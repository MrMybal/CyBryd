// CyBryd - luau/LuauRuntime.h
// The Luau runtime ("luau", ".luau"). Luau itself stays private to CyBryd::Luau: this header does not include
// lua.h, so it coexists with any other Lua flavour in the application.
//
// Execution model
//   - One Luau VM per execution context (profile): scripts of a sandboxed mod never share a VM with trusted
//     gameplay scripts, and each VM enforces its context's ScriptLimits.
//   - The VM is sandboxed (luaL_sandbox: read-only builtins and globals). Each script runs in its own thread with
//     its own global table (luaL_sandboxthread), so scripts of one context cannot overwrite each other.
//   - Exports: the table the chunk returns, or else the script's globals (`function main() ... end`).
//   - The profile's API is resolved by name on first use: `Counter.new()`, `Math.add(1, 2)`, `c.value`,
//     `c:add(5)`, `c.changed:connect(fn)`. Anything outside the profile is a script error.
//   - C++ objects are userdata wrapping an ObjectHandle; the same object is always the same userdata.
//   - Exposed enums are read-only tables of numbers: `Mode.Run`; an unknown name is a script error.
//
// Values
//   nil, boolean, number (integers up to 2^53 cross as i64), string (also for cysokl::Name), enum -> number,
//   Vec3f <-> Luau `vector` (vector.create(x, y, z)), C++ object <-> userdata, ScriptCallable <-> function.
//   An integer of C++ (or of another script) more than 2^53 from zero, which a number does not hold for sure, is an
//   Int64: it keeps its exact value to be given back, compared (==, <, <=), used as a table key, shown (tostring) or
//   rounded (:toNumber()); arithmetic on it is an error. Int64.parse("9007199254740993") makes one from its text.
//   Vec2f, Vec4f, Quatf and DVec3 are immutable userdata built by global tables, with components .x .y .z .w:
//     Vec2.new(x, y)  Vec4.new(x, y, z, w)  DVec3.new(x, y, z)  DVec3.fromVector(v)
//     Quat.new(x, y, z, w)  Quat.identity  Quat.fromAxisAngle(axis, radians)
//   Vectors: + - * / (by a number or component-wise), unary -, ==, :length() :dot(o) :normalized();
//   DVec3 keeps f64 and adds :toVector(). Quat: q * q, q * vector (rotation), :conjugate() :normalized()
//   :length() :rotate(v). typeof() gives "Vec2", "Vec4", "Quat", "DVec3", "Int64".
//   The global names Vec2, Vec4, Quat, DVec3 and Int64 are reserved: an exposed type or enum with one of these script
//   names is hidden behind the builtin table.
//
// Limits (ScriptLimits of the context)
//   maxMemoryBytes      exact: the VM allocator refuses to grow past it.
//   maxExecutionTimeUs  wall clock per call from C++, checked at Luau safepoints (loop back edges, calls).
//   maxInstructions     approximate: counted in safepoints, not in bytecode instructions.
//   maxCallDepth        call frames of the running script's thread, checked on each Luau function entry; the
//                       host's own entry frames (two or three) count too. Fails with ErrorCode::Overflow.
//   allowFileIo, allowNetwork, allowNativeFfi: Luau has no such library; nothing to open.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <string_view>

namespace cybryd::luau {

inline constexpr std::string_view kRuntimeName = "luau";
inline constexpr std::string_view kExtension = ".luau";

struct LuauRuntimeOptions {
    /// Accept ScriptSourceKind::PrecompiledBytecode. Luau does not verify bytecode: loading bytecode from an
    /// untrusted source can corrupt memory. The mod loader only ever passes source for mods; turn this off when
    /// no trusted bytecode is ever loaded.
    bool allowBytecode = true;
    /// Luau optimization level for source loaded at runtime (0..2).
    int optimizationLevel = 1;
    /// Luau debug level for source loaded at runtime (0: none, 1: line info, 2: full). Source loaded while an
    /// asynchronous debugger (DAP server) is attached is compiled for it: debug level 2, optimization level 0.
    int debugLevel = 1;
    /// The runtime's name (runtimeName(), diagnostics, owner of its signal connections). Another name lets a
    /// second Luau runtime live beside the registered one: the nodal runtime runs transpiled graphs in one.
    std::string runtimeName = std::string(kRuntimeName);
};

/// A new Luau runtime, to register with BrydHost::registerRuntime.
[[nodiscard]] CYBRYD_LUAU_API std::unique_ptr<IBrydRuntime> createLuauRuntime(const LuauRuntimeOptions& options = {});

/// A stand-alone Luau compiler (editor, command line tools): source to Luau bytecode. Thread-safe.
[[nodiscard]] CYBRYD_LUAU_API std::unique_ptr<IScriptCompiler> createLuauCompiler();

} // namespace cybryd::luau
