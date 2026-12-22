// CyBryd - BrydRuntime.h
// A script runtime that uses CyBryd's services (profiles, API surfaces, object handles, compilers).
//
// IBrydRuntime is a cysigyr::IScriptRuntime: BrydHost registers it on its ScriptHost, which keeps driving
// load / tick / invokeExport / debugging exactly as for any CySigyr runtime. attach() is called once, before
// IScriptRuntime::initialize, with the host that owns the runtime; the host outlives the runtime.
//
// What CyBryd's runtimes guarantee about the life of a script, and a runtime of your own should too:
//   - a script may be unloaded or hot-reloaded by a call it is making, at any depth, with its context
//     (releaseContext) too. It is gone for the host at once, and what it gave C++ (functions, connections) with it;
//     the calls in progress go on to their end, then the rest is released. One exception: an interpreted graph
//     refuses to be reloaded while it runs (InvalidState), for its variables live on in the new version;
//   - the new version of a hot-reloaded script starts beside the old one, which goes once the new one is there: a
//     version that fails to start changes nothing.
//
// Threads: scripts may be loaded, called and unloaded from any thread, and the functions they gave C++ called from any
// thread. One script runs at a time per BrydHost, all languages together: every runtime runs its scripts under
// BrydHost::scriptMutex, taken in attach(). With a lock per runtime, two scripts that call each other from two threads
// would each hold their own and wait for the other's. A runtime of your own must do the same, and take no other lock
// of its own first; a C++ function called by a script must not wait for a thread that needs a script.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Codegen.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <mutex>

namespace cybryd {

class BrydHost;

/// The lock scripts run under: recursive, for scripts call C++ which may call scripts again. Shared, for a call that
/// waits for it may outlive the runtime, or the host.
using ScriptMutex = std::shared_ptr<std::recursive_mutex>;

class IBrydRuntime : public cysigyr::IScriptRuntime {
public:
    ~IBrydRuntime() override = default;

    /// Gives the runtime its host (profiles, surfaces, objects). Called once, before initialize().
    virtual void attach(BrydHost& host) noexcept = 0;
    /// The runtime's compiler, or nullptr when the language has none in this build.
    [[nodiscard]] virtual IScriptCompiler* compiler() noexcept { return nullptr; }
    /// The runtime's code generation target (declarations for editors), or nullptr.
    [[nodiscard]] virtual const ICodegenTarget* codegen() const noexcept { return nullptr; }
    /// The host shuts down: aborts the calls stopped at a breakpoint (DebugAdapter::close) and stops no more. Called
    /// on every runtime before the first IScriptRuntime::shutdown, without the script lock: a stopped call holds it.
    virtual void closeDebugger() noexcept {}
};

} // namespace cybryd
