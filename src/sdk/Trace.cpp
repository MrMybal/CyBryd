// CyBryd - sdk/Trace.cpp
// CyInsightLib sites, call scopes, statistics and logs, and the cy.insight library (no-ops without CYBRYD_TRACE).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/Trace.h"

#include "cybryd/core/BrydHost.h"

#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
#include <CyInsightLib/Macros.hpp>
#endif

#include <memory>
#include <vector>

namespace cybryd::trace {
namespace {

/// What scripts call through cy.insight.
struct InsightFns {
    static void beginScope(std::string name);
    static void endScope();
    static void counter(std::string name, f64 delta);
    static void value(std::string name, f64 value);
    static void log(std::string message);
};

} // namespace
} // namespace cybryd::trace

CYSIGYR_DECLARE_TYPE_NAME(cybryd::trace::InsightFns, "cybryd.trace.Insight");

namespace cybryd::trace {
namespace {

#if defined(CYBRYD_TRACE) && CYBRYD_TRACE

/// The scopes open on this thread: calls into scripts (CallScope) and those scripts opened themselves.
thread_local std::vector<cyi::ScopeToken> tScopes;

/// The three caches of this file, made at their first use and given back by releaseCaches(): an application that
/// counts what is left allocated when it stops finds nothing of the trace there.
struct Caches {
    std::mutex mutex; ///< Guards the making and the release of the three below, and the use of `metrics`.
    std::unique_ptr<SiteCache> script;
    std::unique_ptr<SiteCache> diagnostic;
    // Behind a pointer: an empty map already holds memory with some standard libraries.
    std::unique_ptr<std::unordered_map<std::string, const cyi::Site*>> metrics;
};

Caches& caches() {
    static Caches all; // holds no memory of its own until a cache is made
    return all;
}

SiteCache& scriptSites() {
    Caches& all = caches();
    std::scoped_lock lock(all.mutex);
    if (all.script == nullptr) {
        all.script = std::make_unique<SiteCache>("script");
    }
    return *all.script;
}

SiteCache& diagnosticSites() {
    Caches& all = caches();
    std::scoped_lock lock(all.mutex);
    if (all.diagnostic == nullptr) {
        all.diagnostic = std::make_unique<SiteCache>("cybryd.diagnostic");
    }
    return *all.diagnostic;
}

const cyi::Site* metricSite(std::string_view category, std::string_view name) {
    // Metric sites carry their numeric type: made directly (MakeSite deduplicates, the cache spares its lock).
    Caches& all = caches();
    std::string key = std::string(category) + '\n' + std::string(name);
    std::scoped_lock lock(all.mutex);
    if (all.metrics == nullptr) {
        all.metrics = std::make_unique<std::unordered_map<std::string, const cyi::Site*>>();
    }
    if (const auto it = all.metrics->find(key); it != all.metrics->end()) {
        return it->second;
    }
    cyi::SiteDesc desc;
    desc.name = name;
    desc.category = category;
    desc.numeric = cyi::NumericType::Double;
    const cyi::Site* site = cyi::MakeSite(desc);
    all.metrics->emplace(std::move(key), site);
    return site;
}

void closeTo(usize mark) noexcept {
    while (tScopes.size() > mark) {
        cyi::ScopeEnd(tScopes.back());
        tScopes.pop_back();
    }
}

#endif

void InsightFns::beginScope(std::string name) {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (const auto* site = static_cast<const cyi::Site*>(scriptSites().site(name))) {
        tScopes.push_back(cyi::ScopeBegin(site));
    }
#else
    (void)name;
#endif
}

void InsightFns::endScope() {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (!tScopes.empty()) {
        cyi::ScopeEnd(tScopes.back());
        tScopes.pop_back();
    }
#endif
}

void InsightFns::counter(std::string name, f64 delta) {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (const cyi::Site* site = metricSite("script.counter", name)) {
        cyi::MetricValue(site, cyi::Kind::CounterAdd, cyi::Number::Real(delta));
    }
#else
    (void)name;
    (void)delta;
#endif
}

void InsightFns::value(std::string name, f64 v) {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (const cyi::Site* site = metricSite("script.value", name)) {
        cyi::MetricValue(site, cyi::Kind::Value, cyi::Number::Real(v));
    }
#else
    (void)name;
    (void)v;
#endif
}

void InsightFns::log(std::string message) {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (const auto* site = static_cast<const cyi::Site*>(scriptSites().site("log"))) {
        cyi::Log(site, cyi::Level::Info, message.c_str());
    }
#else
    (void)message;
#endif
}

} // namespace

// --- SiteCache ----------------------------------------------------------------------------------------------------

SiteCache::SiteCache(std::string category) : category_(std::move(category)) {}

SiteCache::~SiteCache() = default;

void SiteCache::clear() noexcept {
    std::scoped_lock lock(mutex_);
    std::unordered_map<std::string, const void*>().swap(sites_);
}

const void* SiteCache::site(std::string_view name, std::string_view file, u32 line) {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    std::string key;
    key.reserve(name.size() + file.size() + 12);
    key.append(file).push_back('\n');
    key.append(name).push_back('\n');
    key.append(std::to_string(line));
    std::scoped_lock lock(mutex_);
    if (const auto it = sites_.find(key); it != sites_.end()) {
        return it->second;
    }
    const cyi::Site* site = cyi::MakeSite(name, file, line, category_);
    sites_.emplace(std::move(key), site);
    return site;
#else
    (void)name;
    (void)file;
    (void)line;
    return nullptr;
#endif
}

// --- CallScope ----------------------------------------------------------------------------------------------------

CallScope::CallScope(const void* site) noexcept {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    mark_ = tScopes.size();
    if (site != nullptr) {
        try {
            tScopes.push_back(cyi::ScopeBegin(static_cast<const cyi::Site*>(site)));
            open_ = true;
        } catch (...) {
            // Out of memory: the call is not traced.
        }
    }
#else
    (void)site;
#endif
}

CallScope::~CallScope() {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    if (open_ || tScopes.size() > mark_) {
        closeTo(mark_);
    }
#endif
}

// --- Statistics and logs ------------------------------------------------------------------------------------------

void logDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    try {
        const auto* site =
            static_cast<const cyi::Site*>(diagnosticSites().site(d.runtimeName.empty() ? "script" : d.runtimeName));
        if (site == nullptr) {
            return;
        }
        std::string text;
        if (!d.virtualPath.empty()) {
            text = d.virtualPath;
            if (d.line != 0) {
                text += ":" + std::to_string(d.line);
            }
            if (!d.nodeId.empty()) {
                text += " (node " + d.nodeId + ")";
            }
            text += ": ";
        }
        text += d.message;
        const cyi::Level level = d.severity == cysigyr::ScriptDiagnosticSeverity::Error     ? cyi::Level::Error
                                 : d.severity == cysigyr::ScriptDiagnosticSeverity::Warning ? cyi::Level::Warning
                                                                                            : cyi::Level::Info;
        cyi::Log(site, level, text.c_str());
    } catch (...) {
    }
#else
    (void)d;
#endif
}

