// CyBryd - Mod.cpp
// Mod manifests, mod files and ModLoader. See Mod.h for the rules.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Mod.h"

#include "Json.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Version.h"

#include "cysokl/io/FileSystem.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace cybryd {
namespace {

constexpr usize kMaxIdLength = 128;
constexpr usize kMaxPathLength = 1024;
constexpr usize kMaxDirectoryDepth = 32;
constexpr usize kMaxManifestBytes = 1u << 20;
constexpr usize kDiskFileLimit = 64u << 20;
constexpr std::string_view kWasmRuntime = "wasm";
constexpr std::string_view kNativeRuntime = "native";
constexpr std::string_view kPythonRuntime = "python"; ///< not sandboxed: the editor's, never a mod's

void setDetail(std::string* detail, std::string text) {
    if (detail != nullptr) {
        *detail = std::move(text);
    }
}

bool isValidModId(std::string_view id) noexcept {
    if (id.empty() || id.size() > kMaxIdLength || id == "." || id == "..") {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
    });
}

bool isNativeFile(std::string_view path) noexcept {
    const usize dot = path.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return ext == ".dll" || ext == ".so" || ext == ".dylib" || ext == ".exe";
}

std::vector<std::string_view> segments(std::string_view path) {
    std::vector<std::string_view> out;
    usize start = 0;
    for (;;) {
        const usize slash = path.find('/', start);
        out.push_back(path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start));
        if (slash == std::string_view::npos) {
            return out;
        }
        start = slash + 1;
    }
}

