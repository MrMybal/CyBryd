// CyBryd - Mod.h
// Mods: content a player installs, described by a manifest (mod.cybryd.json at the mod's root) and run in
// isolation by ModLoader.
//
// Two modes, one format and one loader: a dynamic mod is a directory on disk (modDirectory), a static mod is built
// into the game (modMemory, files embedded at build time).
//
//     cybryd::ModLoader mods(host, policy);
//     (void)mods.addDirectory("Mods");      // every subdirectory with a mod.cybryd.json
//     (void)mods.loadAll();                 // checks, orders, loads; a refused mod does not stop the others
//     for (const cybryd::ModRecord& m : mods.mods()) { ... m.state, m.issues ... }
//
// ModLoader, for each mod (cybrydc mod check runs the same checks without loading):
//   1. reads the manifest (strict JSON, unknown members refused) and the mod's file list;
//   2. checks the CyBryd version range, the dependencies (present, in range, no cycle) and orders the mods;
//   3. checks that the runtimes it names are registered and among ModPolicy::allowedRuntimes: by default the languages
//      with a sandbox of their own, so neither "csharp" (.NET reaches files, processes and the network) nor "luajit";
//      never "python", whatever the policy: CPython runs editor scripts only. Checks the semver range of each API
//      library it uses;
//   4. assigns a profile: the requested one if ModPolicy grants it, else the policy's default one or a refusal;
//      the profile must make every library of the mod visible, and must not allow native FFI, files or network
//      (ScriptLimits::allowNativeFfi, allowFileIo, allowNetwork: LuaJIT's ffi and io step outside the sandbox);
//   5. checks every entry point: a safe relative path, listed by "files", run by one of the mod's runtimes;
//      a Luau, LuaJIT or AngelScript entry point must be source text (bytecode from a mod is refused: those VMs do
//      not validate bytecode), a Wasm one is validated by the engine; native code is refused;
//   6. on load, gives the mod a context of its own (BrydHost::createContext): its own Luau VM, AngelScript engine
//      and Wasm instances, under the limits of its profile; then loads its entry points in order and calls their
//      export ("onLoad", ...).
// A mod that fails is unloaded entirely, and the mods that depend on it are refused.
//
// Manifest (members other than "id", "version" and "entryPoints" may be left out):
//
//     {
//       "id": "com.example.mymod",              // [a-z0-9_.-], 1 to 128 characters
//       "version": "1.3.0",
//       "name": "My mod", "description": "...",
//       "cybryd": "^0.1",                        // CyBryd versions the mod works with (default "*")
//       "dependencies": { "com.example.base": "^2.0" },
//       "runtimes": ["luau", "wasm"],
//       "libraries": { "cy.math": "^1.2" },
//       "requestedProfile": "Mod",
//       "entryPoints": [ { "file": "scripts/main.luau", "export": "onLoad" } ],
//       "files": ["scripts/**", "wasm/*.wasm"]   // what the mod ships (default: everything); * ** ? globs
//     }
//
// Not thread-safe: one thread drives a ModLoader. It must be destroyed (or unloadAll called) before the host shuts
// down.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiProfile.h"
#include "cybryd/core/ApiVersion.h"
#include "cybryd/core/Config.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cybryd {

class BrydHost;

inline constexpr std::string_view kModManifestFile = "mod.cybryd.json";

struct ModDependency {
    std::string id;
    ApiVersionRange versions = ApiVersionRange::any();
};

struct ModEntryPoint {
    std::string file;       ///< Relative to the mod's root, '/'-separated.
    std::string exportName; ///< Called once loaded; empty: none.
};

struct ModManifest {
    std::string id;
    ApiVersion version{};
    std::string name;
    std::string description;
    ApiVersionRange cybryd = ApiVersionRange::any();
    std::vector<ModDependency> dependencies;
    std::vector<std::string> runtimes;
    std::vector<LibraryRequirement> libraries;
    std::string requestedProfile;
    std::vector<ModEntryPoint> entryPoints;
    std::vector<std::string> files; ///< Globs; empty: every file.

    /// InvalidData with `detail` naming the member at fault (malformed JSON, wrong type, unknown member, bad id,
    /// version or range, duplicate dependency or library, unsafe path or glob).
    [[nodiscard]] CYBRYD_CORE_API static Result<ModManifest> parse(std::string_view json, std::string* detail = nullptr);
};

/// Whether `path` is a safe relative mod path: '/'-separated, no empty, "." or ".." segment, no backslash, colon or
/// control character, not absolute.
[[nodiscard]] CYBRYD_CORE_API bool isSafeModPath(std::string_view path) noexcept;
/// Glob match on '/'-separated paths: `*` and `?` within one segment, `**` across segments.
[[nodiscard]] CYBRYD_CORE_API bool matchModGlob(std::string_view pattern, std::string_view path) noexcept;

/// The files of one mod.
class IModFiles {
public:
    virtual ~IModFiles() = default;
    /// Where the mod comes from, for messages ("Mods/mymod", "builtin:base").
    [[nodiscard]] virtual std::string origin() const = 0;
    /// Every file, relative and '/'-separated, sorted.
    [[nodiscard]] virtual Result<std::vector<std::string>> list() const = 0;
    /// One file (a path from list()). LimitExceeded-like failures are OutOfRange.
    [[nodiscard]] virtual Result<std::vector<std::byte>> read(std::string_view path) const = 0;
};

