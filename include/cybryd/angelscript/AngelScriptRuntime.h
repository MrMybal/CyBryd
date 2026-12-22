// CyBryd - angelscript/AngelScriptRuntime.h
// The AngelScript runtime ("angelscript", ".as"). AngelScript stays private to CyBryd::AngelScript: this header does
// not include angelscript.h.
//
// Execution model
//   - One AngelScript engine per execution context (profile). The engine is built from the profile's API surface
//     on first use: AngelScript is statically typed, so a script that uses anything outside its profile does not
//     compile (the load fails with InvalidData and a diagnostic), where Luau fails at run time.
//   - One module per script: scripts of a context share the registered API, never their globals.
//   - Exports: the module's global functions, by name (`int main() { return 42; }`).
//   - Every function is registered with the generic calling convention; the engine is built with
//     AS_MAX_PORTABILITY, so no per-CPU assembly is involved.
//   - What scripts see (see also generateDeclarations in AngelScriptDeclarations.h):
//       Counter@ c = Counter();   c.value = 3;   c.add(5);   Math::add(1, 2);   Mode::Run
//       c.changed.connect(function(v) { ... });   cast<DerivedCounter>(c)   Vec3(1, 2, 3)   string
//     C++ objects are reference types over an ObjectHandle; one object is one AngelScript object, so `is`
//     compares identity. Fields are `property` accessors; read-only fields have no setter.
//     Typed callables (ScriptFunction<R(Args...)>) are funcdefs named fn_<ret>_<params> (fn_int_int); an
//     anonymous function or a global function converts to them.
//   - A number that the parameter of a script function cannot hold fails the call (OutOfRange).
//
// Limits (ScriptLimits of the context)
//   maxInstructions     approximate: counted in line callbacks (once per statement and loop iteration).
//   maxExecutionTimeUs  wall clock per call from C++, checked in the line callback.
//   maxCallDepth        context call stack size, checked in the line callback. Fails with ErrorCode::Overflow.
//   A limit aborts the call (it cannot be caught by a script's try/catch); the call fails with Timeout.
//   maxMemoryBytes      not enforced: AngelScript has one global allocator, not one per engine (no
//                       MemoryQuotas capability).
//   allowFileIo, allowNetwork, allowNativeFfi: no such add-on is registered.
//
// Bytecode: AngelScript bytecode depends on the exact API registered in the engine. The compiler builds it against
// a profile (CompileInput::context) and it only loads in an engine built from the same surface. AngelScript does
// not verify bytecode: never load bytecode from an untrusted source (`allowBytecode`).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string_view>

namespace cybryd::angelscript {

inline constexpr std::string_view kRuntimeName = "angelscript";
inline constexpr std::string_view kExtension = ".as";

struct AngelScriptRuntimeOptions {
    /// Accept ScriptSourceKind::PrecompiledBytecode (trusted content only, see above).
    bool allowBytecode = true;
};

/// The runtime; its compiler() compiles against the API of a context of the host the runtime is registered in.
[[nodiscard]] CYBRYD_ANGELSCRIPT_API std::unique_ptr<IBrydRuntime> createAngelScriptRuntime(
    const AngelScriptRuntimeOptions& options = {});

} // namespace cybryd::angelscript
