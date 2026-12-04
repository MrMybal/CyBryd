// CyBryd - Plugin.h
// Language plugins: a script runtime brought by a shared library (dynamic plugin) or linked into the program
// (static plugin), behind the C descriptor of cybryd/c_api/cybryd_plugin.h.
//
// Host side:
//
//     std::string detail;
//     auto info = cybryd::loadPlugin(host, "plugins/cybryd_luau_plugin.dll", &detail);
//     if (!info.ok()) { log(detail); }               // incompatible plugin: refused, nothing of it ran
//
// Before any C++ code of the plugin runs, the host compares, in this order: the descriptor size and ABI version,
// the CyBryd version (same major and minor), the CySigyr ABI configuration (epoch and compile-out flags, as in
// cysigyr/core/AbiGuard.h) and the toolchain fingerprint (compiler, standard library, CRT and runtime options,
// architecture, shared or static CyBryd). Any difference refuses the plugin with VersionMismatch and a message
// naming both sides. The runtime is then registered on the host; the library stays loaded until that runtime is
// destroyed (unregisterRuntime or host shutdown).
//
// A plugin is meant to share the host's CyBryd and CySigyr, which takes a shared build of both
// (CYBRYD_BUILD_SHARED): the runtime plugins (cybryd_luau_plugin, ...) are only built there. The fingerprint tells a
// plugin built for a shared CyBryd from one built for a static one and refuses the mix. A plugin built against a
// static CyBryd carries its own copy of CyBryd and CySigyr: it is accepted by a static host, but must not rely on
// process-wide state of theirs (TypeRegistry::global, ...). Static plugins (registerStaticPlugin) go through the
// same checks. CYBRYD_PLUGINS=OFF builds the host without dynamic loading.
//
// Plugin side, in one source file of the plugin:
//
//     #include "cybryd/core/Plugin.h"
//     static std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) { return createMyRuntime(); }
//     CYBRYD_DEFINE_RUNTIME_PLUGIN("mylang", "1.0.0", "MIT", CYBRYD_PLUGIN_CAP_RUNTIME, makeRuntime, ".my")
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/c_api/cybryd_plugin.h"
#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Config.h"
#include "cybryd/core/Version.h"

#include "cysigyr/core/Config.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd {

class BrydHost;

// ------------------------------------------------------------------------------------------------------------------
// Fingerprints, computed where this header is included: the host's in CyBryd::Core, a plugin's in the plugin.
// ------------------------------------------------------------------------------------------------------------------

#define CYBRYD_PLUGIN_STR_(x) #x
#define CYBRYD_PLUGIN_STR(x) CYBRYD_PLUGIN_STR_(x)

#if defined(__clang__)
#define CYBRYD_PLUGIN_TC_COMPILER "clang-" CYBRYD_PLUGIN_STR(__clang_major__)
#elif defined(_MSC_VER)
#define CYBRYD_PLUGIN_TC_COMPILER "msvc-" CYBRYD_PLUGIN_STR(_MSC_VER)
#elif defined(__GNUC__)
#define CYBRYD_PLUGIN_TC_COMPILER "gcc-" CYBRYD_PLUGIN_STR(__GNUC__)
#else
#define CYBRYD_PLUGIN_TC_COMPILER "unknown"
#endif

#if defined(_MSC_VER)
#define CYBRYD_PLUGIN_TC_ABI "msvc"
#else
#define CYBRYD_PLUGIN_TC_ABI "itanium"
#endif

#if defined(_MSVC_STL_VERSION)
#define CYBRYD_PLUGIN_TC_STL "msstl-" CYBRYD_PLUGIN_STR(_MSVC_STL_VERSION)
#elif defined(_LIBCPP_VERSION)
#define CYBRYD_PLUGIN_TC_STL "libc++-abi" CYBRYD_PLUGIN_STR(_LIBCPP_ABI_VERSION)
#elif defined(__GLIBCXX__)
#define CYBRYD_PLUGIN_TC_STL "libstdc++-cxx11abi" CYBRYD_PLUGIN_STR(_GLIBCXX_USE_CXX11_ABI)
#else
#define CYBRYD_PLUGIN_TC_STL "unknown"
#endif