/// A mod on disk (dynamic mod). Symbolic links and files over 64 MiB are left out of list().
[[nodiscard]] CYBRYD_CORE_API std::shared_ptr<IModFiles> modDirectory(std::string path);
/// A mod in memory (static mod): `files` maps relative paths to contents.
[[nodiscard]] CYBRYD_CORE_API std::shared_ptr<IModFiles> modMemory(std::string origin,
                                                                   std::vector<std::pair<std::string, std::string>> files);

enum class ModProfileFallback : u8 {
    Refuse,         ///< A profile the policy does not grant refuses the mod.
    DefaultProfile, ///< ... or the mod gets ModPolicy::defaultProfile (a reduced profile).
};

/// What the host allows mods. A mod requests a profile; the host grants it.
struct ModPolicy {
    std::string defaultProfile = "Mod";          ///< For mods that request none; always grantable.
    std::vector<std::string> grantableProfiles;  ///< Other profiles a mod may get by requesting them.
    ModProfileFallback onDeniedProfile = ModProfileFallback::Refuse;
    /// Languages (runtime names) mods may be written in. Adding one without a sandbox ("csharp", "luajit") trusts every
    /// mod with the process. "python" is refused all the same.
    std::vector<std::string> allowedRuntimes = {"luau", "angelscript", "nodal", "wasm"};
    /// Native code in mods (not sandboxed): needs CYBRYD_ALLOW_NATIVE_MODS=ON as well. Not implemented in this
    /// version: such a mod is refused with NotSupported instead of PermissionDenied.
    bool allowNativeMods = false;
    usize maxFiles = 4096;
    usize maxFileBytes = 64u << 20;
};

enum class ModState : u8 {
    Added,    ///< Read, not checked yet.
    Ready,    ///< Checked: may be loaded.
    Refused,  ///< A check failed (see status and issues).
    Loaded,
    Failed,   ///< Passed the checks, failed while loading.
    Unloaded,
};

[[nodiscard]] CYBRYD_CORE_API std::string_view toString(ModState state) noexcept;

struct ModIssue {
    Status status;
    std::string file;    ///< The file at fault, relative to the mod, if any.
    std::string message;
};

struct ModRecord {
    std::string id;     ///< From the manifest; the origin when the manifest could not be read.
    std::string origin;
    std::optional<ModManifest> manifest;
    std::shared_ptr<IModFiles> files;
    ModState state = ModState::Added;
    Status status;                 ///< Why the mod was refused or failed (the first issue).
    std::vector<ModIssue> issues;
    std::string grantedProfile;    ///< Once checked.
    ScriptContextId context = kDefaultContext; ///< Its own context while loaded.
    std::vector<cysigyr::HostScriptHandle> scripts; ///< Entry points, in load order, while loaded.
};

class ModLoader {
public:
    CYBRYD_CORE_API explicit ModLoader(BrydHost& host, ModPolicy policy = {});
    CYBRYD_CORE_API ~ModLoader();
    ModLoader(const ModLoader&) = delete;
    ModLoader& operator=(const ModLoader&) = delete;

    /// Adds a mod: reads and parses its manifest now. A mod whose manifest cannot be read is still recorded
    /// (state Refused) and the error returned. AlreadyExists when a mod with that id was added.
    CYBRYD_CORE_API Status add(std::shared_ptr<IModFiles> files);
    /// Adds `directory` if it holds a mod.cybryd.json, else each of its subdirectories that does (sorted by name).
    /// Returns how many were added successfully; NotFound when `directory` does not exist.
    CYBRYD_CORE_API Result<usize> addDirectory(std::string_view directory);

    /// Checks every mod that is not loaded (steps 1 to 5 above) and orders them. `compile`: also compiles each
    /// entry point with its runtime's compiler, when it has one, against the mod's profile. Returns the load
    /// order (ids of the Ready mods).
    CYBRYD_CORE_API std::vector<std::string> check(bool compile = true);
    /// check(false), then loads every Ready mod in order. Success when every mod was loaded; otherwise the status of
    /// the first mod that was refused or failed (the others are loaded all the same).
    CYBRYD_CORE_API Status loadAll();
    /// Unloads a mod and, first, the loaded mods that depend on it. NotFound when it is not loaded.
    CYBRYD_CORE_API Status unload(std::string_view id);
    /// Unloads every loaded mod, dependents first.
    CYBRYD_CORE_API void unloadAll() noexcept;

    [[nodiscard]] const std::vector<ModRecord>& mods() const noexcept { return mods_; }
    [[nodiscard]] CYBRYD_CORE_API const ModRecord* find(std::string_view id) const noexcept;
    /// Ids of the loaded mods, in load order.
    [[nodiscard]] CYBRYD_CORE_API std::vector<std::string> loaded() const;
    [[nodiscard]] const ModPolicy& policy() const noexcept { return policy_; }

private:
    ModRecord* findMutable(std::string_view id) noexcept;
    void refuse(ModRecord& mod, Status status, std::string message, std::string file = {});
    void checkOne(ModRecord& mod, bool compile);
    Status loadOne(ModRecord& mod);
    void unloadOne(ModRecord& mod) noexcept;

    BrydHost& host_;
    ModPolicy policy_;
    std::vector<ModRecord> mods_;
    std::vector<std::string> loadOrder_; ///< ids of the loaded mods, in load order
};

} // namespace cybryd
