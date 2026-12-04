// CyBryd - plugins/AngelScriptPlugin.cpp
// cybryd_angelscript_plugin: the AngelScript runtime as a dynamic plugin (shared builds).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/angelscript/AngelScriptRuntime.h"
#include "cybryd/core/Plugin.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) {
    return cybryd::angelscript::createAngelScriptRuntime();
}
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("angelscript", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER | CYBRYD_PLUGIN_CAP_CODEGEN,
                             makeRuntime, ".as")
