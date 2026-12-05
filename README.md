# CyBryd

[Français](README.fr.md)

**CyBryd** is the scripting layer of the **Cyngine** ecosystem. It exposes the types reflected by
[CySigyr](https://github.com/MrMybal/CySigyr) to several script languages at once, from a single C++
declaration, and lets each project choose which languages it supports.

> **Status: 0.1.0, the first release (phases P0 to P11 of the plan).** The core (host, API libraries and profiles, object handles, binder), the
> conformance suite and six languages are in place: **Luau** (`CYBRYD_WITH_LUAU`, on by default, with math values and
> `.d.luau` definitions generated per profile), **AngelScript** (`CYBRYD_WITH_ANGELSCRIPT`, on by default, with
> bytecode and `.as` declarations generated per profile) and **WebAssembly** (`CYBRYD_WITH_WASM`, off by default:
> modules built with clang, Rust and other toolchains, run by WAMR, Wasm3 or Wasmtime behind one interface, one
> instance per script, the CyBryd ABI in [guest/c/cybryd.h](guest/c/cybryd.h), guest SDKs for C/C++ and Rust and
> typed guest bindings generated per profile) and **C#** (`CYBRYD_WITH_CSHARP`, off by default: CoreCLR on the
> desktop through `hostfxr`, Mono on Android, one collectible `AssemblyLoadContext` per script for hot reload,
> sources compiled by the SDK's Roslyn in the editor and assemblies on devices, typed bindings with
> `cybrydc codegen cs.guest`; [CSharpRuntime.h](include/cybryd/csharp/CSharpRuntime.h)) and **LuaJIT**
> (`CYBRYD_WITH_LUAJIT`, off by default, x64 and arm64: Lua 5.1 scripts, one sandboxed environment per script, the
> JIT compiler for contexts without budgets and the interpreter with exact budgets otherwise, `ffi` only for
> profiles that allow native FFI; [LuaJitRuntime.h](include/cybryd/luajit/LuaJitRuntime.h)) and, for the editor
> only, **Python** (`CYBRYD_WITH_PYTHON`, off by default: the CPython of the machine with its whole ecosystem, the
> profile's API as the `cyngine` module, an `Editor` profile for automation, asset import and builds, no sandbox,
> refused for shipping and Android builds and by the mod loader; [PythonRuntime.h](include/cybryd/python/PythonRuntime.h)).
> They link side by side
> in one binary, Luau and LuaJIT included, and with **Interop** (`CYBRYD_WITH_INTEROP`, off by default) scripts call
> the exports of scripts the host publishes, across languages (`Interop.find("inventory", "addItem")` from Luau,
> LuaJIT or Python, to a script in any runtime), with values and object handles only and the caller's profile
> checked ([Interop.h](include/cybryd/interop/Interop.h)). Code generation targets are
> registrable, the **`cybrydc`** tool compiles scripts and runs them, and **static bindings** (C++ calls without
> `Variant`, generated at build time with `cybryd_add_static_bindings()`) give the same results as the dynamic path.
> Runtimes load as **plugins** behind a C descriptor that refuses an incompatible build cleanly
> ([Plugin.h](include/cybryd/core/Plugin.h)), and **mods** (`mod.cybryd.json`) run isolated, one VM or instance per
> mod under the profile the host grants ([Mod.h](include/cybryd/core/Mod.h), `cybrydc mod check`).
> **Node graphs** (`CYBRYD_WITH_GRAPH`, on by default) run in the `nodal` runtime, interpreted or transpiled to Luau
> with the same behaviour, errors pointing at their node, and can be edited while the game runs
> ([Graph.h](include/cybryd/graph/Graph.h), [NodalRuntime.h](include/cybryd/graph/NodalRuntime.h); the node palette
> of a profile with `cybrydc codegen graph.palette`).
> Luau, AngelScript and graph scripts are **debugged** from VS Code or any DAP client (`CYBRYD_WITH_DEBUG`:
> [DapServer.h](include/cybryd/debug/DapServer.h), `cybrydc debug`, [tools/vscode-cybryd](tools/vscode-cybryd)):
> breakpoints, stepping, pause, call stacks, variables and watches, while the application keeps running; with
> `CYBRYD_TRACE` their calls, loads, statistics and diagnostics go to the application's CyInsightLib capture, and
> scripts add their own scopes and counters through `cy.insight` ([Trace.h](include/cybryd/sdk/Trace.h)).
> See [docs/Architecture.md](docs/Architecture.md), [docs/ExecutionPlan.md](docs/ExecutionPlan.md) and
> [VERSION.md](VERSION.md) (what 0.1.0 contains, and its known limitations).

