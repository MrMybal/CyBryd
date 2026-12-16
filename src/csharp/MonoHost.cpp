// CyBryd - csharp/MonoHost.cpp
// The Mono host of Android builds: the Mono runtime of the .NET runtime pack
// (Microsoft.NETCore.App.Runtime.Mono.android-arm64, deployed with the application), loaded with dlopen, in JIT mode.
//
// Layout on the device (CSharpRuntimeOptions, defaults):
//   <managedDir>/CyBryd.dll                    the bridge (managedDir: CYBRYD_CSHARP_DIR or <executable dir>/csharp)
//   <dotnetRoot>/libmonosgen-2.0.so            the runtime pack's native files (dotnetRoot: <managedDir>/runtime)
//   <dotnetRoot>/System.Private.CoreLib.dll    ... and its lib/net8.0 assemblies, in the same directory
//
// The runtime starts with the trusted platform assemblies of <dotnetRoot> and invariant globalization (no ICU to
// deploy), then Bridge.InitializeMono is called with mono_runtime_invoke. Scripts are assemblies compiled on the
// desktop (`cybrydc compile`): there is no compiler on the device.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "ManagedHost.h"

#if defined(CYBRYD_CSHARP_MONO) && CYBRYD_CSHARP_MONO

#include <dlfcn.h>

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