#if defined(_MSC_VER)
#if defined(_DLL)
#define CYBRYD_PLUGIN_TC_CRT_LINK "md"
#else
#define CYBRYD_PLUGIN_TC_CRT_LINK "mt"
#endif
#if defined(_DEBUG)
#define CYBRYD_PLUGIN_TC_CRT CYBRYD_PLUGIN_TC_CRT_LINK "d-idl" CYBRYD_PLUGIN_STR(_ITERATOR_DEBUG_LEVEL)
#else
#define CYBRYD_PLUGIN_TC_CRT CYBRYD_PLUGIN_TC_CRT_LINK "-idl" CYBRYD_PLUGIN_STR(_ITERATOR_DEBUG_LEVEL)
#endif
#elif defined(_GLIBCXX_DEBUG)
#define CYBRYD_PLUGIN_TC_CRT "glibcxx-debug"
#else
#define CYBRYD_PLUGIN_TC_CRT "default"
#endif

#if defined(_M_X64) || defined(__x86_64__)
#define CYBRYD_PLUGIN_TC_ARCH "x86_64"
#elif defined(_M_ARM64) || defined(__aarch64__)
#define CYBRYD_PLUGIN_TC_ARCH "arm64"
#elif defined(_M_IX86) || defined(__i386__)
#define CYBRYD_PLUGIN_TC_ARCH "x86"
#elif defined(__arm__)
#define CYBRYD_PLUGIN_TC_ARCH "arm"
#else
#define CYBRYD_PLUGIN_TC_ARCH "unknown"
#endif

#if defined(__SANITIZE_ADDRESS__)
#define CYBRYD_PLUGIN_TC_ASAN "asan"
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CYBRYD_PLUGIN_TC_ASAN "asan"
#endif
#endif
#ifndef CYBRYD_PLUGIN_TC_ASAN
#define CYBRYD_PLUGIN_TC_ASAN "noasan"
#endif

#if defined(CYBRYD_SHARED) && CYBRYD_SHARED
#define CYBRYD_PLUGIN_TC_LINK "shared"
#else
#define CYBRYD_PLUGIN_TC_LINK "static"
#endif

/// The toolchain text a fingerprint is computed from.
#define CYBRYD_PLUGIN_TOOLCHAIN                                                                                       \
    CYBRYD_PLUGIN_TC_COMPILER ";" CYBRYD_PLUGIN_TC_ABI ";" CYBRYD_PLUGIN_TC_STL ";" CYBRYD_PLUGIN_TC_CRT              \
                              ";" CYBRYD_PLUGIN_TC_ARCH ";" CYBRYD_PLUGIN_TC_ASAN ";cybryd-" CYBRYD_PLUGIN_TC_LINK

/// CySigyr ABI configuration: epoch and compile-out flags (the combination cysigyr/core/AbiGuard.h checks at link).
#define CYBRYD_PLUGIN_CYSIGYR_ABI_CONFIG                                                                              \
    "epoch=" CYBRYD_PLUGIN_STR(CYSIGYR_ABI_EPOCH) ";editor=" CYBRYD_PLUGIN_STR(CYSIGYR_WITH_EDITOR_META)              \
        ";script=" CYBRYD_PLUGIN_STR(CYSIGYR_WITH_SCRIPT_BINDINGS) ";serialization=" CYBRYD_PLUGIN_STR(                \
            CYSIGYR_WITH_SERIALIZATION_META)

namespace plugin {

/// FNV-1a, 64 bits.
[[nodiscard]] constexpr u64 fingerprint(std::string_view text) noexcept {
    u64 h = 14695981039346656037ull;
    for (const char c : text) {
        h ^= static_cast<u64>(static_cast<unsigned char>(c));
        h *= 1099511628211ull;
    }
    return h;
}

inline constexpr std::string_view kToolchain = CYBRYD_PLUGIN_TOOLCHAIN;
inline constexpr u64 kToolchainHash = fingerprint(kToolchain);
inline constexpr std::string_view kCySigyrAbiConfig = CYBRYD_PLUGIN_CYSIGYR_ABI_CONFIG;

/// The descriptor of a plugin built with this header (CYBRYD_DEFINE_RUNTIME_PLUGIN fills it).
[[nodiscard]] constexpr cybryd_plugin_desc_t makeDescriptor(const char* name, const char* version, const char* license,
                                                            u32 capabilities, const char* const* extensions,
                                                            u32 extensionCount,
                                                            void* (*create)(const cybryd_host_api_t*),
                                                            void (*destroy)(void*)) noexcept {
    cybryd_plugin_desc_t d{};
    d.struct_size = sizeof(cybryd_plugin_desc_t);
    d.cybryd_abi_version = CYBRYD_PLUGIN_ABI_VERSION;
    d.name = name;
    d.version = version;
    d.cybryd_version = CYBRYD_VERSION_STRING;
    d.extensions = extensions;
    d.extension_count = extensionCount;
    d.capabilities = capabilities;
    d.license_spdx = license;
    d.cysigyr_abi_config = CYBRYD_PLUGIN_CYSIGYR_ABI_CONFIG;
    d.toolchain_hash = kToolchainHash;
    d.toolchain = CYBRYD_PLUGIN_TOOLCHAIN;
    d.create_runtime = create;
    d.destroy_runtime = destroy;
    return d;
}

} // namespace plugin

