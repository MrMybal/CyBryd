// CyBryd - plugins/CSharpPlugin.cpp
// cybryd_csharp_plugin: the C# runtime as a dynamic plugin (shared builds). The C# assemblies are found like for the
// linked runtime (CYBRYD_CSHARP_DIR, <executable dir>/csharp, the build tree).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"
#include "cybryd/csharp/CSharpRuntime.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) { return cybryd::csharp::createCSharpRuntime(); }
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("csharp", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER | CYBRYD_PLUGIN_CAP_CODEGEN,
                             makeRuntime, ".cs")
