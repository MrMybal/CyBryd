// CyBryd - CyBryd.h
// Umbrella header of the core and the runtime SDK. Prefer the granular headers in hot include paths.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiLibrary.h"
#include "cybryd/core/ApiProfile.h"
#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/ApiVersion.h"
#include "cybryd/core/BrydHost.h"
#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"
#include "cybryd/core/ObjectTable.h"
#include "cybryd/core/StaticBinding.h"
#include "cybryd/core/Version.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/BudgetClock.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/CallingScript.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/MemberCache.h"
#include "cybryd/sdk/ScriptLink.h"

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
#include "cybryd/luau/LuauDefinitions.h"
#include "cybryd/luau/LuauRuntime.h"
#endif
#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT
#include "cybryd/luajit/LuaJitRuntime.h"
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
#include "cybryd/angelscript/AngelScriptDeclarations.h"
#include "cybryd/angelscript/AngelScriptRuntime.h"
#endif
#if defined(CYBRYD_WITH_WASM) && CYBRYD_WITH_WASM
#include "cybryd/wasm/WasmRuntime.h"
#endif
#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP
#include "cybryd/csharp/CSharpRuntime.h"
#endif
#if defined(CYBRYD_WITH_PYTHON) && CYBRYD_WITH_PYTHON
#include "cybryd/python/PythonRuntime.h"
#endif
#if defined(CYBRYD_WITH_INTEROP) && CYBRYD_WITH_INTEROP
#include "cybryd/interop/Interop.h"
#endif
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH
#include "cybryd/graph/Graph.h"
#include "cybryd/graph/NodalRuntime.h"
#include "cybryd/graph/Palette.h"
#endif

namespace cybryd {

/// Registers every runtime enabled in this build (CYBRYD_WITH_*) on `host`, with default options.
[[nodiscard]] inline Status registerEnabledRuntimes([[maybe_unused]] BrydHost& host) {
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    CY_TRY(host.registerRuntime(luau::createLuauRuntime()));
#endif
#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT
    CY_TRY(host.registerRuntime(luajit::createLuaJitRuntime()));
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
    CY_TRY(host.registerRuntime(angelscript::createAngelScriptRuntime()));
#endif
#if defined(CYBRYD_WITH_WASM) && CYBRYD_WITH_WASM
    {
        CY_TRY_ASSIGN(auto wasm, wasm::createWasmRuntime());
        CY_TRY(host.registerRuntime(std::move(wasm)));
    }
#endif
#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP
    CY_TRY(host.registerRuntime(csharp::createCSharpRuntime())); // .NET starts at the first C# load or compile
#endif
#if defined(CYBRYD_WITH_PYTHON) && CYBRYD_WITH_PYTHON
    CY_TRY(host.registerRuntime(python::createPythonRuntime())); // CPython starts at the first Python load or compile
#endif
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH
    CY_TRY(host.registerRuntime(graph::createNodalRuntime()));
#endif
    return Status::success();
}

} // namespace cybryd