// ------------------------------------------------------------------------------------------------------------------
// Host side
// ------------------------------------------------------------------------------------------------------------------

struct PluginInfo {
    std::string name;    ///< Runtime name.
    std::string version;
    std::string license; ///< SPDX identifier.
    std::vector<std::string> extensions;
    u32 capabilities = 0; ///< CYBRYD_PLUGIN_CAP_*
    std::string path;     ///< Library path; empty for a static plugin.
};

/// Checks a descriptor against this host without running any of the plugin's code. VersionMismatch (layout, ABI,
/// CyBryd version, CySigyr configuration, toolchain) or InvalidData (missing name or functions); `detail` gets a
/// message naming both sides.
[[nodiscard]] CYBRYD_CORE_API Status checkPlugin(const cybryd_plugin_desc_t* desc, std::string* detail = nullptr);

/// Loads a plugin library, checks it, creates its runtime and registers it on `host`. NotFound (no such file),
/// InvalidData (not a loadable library, no cybryd_plugin_query, a runtime whose name differs from the descriptor's),
/// the errors of checkPlugin, AlreadyExists (a runtime of that name is registered), NotSupported (CYBRYD_PLUGINS=OFF).
/// A refused library is unloaded at once.
[[nodiscard]] CYBRYD_CORE_API Result<PluginInfo> loadPlugin(BrydHost& host, std::string_view path,
                                                           std::string* detail = nullptr);

/// The same for a plugin linked into the program.
[[nodiscard]] CYBRYD_CORE_API Result<PluginInfo> registerStaticPlugin(BrydHost& host, const cybryd_plugin_desc_t* desc,
                                                                     std::string* detail = nullptr);

/// Reads and checks a plugin library without creating its runtime (the library is unloaded before returning).
[[nodiscard]] CYBRYD_CORE_API Result<PluginInfo> probePlugin(std::string_view path, std::string* detail = nullptr);

} // namespace cybryd

// ------------------------------------------------------------------------------------------------------------------
// Plugin side
// ------------------------------------------------------------------------------------------------------------------

/// Defines `VAR`, a static cybryd_plugin_desc_t for a runtime made by FACTORY, a function
/// `std::unique_ptr<cybryd::IBrydRuntime>(const cybryd_host_api_t*)`; the variadic arguments are the file
/// extensions. For static plugins; dynamic ones use CYBRYD_DEFINE_RUNTIME_PLUGIN.
#define CYBRYD_DEFINE_RUNTIME_PLUGIN_DESC(VAR, NAME, VERSION, LICENSE, CAPS, FACTORY, ...)                            \
    namespace {                                                                                                       \
    void* VAR##_create(const cybryd_host_api_t* host) noexcept {                                                      \
        try {                                                                                                         \
            std::unique_ptr<::cybryd::IBrydRuntime> runtime = FACTORY(host);                                          \
            return runtime.release();                                                                                 \
        } catch (...) {                                                                                               \
            return nullptr;                                                                                           \
        }                                                                                                             \
    }                                                                                                                 \
    void VAR##_destroy(void* runtime) noexcept { delete static_cast<::cybryd::IBrydRuntime*>(runtime); }              \
    const char* const VAR##_extensions[] = {__VA_ARGS__};                                                             \
    }                                                                                                                 \
    static const cybryd_plugin_desc_t VAR = ::cybryd::plugin::makeDescriptor(                                         \
        NAME, VERSION, LICENSE, CAPS, VAR##_extensions,                                                               \
        static_cast<::cybryd::u32>(sizeof(VAR##_extensions) / sizeof(VAR##_extensions[0])), &VAR##_create,            \
        &VAR##_destroy)

/// Defines the descriptor of a dynamic plugin and exports cybryd_plugin_query. One per shared library.
#define CYBRYD_DEFINE_RUNTIME_PLUGIN(NAME, VERSION, LICENSE, CAPS, FACTORY, ...)                                      \
    CYBRYD_DEFINE_RUNTIME_PLUGIN_DESC(cybryd_plugin_descriptor_, NAME, VERSION, LICENSE, CAPS, FACTORY, __VA_ARGS__); \
    extern "C" CYBRYD_PLUGIN_EXPORT const cybryd_plugin_desc_t* cybryd_plugin_query(void) {                          \
        return &cybryd_plugin_descriptor_;                                                                            \
    }
