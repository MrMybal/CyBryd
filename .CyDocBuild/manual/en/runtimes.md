---
id: runtimes
title: Choose a language
description: Runtime options, prerequisites and trust boundaries.
section: Manual
parent: overview
order: 3
revision: 2
---

## Available languages {#languages}

| Runtime | CMake switch | Default | Execution |
| --- | --- | --- | --- |
| Luau | `CYBRYD_WITH_LUAU` | ON | Sandboxed VM per context |
| AngelScript | `CYBRYD_WITH_ANGELSCRIPT` | ON | Engine per context |
| Node graphs | `CYBRYD_WITH_GRAPH` | ON | `nodal`, interpreted or transpiled to Luau |
| LuaJIT | `CYBRYD_WITH_LUAJIT` | OFF | Lua 5.1, x64/arm64 |
| WebAssembly | `CYBRYD_WITH_WASM` | OFF | WAMR, Wasm3 or Wasmtime |
| C# | `CYBRYD_WITH_CSHARP` | OFF | CoreCLR on desktop, Mono on Android |
| Python | `CYBRYD_WITH_PYTHON` | OFF | Trusted editor and tools only |

## Luau and AngelScript {#default-languages}

Both engines compile from vendored sources. Luau supports the reflected API, immutable math values and generated `.d.luau` definitions. It does not include native code generation or Analysis type checking; instruction accounting uses safepoints.

Two runs of a game are the same in Luau and LuaJIT: `math.random` starts from a fixed seed in each context, and `pairs` visits a table in the same order. Call `math.randomseed` with a seed of your own to change the draws. The order of a table whose keys are tables, functions or objects follows their addresses.

AngelScript supports generated `.as` declarations and compilation to bytecode. Both engines require source text for untrusted mods because they do not verify arbitrary precompiled bytecode.

## LuaJIT {#luajit}

The build compiles LuaJIT and its host tools, including when cross-compiling. Scripts have separate environments. The JIT runs without instruction, time or call-depth budgets; budgeted contexts use the interpreter and a count hook. Native `ffi` is exposed only when the profile allows it. Profiles granting FFI, file or network access are refused by the mod loader.

## WebAssembly {#wasm}

`CYBRYD_WASM_WAMR` and `CYBRYD_WASM_WASM3` default to ON; `CYBRYD_WASM_WASMTIME` defaults to OFF. Wasmtime uses a vendored prebuilt C API for Windows x64 and Linux x86_64. Compile guests with a wasm32-capable clang, Rust or a compatible toolchain. Rust examples require `wasm32-unknown-unknown`.

The C/C++ ABI is in `guest/c/cybryd.h`; the Rust SDK is in `guest/rust/cybryd`. Generate profile-specific typed guest bindings. The memory, instruction and time limits of the context hold in the three engines; a string that C++ returns counts in the memory of the module until it takes it. WAMR AOT is not implemented.

## C# {#csharp}

Building needs the .NET 8 SDK or later (`dotnet` or `CYBRYD_DOTNET`). Desktop execution locates `hostfxr` and CoreCLR in the installed runtime. Roslyn compiles source in the editor; devices load precompiled assemblies. Each script uses a collectible `AssemblyLoadContext` for hot reload.

Android uses the .NET Android workload's Mono runtime pack deployed with the application. The compiler adds a checkpoint to each loop, function and `goto`: a script that exceeds its time, instruction (counted in checkpoints) or memory limit stops there, and a recursion stops before the stack is full. Compile assemblies with `cybrydc`: one built by another compiler is only checked where it calls C++, and a warning says so when it loads. Use a .NET debugger. `examples/csharp` shows a script controlling a C++ object and its signal.

## Python {#python}

CMake finds CPython 3.10+ and its embedding headers (`Python3_ROOT_DIR` selects it). Python links the installed interpreter and is not vendored. `.pyc` files require the same CPython minor version. A profile's API appears as `cyngine`; the standard library and installed packages remain available.

Python has no sandbox or enforced quotas. It is refused for Android, shipping builds without editor metadata, and all mods. `python::editorProfile()` grants editor and live-editing rights; `examples/python` demonstrates asset automation and a build report.