- License: MIT. Platforms: Windows x64, Linux x64, Android arm64. C++20, CMake 3.24+.
- Depends on CySokl 0.3.1 and CySigyr 0.2.1 (validated with CySkalyr 0.12.0 and CyKive 0.5.0).

## Build

```sh
python scripts/build.py                 # Release, tests, ctest (Windows: finds Visual Studio itself)
python scripts/build.py --asan          # AddressSanitizer (clang-cl on Windows)
python scripts/build.py -D CYBRYD_WITH_LUAU=OFF   # without Luau
python scripts/build.py -D CYBRYD_WITH_ANGELSCRIPT=OFF   # without AngelScript
python scripts/build.py -D CYBRYD_WITH_WASM=ON -D CYBRYD_WASM_WASMTIME=ON   # Wasm: WAMR, Wasm3 and Wasmtime
python scripts/build.py -D CYBRYD_WITH_CSHARP=ON   # C# (needs the .NET 8 SDK or later)
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON   # LuaJIT (x64 and arm64)
python scripts/build.py -D CYBRYD_WITH_PYTHON=ON   # Python, editor only (needs CPython 3.10+ with its headers)
python scripts/build.py -D CYBRYD_WITH_INTEROP=ON   # calls between scripts across runtimes
python3 scripts/build.py --compiler g++   # Linux (also clang++), dependencies from build/install-linux[-shared]
python scripts/build_android.py --run-tests   # Android arm64-v8a (NDK), tests run on the device through adb
```

`scripts/build_android.py` takes the dependencies from the `build/install-android-arm64-v8a` prefixes and the newest
NDK of the Android SDK. The tests generate code at build time: the script first builds those generators for the
host (`--host-build`, passed as `CYBRYD_HOST_TOOLS_DIR`), and the tests read their data from the device directory
`CYBRYD_TEST_DATA_ROOT` (`/data/local/tmp/cybryd`), which `--run-tests` fills, then removes (unless `--keep`).

The Wasm engines are chosen with `CYBRYD_WASM_WAMR` (ON), `CYBRYD_WASM_WASM3` (ON) and `CYBRYD_WASM_WASMTIME` (OFF,
prebuilt C API, Windows x64 and Linux). The Wasm tests compile their guest modules at build time: clang with the
wasm32 target (an LLVM release) and, for the Rust module, rustc with `wasm32-unknown-unknown`.

C# needs the .NET 8 SDK or later to build (`dotnet`, or `CYBRYD_DOTNET`): it builds `CyBryd.dll` (the scripts'
API and the bridge) and `CyBryd.Compiler.dll` (Roslyn) into `<build>/csharp`, installed in `<bindir>/csharp`.
Running C# scripts needs a .NET 8 runtime or later on the desktop. On Android the runtime is Mono, from the .NET 8
runtime pack of the SDK's Android workload (`dotnet workload install android`), staged into `csharp/runtime` and
deployed with the application; devices load assemblies compiled beforehand (`cybrydc compile --runtime csharp`).
C# scripts are trusted code (no instruction or memory quotas) and are debugged by attaching a .NET debugger.

LuaJIT is built from `third_party/luajit` by CMake: its build tools (minilua, buildvm) are compiled for the build
machine, also when cross-compiling (`CYBRYD_LUAJIT_HOST_C_COMPILER` names their compiler; by default the target's
compiler natively, else one found on the machine). A context with an instruction, time or call depth budget runs
in LuaJIT's interpreter with a count hook, so its budgets hold; a context without one runs compiled code.

Python links the CPython 3.10 or later found by CMake (`Python3_ROOT_DIR` picks one; on Linux the `python3-dev`
package): an editor running Python scripts needs that CPython, and its `.pyc` files load only on the same minor
version. CMake refuses `CYBRYD_WITH_PYTHON` for Android and against a CySigyr built without editor metadata.
Python scripts are trusted code: no sandbox, no quotas, never mods.

`CYBRYD_PLUGINS` (ON) enables dynamic plugin loading (in shared builds each runtime is also built as a plugin
module); `CYBRYD_ALLOW_NATIVE_MODS` (OFF) is reserved for native mods, not implemented yet.

Dependencies are taken from the official install prefixes of the sibling checkouts
(`../CySokl/build/install`, `../CySigyr/build/install`, ...), or from `CMAKE_PREFIX_PATH`.

A project builds its own `cybrydc` with its reflection (see `include/cybryd/cybrydc/Cybrydc.h`), then:

```cmake
cybryd_add_static_bindings(MyGame GENERATOR mygame_cybrydc PROFILE Gameplay LIBRARIES cy.math)
```

```cmake
find_package(CyBryd 0.1 CONFIG REQUIRED)
target_link_libraries(MyGame PRIVATE CyBryd::CyBryd)
```