void publishStats(std::string_view runtimeName, const cysigyr::ScriptRuntimeStats& s) noexcept {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    try {
        const std::string prefix(runtimeName);
        const auto set = [&](std::string_view name, f64 v) {
            if (const cyi::Site* site = metricSite("cybryd.stats", prefix + "." + std::string(name))) {
                cyi::MetricValue(site, cyi::Kind::CounterSet, cyi::Number::Real(v));
            }
        };
        set("modules", static_cast<f64>(s.loadedModules));
        set("memoryBytes", static_cast<f64>(s.allocatedMemoryBytes));
        set("invocations", static_cast<f64>(s.totalInvocations));
        set("instructions", static_cast<f64>(s.totalInstructionsExecuted));
        set("limitViolations", static_cast<f64>(s.limitViolations));
    } catch (...) {
    }
#else
    (void)runtimeName;
    (void)s;
#endif
}

void releaseCaches() noexcept {
#if defined(CYBRYD_TRACE) && CYBRYD_TRACE
    Caches& all = caches();
    {
        std::scoped_lock lock(all.mutex);
        all.script.reset();
        all.diagnostic.reset();
        all.metrics.reset();
    }
    std::vector<cyi::ScopeToken>().swap(tScopes);
#endif
}

// --- cy.insight ---------------------------------------------------------------------------------------------------

Status installInsightLibrary(BrydHost& host) {
    using cysigyr::MethodFlags;
    namespace attr = cysigyr::script_attr;
    cysigyr::TypeRegistry& registry = host.registry();
    if (registry.findType(cysigyr::TypeId::of<InsightFns>()) == nullptr) {
        cysigyr::ModuleRegistrationScope scope(registry, ModuleId::fromName("cybryd.trace"),
                                               /*autoUnregisterOnDestroy=*/false);
        CY_TRY(scope.reflect<InsightFns>("cybryd.trace.Insight", [](auto& type) {
            type.flags(cysigyr::TypeFlags::Namespace)
                .scriptAttribute(attr::kName, "Insight")
                .scriptAttribute(attr::kLibrary, "cy.insight");
            type.template method<&InsightFns::beginScope>("beginScope", {"name"}).flags(MethodFlags::ScriptCallable);
            type.template method<&InsightFns::endScope>("endScope").flags(MethodFlags::ScriptCallable);
            type.template method<&InsightFns::counter>("counter", {"name", "delta"}).flags(MethodFlags::ScriptCallable);
            type.template method<&InsightFns::value>("value", {"name", "value"}).flags(MethodFlags::ScriptCallable);
            type.template method<&InsightFns::log>("log", {"message"}).flags(MethodFlags::ScriptCallable);
        }));
    }
    if (!host.libraries().contains("cy.insight")) {
        CY_TRY(host.declareLibrary({"cy.insight", {1, 0, 0}, "Profiling scopes, counters, values and logs (CyInsightLib)"}));
    }
    return Status::success();
}

} // namespace cybryd::trace
