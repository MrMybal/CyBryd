---
id: tools
title: Compile scripts and generate bindings
description: Use cybrydc with your application's reflected API.
section: Manual
parent: getting-started
order: 1
revision: 2
---

## Commands {#commands}

The stock `cybrydc` has the enabled runtimes and an empty default profile. Build your own tool to expose your project's reflected types, libraries and profiles: provide a configure callback to `cybryd::cybrydc::main` (header `cybryd/cybrydc/Cybrydc.h`). That callback also supplies C++ type names for static bindings.

```sh
cybrydc info
cybrydc check --runtime luau --profile default scripts/main.luau
cybrydc compile --runtime luau --profile default --out main.luauc scripts/main.luau
cybrydc codegen luau.definitions --profile default --out generated
```

Use a profile defined by your configure callback in place of `default` for a game API. `compile` also accepts `--no-debug` and `--no-optimize`. Exit codes are 0 for success, 1 for failure and 2 for a usage error. `check` reports compiler diagnostics without loading the script.

## Code generation {#codegen}

Run `info` to discover the targets in your build. They include `luau.definitions`, `angelscript.declarations`, `wasm.guest`, `cs.guest`, `python.stubs`, `graph.palette` and `cpp.static` when their modules are present. `--library` filters libraries; `--name` sets the output name where supported.

## Static bindings {#static}

A project's generator can produce direct C++ calls without the generic Variant path:

```cmake
cybryd_add_static_bindings(MyGame
    GENERATOR mygame_cybrydc
    PROFILE Gameplay
    LIBRARIES cy.math)
```

The generator must register the same reflected API as the application and populate `NativeBindingMap` with C++ includes and type names. Generated files become target sources and are rebuilt when their dependencies change. Dynamic calls remain available for cases the static binding cannot handle.
