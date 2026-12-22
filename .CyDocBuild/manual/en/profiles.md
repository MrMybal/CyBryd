---
id: profiles
title: Libraries, profiles and limits
description: Grant scripts the API and rights they need.
section: Manual
parent: overview
order: 2
revision: 1
---

## Libraries {#libraries}

An API library has a name and a semantic version. Assign scriptable CySigyr types to a library, then declare it with `BrydHost::declareLibrary(ApiLibraryDesc)`. Profile requirements select libraries by version range, such as `^1.0`.

## Profiles {#profiles}

Call `defineProfile(ApiProfileDesc)` before loading scripts. The descriptor contains a name, `LibraryRequirement` entries, `cysigyr::ScriptLimits` and `ProfileRights`. `loadScript(profileName, request, runtimeName)` selects the context; an empty runtime name uses the file extension.

The implicit `default` profile sees all scriptable libraries, including types without a library. Named profiles see only their declared libraries. The host grants profiles; scripts and mods cannot grant themselves access.

Rights are explicit: `EditorApi` exposes editor-callable methods, `LiveEditing` permits live script and graph edits, and `Interop` permits calls to published script exports. A broad library surface does not automatically grant Interop.

## Limits and isolation {#limits}

`ScriptLimits` includes memory, execution-time, instruction and call-depth budgets, plus file, network and native-FFI permissions. Enforcement depends on the [runtime](doc:runtimes#languages). C# and Python are trusted execution environments: C# stops at its limits but reaches all of .NET, Python has no instruction or memory quotas.

`createContext(profileName)` creates an additional context with that profile's API and rights. Return it with `releaseContext(context)` when no longer needed. The mod loader uses separate contexts so mods receive their own VMs or instances.

## Calls between scripts {#interop}

Enable `CYBRYD_WITH_INTEROP` and create `interop::Interop` for the host. A caller must list `cy.interop` and hold `ProfileRights::Interop`. The host publishes a script with a name, allowed exports and allowed caller profiles.

Luau, LuaJIT and Python can obtain a callable with `Interop.find("inventory", "addItem")`; `Interop.has` checks availability. All runtimes can be targets. Only values and object handles cross, never functions. Calls are synchronous, checked each time, and bounded by `InteropOptions::maxDepth` (16 by default). Unpublishing a target invalidates previously obtained callables.
