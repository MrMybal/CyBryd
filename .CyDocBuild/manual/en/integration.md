---
id: integration
title: Object lifetime and runtime SDK
description: Integrate handles, shutdown and an additional language.
section: Manual
parent: getting-started
order: 2
revision: 2
---

## Object lifetime {#objects}

Scripts hold `ObjectHandle` values containing a slot and generation, rather than raw pointers. `BrydHost::objects()` provides the `ObjectTable`.

For an `Ownership::Engine` object, scripts have weak references. Its owner **must call `onObjectDestroying(object)` before freeing the object**. Generational handles cannot detect a deletion the host never reports. `resolve(handle)` returns a failure for invalidated handles.

An `Ownership::Script` object is destroyed through its type factory after its last script reference is released. Finalizers may release from other threads; collection runs on the owner thread. `BrydHost::tick(dt)` ticks runtimes and performs deferred object destruction. Module unregistration invalidates the module's objects while its metadata and code are still available.

## Host lifecycle {#lifecycle}

Keep the `TypeRegistry` alive longer than the host. Destroy or unload mods before host shutdown. Stop runtime use, release Interop and application bridges, then shut down the host; runtimes release their handles before the object table is cleared. Drive `tick` on the owner thread.

Scripts may be loaded, called and unloaded from any thread. All the languages of a host share one lock, `BrydHost::scriptMutex()`: one script runs at a time, and a call from another thread waits for its turn. A C++ function called by a script must therefore not wait for a thread that needs a script. A script stopped at a breakpoint holds the lock until it resumes.

## Add a runtime {#sdk}

Implement `IBrydRuntime` using the interfaces in `cybryd/core/BrydRuntime.h` and the helpers under `cybryd/sdk/`. Register it with `BrydHost::registerRuntime`, and run its scripts under `BrydHost::scriptMutex()`. Provide `IScriptCompiler` and `ICodegenTarget` implementations when supported.

Use `CyBryd::Conformance` to exercise API access, values, objects, identity, lifetime, signals and context limits. Report unsupported capabilities honestly. Debugging adapters and plugin descriptors are optional integrations, not automatic features of a new runtime.
