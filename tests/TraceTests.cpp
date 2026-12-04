// CyBryd - tests/TraceTests.cpp
// Tracing (P7, CYBRYD_TRACE): a CyInsightLib session captures a .cytrace while Luau, AngelScript and graph scripts
// run; the file read back holds the script scopes (one site per script function, category = runtime, file = the
// script), the loads, the scopes, counters, values and logs scripts record through cy.insight, the diagnostics as
// logs and the runtimes' statistics.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/sdk/Trace.h"

#include <CyInsightLib/CyInsight.hpp>
#include <CyInsightLib/Trace.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace cybryd;

namespace {

constexpr std::string_view kProfile = "trace.full";

constexpr std::string_view kLuau = R"(function run(n)
    Insight.beginScope("work")
    local total = 0
    for i = 1, n do
        total = total + i
    end
    Insight.counter("loops", n)
    Insight.value("total", total)
    Insight.endScope()
    Insight.log("run done")
    return total
end
function leaky()
    Insight.beginScope("left open")
    return 1
end
function broken()
    error("trace me")
end
)";

constexpr std::string_view kAngelScript = R"(int twice(int x) {
    Insight::beginScope("as work");
    int r = x * 2;
    Insight::endScope();
    return r;
}
)";

struct Site {
    std::string name, file, category;
    u32 line = 0;
};

/// What the capture holds, by site.
class Collector final : public cyi::TraceVisitor {
public:
    void Site(const cyi::SiteInfo& s) override { sites[s.id] = {s.name, s.file, s.category, s.line}; }
    void Event(const cyi::TraceEvent& e) override { events.push_back(e); }

    /// Events of `kind` at the site named `name` (and of `category` when given).
    [[nodiscard]] usize count(cyi::Kind kind, std::string_view name, std::string_view category = {}) const {
        usize n = 0;
        for (const cyi::TraceEvent& e : events) {
            const auto it = sites.find(e.site);
            if (e.kind == kind && it != sites.end() && it->second.name == name &&
                (category.empty() || it->second.category == category)) {
                ++n;
            }
        }
        return n;
    }
    [[nodiscard]] const ::Site* site(std::string_view name, std::string_view category) const {
        for (const auto& [id, s] : sites) {
            if (s.name == name && s.category == category) {
                return &s;
            }
        }
        return nullptr;
    }
    [[nodiscard]] bool logged(std::string_view text) const {
        for (const cyi::TraceEvent& e : events) {
            if (e.kind == cyi::Kind::Log && e.text.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    std::map<u64, ::Site> sites;
    std::vector<cyi::TraceEvent> events;
};

Result<cysigyr::HostScriptHandle> load(BrydHost& host, std::string_view path, std::string_view source,
                                       std::string_view runtime) {
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = path;
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    return host.loadScript(kProfile, r, runtime);
}

} // namespace

CYBRYD_TEST(Trace_ScriptScopesInCapture) {
    CYBRYD_CHECK(trace::kEnabled);
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cybryd_trace_tests.cytrace";
    std::filesystem::remove(file);

    cyi::Session session;
    cyi::Config config;
    config.file = file.string();
    std::string error;
    CYBRYD_REQUIRE(session.Start(config, error));
    {
        cysigyr::TypeRegistry reg;
        BrydHost host;
        CYBRYD_REQUIRE(host.initialize(reg).ok());
        CYBRYD_REQUIRE(conformance::installFixtures(host).ok());
        CYBRYD_REQUIRE(trace::installInsightLibrary(host).ok());
        CYBRYD_REQUIRE(trace::installInsightLibrary(host).ok()); // idempotent
        ApiProfileDesc profile{};
        profile.name = std::string(kProfile);
        profile.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}, {"cy.insight", *ApiVersionRange::parse("^1.0")}};
        profile.limits = cysigyr::ScriptLimits::trustedGameplay();
        CYBRYD_REQUIRE(host.defineProfile(std::move(profile)).ok());
        CYBRYD_REQUIRE(registerEnabledRuntimes(host).ok());

        const auto lua = load(host, "trace/sample.luau", kLuau, "luau");
        CYBRYD_REQUIRE(lua.ok());
        for (i64 n = 1; n <= 3; ++n) {
            const Variant arg(n * 10);
            auto r = host.scriptHost().invokeExport(lua.value(), "run", cysokl::Span<const Variant>(&arg, 1));
            CYBRYD_REQUIRE(r.ok());
        }
        CYBRYD_CHECK(host.scriptHost().invokeExport(lua.value(), "leaky", {}).ok());
        CYBRYD_CHECK(host.scriptHost().invokeExport(lua.value(), "broken", {}).failed());

        const auto as = load(host, "trace/sample.as", kAngelScript, "angelscript");
        CYBRYD_REQUIRE(as.ok());
        const Variant x(i64{21});
        auto twice = host.scriptHost().invokeExport(as.value(), "twice", cysokl::Span<const Variant>(&x, 1));
        CYBRYD_REQUIRE(twice.ok());
        CYBRYD_CHECK(twice.value().asI64().value_or(0) == 42);

        host.scriptHost().tick(1.0f / 60.0f);
        host.shutdown();
    }
    session.Stop();

    Collector capture;
    cyi::TraceSummary summary;
    CYBRYD_REQUIRE(cyi::ReadTrace(file.string(), capture, summary, error));
    CYBRYD_CHECK(summary.complete);

    // A scope per call into a script function, its site named after it, in its runtime's category and script.
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "run", "luau") == 3);
    const Site* run = capture.site("run", "luau");
    CYBRYD_REQUIRE(run != nullptr);
    CYBRYD_CHECK(run->file == "trace/sample.luau");
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "load", "luau") == 1);
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "twice", "angelscript") == 1);
    const Site* twiceSite = capture.site("twice", "angelscript");
    CYBRYD_REQUIRE(twiceSite != nullptr);
    CYBRYD_CHECK(twiceSite->file == "trace/sample.as");
    CYBRYD_CHECK(twiceSite->line == 1);

    // What the scripts recorded themselves (cy.insight); a scope left open is closed with its call.
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "work", "script") == 3);
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "as work", "script") == 1);
    CYBRYD_CHECK(capture.count(cyi::Kind::Scope, "left open", "script") == 1);
    CYBRYD_CHECK(capture.count(cyi::Kind::CounterAdd, "loops") == 3);
    CYBRYD_CHECK(capture.count(cyi::Kind::Value, "total") == 3);
    CYBRYD_CHECK(capture.logged("run done"));

    // Diagnostics as logs, statistics as metrics.
    CYBRYD_CHECK(capture.logged("trace me"));
    CYBRYD_CHECK(capture.count(cyi::Kind::CounterSet, "luau.invocations") >= 1);
    CYBRYD_CHECK(capture.count(cyi::Kind::CounterSet, "angelscript.modules") >= 1);
    std::filesystem::remove(file);
}

int main() { return cybryd::test::runAll("cybryd_trace_tests"); }
