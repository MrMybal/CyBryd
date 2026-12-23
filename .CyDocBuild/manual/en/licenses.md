---
id: licenses
title: Licenses
description: CyBryd and the licenses of its optional components.
section: Manual
parent: overview
order: 7
revision: 2
---

## CyBryd {#license}

CyBryd is licensed under MIT, copyright 2026 MrMybal CyberAlien. Keep the complete license supplied with the library. Third-party components retain their own terms.

## Components {#components}

| Component | License | Scope |
| --- | --- | --- |
| CySokl 0.4.0, CySigyr 0.2.2 | MIT | Required C++ packages, distributed separately |
| CySkalyr 0.12.0, CyKive 0.5.0 | MIT | Dependencies when enabled by the CySigyr package |
| Luau 0.748 | MIT, including Lua-derived code notices | Default runtime |
| AngelScript 2.39.0 | zlib | Default runtime and selected add-ons |
| LuaJIT 2.1.1795877850 | MIT, including Lua-derived code notices | Optional runtime |
| WAMR 2.4.6 | Apache-2.0 with LLVM exception | Optional Wasm engine; retain its attributions |
| Wasm3 0.9.0 | MIT | Optional Wasm engine |
| Wasmtime 51.0.0 | Apache-2.0 with LLVM exception | Optional prebuilt Wasm engine |
| .NET / Roslyn | MIT and distribution notices | Optional C# host/compiler; Mono pack when deployed |
| CPython 3.10+ | PSF-2.0 and distribution notices | Optional editor interpreter |
| CyInsightLib 0.1.1 | MIT | Optional tracing, shared runtime |
| CyDoc 0.2.0 | MIT | Documentation reader and generation |
| marked, PrismJS, esbuild | MIT | Documentation build dependencies |

The root `THIRD_PARTY_NOTICES.md` and the notices inside `third_party/` provide the detailed engine terms and upstream sources. When redistributing .NET or CPython, also keep the notices supplied with those distributions. The documentation export includes its generator and dependency license texts under `DocData/licenses/`. This table is an index, not a replacement for complete notices.
