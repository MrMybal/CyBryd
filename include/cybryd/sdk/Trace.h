// CyBryd - sdk/Trace.h
// What CyBryd records in the application's CyInsightLib capture when built with CYBRYD_TRACE (CyBryd::SDK): a scope
// per call from C++ into a script (one site per script function, category = the runtime's name, file = the
// script's virtual path), a scope per script load or reload, the runtimes' statistics as metrics at each tick, the
// diagnostics as logs, and what scripts record themselves through the cy.insight library.
//
// Without CYBRYD_TRACE everything here compiles and does nothing (kEnabled is false, sites are null): runtimes call
// it unconditionally, and scripts that use cy.insight run unchanged in builds without tracing.
//
// The application owns the capture: it starts a cyi::Session (CyInsightLib) and stops it; CyBryd never does.
//
// Script side (library "cy.insight" 1.0, installInsightLibrary; a profile must grant it):
//     Insight.beginScope("pathfinding")   -- a scope, closed by endScope() (or when the call from C++ returns)
//     Insight.endScope()
//     Insight.counter("spawned", 1)       -- adds to a counter
//     Insight.value("enemies", n)         -- records a value
//     Insight.log("wave started")         -- an Info log
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include "cysigyr/script/ScriptRuntime.h"

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cybryd {
class BrydHost;
}

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd::trace {

#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
inline constexpr bool kEnabled = true;
#else
inline constexpr bool kEnabled = false;
#endif

/// The CyInsightLib sites of one category (a runtime): one per (file, name, line), made once and kept.
/// Thread-safe. Null sites (tracing off, or the library refused one) are accepted everywhere.
class CYBRYD_SDK_API SiteCache {
public:
    explicit SiteCache(std::string category);
    ~SiteCache();
    SiteCache(const SiteCache&) = delete;
    SiteCache& operator=(const SiteCache&) = delete;

    [[nodiscard]] const void* site(std::string_view name, std::string_view file = {}, u32 line = 0);
    /// Forgets every site and gives back the memory of the cache. CyInsightLib keeps its sites: asking again for
    /// one gives the same site back.
    void clear() noexcept;

private:
    std::string category_;
    std::mutex mutex_;
    std::unordered_map<std::string, const void*> sites_;
};

/// A call from C++ into a script, on the calling thread. Its end also closes the scopes the script opened with
/// Insight.beginScope and left open.
class CYBRYD_SDK_API CallScope {
public:
    explicit CallScope(const void* site) noexcept;
    ~CallScope();
    CallScope(const CallScope&) = delete;
    CallScope& operator=(const CallScope&) = delete;

private:
    // A build without trace uses neither field, and Clang says so (-Wunused-private-field).
    [[maybe_unused]] usize mark_ = 0;
    [[maybe_unused]] bool open_ = false;
};

/// A diagnostic as a log of the capture (level from its severity).
CYBRYD_SDK_API void logDiagnostic(const cysigyr::ScriptDiagnostic& diagnostic) noexcept;
/// A runtime's statistics as metrics ("<runtime>.modules", ".invocations", ".limitViolations", ...).
CYBRYD_SDK_API void publishStats(std::string_view runtimeName, const cysigyr::ScriptRuntimeStats& stats) noexcept;

/// Registers the Insight namespace (type "cybryd.trace.Insight") and declares the library "cy.insight" 1.0 in
/// `host`. Idempotent. A profile lists "cy.insight" to give it to its scripts.
[[nodiscard]] CYBRYD_SDK_API Status installInsightLibrary(BrydHost& host);

/// Gives back what the trace keeps between calls: the sites of the scripts' own scopes, of the diagnostics and of
/// the statistics, and the calling thread's stack of open scopes. Without it they live as long as the process. For
/// an application that counts what is left allocated when it stops: call it when scripting shuts down, on the
/// thread the scripts ran on, never while a script runs. Using the trace again afterwards makes them again.
/// Does nothing without CYBRYD_TRACE.
CYBRYD_SDK_API void releaseCaches() noexcept;

} // namespace cybryd::trace
CYBRYD_DLL_CLASSES_END
