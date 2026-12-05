// CyBryd - plugins/LuaJitPlugin.cpp
// cybryd_luajit_plugin: the LuaJIT runtime as a dynamic plugin (shared builds), with its compiler.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"
#include "cybryd/luajit/LuaJitRuntime.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) { return cybryd::luajit::createLuaJitRuntime(); }
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("luajit", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER, makeRuntime, ".lua")