/// `*` and `?` within one segment.
bool matchSegment(std::string_view pattern, std::string_view text) noexcept {
    usize p = 0;
    usize t = 0;
    usize star = std::string_view::npos;
    usize mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

/// `**` is any number of segments. Only the last one met is ever made longer: whatever an earlier one could take, the
/// last can take too. A match costs at most the segments of the pattern times those of the path.
bool matchSegments(const std::vector<std::string_view>& pattern, const std::vector<std::string_view>& path) noexcept {
    usize p = 0;
    usize t = 0;
    usize star = std::string_view::npos; // after the last `**`
    usize mark = 0;                      // where what follows it was last tried
    while (t < path.size()) {
        if (p < pattern.size() && pattern[p] == "**") {
            star = ++p;
            mark = t;
        } else if (p < pattern.size() && matchSegment(pattern[p], path[t])) {
            ++p;
            ++t;
        } else if (star != std::string_view::npos) {
            p = star;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == "**") {
        ++p;
    }
    return p == pattern.size();
}

// --- Manifest -----------------------------------------------------------------------------------------------------

class ManifestReader {
public:
    explicit ManifestReader(std::string* detail) noexcept : detail_(detail) {}

    Result<ModManifest> read(std::string_view text) {
        std::string error;
        auto doc = json::parse(text, &error, json::Limits{kMaxManifestBytes, 16});
        if (!doc.ok()) {
            return fail("malformed JSON: " + error);
        }
        const json::Value& root = doc.value();
        if (!root.isObject()) {
            return fail("the manifest is not a JSON object");
        }
        static constexpr std::string_view kKnown[] = {"id",       "version",          "name",        "description",
                                                      "cybryd",   "dependencies",     "runtimes",    "libraries",
                                                      "requestedProfile", "entryPoints", "files"};
        for (const auto& [key, value] : root.object) {
            if (std::find(std::begin(kKnown), std::end(kKnown), key) == std::end(kKnown)) {
                return fail("unknown member '" + key + "'");
            }
        }
        ModManifest m{};
        CY_TRY_ASSIGN(m.id, requiredString(root, "id"));
        if (!isValidModId(m.id)) {
            return fail("'id' must be 1 to 128 characters among a-z 0-9 _ . -");
        }
        CY_TRY_ASSIGN(const std::string version, requiredString(root, "version"));
        const auto v = ApiVersion::parse(version);
        if (!v) {
            return fail("'version' is not a version (\"1.2.3\")");
        }
        m.version = *v;
        CY_TRY_ASSIGN(m.name, optionalString(root, "name"));
        CY_TRY_ASSIGN(m.description, optionalString(root, "description"));
        CY_TRY_ASSIGN(m.requestedProfile, optionalString(root, "requestedProfile"));
        if (const json::Value* c = root.find("cybryd")) {
            CY_TRY_ASSIGN(m.cybryd, range(*c, "cybryd"));
        }
        if (const json::Value* deps = root.find("dependencies")) {
            if (!deps->isObject()) {
                return fail("'dependencies' must be an object of id: version range");
            }
            for (const auto& [id, r] : deps->object) {
                if (!isValidModId(id)) {
                    return fail("dependency '" + id + "' is not a valid mod id");
                }
                if (id == m.id) {
                    return fail("a mod cannot depend on itself");
                }
                CY_TRY_ASSIGN(const ApiVersionRange versions, range(r, "dependencies." + id));
                m.dependencies.push_back(ModDependency{id, versions});
            }
        }
        if (const json::Value* runtimes = root.find("runtimes")) {
            CY_TRY_ASSIGN(m.runtimes, stringArray(*runtimes, "runtimes"));
            for (usize i = 0; i < m.runtimes.size(); ++i) {
                if (m.runtimes[i].empty()) {
                    return fail("'runtimes' has an empty name");
                }
                if (std::find(m.runtimes.begin(), m.runtimes.begin() + static_cast<std::ptrdiff_t>(i), m.runtimes[i]) !=
                    m.runtimes.begin() + static_cast<std::ptrdiff_t>(i)) {
                    return fail("'runtimes' lists '" + m.runtimes[i] + "' twice");
                }
            }
        }
        if (const json::Value* libs = root.find("libraries")) {
            if (!libs->isObject()) {
                return fail("'libraries' must be an object of name: version range");
            }
            for (const auto& [name, r] : libs->object) {
                if (name.empty()) {
                    return fail("'libraries' has an empty name");
                }
                CY_TRY_ASSIGN(const ApiVersionRange versions, range(r, "libraries." + name));
                m.libraries.push_back(LibraryRequirement{name, versions});
            }
        }
        const json::Value* entries = root.find("entryPoints");
        if (entries == nullptr || !entries->isArray() || entries->array.empty()) {
            return fail("'entryPoints' must be a non-empty array");
        }
        for (const json::Value& e : entries->array) {
            if (!e.isObject()) {
                return fail("each entry point must be an object { \"file\": ..., \"export\": ... }");
            }
            for (const auto& [key, value] : e.object) {
                if (key != "file" && key != "export") {
                    return fail("unknown member '" + key + "' in an entry point");
                }
            }
            ModEntryPoint ep{};
            CY_TRY_ASSIGN(ep.file, requiredString(e, "file"));
            CY_TRY_ASSIGN(ep.exportName, optionalString(e, "export"));
            if (!isSafeModPath(ep.file)) {
                return fail("entry point '" + ep.file + "' is not a safe relative path");
            }
            for (const ModEntryPoint& other : m.entryPoints) {
                if (other.file == ep.file) {
                    return fail("entry point '" + ep.file + "' is listed twice");
                }
            }
            m.entryPoints.push_back(std::move(ep));
        }
        if (const json::Value* files = root.find("files")) {
            CY_TRY_ASSIGN(m.files, stringArray(*files, "files"));
            for (const std::string& glob : m.files) {
                if (!isSafeModPath(glob)) {
                    return fail("'files' pattern '" + glob + "' is not a safe relative path");
                }
            }
        }
        return m;
    }

private:
    Status fail(std::string message) {
        setDetail(detail_, std::move(message));
        return Status(ErrorCode::InvalidData, "Invalid mod manifest");
    }

    Result<std::string> requiredString(const json::Value& object, std::string_view key) {
        const json::Value* v = object.find(key);
        if (v == nullptr) {
            return fail("'" + std::string(key) + "' is missing");
        }
        if (!v->isString()) {
            return fail("'" + std::string(key) + "' must be a string");
        }
        return v->string;
    }

    Result<std::string> optionalString(const json::Value& object, std::string_view key) {
        const json::Value* v = object.find(key);
        if (v == nullptr) {
            return std::string();
        }
        if (!v->isString()) {
            return fail("'" + std::string(key) + "' must be a string");
        }
        return v->string;
    }

    Result<ApiVersionRange> range(const json::Value& v, const std::string& where) {
        if (!v.isString()) {
            return fail("'" + where + "' must be a version range string (\"^1.2\")");
        }
        const auto r = ApiVersionRange::parse(v.string);
        if (!r) {
            return fail("'" + where + "' is not a version range: \"" + v.string + "\"");
        }
        return *r;
    }

    Result<std::vector<std::string>> stringArray(const json::Value& v, std::string_view where) {
        if (!v.isArray()) {
            return fail("'" + std::string(where) + "' must be an array of strings");
        }
        std::vector<std::string> out;
        for (const json::Value& e : v.array) {
            if (!e.isString()) {
                return fail("'" + std::string(where) + "' must be an array of strings");
            }
            out.push_back(e.string);
        }
        return out;
    }

    std::string* detail_;
};

// --- Mod files ----------------------------------------------------------------------------------------------------

class DirectoryFiles final : public IModFiles {
public:
    explicit DirectoryFiles(std::string root) : root_(std::move(root)) {}

    [[nodiscard]] std::string origin() const override { return root_; }

    [[nodiscard]] Result<std::vector<std::string>> list() const override {
        std::vector<std::string> out;
        CY_TRY(walk(cysokl::Path(root_), std::string(), 0, out));
        std::sort(out.begin(), out.end());
        return out;
    }

    [[nodiscard]] Result<std::vector<std::byte>> read(std::string_view path) const override {
        if (!isSafeModPath(path)) {
            return Status(ErrorCode::InvalidArgument, "Unsafe mod path");
        }
        const cysokl::Path full = cysokl::Path(root_) / path;
        const auto info = cysokl::fs::stat(full);
        if (!info.ok() || info.value().type != cysokl::fs::FileType::File) {
            return Status(ErrorCode::NotFound, "No such file in the mod");
        }
        if (info.value().size > kDiskFileLimit) {
            return Status(ErrorCode::OutOfRange, "Mod file too large");
        }
        cysokl::Vector<u8> bytes;
        CY_TRY(cysokl::fs::readFile(full, bytes));
        std::vector<std::byte> out(bytes.size());
        if (!out.empty()) {
            std::memcpy(out.data(), bytes.data(), bytes.size());
        }
        return out;
    }

private:
    static Status walk(const cysokl::Path& dir, const std::string& prefix, usize depth, std::vector<std::string>& out) {
        if (depth > kMaxDirectoryDepth) {
            return Status(ErrorCode::OutOfRange, "Mod directories nested too deeply");
        }
        cysokl::Vector<cysokl::fs::DirectoryEntry> entries;
        CY_TRY(cysokl::fs::listDirectory(dir, entries));
        for (const cysokl::fs::DirectoryEntry& e : entries) {
            const std::string name(e.name.view());
            const std::string rel = prefix.empty() ? name : prefix + "/" + name;
            if (e.type == cysokl::fs::FileType::File) {
                out.push_back(rel);
            } else if (e.type == cysokl::fs::FileType::Directory) {
                CY_TRY(walk(dir / name, rel, depth + 1, out));
            }
        }
        return Status::success();
    }

    std::string root_;
};

class MemoryFiles final : public IModFiles {
public:
    MemoryFiles(std::string origin, std::vector<std::pair<std::string, std::string>> files) : origin_(std::move(origin)) {
        for (auto& [path, content] : files) {
            files_[std::move(path)] = std::move(content);
        }
    }

    [[nodiscard]] std::string origin() const override { return origin_; }

    [[nodiscard]] Result<std::vector<std::string>> list() const override {
        std::vector<std::string> out;
        for (const auto& [path, content] : files_) {
            if (isSafeModPath(path)) {
                out.push_back(path);
            }
        }
        return out; // std::map: sorted
    }

    [[nodiscard]] Result<std::vector<std::byte>> read(std::string_view path) const override {
        const auto it = files_.find(std::string(path));
        if (it == files_.end() || !isSafeModPath(path)) {
            return Status(ErrorCode::NotFound, "No such file in the mod");
        }
        std::vector<std::byte> out(it->second.size());
        if (!out.empty()) {
            std::memcpy(out.data(), it->second.data(), it->second.size());
        }
        return out;
    }

private:
    std::string origin_;
    std::map<std::string, std::string> files_;
};

std::string_view textOf(const std::vector<std::byte>& bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string virtualPathOf(const ModRecord& mod, std::string_view file) {
    return "mods/" + mod.id + "/" + std::string(file);
}

} // namespace

// --- Free functions -----------------------------------------------------------------------------------------------

bool isSafeModPath(std::string_view path) noexcept {
    if (path.empty() || path.size() > kMaxPathLength || path.front() == '/') {
        return false;
    }
    for (const char c : path) {
        if (c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20 || c == 0x7F) {
            return false;
        }
    }
    for (const std::string_view s : segments(path)) {
        if (s.empty() || s == "." || s == "..") {
            return false;
        }
    }
    return true;
}

bool matchModGlob(std::string_view pattern, std::string_view path) noexcept {
    return matchSegments(segments(pattern), segments(path));
}

Result<ModManifest> ModManifest::parse(std::string_view json, std::string* detail) {
    return ManifestReader(detail).read(json);
}

std::shared_ptr<IModFiles> modDirectory(std::string path) { return std::make_shared<DirectoryFiles>(std::move(path)); }

std::shared_ptr<IModFiles> modMemory(std::string origin, std::vector<std::pair<std::string, std::string>> files) {
    return std::make_shared<MemoryFiles>(std::move(origin), std::move(files));
}

std::string_view toString(ModState state) noexcept {
    switch (state) {
    case ModState::Added: return "added";
    case ModState::Ready: return "ready";
    case ModState::Refused: return "refused";
    case ModState::Loaded: return "loaded";
    case ModState::Failed: return "failed";
    case ModState::Unloaded: return "unloaded";
    }
    return "unknown";
}

// --- ModLoader ----------------------------------------------------------------------------------------------------

ModLoader::ModLoader(BrydHost& host, ModPolicy policy) : host_(host), policy_(std::move(policy)) {}

ModLoader::~ModLoader() { unloadAll(); }

ModRecord* ModLoader::findMutable(std::string_view id) noexcept {
    // The loaded one first, then the first added.
    for (ModRecord& m : mods_) {
        if (m.id == id && m.state == ModState::Loaded) {
            return &m;
        }
    }
    for (ModRecord& m : mods_) {
        if (m.id == id) {
            return &m;
        }
    }
    return nullptr;
}

const ModRecord* ModLoader::find(std::string_view id) const noexcept {
    return const_cast<ModLoader*>(this)->findMutable(id);
}

std::vector<std::string> ModLoader::loaded() const { return loadOrder_; }

void ModLoader::refuse(ModRecord& mod, Status status, std::string message, std::string file) {
    if (mod.issues.empty()) {
        mod.status = status;
    }
    mod.issues.push_back(ModIssue{status, std::move(file), std::move(message)});
    mod.state = ModState::Refused;
}

Status ModLoader::add(std::shared_ptr<IModFiles> files) {
    if (!files) {
        return Status(ErrorCode::InvalidArgument, "Null mod files");
    }
    ModRecord mod{};
    mod.origin = files->origin();
    mod.id = mod.origin;
    mod.files = files;
    Status result = Status::success();
    auto manifestBytes = files->read(kModManifestFile);
    if (!manifestBytes.ok()) {
        refuse(mod, Status(ErrorCode::NotFound, "The mod has no manifest"),
               "no " + std::string(kModManifestFile) + " at the root of the mod", std::string(kModManifestFile));
        result = mod.status;
    } else {
        std::string detail;
        auto manifest = ModManifest::parse(textOf(manifestBytes.value()), &detail);
        if (!manifest.ok()) {
            refuse(mod, manifest.status(), std::move(detail), std::string(kModManifestFile));
            result = mod.status;
        } else {
            mod.id = manifest.value().id;
            mod.manifest = std::move(manifest).value();
            for (const ModRecord& other : mods_) {
                if (other.manifest && other.id == mod.id) {
                    refuse(mod, Status(ErrorCode::AlreadyExists, "Another mod has the same id"),
                           "the mod '" + mod.id + "' is already added from " + other.origin);
                    result = mod.status;
                    break;
                }
            }
        }
    }
    mods_.push_back(std::move(mod));
    return result;
}

Result<usize> ModLoader::addDirectory(std::string_view directory) {
    const cysokl::Path dir(directory);
    if (!cysokl::fs::isDirectory(dir)) {
        return Status(ErrorCode::NotFound, "No such mod directory");
    }
    if (cysokl::fs::isFile(dir / kModManifestFile)) {
        return add(modDirectory(std::string(directory))).ok() ? usize{1} : usize{0};
    }
    cysokl::Vector<cysokl::fs::DirectoryEntry> entries;
    CY_TRY(cysokl::fs::listDirectory(dir, entries));
    usize added = 0;
    for (const cysokl::fs::DirectoryEntry& e : entries) {
        if (e.type != cysokl::fs::FileType::Directory) {
            continue;
        }
        const cysokl::Path sub = dir / e.name.view();
        if (cysokl::fs::isFile(sub / kModManifestFile)) {
            if (add(modDirectory(std::string(sub.view()))).ok()) {
                ++added;
            }
        }
    }
    return added;
}

void ModLoader::checkOne(ModRecord& mod, bool compile) {
    const ModManifest& m = *mod.manifest;
    const ApiVersion cybrydVersion{CYBRYD_VERSION_MAJOR, CYBRYD_VERSION_MINOR, CYBRYD_VERSION_PATCH};
    if (!m.cybryd.contains(cybrydVersion)) {
        refuse(mod, Status(ErrorCode::VersionMismatch, "The mod needs another CyBryd version"),
               "the mod needs another CyBryd version than " CYBRYD_VERSION_STRING);
        return;
    }

    auto listed = mod.files->list();
    if (!listed.ok()) {
        refuse(mod, listed.status(), "the files of the mod could not be listed");
        return;
    }
    const std::vector<std::string>& files = listed.value();
    if (files.size() > policy_.maxFiles) {
        refuse(mod, Status(ErrorCode::OutOfRange, "The mod has too many files"),
               "the mod has " + std::to_string(files.size()) + " files, at most " + std::to_string(policy_.maxFiles));
        return;
    }

    const bool nativeAllowed =
#if defined(CYBRYD_ALLOW_NATIVE_MODS) && CYBRYD_ALLOW_NATIVE_MODS
        policy_.allowNativeMods;
#else
        false;
#endif
    const auto refuseNative = [&](std::string file) {
        if (nativeAllowed) {
            refuse(mod, Status(ErrorCode::NotSupported, "Native mods are not implemented yet"),
                   "native code is allowed, but this version of CyBryd cannot load it", std::move(file));
        } else {
            refuse(mod, Status(ErrorCode::PermissionDenied, "Native code is not allowed in mods"),
                   "native code is not allowed in mods (CYBRYD_ALLOW_NATIVE_MODS and the host's consent)",
                   std::move(file));
        }
    };

    for (const std::string& runtime : m.runtimes) {
        if (runtime == kNativeRuntime) {
            refuseNative({});
            return;
        }
        if (runtime == kPythonRuntime) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "Mods never run Python"),
                   "Python is not sandboxed: it runs editor scripts, never mods");
            return;
        }
        if (host_.findRuntime(runtime) == nullptr) {
            refuse(mod, Status(ErrorCode::NotFound, "The mod needs a runtime the host does not have"),
                   "runtime '" + runtime + "' is not available");
            return;
        }
        if (std::find(policy_.allowedRuntimes.begin(), policy_.allowedRuntimes.end(), runtime) ==
            policy_.allowedRuntimes.end()) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "The mod's language is not allowed in mods"),
                   "runtime '" + runtime + "' is not allowed in mods (ModPolicy::allowedRuntimes)");
            return;
        }
    }

    // The profile: requested, granted by the policy, defined on the host.
    const std::string requested = m.requestedProfile.empty() ? policy_.defaultProfile : m.requestedProfile;
    std::string granted = requested;
    const bool grantable = requested == policy_.defaultProfile ||
                           std::find(policy_.grantableProfiles.begin(), policy_.grantableProfiles.end(), requested) !=
                               policy_.grantableProfiles.end();
    if (!grantable) {
        if (policy_.onDeniedProfile == ModProfileFallback::Refuse) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "The requested profile is not granted to mods"),
                   "profile '" + requested + "' is not granted to mods");
            return;
        }
        granted = policy_.defaultProfile;
    }
    const auto profile = host_.profiles().find(granted);
    if (!profile) {
        refuse(mod, Status(ErrorCode::NotFound, "The mod's profile is not defined on the host"),
               "profile '" + granted + "' is not defined on the host");
        return;
    }
    // Native FFI, file and network access step outside the sandbox: never given to a mod, whatever the policy.
    const cysigyr::ScriptLimits& limits = profile->desc.limits;
    if (limits.allowNativeFfi || limits.allowFileIo || limits.allowNetwork) {
        refuse(mod, Status(ErrorCode::PermissionDenied, "The mod's profile allows native FFI, files or network"),
               "profile '" + granted + "' allows native FFI, file or network access, never granted to mods");
        return;
    }
    mod.grantedProfile = granted;

    for (const LibraryRequirement& req : m.libraries) {
        const auto lib = host_.libraries().find(req.name);
        if (!lib) {
            refuse(mod, Status(ErrorCode::NotFound, "The mod needs an API library the host does not declare"),
                   "API library '" + req.name + "' is not declared");
            return;
        }
        if (!req.versions.contains(lib->version)) {
            refuse(mod, Status(ErrorCode::VersionMismatch, "The mod needs another version of an API library"),
                   "API library '" + req.name + "' is " + lib->version.toString() + ", outside the mod's range");
            return;
        }
        if (!profile->allowsLibrary(req.name)) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "The mod's profile does not give one of its libraries"),
                   "profile '" + granted + "' does not give API library '" + req.name + "'");
            return;
        }
    }

    for (const ModEntryPoint& ep : m.entryPoints) {
        if (!std::binary_search(files.begin(), files.end(), ep.file)) {
            refuse(mod, Status(ErrorCode::NotFound, "An entry point file is missing"), "no such file", ep.file);
            return;
        }
        if (!m.files.empty() && std::none_of(m.files.begin(), m.files.end(), [&](const std::string& glob) {
                return matchModGlob(glob, ep.file);
            })) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "An entry point is not among the mod's files"),
                   "the file is not matched by the manifest's 'files'", ep.file);
            return;
        }
        if (isNativeFile(ep.file)) {
            refuseNative(ep.file);
            return;
        }
        const cysigyr::IScriptRuntime* runtime = host_.scriptHost().findRuntimeForPath(ep.file);
        if (runtime == nullptr) {
            refuse(mod, Status(ErrorCode::NotSupported, "No runtime runs an entry point"),
                   "no registered runtime handles this file type", ep.file);
            return;
        }
        const std::string runtimeName(runtime->runtimeName());
        if (std::find(m.runtimes.begin(), m.runtimes.end(), runtimeName) == m.runtimes.end()) {
            refuse(mod, Status(ErrorCode::InvalidData, "An entry point needs a runtime the manifest does not list"),
                   "runtime '" + runtimeName + "' is not listed in 'runtimes'", ep.file);
            return;
        }
        auto bytes = mod.files->read(ep.file);
        if (!bytes.ok()) {
            refuse(mod, bytes.status(), "the file could not be read", ep.file);
            return;
        }
        if (bytes.value().size() > policy_.maxFileBytes) {
            refuse(mod, Status(ErrorCode::OutOfRange, "An entry point file is too large"),
                   "the file is larger than ModPolicy::maxFileBytes", ep.file);
            return;
        }
        if (runtimeName != kWasmRuntime && textOf(bytes.value()).find('\0') != std::string_view::npos) {
            refuse(mod, Status(ErrorCode::PermissionDenied, "Bytecode is not accepted from mods"),
                   "this is not source text: a mod ships " + runtimeName + " source, never bytecode", ep.file);
            return;
        }
        if (compile) {
            const std::string virtualPath = virtualPathOf(mod, ep.file);
            CompileInput input{};
            input.virtualPath = virtualPath;
            input.source = cysokl::ByteSpan(bytes.value().data(), bytes.value().size());
            input.context = profile->context;
            auto out = host_.compile(runtimeName, input);
            if (!out.ok()) {
                if (out.status().code() != ErrorCode::NotSupported) {
                    refuse(mod, out.status(), "the runtime's compiler could not run", ep.file);
                    return;
                }
            } else if (out.value().hasErrors()) {
                std::string message = "compile error";
                for (const cysigyr::ScriptDiagnostic& d : out.value().diagnostics) {
                    if (d.severity == cysigyr::ScriptDiagnosticSeverity::Error) {
                        message = d.line != 0 ? std::to_string(d.line) + ": " + d.message : d.message;
                        break;
                    }
                }
                refuse(mod, Status(ErrorCode::InvalidData, "An entry point does not compile"), std::move(message),
                       ep.file);
                return;
            }
        }
    }
    mod.state = ModState::Ready;
}

