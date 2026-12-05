// CyBryd - Config.h
// Export macros of the CyBryd libraries and the common includes of the core.
//
// Each library has its own macro (CYBRYD_CORE_API, CYBRYD_SDK_API, CYBRYD_CODEGEN_API, ...). In a shared build
// (CYBRYD_SHARED=1, propagated by CMake) the macro exports from the library being built and imports elsewhere;
// in a static build it is empty.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Version.h"

#include "cysigyr/CySigyr.h"
#include "cysokl/platform/Macros.h"

#if !CYSIGYR_ENABLED || !CYSIGYR_WITH_SCRIPT_BINDINGS
#error "CyBryd needs CySigyr with CYSIGYR_ENABLED=1 and CYSIGYR_WITH_SCRIPT_BINDINGS=1 (scripting compiled out: do not link CyBryd)"
#endif

#if defined(CYBRYD_SHARED) && CYBRYD_SHARED
#if defined(CYBRYD_CORE_BUILDING)
#define CYBRYD_CORE_API CY_DLL_EXPORT
#else
#define CYBRYD_CORE_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_SDK_BUILDING)
#define CYBRYD_SDK_API CY_DLL_EXPORT
#else
#define CYBRYD_SDK_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_CONFORMANCE_BUILDING)
#define CYBRYD_CONFORMANCE_API CY_DLL_EXPORT
#else
#define CYBRYD_CONFORMANCE_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_LUAU_BUILDING)
#define CYBRYD_LUAU_API CY_DLL_EXPORT
#else
#define CYBRYD_LUAU_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_ANGELSCRIPT_BUILDING)
#define CYBRYD_ANGELSCRIPT_API CY_DLL_EXPORT
#else
#define CYBRYD_ANGELSCRIPT_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_WASM_BUILDING)
#define CYBRYD_WASM_API CY_DLL_EXPORT
#else
#define CYBRYD_WASM_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_LUAJIT_BUILDING)
#define CYBRYD_LUAJIT_API CY_DLL_EXPORT
#else
#define CYBRYD_LUAJIT_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_CSHARP_BUILDING)
#define CYBRYD_CSHARP_API CY_DLL_EXPORT
#else
#define CYBRYD_CSHARP_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_PYTHON_BUILDING)
#define CYBRYD_PYTHON_API CY_DLL_EXPORT
#else
#define CYBRYD_PYTHON_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_CODEGEN_BUILDING)
#define CYBRYD_CODEGEN_API CY_DLL_EXPORT
#else
#define CYBRYD_CODEGEN_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_CYBRYDC_BUILDING)
#define CYBRYD_CYBRYDC_API CY_DLL_EXPORT
#else
#define CYBRYD_CYBRYDC_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_GRAPH_BUILDING)
#define CYBRYD_GRAPH_API CY_DLL_EXPORT
#else
#define CYBRYD_GRAPH_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_INTEROP_BUILDING)
#define CYBRYD_INTEROP_API CY_DLL_EXPORT
#else
#define CYBRYD_INTEROP_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_DEBUG_BUILDING)
#define CYBRYD_DEBUG_API CY_DLL_EXPORT
#else
#define CYBRYD_DEBUG_API CY_DLL_IMPORT
#endif
#if defined(CYBRYD_TRACE_BUILDING)
#define CYBRYD_TRACE_API CY_DLL_EXPORT
#else
#define CYBRYD_TRACE_API CY_DLL_IMPORT
#endif
#else
#define CYBRYD_CORE_API
#define CYBRYD_SDK_API
#define CYBRYD_CONFORMANCE_API
#define CYBRYD_LUAU_API
#define CYBRYD_ANGELSCRIPT_API
#define CYBRYD_WASM_API
#define CYBRYD_CSHARP_API
#define CYBRYD_LUAJIT_API
#define CYBRYD_PYTHON_API
#define CYBRYD_CODEGEN_API
#define CYBRYD_CYBRYDC_API
#define CYBRYD_GRAPH_API
#define CYBRYD_INTEROP_API
#define CYBRYD_DEBUG_API
#define CYBRYD_TRACE_API
#endif

// Classes exported whole silence MSVC's C4251 (standard-library members) and C4275 (a non-exported interface as
// base, such as cysigyr::IScriptDebugHook) between these two: every CyBryd library and its users already share one
// C++ runtime, since the exported functions take and return std types.
#if defined(_MSC_VER)
#define CYBRYD_DLL_CLASSES_BEGIN __pragma(warning(push)) __pragma(warning(disable : 4251 4275))
#define CYBRYD_DLL_CLASSES_END __pragma(warning(pop))
#else
#define CYBRYD_DLL_CLASSES_BEGIN
#define CYBRYD_DLL_CLASSES_END
#endif

namespace cybryd {

using cysigyr::f32;
using cysigyr::f64;
using cysigyr::i16;
using cysigyr::i32;
using cysigyr::i64;
using cysigyr::i8;
using cysigyr::u16;
using cysigyr::u32;
using cysigyr::u64;
using cysigyr::u8;
using cysigyr::usize;

using cysigyr::ModuleId;
using cysigyr::ScriptContextId;
using cysigyr::TypeId;
using cysigyr::Variant;

using cysokl::ErrorCode;
using cysokl::Result;
using cysokl::Status;

/// Context of the implicit "default" profile: every scriptable type and member, the host's global limits.
inline constexpr ScriptContextId kDefaultContext = cysigyr::kDefaultScriptContext;

} // namespace cybryd
