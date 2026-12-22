---
id: limitations
title: Known limitations
description: Boundaries of CyBryd 0.1.0 and supported build combinations.
section: Manual
parent: overview
order: 6
revision: 1
---

## First release {#limits}

Version 0.1.0 is the first release, covering phases P0 through P11. It does not promise every runtime capability on every platform. Source version notes in `VERSION.md` contain the full change history.

- Luau: no native code generation or Analysis type checking.
- C#: limits hold at the checkpoints its compiler adds, not inside a single .NET call that never returns, nor on threads the script starts; memory is counted as far as it can be proved; recursion stops at the end of the stack, not at `maxCallDepth`. No NativeAOT; Android uses Mono.
- Lua languages and graphs: every number is a double. A 64-bit integer more than 2^53 from zero arrives as an `Int64` value, exact, that a script keeps, compares and gives back, but does not calculate with.
- Python: trusted editor code, no sandbox or quotas; refused for mods and devices.
- Wasm: no WAMR AOT or dedicated Zig/AssemblyScript guest SDKs.
- Graphs: no behavior-tree/dialogue/state-machine families or latent nodes.
- Mods: provisional manifest format, no native mods, signing or hot reload.
- Interop: synchronous calls; C#, AngelScript, Wasm and graphs are targets only.
- Debugging: Luau, AngelScript and interpreted graphs; no conditional breakpoints, variable writes or general expression evaluation.
- Tracing: no C# integration or scopes originating in LuaJIT/Python scripts.

## Platforms {#platforms}

The release notes record Windows x64, Linux x86_64 and Android arm64-v8a validation. Linux arm64 and 32-bit targets remain unvalidated. The VS Code integration was exercised through a DAP client, not the VS Code UI.

Linux shared builds need position-independent dependency archives. The official CyKive 0.5.0 Linux shared prefix contains archives that are not position-independent; rebuild that dependency with `CMAKE_POSITION_INDEPENDENT_CODE=ON` for this combination. Android shared builds lack a shared CySigyr dependency prefix.

## Report a problem {#issues}

Consult the [GitHub issue tracker](https://github.com/MrMybal/CyBryd/issues). Include the CyBryd version, platform, compiler, enabled CMake options, runtime and a minimal reproduction. Runtime diagnostics include source paths and, when available, lines or graph node IDs. Remove private data from reports.