std::vector<std::string> ModLoader::check(bool compile) {
    // Per-mod checks.
    for (usize i = 0; i < mods_.size(); ++i) {
        ModRecord& mod = mods_[i];
        if (mod.state == ModState::Loaded || !mod.manifest) {
            continue;
        }
        mod.issues.clear();
        mod.status = Status::success();
        mod.grantedProfile.clear();
        mod.state = ModState::Added;
        const bool duplicate = std::any_of(mods_.begin(), mods_.begin() + static_cast<std::ptrdiff_t>(i),
                                           [&](const ModRecord& other) {
                                               return other.manifest && other.id == mod.id;
                                           }) ||
                               std::any_of(mods_.begin() + static_cast<std::ptrdiff_t>(i) + 1, mods_.end(),
                                           [&](const ModRecord& other) {
                                               return other.id == mod.id && other.state == ModState::Loaded;
                                           });
        if (duplicate) {
            refuse(mod, Status(ErrorCode::AlreadyExists, "Another mod has the same id"),
                   "another mod with the id '" + mod.id + "' comes first");
            continue;
        }
        checkOne(mod, compile);
    }

    // Dependencies: present (loaded or ready), in range; a refusal may refuse dependents, so repeat until stable.
    const auto provider = [&](std::string_view id) -> const ModRecord* {
        for (const ModRecord& m : mods_) {
            if (m.id == id && (m.state == ModState::Loaded || m.state == ModState::Ready)) {
                return &m;
            }
        }
        return nullptr;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (ModRecord& mod : mods_) {
            if (mod.state != ModState::Ready) {
                continue;
            }
            for (const ModDependency& dep : mod.manifest->dependencies) {
                const ModRecord* p = provider(dep.id);
                if (p == nullptr) {
                    refuse(mod, Status(ErrorCode::NotFound, "A dependency is missing or refused"),
                           "dependency '" + dep.id + "' is not available");
                    changed = true;
                    break;
                }
                if (!dep.versions.contains(p->manifest->version)) {
                    refuse(mod, Status(ErrorCode::VersionMismatch, "A dependency has another version"),
                           "dependency '" + dep.id + "' is " + p->manifest->version.toString() +
                               ", outside the mod's range");
                    changed = true;
                    break;
                }
            }
        }
    }

    // Order (Kahn, ready mods by id): a mod after its dependencies. What remains is a cycle.
    std::vector<std::string> order;
    std::vector<ModRecord*> pending;
    for (ModRecord& mod : mods_) {
        if (mod.state == ModState::Ready) {
            pending.push_back(&mod);
        }
    }
    std::sort(pending.begin(), pending.end(), [](const ModRecord* a, const ModRecord* b) { return a->id < b->id; });
    for (bool progress = true; progress && !pending.empty();) {
        progress = false;
        for (auto it = pending.begin(); it != pending.end(); ++it) {
            const ModRecord& mod = **it;
            const bool satisfied = std::all_of(
                mod.manifest->dependencies.begin(), mod.manifest->dependencies.end(), [&](const ModDependency& dep) {
                    const ModRecord* p = provider(dep.id);
                    return p != nullptr && (p->state == ModState::Loaded ||
                                            std::find(order.begin(), order.end(), dep.id) != order.end());
                });
            if (satisfied) {
                order.push_back(mod.id);
                pending.erase(it);
                progress = true;
                break; // restart: keeps the order by id among the mods that became ready
            }
        }
    }
    for (ModRecord* mod : pending) {
        refuse(*mod, Status(ErrorCode::InvalidData, "Dependency cycle"), "the mod is part of a dependency cycle, or depends on one");
    }
    return order;
}

