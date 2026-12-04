// CyBryd - plugins/WasmPlugin.cpp
// cybryd_wasm_plugin: the Wasm runtime as a dynamic plugin (shared builds), on the first engine of the build.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"
#include "cybryd/wasm/WasmRuntime.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) {
    auto runtime = cybryd::wasm::createWasmRuntime();
    return runtime.ok() ? std::move(runtime).value() : nullptr;
}
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("wasm", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER | CYBRYD_PLUGIN_CAP_CODEGEN,
                             makeRuntime, ".wasm")
