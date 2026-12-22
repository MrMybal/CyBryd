// CyBryd - csharp/ManagedHost.cpp
// Shared helpers of the managed host, and the CoreCLR host (hostfxr) of desktop builds. The Mono host of Android
// builds is MonoHost.cpp.
//
// CoreCLR: hostfxr is found in <dotnet root>/host/fxr/<newest version>/ (what nethost does), initialized from
// CyBryd.runtimeconfig.json (.NET 8, rolling forward to the newest installed major version), then CyBryd.dll is
// loaded into the default AssemblyLoadContext and Bridge.Initialize, an [UnmanagedCallersOnly] method, is called
// through its function pointer.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "ManagedHost.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace cybryd::csharp::detail {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

std::string toUtf8(const fs::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

} // namespace

std::string executableDirectory() {
#if defined(_WIN32)
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) {
            return {};
        }
        if (n < buffer.size()) {
            buffer.resize(n);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return toUtf8(fs::path(buffer).parent_path());
#elif defined(__APPLE__)
    u32 size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    return fs::path(buffer.c_str()).parent_path().string();
#else
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : self.parent_path().string();
#endif
}

bool fileExists(const std::string& path) {
    std::error_code ec;
    return !path.empty() && fs::is_regular_file(toPath(path), ec);
}

namespace {

std::string env(const char* name) {
#if defined(_WIN32)
    // getenv is deprecated by MSVC; the wide API also handles non-ASCII paths.
    std::wstring wname(name, name + std::char_traits<char>::length(name));
    const DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (n == 0) {
        return {};
    }
    std::wstring value(n, L'\0');
    const DWORD got = GetEnvironmentVariableW(wname.c_str(), value.data(), n);
    value.resize(got);
    return toUtf8(fs::path(value));
#else
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
#endif
}

std::string join(const std::string& dir, std::string_view name) {
    return toUtf8(toPath(dir) / toPath(std::string(name)));
}

} // namespace

std::string managedDirectory(const CSharpRuntimeOptions& options) {
    std::vector<std::string> candidates;
    if (!options.managedDir.empty()) {
        return options.managedDir;
    }
    if (std::string e = env("CYBRYD_CSHARP_DIR"); !e.empty()) {
        return e;
    }
    if (std::string exe = executableDirectory(); !exe.empty()) {
        candidates.push_back(join(exe, "csharp"));
    }
#if defined(CYBRYD_CSHARP_BUILD_DIR)
    candidates.emplace_back(CYBRYD_CSHARP_BUILD_DIR);
#endif
    for (const std::string& dir : candidates) {
        if (fileExists(join(dir, "CyBryd.dll"))) {
            return dir;
        }
    }
    return candidates.empty() ? std::string() : candidates.front();
}

std::string bridgeConfig(const CSharpRuntimeOptions& options, const std::string& dotnetRoot) {
    std::string config;
    const auto line = [&](std::string_view key, const std::string& value) {
        if (!value.empty()) {
            config.append(key).append("=").append(value).append("\n");
        }
    };
    line("dotnet_root", dotnetRoot);
    line("roslyn", options.roslynDir);
    line("references", options.referenceDir);
    return config;
}

#if !(defined(CYBRYD_CSHARP_MONO) && CYBRYD_CSHARP_MONO)

