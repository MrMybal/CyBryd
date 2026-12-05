// CyBryd - plugins/PythonPlugin.cpp
// cybryd_python_plugin: the Python runtime as a dynamic plugin (shared builds), with its compiler. Editor only.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"
#include "cybryd/python/PythonRuntime.h"

namespace {
std::unique_ptr<cybryd::IBrydRuntime> makeRuntime(const cybryd_host_api_t*) { return cybryd::python::createPythonRuntime(); }
} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN("python", CYBRYD_VERSION_STRING, "MIT",
                             CYBRYD_PLUGIN_CAP_RUNTIME | CYBRYD_PLUGIN_CAP_COMPILER, makeRuntime, ".py")
