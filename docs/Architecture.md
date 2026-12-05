# CyBryd Architecture

> Status: **0.1.0**, every module below is implemented: the core, the conformance suite, Luau, AngelScript, code
> generation (`cybrydc`, static bindings), the Wasm runtime (WAMR, Wasm3, Wasmtime; C/C++ and Rust guest SDKs), C#
> (CoreCLR, Mono on Android), LuaJIT, Python (editor only), dynamic plugins and mods (`ModLoader`,
> `cybrydc mod check`), node graphs (`CyBryd::Graph`: the `nodal` runtime, interpreted or transpiled to Luau, live
> editing, generated palette), debugging (`DebugAdapter` in the SDK, the DAP server of `CyBryd::Debug`,
> `cybrydc debug`, a VS Code extension), tracing (`CYBRYD_TRACE`, `cy.insight`) and calls between scripts
> (`CyBryd::Interop`). [VERSION.md](../VERSION.md) lists what each phase brought and the known limitations. The
> complete specification, decisions and roadmap live in [ExecutionPlan.md](ExecutionPlan.md) (French).

CyBryd is the scripting layer of the Cyngine ecosystem. It embeds the script languages that
[CySigyr](https://github.com/MrMybal/CySigyr) deliberately leaves out, and exposes the types reflected by CySigyr to all of
them at once, from a single C++ declaration. Every language is an optional module; new languages and
visual (nodal) systems are added as plugins through the same SDK the built-in languages use.

- License: **MIT** (the core and every module written for CyBryd). Third-party engines keep their own
  permissive license and are listed in `THIRD_PARTY_NOTICES.md`.
- Platforms: **Windows x64, Linux x64, Android arm64**.
- Language: C++20, CMake 3.24+.

## Position in the stack

```text
CySokl      types, containers, handles, Status/Result, Name, XXH64
   │
CySkalyr    SIMD maths (Vec3, DVec3, Quat, ...)         (optional, value types for scripts)
   │
CySigyr     TypeRegistry, Variant, MethodMeta/SignalMeta, IScriptRuntime, ScriptHost, C ABI, schema export
   │
CyBryd      script engines + API libraries/profiles + object handles + compilers + codegen + nodal + mods
   │
CyngineCore / CyngineEditor / CyngineBuild / game
```

CyInsightLib is an optional side dependency (`CYBRYD_TRACE`), shared at runtime with the rest of the
process.

## Layers

```text
CyBryd::Core       BrydHost (wraps cysigyr::ScriptHost), ObjectTable (generational handles),
                   ApiLibrary / ApiProfile registries, IScriptCompiler, plugin & mod loader
CyBryd::SDK        kit to write a runtime: value marshalling, object bridge, compiler, codegen target,
                   debug adapter interfaces + cybryd_conformance test suite
CyBryd::Codegen    .cysigyr.json + libraries -> .d.luau / .as / .cs / .pyi / wasm guest headers,
                   optional static (Variant-free) C++ bindings
CyBryd::Graph      shared node-graph model, palette generated from libraries, "nodal" interpreter,
                   graph -> script transpilers with node source maps
CyBryd::Interop    (optional) calls between scripts across runtimes: exports the host publishes, the caller's
                   profile checked (ProfileRights::Interop), Variant values and object handles only
CyBryd::Debug      (editor) Debug Adapter Protocol server over cysigyr::IScriptDebugHook (DapServer,
                   loopback TCP / stdio / in-process transports); runtimes debug through the SDK's DebugAdapter
CYBRYD_TRACE       (optional) CyInsightLib bridge, built into the SDK (cybryd/sdk/Trace.h, cy.insight)

Runtimes           CyBryd::Luau, CyBryd::AngelScript, CyBryd::Wasm (WAMR | Wasm3 | Wasmtime),
                   CyBryd::CSharp, CyBryd::LuaJIT, CyBryd::Python (editor only)
```

Each runtime implements `cysigyr::IScriptRuntime` (plus the CyBryd extensions) and is available both
as a static library (selected with `CYBRYD_WITH_<LANG>`) and as a dynamically loaded plugin.

## The Wasm runtime

`CyBryd::Wasm` (`cybryd/wasm/WasmRuntime.h`, runtime name `wasm`) runs WebAssembly modules built by external
toolchains. The engines sit behind a private `IWasmEngine` interface (compile, instantiate, call, linear memory,
limits) and are picked by name at run time among those of the build:

| Engine   | Kind                          | Instruction budget                 | Memory limit   | Platforms                |
|----------|-------------------------------|------------------------------------|----------------|--------------------------|
| WAMR     | fast interpreter, from source | per instruction (metering)         | max pages      | Windows, Linux, Android  |
| Wasm3    | interpreter, from source      | calls and loop iterations (hook)   | max pages      | everywhere               |
| Wasmtime | Cranelift JIT, prebuilt C API | fuel                               | store limiter  | Windows x64, Linux       |

A module talks to the host only through the **CyBryd ABI** (import module `cybryd`, reference
[guest/c/cybryd.h](../guest/c/cybryd.h)): it resolves types and members of its profile by name, calls them with
32-byte `cy_value`s in linear memory, and gives functions to C++ as table indices called back through its export
`cy_dispatch`. Any other import refuses the module. Each script is its own instance: own memory, own references on
the C++ objects it has seen, released at unload. The guest SDKs (`guest/c`, `guest/rust/cybryd`) and the
`wasm.guest` code generation target (typed `<name>.h` / `<name>.rs` per profile) sit on top of the same ABI.

## Core invariants

1. **No raw pointer crosses into a script.** C++ objects are exposed through 64-bit generational handles
   from `ObjectTable`. Using a handle whose object is gone is a script error, never a crash.
   Module unload (`onModuleUnregistered`) invalidates every handle of that module.
2. **Scripts only see what their profile grants.** An `ApiProfile` is a set of versioned `ApiLibrary`
   plus `ScriptLimits`. The host assigns the profile; a mod can request one but cannot grant itself one.
3. **Library membership survives shipping builds.** A type or member names its library with the
   `script.library` script attribute (CySigyr 0.2.0 `ScriptAttributeSet`, kept whenever
   `CYSIGYR_WITH_SCRIPT_BINDINGS=ON`, unlike the editor `AttributeSet`). The host can also assign types
   explicitly with `ApiLibraryRegistry::assignType`, which wins over the attribute.
4. **CyBryd knows no language.** Built-in runtimes use the public SDK and must pass `cybryd_conformance`
   like any third-party plugin.
5. **Untrusted code is source or Wasm, never VM bytecode.** Lua, LuaJIT and AngelScript bytecode are not
   validated by their VMs; mods ship source (compiled on load) or Wasm modules.
6. **One TypeRegistry, one CyInsightLib runtime per process**, like the rest of Cyngine.
7. **Value types stay values.** CySkalyr vectors and quaternions map to each language's native value
   type; `DVec3` (large world coordinates) keeps f64 precision everywhere.

## Further reading

- [ExecutionPlan.md](ExecutionPlan.md) — full specification, per-language notes, licenses, mods,
  nodal systems, debugging, build profiles, phases and open decisions.
- CySigyr [ScriptRuntimeContract.md](../../CySigyr/docs/ScriptRuntimeContract.md) and
  [ConsumerHandoff.md](../../CySigyr/docs/ConsumerHandoff.md).
