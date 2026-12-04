// CyBryd - plugins/LuauPlugin.cpp
// cybryd_luau_plugin: the Luau runtime as a dynamic plugin (shared builds), with its compiler and .d.luau target.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"
#include "cybryd/luau/LuauRuntime.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) { return cybryd::luau::createLuauRuntime(); }
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("luau", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER | CYBRYD_PLUGIN_CAP_CODEGEN,
                             makeRuntime, ".luau")
