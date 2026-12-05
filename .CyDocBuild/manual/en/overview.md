---
id: overview
title: CyBryd
description: One C++ API for several scripting languages.
section: Manual
order: 0
revision: 1
---

## One API, several languages {#overview}

CyBryd 0.1.0 is the scripting layer of Cyngine. C++ applications describe their types with CySigyr, group their script API into versioned libraries, and grant profiles access to those libraries. Each application chooses the runtimes it links or loads.

Luau, AngelScript and node graphs are enabled by default. Optional modules add LuaJIT, WebAssembly, C#, Python for editor tools, debugging, tracing and calls between scripts. Choose a runtime whose trust model and limits suit your content.

## Start here {#start}

1. [Build and link CyBryd](doc:getting-started#build).
2. [Define libraries and profiles](doc:profiles#profiles).
3. [Choose a language](doc:runtimes#languages).
4. [Compile scripts or generate bindings](doc:tools#commands).

For application integration, read [object lifetime and the runtime SDK](doc:integration#objects). For content packages, read [mods and plugins](doc:mods#mods). [Known limitations](doc:limitations#limits) describe the boundaries of this first release.

## Distribution {#distribution}

CyBryd uses the MIT license. Optional language engines retain their own licenses; see the [component index](doc:licenses#components).

Open this manual directly from `Documentation.html`; keep its accompanying `DocData` directory when copying it. English and French cover the same topics. Use the language selector to switch between them.
