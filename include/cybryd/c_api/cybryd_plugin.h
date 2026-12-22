/* CyBryd - cybryd_plugin.h
 * The C entry point of a CyBryd plugin: a shared library that brings a script runtime (a language) to a BrydHost.
 *
 * A plugin exports one C function, cybryd_plugin_query, which returns a static descriptor. The entry point is plain
 * C so that a host can read it, and refuse the plugin cleanly, whatever C++ ABI the plugin was built with: the host
 * compares the descriptor's ABI version, CyBryd version, CySigyr ABI configuration and toolchain fingerprint with
 * its own before it calls any C++ code of the plugin (cybryd/core/Plugin.h). Only then does it call create_runtime,
 * whose result is a cybryd::IBrydRuntime* built by the plugin and used as C++ from there on.
 *
 * A C++ plugin fills the descriptor with CYBRYD_DEFINE_RUNTIME_PLUGIN (cybryd/core/Plugin.h), which computes the
 * fingerprints from the plugin's own build. A language plugin is trusted native code installed with the game or
 * the editor; it is never a mod.
 *
 * Copyright (c) 2026 MrMybal CyberAlien - MIT License
 */
#ifndef CYBRYD_C_API_CYBRYD_PLUGIN_H
#define CYBRYD_C_API_CYBRYD_PLUGIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Version of this descriptor layout, of the create_runtime / destroy_runtime contract, and of what it gives: a change
 * of cybryd::IBrydRuntime, or of a C++ class of CyBryd that runtimes use, is a new version when the version of CyBryd
 * stays the same. 2: IBrydRuntime::closeDebugger. */
#define CYBRYD_PLUGIN_ABI_VERSION 2u

/** Name of the function every plugin exports. */
#define CYBRYD_PLUGIN_QUERY_SYMBOL "cybryd_plugin_query"

#if defined(_WIN32)
#define CYBRYD_PLUGIN_EXPORT __declspec(dllexport)
#else
#define CYBRYD_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/** cybryd_plugin_desc_t::capabilities */
#define CYBRYD_PLUGIN_CAP_RUNTIME 0x1u  /**< create_runtime gives a script runtime. */
#define CYBRYD_PLUGIN_CAP_COMPILER 0x2u /**< The runtime has a compiler (IBrydRuntime::compiler). */
#define CYBRYD_PLUGIN_CAP_CODEGEN 0x4u  /**< The runtime has a code generation target (IBrydRuntime::codegen). */

/** What the host gives create_runtime. */
typedef struct cybryd_host_api_t {
    uint32_t struct_size;        /**< sizeof(cybryd_host_api_t) of the host. */
    uint32_t cybryd_abi_version; /**< CYBRYD_PLUGIN_ABI_VERSION of the host. */
    void* host;                  /**< The cybryd::BrydHost the runtime will be registered on. */
} cybryd_host_api_t;

typedef struct cybryd_plugin_desc_t {
    uint32_t struct_size;               /**< sizeof(cybryd_plugin_desc_t) of the plugin. */
    uint32_t cybryd_abi_version;        /**< CYBRYD_PLUGIN_ABI_VERSION of the plugin. */
    const char* name;                   /**< Runtime name: "luau". Must equal the runtime's runtimeName(). */
    const char* version;                /**< Plugin version: "0.1.0". */
    const char* cybryd_version;         /**< CyBryd version the plugin was built against: "0.1.0". */
    const char* const* extensions;      /**< File extensions, with the dot: { ".luau", ".lua" }. */
    uint32_t extension_count;
    uint32_t capabilities;              /**< CYBRYD_PLUGIN_CAP_* */
    const char* license_spdx;           /**< "MIT" */
    const char* cysigyr_abi_config;     /**< CySigyr ABI epoch and compile-out flags (cf. cysigyr/core/AbiGuard.h). */
    uint64_t toolchain_hash;            /**< Fingerprint of the compiler, standard library and runtime options. */
    const char* toolchain;              /**< The text the fingerprint is computed from, for messages. */
    /** A new cybryd::IBrydRuntime*, or NULL on failure. Called once per registration. */
    void* (*create_runtime)(const cybryd_host_api_t* host);
    /** Destroys a runtime returned by create_runtime (the plugin frees what it allocated). */
    void (*destroy_runtime)(void* runtime);
} cybryd_plugin_desc_t;

typedef const cybryd_plugin_desc_t* (*cybryd_plugin_query_fn)(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* CYBRYD_C_API_CYBRYD_PLUGIN_H */