namespace {

#if defined(_WIN32)
using char_t = wchar_t;
#define CYBRYD_HOSTFXR_CALL __cdecl
#define CYBRYD_DELEGATE_CALL __stdcall
std::wstring native(const std::string& utf8) { return toPath(utf8).wstring(); }
constexpr const char* kHostfxrName = "hostfxr.dll";
#else
using char_t = char;
#define CYBRYD_HOSTFXR_CALL
#define CYBRYD_DELEGATE_CALL
std::string native(const std::string& utf8) { return utf8; }
#if defined(__APPLE__)
constexpr const char* kHostfxrName = "libhostfxr.dylib";
#else
constexpr const char* kHostfxrName = "libhostfxr.so";
#endif
#endif

struct HostfxrParameters {
    size_t size;
    const char_t* hostPath;
    const char_t* dotnetRoot;
};

using InitializeForRuntimeConfigFn = i32(CYBRYD_HOSTFXR_CALL*)(const char_t*, const HostfxrParameters*, void**);
using GetRuntimeDelegateFn = i32(CYBRYD_HOSTFXR_CALL*)(void*, i32, void**);
using CloseFn = i32(CYBRYD_HOSTFXR_CALL*)(void*);
using ErrorWriterFn = void(CYBRYD_HOSTFXR_CALL*)(const char_t*);
using SetErrorWriterFn = ErrorWriterFn(CYBRYD_HOSTFXR_CALL*)(ErrorWriterFn);
using LoadAssemblyFn = i32(CYBRYD_DELEGATE_CALL*)(const char_t*, void*, void*);
using GetFunctionPointerFn = i32(CYBRYD_DELEGATE_CALL*)(const char_t*, const char_t*, const char_t*, void*, void*,
                                                        void**);

constexpr i32 kDelegateGetFunctionPointer = 6; // hdt_get_function_pointer
constexpr i32 kDelegateLoadAssembly = 7;       // hdt_load_assembly (.NET 8)

std::string& hostfxrErrors() {
    static std::string text;
    return text;
}

void CYBRYD_HOSTFXR_CALL recordHostfxrError(const char_t* message) {
    if (message == nullptr) {
        return;
    }
#if defined(_WIN32)
    hostfxrErrors().append(toUtf8(fs::path(message)));
#else
    hostfxrErrors().append(message);
#endif
    hostfxrErrors().append("\n");
}

void* openLibrary(const std::string& path) {
#if defined(_WIN32)
    // Without a dialog box from Windows ("Bad Image") when the file is damaged: the caller reports the error.
    DWORD previous = 0;
    const bool set = SetThreadErrorMode(GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX,
                                        &previous) != 0;
    auto* library = reinterpret_cast<void*>(LoadLibraryW(native(path).c_str()));
    if (set) {
        SetThreadErrorMode(previous, nullptr);
    }
    return library;
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void* symbol(void* library, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
    return dlsym(library, name);
#endif
}

template <typename Fn>
Fn function(void* library, const char* name) {
    return reinterpret_cast<Fn>(symbol(library, name));
}

/// .NET installation candidates, in order.
std::vector<std::string> dotnetRoots(const CSharpRuntimeOptions& options) {
    std::vector<std::string> roots;
    if (!options.dotnetRoot.empty()) {
        roots.push_back(options.dotnetRoot);
        return roots;
    }
    for (const char* var : {"DOTNET_ROOT", "DOTNET_ROOT_X64"}) {
        if (std::string e = env(var); !e.empty()) {
            roots.push_back(e);
        }
    }
#if defined(_WIN32)
    for (const char* var : {"ProgramW6432", "ProgramFiles"}) {
        if (std::string e = env(var); !e.empty()) {
            roots.push_back(join(e, "dotnet"));
        }
    }
#elif defined(__APPLE__)
    roots.emplace_back("/usr/local/share/dotnet");
    roots.emplace_back("/opt/homebrew/share/dotnet");
#else
    roots.emplace_back("/usr/share/dotnet");
    roots.emplace_back("/usr/lib/dotnet");
    roots.emplace_back("/usr/lib64/dotnet");
    roots.emplace_back("/usr/local/share/dotnet");
    roots.emplace_back("/opt/dotnet");
    if (std::string home = env("HOME"); !home.empty()) {
        roots.push_back(join(home, ".dotnet"));
    }
#endif
    return roots;
}

/// Numeric comparison of "8.0.20" style versions (a preview suffix sorts before the release).
std::vector<int> versionKey(const std::string& name) {
    std::vector<int> key;
    int current = 0;
    bool any = false;
    for (const char c : name) {
        if (c >= '0' && c <= '9') {
            current = current * 10 + (c - '0');
            any = true;
        } else if (c == '.') {
            key.push_back(current);
            current = 0;
        } else {
            key.push_back(current);
            key.push_back(-1); // "-preview": before the release of the same number
            return key;
        }
    }
    if (any) {
        key.push_back(current);
    }
    return key;
}

/// hostfxr of the newest version under <root>/host/fxr.
std::string findHostfxr(const std::string& root) {
    std::error_code ec;
    const fs::path fxr = toPath(root) / "host" / "fxr";
    if (!fs::is_directory(fxr, ec)) {
        return {};
    }
    std::string best;
    std::vector<int> bestKey;
    for (const fs::directory_entry& e : fs::directory_iterator(fxr, ec)) {
        const fs::path lib = e.path() / kHostfxrName;
        if (!fs::is_regular_file(lib, ec)) {
            continue;
        }
        const std::vector<int> key = versionKey(e.path().filename().string());
        if (best.empty() || key > bestKey) {
            best = toUtf8(lib);
            bestKey = key;
        }
    }
    return best;
}

ManagedStart startCoreClr(const abi::HostApi& host, const CSharpRuntimeOptions& options) {
    ManagedStart out;
    const std::string dir = managedDirectory(options);
    const std::string assembly = join(dir, "CyBryd.dll");
    const std::string config = join(dir, "CyBryd.runtimeconfig.json");
    if (!fileExists(assembly) || !fileExists(config)) {
        out.error = "CyBryd.dll or CyBryd.runtimeconfig.json not found in '" + dir +
                    "' (CSharpRuntimeOptions::managedDir or CYBRYD_CSHARP_DIR)";
        return out;
    }
    std::string root;
    std::string fxrPath;
    for (const std::string& candidate : dotnetRoots(options)) {
        fxrPath = findHostfxr(candidate);
        if (!fxrPath.empty()) {
            // With the separators of the system: on Windows CoreCLR does not start (E_INVALIDARG, no load_assembly
            // delegate) when the installation is named with forward slashes, as a host that writes portable paths
            // names it.
            root = toUtf8(toPath(candidate).make_preferred());
            fxrPath = toUtf8(toPath(fxrPath).make_preferred());
            break;
        }
    }
    if (fxrPath.empty()) {
        out.error = "no .NET runtime found (install .NET 8 or later, or set DOTNET_ROOT)";
        return out;
    }
    void* fxr = openLibrary(fxrPath);
    if (fxr == nullptr) {
        out.error = "cannot load " + fxrPath;
        return out;
    }
    const auto init = function<InitializeForRuntimeConfigFn>(fxr, "hostfxr_initialize_for_runtime_config");
    const auto getDelegate = function<GetRuntimeDelegateFn>(fxr, "hostfxr_get_runtime_delegate");
    const auto close = function<CloseFn>(fxr, "hostfxr_close");
    const auto setErrorWriter = function<SetErrorWriterFn>(fxr, "hostfxr_set_error_writer");
    if (init == nullptr || getDelegate == nullptr || close == nullptr) {
        out.error = fxrPath + " is too old (needs .NET 8 or later)";
        return out;
    }
    if (setErrorWriter != nullptr) {
        (void)setErrorWriter(&recordHostfxrError);
    }
    const auto nativeRoot = native(root);
    const auto nativeConfig = native(config);
    const HostfxrParameters parameters{sizeof(HostfxrParameters), nullptr, nativeRoot.c_str()};
    void* context = nullptr;
    const i32 rc = init(nativeConfig.c_str(), &parameters, &context);
    const auto fail = [&](std::string what) {
        out.error = std::move(what);
        if (!hostfxrErrors().empty()) {
            out.error += ": " + hostfxrErrors();
            while (!out.error.empty() && (out.error.back() == '\n' || out.error.back() == '\r')) {
                out.error.pop_back();
            }
        }
        if (setErrorWriter != nullptr) {
            (void)setErrorWriter(nullptr);
        }
        return out;
    };
    if (rc < 0 || context == nullptr) {
        char code[16];
        (void)std::snprintf(code, sizeof(code), "0x%08x", static_cast<unsigned>(rc));
        return fail(std::string("hostfxr_initialize_for_runtime_config failed (") + code +
                    "): .NET 8 or later is needed");
    }
    void* loadAssemblyPtr = nullptr;
    void* getFunctionPtr = nullptr;
    const bool delegates = getDelegate(context, kDelegateLoadAssembly, &loadAssemblyPtr) == 0 &&
                           getDelegate(context, kDelegateGetFunctionPointer, &getFunctionPtr) == 0;
    (void)close(context);
    if (!delegates || loadAssemblyPtr == nullptr || getFunctionPtr == nullptr) {
        return fail("the .NET runtime has no load_assembly delegate (needs .NET 8 or later)");
    }
    const auto loadAssembly = reinterpret_cast<LoadAssemblyFn>(loadAssemblyPtr);
    const auto getFunction = reinterpret_cast<GetFunctionPointerFn>(getFunctionPtr);
    const auto nativeAssembly = native(assembly);
    if (loadAssembly(nativeAssembly.c_str(), nullptr, nullptr) != 0) {
        return fail("cannot load " + assembly);
    }
    void* initialize = nullptr;
#if defined(_WIN32)
    const char_t* typeName = L"CyBryd.Hosting.Bridge, CyBryd";
    const char_t* methodName = L"Initialize";
#else
    const char_t* typeName = "CyBryd.Hosting.Bridge, CyBryd";
    const char_t* methodName = "Initialize";
#endif
    const auto* unmanagedCallersOnly = reinterpret_cast<const char_t*>(static_cast<intptr_t>(-1));
    if (getFunction(typeName, methodName, unmanagedCallersOnly, nullptr, nullptr, &initialize) != 0 ||
        initialize == nullptr) {
        return fail("CyBryd.dll has no CyBryd.Hosting.Bridge.Initialize (version mismatch?)");
    }
    static abi::ManagedApi api{};
    api.size = sizeof(abi::ManagedApi);
    api.version = 0;
    const std::string bridge = bridgeConfig(options, root);
    const i32 status = reinterpret_cast<abi::InitializeFn>(initialize)(
        &host, &api, reinterpret_cast<const u8*>(bridge.data()), static_cast<i32>(bridge.size()));
    if (status != 0 || api.version != abi::kManagedApiVersion) {
        return fail("CyBryd.dll refused the host (bridge version " + std::to_string(api.version) + ", expected " +
                    std::to_string(abi::kManagedApiVersion) + ")");
    }
    if (setErrorWriter != nullptr) {
        (void)setErrorWriter(nullptr);
    }
    out.api = &api;
    return out;
}

} // namespace

namespace {

/// The start of .NET, once per process. Outside startManaged so that releaseManagedText reaches it.
struct ProcessStart {
    std::mutex mutex;
    ManagedStart started;
    bool attempted = false;
};

ProcessStart& processStart() {
    static ProcessStart state;
    return state;
}

} // namespace

const ManagedStart& startManaged(const abi::HostApi& host, const CSharpRuntimeOptions& options) {
    ProcessStart& state = processStart();
    std::scoped_lock lock(state.mutex);
    if (!state.attempted) {
        state.attempted = true;
        try {
            state.started = startCoreClr(host, options);
        } catch (const std::exception& e) {
            state.started.error = e.what();
        }
    } else if (state.started.api == nullptr && state.started.error.empty()) {
        // releaseManagedText gave the first reason back.
        state.started.error = "the .NET runtime failed to start earlier in this process";
    }
    return state.started;
}

void releaseManagedText() noexcept {
    ProcessStart& state = processStart();
    std::scoped_lock lock(state.mutex);
    std::string().swap(state.started.error);
    std::string().swap(hostfxrErrors());
}

#endif // CoreCLR

} // namespace cybryd::csharp::detail
