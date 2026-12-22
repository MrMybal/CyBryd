---
id: mods
title: Mods and runtime plugins
description: Package content and load compatible runtime modules.
section: Manual
parent: overview
order: 4
revision: 1
---

## Mods {#mods}

A mod directory contains `mod.cybryd.json` and its content. A minimal Luau example:

```json
{
  "id": "com.example.hello",
  "version": "1.0.0",
  "cybryd": "^0.1",
  "runtimes": ["luau"],
  "entryPoints": [{"file": "scripts/main.luau", "export": "onLoad"}],
  "files": ["scripts/**"]
}
```

Provide the listed script with an `onLoad` export. The host chooses the granted profile through `ModPolicy`; a manifest's `requestedProfile` never grants rights. `ModLoader` checks versions, dependency order, relative paths, available runtimes, API libraries and entry points before loading. A failed mod unloads entirely; its dependents are refused.

```sh
cybrydc mod check --default-profile Mod --grant Mod Mods
```

Use your project's tool with its `Mod` profile registered. Mods are written in the languages of `ModPolicy::allowedRuntimes`: by default Luau, AngelScript, graphs (`nodal`) and WebAssembly. Text entry points must be source. Python and native mods are always refused. Profiles allowing native FFI, file or network access are refused. C# and LuaJIT are refused by default: C# reaches all of .NET and has no sandbox. Adding them to the list trusts every mod with the process.

## Plugins {#plugins}

`CYBRYD_PLUGINS` enables dynamic loading; shared builds also produce runtime plugin modules. The C descriptor in `cybryd/core/Plugin.h` rejects incompatible builds before using them.

`cybrydc plugin check` accepts a library path and validates its descriptor without running scripts. A native plugin executes process code: use compatible, trusted libraries. Do not confuse a runtime plugin with a sandboxed content mod.

Native mods, signing and mod hot reload are not implemented. `CYBRYD_ALLOW_NATIVE_MODS` is reserved for future support.
