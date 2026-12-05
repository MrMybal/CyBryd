# Third-party notices

CyBryd is MIT-licensed. Its Cyngine dependencies (CySokl, CySigyr) are MIT-licensed and distributed separately.
Third-party code compiled into CyBryd is listed below with its license; every one of them is permissive.

## Luau 0.748 (`third_party/luau`, built when `CYBRYD_WITH_LUAU=ON`)

- Source: https://github.com/luau-lang/luau, tag `0.748` (commit `3d91c9d5c280c95bfc4be63aac46012cf861d394`).
- License: MIT. Copyright (c) 2019-2026 Roblox Corporation; Copyright (c) 1994-2019 Lua.org, PUC-Rio.
  Full texts: `third_party/luau/LICENSE.txt` and `third_party/luau/lua_LICENSE.txt` (the Lua license applies to
  the parts of the VM derived from Lua 5.1). Both notices must ship with any binary that contains Luau.
- See `third_party/luau/CYBRYD.md` for what was removed from the upstream tree.

## LuaJIT 2.1.1795877850 (`third_party/luajit`, built when `CYBRYD_WITH_LUAJIT=ON`)

- Source: https://github.com/LuaJIT/LuaJIT, branch `v2.1`, commit `b82d612fe6d4d9901e63cb9fb9d7ddd201b03180`.
- License: MIT. Copyright (c) 2005-2026 Mike Pall; Copyright (c) 1994-2012 Lua.org, PUC-Rio (the code derived
  from Lua 5.1/5.2). Full text of both: `third_party/luajit/COPYRIGHT`, to ship with any binary that contains
  LuaJIT.
- See `third_party/luajit/CYBRYD.md` for what was removed from the upstream tree.

## AngelScript 2.39.0 (`third_party/angelscript`, built when `CYBRYD_WITH_ANGELSCRIPT=ON`)

- Source: https://www.angelcode.com/angelscript/, SDK `angelscript_2.39.0.zip`, with the add-ons
  `scriptstdstring` and `scriptarray`.
- License: zlib. Copyright (c) 2003-2026 Andreas Jonsson. Full text: `third_party/angelscript/LICENSE.txt`.
  The zlib license asks that altered sources be marked as such; CyBryd does not alter them.
- See `third_party/angelscript/CYBRYD.md` for what was kept from the SDK.

## WAMR 2.4.6 (`third_party/wamr`, built when `CYBRYD_WITH_WASM=ON` and `CYBRYD_WASM_WAMR=ON`)

- Source: https://github.com/bytecodealliance/wasm-micro-runtime, tag `WAMR-2.4.6`.
- License: Apache-2.0 with LLVM exception. Copyright (c) Intel Corporation and the WAMR contributors. Full text:
  `third_party/wamr/LICENSE`; `third_party/wamr/ATTRIBUTIONS.md` lists the third-party code inside WAMR. Both must
  ship with any binary that contains WAMR. One file is modified (marked `CyBryd patch`), as Apache-2.0 section 4
  requires stating.
- See `third_party/wamr/CYBRYD.md` for what was kept and the change.

## Wasm3 0.9.0 (`third_party/wasm3`, built when `CYBRYD_WITH_WASM=ON` and `CYBRYD_WASM_WASM3=ON`)

- Source: https://github.com/wasm3/wasm3, tag `v0.9.0`.
- License: MIT. Copyright (c) 2019 Steven Massey, Volodymyr Shymanskyy. Full text: `third_party/wasm3/LICENSE`.
- See `third_party/wasm3/CYBRYD.md` for what was kept and the local change (marked `CyBryd patch`).

## Wasmtime 51.0.0 (`third_party/wasmtime`, linked when `CYBRYD_WITH_WASM=ON` and `CYBRYD_WASM_WASMTIME=ON`)

- Source: https://github.com/bytecodealliance/wasmtime, release `v51.0.0`, prebuilt C API (shared library: Windows
  x64 `wasmtime.dll`, Linux x86_64 `libwasmtime.so`).
- License: Apache-2.0 with LLVM exception. Copyright (c) the Wasmtime project authors (Bytecode Alliance). Full
  text: `third_party/wasmtime/LICENSE`, to ship with `wasmtime.dll` / `libwasmtime.so`. Not modified.
- See `third_party/wasmtime/CYBRYD.md`.

## .NET (used when `CYBRYD_WITH_CSHARP=ON`; not in the source tree)

- CyBryd's C# runtime hosts .NET; nothing of .NET is vendored. On the desktop it uses the .NET runtime installed on
  the machine (`hostfxr`, CoreCLR), and the editor compiles C# with the Roslyn of the installed .NET SDK
  (`Microsoft.CodeAnalysis.CSharp`). On Android, the build copies the Mono runtime of the .NET 8 runtime pack
  (`Microsoft.NETCore.App.Runtime.Mono.android-<abi>`, from the .NET SDK's Android workload) into
  `<build>/csharp/runtime`, to deploy with the application. Not modified.
- License: MIT. Copyright (c) .NET Foundation and Contributors (https://github.com/dotnet/runtime,
  https://github.com/dotnet/roslyn). An application that ships the Mono runtime pack ships its notices
  (`LICENSE.TXT` and `THIRD-PARTY-NOTICES.TXT` of the pack, copied into `csharp/runtime` with it).

## CPython (linked when `CYBRYD_WITH_PYTHON=ON`; not in the source tree)

- CyBryd's Python runtime links the CPython 3.10 or later installed on the machine (`pythonXY.dll` /
  `libpython3.XY.so`, found by CMake); nothing of CPython is vendored. On Windows the build copies `pythonXY.dll`
  beside the `python` plugin. Not modified. Editor and tools only: never in shipping builds nor on devices.
- License: Python Software Foundation License Version 2 (PSF-2.0, permissive). Copyright (c) 2001 Python Software
  Foundation; All Rights Reserved (https://github.com/python/cpython, `LICENSE`). An editor that redistributes
  CPython ships its `LICENSE.txt`, which also lists the licenses of the libraries inside CPython's distribution.

## CyInsightLib 0.1.1 (optional tracing; distributed separately)

- Source: https://github.com/MrMybal/CyInsightLib, tag `v0.1.1` when fetched by CMake.
- License: MIT. Used only with `CYBRYD_TRACE=ON`, as one shared runtime with the application.
  Preserve the license supplied with that dependency.

## CyDoc 0.2.0 (documentation only)

- Source: https://github.com/MrMybal/CyDoc, tag `v0.2.0`, commit
  `dd4e7dd2e0372871ae4540d6fb4d4508b0be5924`. MIT; the official package archive is in `.CyDocBuild/vendor/`.
- The generated reader is distributed in `Documentation/`; generation uses marked, PrismJS and esbuild (MIT).
  Exact build dependencies are pinned in `.CyDocBuild/package-lock.json`.
- Full documentation-tool license texts are distributed in `Documentation/DocData/licenses/`.
  These tools are not dependencies of the CyBryd C++ runtime.
