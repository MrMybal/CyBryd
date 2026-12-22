// CyBryd - wasm/WasmRuntime.h
// The Wasm runtime ("wasm", ".wasm"): WebAssembly modules compiled by external toolchains (C/C++ with clang,
// Rust, Zig, AssemblyScript), run by one of the engines of the build behind one interface:
//
//   wamr       WAMR (wasm-micro-runtime), fast interpreter. Recommended engine, C only, every platform.
//   wasm3      Wasm3, interpreter. Very small fallback.
//   wasmtime   Wasmtime (prebuilt C API, Cranelift JIT). Desktop and editor.
//
// The engines are not visible here: a program picks one by name (WasmRuntimeOptions::engine) and never includes an
// engine header. Each one is built only when its CMake option is ON (CYBRYD_WASM_WAMR, _WASM3, _WASMTIME).
//
// Execution model
//   - One instance per script: its own linear memory, nothing shared with other scripts. The recommended way to
//     run compiled code from third parties.
//   - A module talks to the host through the CyBryd ABI only: function imports of the module "cybryd" (see
//     guest/c/cybryd.h, the reference of the ABI). Any other import refuses the module at load time.
//   - The profile's API is resolved by name at run time (cybryd.type / method / field / signal), then called
//     through the returned references, with values in a fixed-size `cy_value` (32 bytes) in linear memory.
//     A member outside the profile, a read-only field, a dead object: the call traps and the host gets the error.
//   - Exports are plain functions. Arguments map to their WebAssembly types (an object to its i64 handle, numbers
//     and booleans to i32/i64/f32/f64, OutOfRange when they do not fit); arguments past the export's own parameters are allowed and, like every
//     argument, read as `cy_value`s with `cybryd.arg` (strings, math values). `cybryd.return_value` returns any
//     value instead of the core result.
//   - C++ objects are i64 ObjectHandles. The instance holds one reference on each object it has seen, released at
//     unload (or earlier with cybryd.release), and may use those only: any other handle is refused
//     (PermissionDenied). Script-made objects (cybryd.construct) die with their script.
//   - Script functions given to C++ (callables, signal listeners) are function-table indices called back through
//     the module's export `cy_dispatch(fn, ctx)`, which the guest SDKs provide.
//
// Limits (ScriptLimits of the context)
//   maxInstructions     wamr: counted per instruction; wasmtime: fuel (about one unit per instruction); wasm3:
//                       counted at calls and loop iterations (approximate). Filling or copying a block of memory
//                       counts for its size.
//   maxExecutionTimeUs  checked at every host call and while the module runs, whatever it does: wamr reads the clock
//                       every so many instructions, wasm3 at calls and loop iterations, wasmtime has a thread that
//                       interrupts the compiled code (started by the first call that has a time limit).
//   maxMemoryBytes      exact: linear memory cannot grow past it (rounded down to 64 KiB pages).
//   maxCallDepth        not enforced: the engine's own stack limit (WasmRuntimeOptions::stackBytes) traps instead.
//   allowFileIo, allowNetwork, allowNativeFfi: no WASI, nothing to open.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::wasm {

inline constexpr std::string_view kRuntimeName = "wasm";
inline constexpr std::string_view kExtension = ".wasm";

/// Version of the CyBryd Wasm ABI (guest/c/cybryd.h, CY_ABI_VERSION).
inline constexpr u32 kAbiVersion = 1;

inline constexpr std::string_view kEngineWamr = "wamr";
inline constexpr std::string_view kEngineWasm3 = "wasm3";
inline constexpr std::string_view kEngineWasmtime = "wasmtime";

struct WasmRuntimeOptions {
    /// Engine name (kEngineWamr, ...). Empty: the first engine of the build in the order wamr, wasm3, wasmtime.
    std::string engine;
    /// Wasm operand stack of each instance, in bytes (wamr, wasm3; wasmtime sizes its own stack).
    u32 stackBytes = 256 * 1024;
};

/// Engines compiled into this build, in order of preference.
[[nodiscard]] CYBRYD_WASM_API std::vector<std::string_view> availableEngines();

/// A new Wasm runtime, to register with BrydHost::registerRuntime. NotFound when the engine is not in this build.
[[nodiscard]] CYBRYD_WASM_API Result<std::unique_ptr<IBrydRuntime>> createWasmRuntime(const WasmRuntimeOptions& options = {});

/// The `wasm.guest` code generation target (also the runtime's codegen()): typed bindings of a profile for guest
/// code, `<name>.h` for C/C++ and `<name>.rs` for Rust, over the SDKs of guest/c and guest/rust.
[[nodiscard]] CYBRYD_WASM_API const ICodegenTarget& guestBindingsTarget();
inline constexpr std::string_view kGuestTarget = "wasm.guest";

} // namespace cybryd::wasm
