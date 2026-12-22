// CyBryd - luajit/LuaJitRuntime.h
// The LuaJIT runtime ("luajit", ".lua"): Lua 5.1 scripts run by LuaJIT 2.1. LuaJIT stays private to
// CyBryd::LuaJIT: this header does not include lua.h, and LuaJIT's C symbols never meet Luau's (C++ linkage), so
// both runtimes live in one binary.
//
// Execution model
//   - One LuaJIT VM per execution context (profile), as for Luau: each VM enforces its context's ScriptLimits.
//   - Each script runs in its own environment (a global table of its own, with its own copies of the library
//     tables): scripts of one context cannot see or overwrite each other's globals or libraries.
//   - Exports: the table the chunk returns, or else the script's globals (`function main() ... end`).
//   - The profile's API is resolved by name on first use: `Counter.new()`, `Math.add(1, 2)`, `c.value`,
//     `c:add(5)`, `c.changed:connect(fn)`. Anything outside the profile is a script error.
//   - C++ objects are userdata wrapping an ObjectHandle; the same object is always the same userdata.
//   - Exposed enums are read-only tables of numbers: `Mode.Run`; an unknown name is a script error.
//
// Sandbox
//   Scripts see: assert error ipairs next pairs pcall xpcall print select tonumber tostring type unpack rawequal
//   rawget rawset setmetatable getmetatable (the metatables of CyBryd values and of strings are locked),
//   collectgarbage("count"), _VERSION, and the libraries string (without dump), table, math, bit,
//   coroutine, os.clock / os.time / os.date / os.difftime. Never: load, loadstring, loadfile, dofile, require,
//   module, package, getfenv, setfenv, newproxy, debug, jit. With ScriptLimits::allowFileIo: io and the rest of os.
//   With ScriptLimits::allowNativeFfi: the `ffi` library (native code, outside the sandbox). The libraries of a
//   context are chosen when its VM is created. os.date takes the conversions of C99 (without the E and O modifiers),
//   io.open the modes r, w, a with + and b or t: anything else is a script error.
//
// Values
//   nil, boolean, number (integers up to 2^53 cross as i64), string (also for cysokl::Name), enum -> number,
//   C++ object <-> userdata, ScriptCallable <-> function. Vec2f, Vec3f, Vec4f, Quatf and DVec3 are immutable
//   userdata built by global tables, with components .x .y .z .w:
//     Vec2.new(x, y)  Vec3.new(x, y, z)  Vec4.new(x, y, z, w)  DVec3.new(x, y, z)  DVec3.fromVector(v)
//     Quat.new(x, y, z, w)  Quat.identity  Quat.fromAxisAngle(axis, radians)
//   Vectors: + - * / (by a number or component-wise), unary -, ==, :length() :dot(o) :normalized();
//   DVec3 keeps f64 and adds :toVector() (a Vec3). Quat: q * q, q * Vec3 (rotation), :conjugate() :normalized()
//   :length() :rotate(v). The global names Vec2, Vec3, Vec4, Quat, DVec3 and Int64 are reserved.
//   An integer of C++ (or of another script) more than 2^53 from zero, which a number does not hold for sure, is an
//   Int64: it keeps its exact value to be given back, compared (==, <, <=), used as a table key, shown (tostring) or
//   rounded (:toNumber()); arithmetic on it is an error. Int64.parse("9007199254740993") makes one from its text.
//
// JIT and limits (ScriptLimits of the context)
//   A context with an instruction, time or call depth budget runs in LuaJIT's interpreter, with a count hook every
//   LuaJitRuntimeOptions::hookInterval instructions: compiled code never calls hooks, so a compiled loop could not
//   be stopped. A context with none of the three (ScriptLimits::unlimited(), or limits that only cap memory) runs
//   with the JIT compiler. LuaJitRuntimeOptions::jitUnderBudgets keeps the JIT on everywhere: budgets then become
//   approximate (checked only while code is interpreted; a compiled loop may overrun them).
//   maxMemoryBytes      exact: the VM allocator refuses to grow past it (machine code of the JIT excluded).
//   maxExecutionTimeUs  wall clock per call from C++, checked at each hook.
//   maxInstructions     counted in steps of hookInterval bytecode instructions.
//   maxCallDepth        Lua frames of the running state, the host's entry frames included, checked at each hook
//                       (approximate: a frame deeper than the limit runs until the next hook). ErrorCode::Overflow.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <string_view>

namespace cybryd::luajit {

inline constexpr std::string_view kRuntimeName = "luajit";
inline constexpr std::string_view kExtension = ".lua";

struct LuaJitRuntimeOptions {
    /// Accept ScriptSourceKind::PrecompiledBytecode (LuaJIT bytecode, from createLuaJitCompiler()). LuaJIT does not
    /// verify bytecode: loading bytecode from an untrusted source can corrupt memory. The mod loader only ever passes
    /// source for mods; turn this off when no trusted bytecode is ever loaded.
    bool allowBytecode = true;
    /// The JIT compiler, for contexts without an instruction, time or call depth budget (see above).
    bool jit = true;
    /// Keep the JIT compiler on for contexts with budgets too: faster, but budgets only hold in interpreted code.
    bool jitUnderBudgets = false;
    /// Bytecode instructions between two checks of the budgets (count hook).
    int hookInterval = 1000;
};

/// A new LuaJIT runtime, to register with BrydHost::registerRuntime.
[[nodiscard]] CYBRYD_LUAJIT_API std::unique_ptr<IBrydRuntime> createLuaJitRuntime(const LuaJitRuntimeOptions& options = {});

/// A stand-alone LuaJIT compiler (editor, command line tools, devices): source to LuaJIT bytecode, which loads on
/// every 64-bit target of this build (x64, arm64). Without CompileOptions::debugInfo, the bytecode is stripped of
/// line information. Thread-safe.
[[nodiscard]] CYBRYD_LUAJIT_API std::unique_ptr<IScriptCompiler> createLuaJitCompiler();

/// The LuaJIT version this build carries ("LuaJIT 2.1.<release>").
[[nodiscard]] CYBRYD_LUAJIT_API std::string_view luaJitVersion() noexcept;

} // namespace cybryd::luajit