Status ModLoader::loadOne(ModRecord& mod) {
    const auto fail = [&](Status status, std::string message, std::string file) {
        unloadOne(mod);
        if (mod.issues.empty()) {
            mod.status = status;
        }
        mod.issues.push_back(ModIssue{status, std::move(file), std::move(message)});
        mod.state = ModState::Failed;
        return status;
    };
    for (const ModDependency& dep : mod.manifest->dependencies) {
        const ModRecord* p = find(dep.id);
        if (p == nullptr || p->state != ModState::Loaded) {
            return fail(Status(ErrorCode::Unavailable, "A dependency is not loaded"),
                        "dependency '" + dep.id + "' did not load", {});
        }
    }
    auto context = host_.createContext(mod.grantedProfile);
    if (!context.ok()) {
        return fail(context.status(), "no context for profile '" + mod.grantedProfile + "'", {});
    }
    mod.context = context.value();
    for (const ModEntryPoint& ep : mod.manifest->entryPoints) {
        auto bytes = mod.files->read(ep.file);
        if (!bytes.ok()) {
            return fail(bytes.status(), "the file could not be read", ep.file);
        }
        const cysigyr::IScriptRuntime* runtime = host_.scriptHost().findRuntimeForPath(ep.file);
        if (runtime == nullptr) {
            return fail(Status(ErrorCode::NotSupported, "No runtime runs an entry point"),
                        "no registered runtime handles this file type", ep.file);
        }
        const std::string runtimeName(runtime->runtimeName());
        const std::string virtualPath = virtualPathOf(mod, ep.file);
        cysigyr::ScriptLoadRequest request{};
        request.virtualPath = virtualPath;
        request.payload = cysokl::ByteSpan(bytes.value().data(), bytes.value().size());
        request.kind = runtimeName == kWasmRuntime ? cysigyr::ScriptSourceKind::PrecompiledBytecode
                                                   : cysigyr::ScriptSourceKind::TextSource;
        request.context = mod.context;
        auto handle = host_.scriptHost().loadScript(runtimeName, request);
        if (!handle.ok()) {
            return fail(handle.status(), "the entry point did not load", ep.file);
        }
        mod.scripts.push_back(handle.value());
        if (!ep.exportName.empty()) {
            auto r = host_.scriptHost().invokeExport(handle.value(), ep.exportName);
            if (!r.ok()) {
                return fail(r.status(), "export '" + ep.exportName + "' failed", ep.file);
            }
        }
    }
    mod.state = ModState::Loaded;
    loadOrder_.push_back(mod.id);
    return Status::success();
}