namespace cybryd::csharp::detail {

namespace {

namespace fs = std::filesystem;

// The few Mono embedding functions used here (mono/jit/jit.h, mono/metadata/*.h), resolved with dlsym.
struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoClass;
struct MonoMethod;
struct MonoObject;

using MonovmInitializeFn = int (*)(int, const char**, const char**);
using JitInitVersionFn = MonoDomain* (*)(const char*, const char*);
using DomainAssemblyOpenFn = MonoAssembly* (*)(MonoDomain*, const char*);
using AssemblyGetImageFn = MonoImage* (*)(MonoAssembly*);
using ClassFromNameFn = MonoClass* (*)(MonoImage*, const char*, const char*);
using ClassGetMethodFromNameFn = MonoMethod* (*)(MonoClass*, const char*, int);
using RuntimeInvokeFn = MonoObject* (*)(MonoMethod*, void*, void**, MonoObject**);
using ObjectUnboxFn = void* (*)(MonoObject*);

// The runtime identifier of this build (the runtime pack's).
#if defined(__aarch64__)
constexpr const char* kRuntimeIdentifier = "android-arm64";
#elif defined(__arm__)
constexpr const char* kRuntimeIdentifier = "android-arm";
#elif defined(__x86_64__)
constexpr const char* kRuntimeIdentifier = "android-x64";
#else
constexpr const char* kRuntimeIdentifier = "android-x86";
#endif

std::string join(const std::string& dir, std::string_view name) { return (fs::path(dir) / std::string(name)).string(); }

ManagedStart startMono(const abi::HostApi& host, const CSharpRuntimeOptions& options) {
    ManagedStart out;
    const std::string dir = managedDirectory(options);
    const std::string assembly = join(dir, "CyBryd.dll");
    const std::string root = !options.dotnetRoot.empty() ? options.dotnetRoot : join(dir, "runtime");
    const std::string monoLibrary = join(root, "libmonosgen-2.0.so");
    if (!fileExists(assembly)) {
        out.error = "CyBryd.dll not found in '" + dir + "' (CSharpRuntimeOptions::managedDir or CYBRYD_CSHARP_DIR)";
        return out;
    }
    if (!fileExists(monoLibrary) || !fileExists(join(root, "System.Private.CoreLib.dll"))) {
        out.error = "the Mono runtime pack is not in '" + root + "' (libmonosgen-2.0.so, System.Private.CoreLib.dll)";
        return out;
    }
    void* mono = dlopen(monoLibrary.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (mono == nullptr) {
        const char* why = dlerror();
        out.error = "cannot load " + monoLibrary + (why != nullptr ? std::string(": ") + why : std::string());
        return out;
    }
    const auto sym = [&](const char* name) { return dlsym(mono, name); };
    const auto monovmInitialize = reinterpret_cast<MonovmInitializeFn>(sym("monovm_initialize"));
    const auto jitInit = reinterpret_cast<JitInitVersionFn>(sym("mono_jit_init_version"));
    const auto assemblyOpen = reinterpret_cast<DomainAssemblyOpenFn>(sym("mono_domain_assembly_open"));
    const auto getImage = reinterpret_cast<AssemblyGetImageFn>(sym("mono_assembly_get_image"));
    const auto classFromName = reinterpret_cast<ClassFromNameFn>(sym("mono_class_from_name"));
    const auto methodFromName = reinterpret_cast<ClassGetMethodFromNameFn>(sym("mono_class_get_method_from_name"));
    const auto runtimeInvoke = reinterpret_cast<RuntimeInvokeFn>(sym("mono_runtime_invoke"));
    const auto unbox = reinterpret_cast<ObjectUnboxFn>(sym("mono_object_unbox"));
    if (monovmInitialize == nullptr || jitInit == nullptr || assemblyOpen == nullptr || getImage == nullptr ||
        classFromName == nullptr || methodFromName == nullptr || runtimeInvoke == nullptr || unbox == nullptr) {
        out.error = monoLibrary + " lacks the Mono embedding API";
        return out;
    }

    // Trusted platform assemblies: the pack's assemblies, then the bridge.
    std::string tpa;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(root, ec)) {
        if (e.path().extension() == ".dll") {
            tpa += e.path().string() + ":";
        }
    }
    tpa += assembly;
    const std::string nativeDirs = root + ":" + dir + ":";
    const char* keys[] = {"TRUSTED_PLATFORM_ASSEMBLIES", "NATIVE_DLL_SEARCH_DIRECTORIES", "APP_CONTEXT_BASE_DIRECTORY",
                          "RUNTIME_IDENTIFIER", "System.Globalization.Invariant"};
    const std::string base = dir + "/";
    const char* values[] = {tpa.c_str(), nativeDirs.c_str(), base.c_str(), kRuntimeIdentifier, "true"};
    if (monovmInitialize(static_cast<int>(std::size(keys)), keys, values) != 0) {
        out.error = "monovm_initialize failed";
        return out;
    }
    MonoDomain* domain = jitInit("cybryd", "v4.0.30319");
    if (domain == nullptr) {
        out.error = "mono_jit_init_version failed";
        return out;
    }
    MonoAssembly* bridgeAssembly = assemblyOpen(domain, assembly.c_str());
    MonoImage* image = bridgeAssembly != nullptr ? getImage(bridgeAssembly) : nullptr;
    MonoClass* bridge = image != nullptr ? classFromName(image, "CyBryd.Hosting", "Bridge") : nullptr;
    MonoMethod* initialize = bridge != nullptr ? methodFromName(bridge, "InitializeMono", 4) : nullptr;
    if (initialize == nullptr) {
        out.error = "cannot load CyBryd.Hosting.Bridge.InitializeMono from " + assembly;
        return out;
    }
    static abi::ManagedApi api{};
    api.size = sizeof(abi::ManagedApi);
    api.version = 0;
    const std::string config = bridgeConfig(options, root);
    void* hostArg = const_cast<abi::HostApi*>(&host);
    void* apiArg = &api;
    void* configArg = const_cast<char*>(config.data());
    int configLength = static_cast<int>(config.size());
    void* args[] = {&hostArg, &apiArg, &configArg, &configLength};
    MonoObject* exception = nullptr;
    MonoObject* result = runtimeInvoke(initialize, nullptr, args, &exception);
    if (exception != nullptr || result == nullptr) {
        out.error = "Bridge.InitializeMono threw";
        return out;
    }
    const int status = *static_cast<int*>(unbox(result));
    if (status != 0 || api.version != abi::kManagedApiVersion) {
        out.error = "CyBryd.dll refused the host (bridge version " + std::to_string(api.version) + ", expected " +
                    std::to_string(abi::kManagedApiVersion) + ")";
        return out;
    }
    out.api = &api;
    return out;
}

} // namespace

namespace {

/// The start of Mono, once per process. Outside startManaged so that releaseManagedText reaches it.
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
            state.started = startMono(host, options);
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
}

} // namespace cybryd::csharp::detail

#endif // CYBRYD_CSHARP_MONO