Status ModLoader::loadAll() {
    const std::vector<std::string> order = check(false);
    Status first = Status::success();
    for (const ModRecord& mod : mods_) {
        if (mod.state == ModState::Refused && first.ok()) {
            first = mod.status;
        }
    }
    for (const std::string& id : order) {
        ModRecord* mod = nullptr;
        for (ModRecord& m : mods_) {
            if (m.id == id && m.state == ModState::Ready) {
                mod = &m;
                break;
            }
        }
        if (mod == nullptr) {
            continue;
        }
        const Status s = loadOne(*mod);
        if (s.failed() && first.ok()) {
            first = s;
        }
    }
    return first;
}

void ModLoader::unloadOne(ModRecord& mod) noexcept {
    for (auto it = mod.scripts.rbegin(); it != mod.scripts.rend(); ++it) {
        (void)host_.scriptHost().unloadScript(*it);
    }
    mod.scripts.clear();
    if (mod.context != kDefaultContext) {
        (void)host_.releaseContext(mod.context);
        mod.context = kDefaultContext;
    }
}

Status ModLoader::unload(std::string_view id) {
    ModRecord* mod = findMutable(id);
    if (mod == nullptr || mod->state != ModState::Loaded) {
        return Status(ErrorCode::NotFound, "No loaded mod with that id");
    }
    // Dependents first, latest loaded first.
    const std::vector<std::string> order = loadOrder_;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const ModRecord* other = find(*it);
        if (other == nullptr || other->state != ModState::Loaded || other->id == id) {
            continue;
        }
        const auto& deps = other->manifest->dependencies;
        if (std::any_of(deps.begin(), deps.end(), [&](const ModDependency& d) { return d.id == id; })) {
            (void)unload(other->id);
        }
    }
    mod = findMutable(id);
    unloadOne(*mod);
    mod->state = ModState::Unloaded;
    std::erase(loadOrder_, std::string(id));
    return Status::success();
}

void ModLoader::unloadAll() noexcept {
    while (!loadOrder_.empty()) {
        const std::string id = loadOrder_.back();
        if (unload(id).failed()) {
            std::erase(loadOrder_, id);
        }
    }
}

} // namespace cybryd
