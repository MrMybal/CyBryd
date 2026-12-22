// CyBryd - tests/GraphTests.cpp
// Nodal graphs (P6): the conformance suite run interpreted and transpiled (graphs in tests/conformance/nodal), the
// model and its checks, the palette, the Luau transpiler and its source map, the same results in both modes,
// errors pointing at the node at fault, live editing (variables kept, mode switches, the ProfileRight policy),
// limits, breakpoints and the compiler.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/cybrydc/Cybrydc.h"
#include "cybryd/graph/Graph.h"
#include "cybryd/graph/NodalRuntime.h"
#include "cybryd/graph/Palette.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef CYBRYD_NODAL_CONFORMANCE_DIR
#error "CYBRYD_NODAL_CONFORMANCE_DIR must name tests/conformance/nodal"
#endif

using namespace cybryd;
using conformance::Counter;
using graph::Execution;

namespace {

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
constexpr bool kHaveTranspiledMode = true;
#else
constexpr bool kHaveTranspiledMode = false;
#endif

std::optional<std::string> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

class NodalLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return graph::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return graph::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        return readFile(std::string(CYBRYD_NODAL_CONFORMANCE_DIR) + "/" + std::string(caseId) + ".cygraph");
    }
};

/// Records what the runtime reports.
class RecordingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame& frame,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        hits.push_back(frame.nodeId);
        if (!actions.empty()) {
            const cysigyr::ScriptDebugAction a = actions.front();
            actions.erase(actions.begin());
            return a;
        }
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        diagnostics.push_back(d);
        if (verbose) {
            std::printf("  [diag] %s node '%s' line %u: %s (%s, %s)\n", d.virtualPath.c_str(), d.nodeId.c_str(), d.line,
                        d.message.c_str(), d.code.c_str(), d.runtimeName.c_str());
        }
    }
    void onLimitExceeded(std::string_view, std::string_view reason) noexcept override {
        ++limits;
        if (verbose) {
            std::printf("  [limit] %.*s\n", static_cast<int>(reason.size()), reason.data());
        }
    }

    bool verbose = true;
    std::vector<cysigyr::ScriptDiagnostic> diagnostics;
    std::vector<std::string> hits;
    std::vector<cysigyr::ScriptDebugAction> actions;
    int limits = 0;
};

struct GraphHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    RecordingHook hook;
    graph::INodalRuntime* nodal = nullptr;
    bool ok = false;

    explicit GraphHost(const graph::NodalRuntimeOptions& options = {}) {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok();
        if (ok) {
            auto runtime = graph::createNodalRuntime(options);
            nodal = runtime.get();
            ok = host.registerRuntime(std::move(runtime)).ok();
        }
        host.scriptHost().setDebugHook(&hook);
    }
    ~GraphHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view path, const std::string& source) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = cysigyr::ScriptSourceKind::TextSource;
        return host.loadScript(profile, r, graph::kRuntimeName);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }
};

graph::NodalRuntimeOptions mode(Execution execution) {
    graph::NodalRuntimeOptions o{};
    o.execution = execution;
    return o;
}

void runConformance(Execution execution) {
    GraphHost f(mode(execution));
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const NodalLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("[%s]\n%s", std::string(graph::toString(execution)).c_str(), report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

std::shared_ptr<const ApiSurface> surfaceOf(BrydHost& host, std::string_view profile) {
    const auto context = host.contextOf(profile);
    if (context.failed()) {
        return nullptr;
    }
    auto surface = host.surface(context.value());
    return surface.ok() ? surface.value() : nullptr;
}

std::string describe(const std::vector<graph::GraphIssue>& issues) {
    std::string text;
    for (const graph::GraphIssue& i : issues) {
        text += "    " + i.function + "/" + i.nodeId + " " + i.code + ": " + i.message + "\n";
    }
    return text;
}

std::string testGraph(std::string_view name) {
    return readFile(std::string(CYBRYD_TEST_GRAPHS_DIR) + "/" + std::string(name) + ".cygraph").value_or(std::string{});
}

/// A result as text, to compare the two modes: "nil", "true", "3", "1.5", "'text'", "error:<code>".
std::string show(const Result<Variant>& r) {
    if (r.failed()) {
        return "error:" + std::to_string(static_cast<int>(r.status().code()));
    }
    const Variant& v = r.value();
    if (v.isVoid()) {
        return "nil";
    }
    if (v.kind() == cysigyr::VariantKind::Bool) {
        return *v.asBool() ? "true" : "false";
    }
    if (const auto s = v.asStringView()) {
        return "'" + std::string(*s) + "'";
    }
    if (const auto i = v.asI64(); i && (v.kind() == cysigyr::VariantKind::I64 || v.kind() == cysigyr::VariantKind::I32)) {
        return std::to_string(*i);
    }
    if (const auto d = v.asF64()) {
        char text[64];
        std::snprintf(text, sizeof text, "%.17g", *d);
        return text;
    }
    return "kind" + std::to_string(static_cast<int>(v.kind()));
}

const graph::PaletteNode* findNode(const graph::Palette& p, std::string_view kind, std::string_view type,
                                   std::string_view member) {
    for (const graph::PaletteNode& n : p.nodes) {
        if (n.kind == kind && n.type == type && n.member == member) {
            return &n;
        }
    }
    return nullptr;
}

bool hasPin(const std::vector<graph::PalettePin>& pins, std::string_view name, std::string_view type) {
    for (const graph::PalettePin& p : pins) {
        if (p.name == name && p.type == type) {
            return true;
        }
    }
    return false;
}

Result<cysigyr::HostScriptHandle> loadFrom(GraphHost& f, std::string_view profile, std::string_view graphName) {
    return f.load(profile, "graphs/" + std::string(graphName) + ".cygraph", testGraph(graphName));
}

Status reload(GraphHost& f, cysigyr::HostScriptHandle h, std::string_view graphName) {
    const std::string source = testGraph(graphName);
    cysigyr::ScriptLoadRequest r{};
    const std::string path = "graphs/" + std::string(graphName) + ".cygraph";
    r.virtualPath = path;
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    return f.host.scriptHost().hotReloadScript(h, r);
}

std::vector<Execution> modes() {
    if (kHaveTranspiledMode) {
        return {Execution::Interpreted, Execution::Transpiled};
    }
    return {Execution::Interpreted};
}

} // namespace

// Every conformance graph that must load passes check() under conf.full; load_error is refused at its node.
CYBRYD_TEST(Graph_ConformanceGraphsCheck) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto surface = surfaceOf(f.host, conformance::kFullProfile);
    CYBRYD_REQUIRE(surface != nullptr);
    const NodalLanguage language;
    for (const std::string_view id : conformance::caseIds()) {
        const auto source = language.source(id);
        if (!source) {
            continue;
        }
        std::vector<graph::GraphIssue> parseIssues;
        const auto parsed = graph::Graph::parse(*source, &parseIssues);
        if (parsed.failed()) {
            std::printf("  %.*s does not parse:\n%s", static_cast<int>(id.size()), id.data(), describe(parseIssues).c_str());
            CYBRYD_CHECK(parsed.ok());
            continue;
        }
        const auto issues = graph::check(parsed.value(), *surface);
        if (id == "load_error") {
            CYBRYD_REQUIRE(issues.size() == 1);
            CYBRYD_CHECK(issues[0].nodeId == "boom");
            CYBRYD_CHECK(issues[0].code == "nodal:api");
            continue;
        }
        if (!issues.empty()) {
            std::printf("  %.*s:\n%s", static_cast<int>(id.size()), id.data(), describe(issues).c_str());
        }
        CYBRYD_CHECK(issues.empty());
    }
}

CYBRYD_TEST(Graph_ConformanceInterpreted) { runConformance(Execution::Interpreted); }

CYBRYD_TEST(Graph_ConformanceTranspiled) {
    if (!kHaveTranspiledMode) {
        return;
    }
    runConformance(Execution::Transpiled);
}

// --- Model ----------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_ParseErrors) {
    std::vector<graph::GraphIssue> issues;
    CYBRYD_CHECK(graph::Graph::parse("{ not json", &issues).status().code() == ErrorCode::InvalidData);
    CYBRYD_REQUIRE(!issues.empty());
    CYBRYD_CHECK(issues[0].code == "nodal:json");

    issues.clear();
    CYBRYD_CHECK(graph::Graph::parse(R"({"format":"other","version":1,"functions":[]})", &issues).failed());
    CYBRYD_REQUIRE(!issues.empty());
    CYBRYD_CHECK(issues[0].code == "nodal:format");

    issues.clear();
    CYBRYD_CHECK(graph::Graph::parse(R"({"format":"cybryd.graph","version":2,"functions":[]})", &issues).status().code() ==
                 ErrorCode::VersionMismatch);
    CYBRYD_REQUIRE(!issues.empty());
    CYBRYD_CHECK(issues[0].code == "nodal:version");

    issues.clear();
    CYBRYD_CHECK(graph::Graph::parse(R"({"format":"cybryd.graph","version":1,"functions":[],"extra":1})", &issues).failed());
    CYBRYD_CHECK(!issues.empty() && issues[0].code == "nodal:json");

    issues.clear();
    CYBRYD_CHECK(graph::Graph::parse(R"({"format":"cybryd.graph","version":1,"functions":[{"name":"f","nodes":[
        {"id":"bad id!","kind":"entry"}],"links":[]}]})",
                                     &issues)
                     .failed());
    CYBRYD_CHECK(!issues.empty() && issues[0].code == "nodal:json");

    issues.clear();
    CYBRYD_CHECK(graph::Graph::parse(R"({"format":"cybryd.graph","version":1,"functions":[{"name":"f","nodes":[
        {"id":"a","kind":"teleport"}],"links":[]}]})",
                                     &issues)
                     .failed());
    CYBRYD_CHECK(!issues.empty() && issues[0].code == "nodal:kind" && issues[0].nodeId == "a");

    // "ui" is allowed everywhere, for the editor.
    const auto ok = graph::Graph::parse(R"({"format":"cybryd.graph","version":1,"ui":{"zoom":2},"functions":[
        {"name":"f","ui":[1],"nodes":[{"id":"s","kind":"entry","ui":{"x":10,"y":20}},{"id":"r","kind":"return"}],
         "links":[{"from":"s.then","to":"r.exec","ui":"red"}]}]})");
    CYBRYD_REQUIRE(ok.ok());
    CYBRYD_CHECK(ok.value().functions.size() == 1);
    CYBRYD_CHECK(ok.value().functions[0].nodes.size() == 2);
}

CYBRYD_TEST(Graph_CheckIssues) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto full = surfaceOf(f.host, conformance::kFullProfile);
    const auto sandbox = surfaceOf(f.host, conformance::kSandboxProfile);
    CYBRYD_REQUIRE(full != nullptr && sandbox != nullptr);
    const auto issuesOf = [](const ApiSurface& surface, std::string_view nodes, std::string_view links,
                             std::string_view params = "[]") {
        const std::string json = std::string(R"({"format":"cybryd.graph","version":1,"functions":[{"name":"f","params":)") +
                                 std::string(params) + R"(,"nodes":[{"id":"s","kind":"entry"},)" + std::string(nodes) +
                                 R"(],"links":[)" + std::string(links) + "]}]}";
        const auto g = graph::Graph::parse(json);
        return g.ok() ? graph::check(g.value(), surface)
                      : std::vector<graph::GraphIssue>{graph::GraphIssue{{}, {}, "parse", "does not parse"}};
    };
    const auto has = [](const std::vector<graph::GraphIssue>& issues, std::string_view node, std::string_view code) {
        for (const graph::GraphIssue& i : issues) {
            if (i.nodeId == node && i.code == code) {
                return true;
            }
        }
        std::printf("%s", describe(issues).c_str());
        return false;
    };
    // An unknown variable; an exec cycle (loops are while / for nodes).
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"a","kind":"var.set","variable":"x"},{"id":"b","kind":"fail"})",
                              R"({"from":"s.then","to":"a.exec"})"),
                     "a", "nodal:name"));
    CYBRYD_CHECK(has(issuesOf(*full,
                              R"({"id":"a","kind":"branch","inputs":{"cond":true}},
                                 {"id":"b","kind":"branch","inputs":{"cond":true}},{"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"a.exec"},{"from":"a.true","to":"b.exec"},{"from":"b.true","to":"a.exec"},
                                 {"from":"a.false","to":"r.exec"},{"from":"b.false","to":"r.exec"})"),
                     "a", "nodal:cycle"));
    // Data cycle between pure nodes.
    CYBRYD_CHECK(has(issuesOf(*full,
                              R"({"id":"x","kind":"op","op":"add"},{"id":"y","kind":"op","op":"add","inputs":{"b":1}},
                                 {"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"r.exec"},{"from":"x.value","to":"y.a"},{"from":"y.value","to":"x.a"},
                                 {"from":"y.value","to":"x.b"},{"from":"x.value","to":"r.value"})"),
                     "x", "nodal:cycle"));
    // A required input left unlinked; a literal of the wrong type; a link of the wrong type.
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"m","kind":"op","op":"mul","inputs":{"a":2}},{"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"r.exec"},{"from":"m.value","to":"r.value"})"),
                     "m", "nodal:link"));
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"m","kind":"op","op":"mul","inputs":{"a":2,"b":"two"}},{"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"r.exec"},{"from":"m.value","to":"r.value"})"),
                     "m", "nodal:type"));
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"t","kind":"set","type":"Body","field":"tag"},{"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"t.exec"},{"from":"t.then","to":"r.exec"},{"from":"s.c","to":"t.self"},
                                 {"from":"s.c","to":"t.value"})",
                              R"([{"name":"c","type":"Counter"}])"),
                     "t", "nodal:type"));
    // The profile: a read-only field, a member the sandbox does not see, an unknown enum value.
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"w","kind":"set","type":"Counter","field":"id","inputs":{"value":1}})",
                              R"({"from":"s.then","to":"w.exec"},{"from":"s.c","to":"w.self"})", R"([{"name":"c","type":"Counter"}])"),
                     "w", "nodal:api"));
    CYBRYD_CHECK(has(issuesOf(*sandbox, R"({"id":"p","kind":"call","type":"Extra","method":"ping"})",
                              R"({"from":"s.then","to":"p.exec"})"),
                     "p", "nodal:api"));
    CYBRYD_CHECK(issuesOf(*full, R"({"id":"p","kind":"call","type":"Extra","method":"ping"})", R"({"from":"s.then","to":"p.exec"})")
                     .empty());
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"e","kind":"enum","type":"Mode","value":"Fly"},{"id":"r","kind":"return"})",
                              R"({"from":"s.then","to":"r.exec"},{"from":"e.value","to":"r.value"})"),
                     "e", "nodal:api"));
    // An exec output leads to one node.
    CYBRYD_CHECK(has(issuesOf(*full, R"({"id":"r","kind":"return"},{"id":"r2","kind":"return"})",
                              R"({"from":"s.then","to":"r.exec"},{"from":"s.then","to":"r2.exec"})"),
                     "s", "nodal:link"));
    // A graph that fails check() does not load, and the diagnostic names the node.
    const std::string broken = R"({"format":"cybryd.graph","version":1,"functions":[{"name":"f","nodes":[
        {"id":"s","kind":"entry"},{"id":"bad","kind":"op","op":"mul","inputs":{"a":2}},{"id":"r","kind":"return"}],
        "links":[{"from":"s.then","to":"r.exec"},{"from":"bad.value","to":"r.value"}]}]})";
    f.hook.verbose = false;
    f.hook.diagnostics.clear();
    CYBRYD_CHECK(f.load(conformance::kFullProfile, "graphs/broken.cygraph", broken).status().code() == ErrorCode::InvalidData);
    CYBRYD_REQUIRE(!f.hook.diagnostics.empty());
    CYBRYD_CHECK(f.hook.diagnostics.back().nodeId == "bad");
    CYBRYD_CHECK(f.hook.diagnostics.back().runtimeName == "nodal");
    CYBRYD_CHECK(f.hook.diagnostics.back().virtualPath == "graphs/broken.cygraph");
}

// --- Palette --------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_Palette) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto full = surfaceOf(f.host, conformance::kFullProfile);
    const auto sandbox = surfaceOf(f.host, conformance::kSandboxProfile);
    CYBRYD_REQUIRE(full != nullptr && sandbox != nullptr);
    const graph::Palette p = graph::buildPalette(*full);
    CYBRYD_CHECK(p.profile == conformance::kFullProfile);
    // Built-in nodes.
    CYBRYD_CHECK(findNode(p, "branch", "", "") != nullptr);
    CYBRYD_CHECK(findNode(p, "for", "", "") != nullptr);
    const graph::PaletteNode* add = findNode(p, "op", "", "add");
    CYBRYD_REQUIRE(add != nullptr);
    CYBRYD_CHECK(add->pure);
    CYBRYD_CHECK(hasPin(add->inputs, "a", "number") && hasPin(add->outputs, "value", "number"));
    CYBRYD_CHECK(findNode(p, "make", "Vec3", "") != nullptr);
    // Nodes of the profile's API.
    const graph::PaletteNode* counterAdd = findNode(p, "call", "Counter", "add");
    CYBRYD_REQUIRE(counterAdd != nullptr);
    CYBRYD_CHECK(!counterAdd->pure);
    CYBRYD_CHECK(hasPin(counterAdd->inputs, "exec", "exec"));
    CYBRYD_CHECK(hasPin(counterAdd->inputs, "self", "Counter"));
    CYBRYD_CHECK(hasPin(counterAdd->inputs, "amount", "number"));
    bool timesOptional = false;
    for (const graph::PalettePin& pin : counterAdd->inputs) {
        timesOptional = timesOptional || (pin.name == "times" && pin.optional);
    }
    CYBRYD_CHECK(timesOptional);
    CYBRYD_CHECK(hasPin(counterAdd->outputs, "result", "number"));
    CYBRYD_CHECK(hasPin(counterAdd->outputs, "then", "exec"));
    CYBRYD_CHECK(findNode(p, "get", "Counter", "value") != nullptr);
    CYBRYD_CHECK(findNode(p, "set", "Counter", "value") != nullptr);
    CYBRYD_CHECK(findNode(p, "get", "Counter", "id") != nullptr);
    CYBRYD_CHECK(findNode(p, "set", "Counter", "id") == nullptr); // read-only
    CYBRYD_CHECK(findNode(p, "connect", "Counter", "changed") != nullptr);
    CYBRYD_CHECK(findNode(p, "new", "Counter", "") != nullptr);
    CYBRYD_CHECK(findNode(p, "enum", "Mode", "Run") != nullptr);
    CYBRYD_CHECK(findNode(p, "call", "Counter", "adminReset") != nullptr); // conf.full has EditorApi
    CYBRYD_CHECK(findNode(p, "call", "Counter", "hiddenMethod") == nullptr);
    CYBRYD_CHECK(findNode(p, "call", "Math", "add") != nullptr);
    // The sandbox sees less.
    const graph::Palette s = graph::buildPalette(*sandbox);
    CYBRYD_CHECK(findNode(s, "call", "Counter", "adminReset") == nullptr);
    CYBRYD_CHECK(findNode(s, "call", "Extra", "ping") == nullptr);
    CYBRYD_CHECK(findNode(s, "call", "Counter", "add") != nullptr);
    CYBRYD_CHECK(s.nodes.size() < p.nodes.size());
    // JSON, and the codegen target the runtime offers (cybrydc codegen graph.palette).
    const std::string json = graph::toJson(p);
    CYBRYD_CHECK(json.find("\"Counter\"") != std::string::npos);
    const auto generated = f.host.generate(graph::paletteTarget().name(), conformance::kFullProfile, CodegenOptions{});
    CYBRYD_REQUIRE(generated.ok());
    CYBRYD_REQUIRE(generated.value().files.size() == 1);
    CYBRYD_CHECK(generated.value().files[0].content == json);
}

// --- Transpiler and source map --------------------------------------------------------------------------------------

// The transpiler needs no Luau runtime (only transpiled execution does).
CYBRYD_TEST(Graph_TranspileSourceMap) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto full = surfaceOf(f.host, conformance::kFullProfile);
    CYBRYD_REQUIRE(full != nullptr);
    const NodalLanguage language;
    const auto g = graph::Graph::parse(*language.source("engine_object"));
    CYBRYD_REQUIRE(g.ok());
    graph::TranspileOptions options{};
    options.sourcePath = "graphs/engine_object.cygraph";
    const auto t = graph::transpileToLuau(g.value(), *full, options);
    CYBRYD_REQUIRE(t.ok());
    const graph::TranspiledGraph& code = t.value();
    CYBRYD_CHECK(code.luau.find("__cybryd_get") != std::string::npos);
    bool store = false;
    bool add10 = false;
    bool ret = false;
    for (const SourceMapEntry& e : code.sourceMap) {
        CYBRYD_CHECK(e.sourcePath == "graphs/engine_object.cygraph");
        CYBRYD_CHECK(code.nodeAt(e.generatedLine) == e.nodeId);
        store = store || e.nodeId == "store";
        add10 = add10 || e.nodeId == "add10";
        ret = ret || e.nodeId == "ret";
    }
    CYBRYD_CHECK(store && add10 && ret);
    CYBRYD_CHECK(code.nodeAt(0).empty());

    options.variableAccess = false;
    const auto bare = graph::transpileToLuau(g.value(), *full, options);
    CYBRYD_REQUIRE(bare.ok());
    CYBRYD_CHECK(bare.value().luau.find("__cybryd_get") == std::string::npos);

    // A graph that does not check does not transpile.
    std::vector<graph::GraphIssue> issues;
    const auto broken = graph::Graph::parse(*language.source("load_error"));
    CYBRYD_REQUIRE(broken.ok());
    CYBRYD_CHECK(graph::transpileToLuau(broken.value(), *full, {}, &issues).status().code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(!issues.empty() && issues[0].nodeId == "boom");
}

// --- Both modes agree -----------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_SameResultsBothModes) {
    struct Call {
        std::string_view fn;
        std::vector<Variant> args;
        std::string_view expected;
    };
    const std::vector<Call> calls = {
        {"sumOdd", {Variant(f64{10})}, "25"},
        {"sumOdd", {Variant(f64{0})}, "0"},
        {"classify", {Variant(f64{-4})}, "'negative!'"},
        {"classify", {Variant(f64{0})}, "'zero!'"},
        {"classify", {Variant(f64{7.5})}, "'positive!'"},
        {"choose", {Variant(true), Variant(f64{5})}, "5"},
        {"choose", {Variant(false), Variant(f64{5})}, "'none'"},
        {"choose", {Variant{}, Variant(f64{5})}, "'none'"},
        {"choose", {Variant(f64{1}), Variant(false)}, "'none'"},
        {"safe", {Variant(f64{3})}, "3"},
        {"safe", {Variant(false)}, ""}, // fails: -nil
        {"collatz", {Variant(f64{27})}, "111"},
        {"collatz", {Variant(f64{1})}, "0"},
        {"mathy", {Variant(f64{3})}, "14"},
        {"mathy", {Variant(f64{0.5})}, "2.75"},
        {"modulo", {Variant(f64{-3}), Variant(f64{2})}, "1"},
        {"modulo", {Variant(f64{5.5}), Variant(f64{-2})}, "-0.5"},
        {"divide", {Variant(f64{1}), Variant(f64{4})}, "0.25"},
        {"divide", {Variant(f64{1}), Variant(f64{0})}, "inf"},
        {"less", {Variant(f64{1}), Variant(f64{2})}, "true"},
        {"less", {Variant("abc"), Variant("abd")}, "true"},
        {"less", {Variant(f64{1}), Variant("x")}, ""}, // fails: number < string
        {"same", {Variant(f64{1}), Variant("1")}, "false"},
        {"same", {Variant("a"), Variant("a")}, "true"},
        {"same", {Variant{}, Variant(false)}, "false"},
        {"negate", {Variant(f64{0})}, "false"},
        {"negate", {Variant{}}, "true"},
        {"greet", {Variant("you")}, "'hi you'"},
        {"greet", {Variant(f64{2})}, ""}, // fails: concat takes strings
        {"grid", {Variant(f64{3})}, "36"},
        {"grid", {Variant(f64{-1})}, "0"},
    };
    std::vector<std::vector<std::string>> results;
    for (const Execution m : modes()) {
        GraphHost f(mode(m));
        CYBRYD_REQUIRE(f.ok);
        f.hook.verbose = false;
        const auto h = loadFrom(f, conformance::kFullProfile, "programs");
        CYBRYD_REQUIRE(h.ok());
        CYBRYD_CHECK(f.nodal->execution(h.value().moduleHandle).value() == m);
        std::vector<std::string> out;
        for (usize i = 0; i < calls.size(); ++i) {
            const Call& c = calls[i];
            const auto r = f.host.scriptHost().invokeExport(h.value(), c.fn,
                                                            cysokl::Span<const Variant>(c.args.data(), c.args.size()));
            const std::string text = show(r);
            out.push_back(text);
            const bool expected = c.expected.empty() ? r.failed() : text == c.expected;
            if (!expected) {
                std::printf("  [%s] %.*s #%zu: %s\n", std::string(graph::toString(m)).c_str(), static_cast<int>(c.fn.size()),
                            c.fn.data(), static_cast<size_t>(i), text.c_str());
            }
            CYBRYD_CHECK(expected);
        }
        results.push_back(std::move(out));
    }
    if (results.size() == 2) {
        CYBRYD_CHECK(results[0] == results[1]); // the same values, and the same error codes
    }
}

// --- Errors point at the node ---------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_RuntimeErrorsNameTheNode) {
    struct Expect {
        std::string_view fn;
        std::string_view node;
        std::string_view text; ///< In the message
    };
    const Expect expects[] = {
        {"nilSelf", "nilSelf_bump", ""},
        {"arith", "arith_plus", ""},
        {"failing", "failing_boom", "custom failure"},
        {"compare", "compare_lt", ""},
    };
    std::vector<std::vector<int>> codes;
    for (const Execution m : modes()) {
        GraphHost f(mode(m));
        CYBRYD_REQUIRE(f.ok);
        f.hook.verbose = false;
        const auto h = loadFrom(f, conformance::kFullProfile, "errors");
        CYBRYD_REQUIRE(h.ok());
        std::vector<int> c;
        for (const Expect& e : expects) {
            f.hook.diagnostics.clear();
            const auto r = f.invoke(h.value(), e.fn);
            CYBRYD_CHECK(r.failed());
            c.push_back(static_cast<int>(r.status().code()));
            CYBRYD_REQUIRE(!f.hook.diagnostics.empty());
            const cysigyr::ScriptDiagnostic& d = f.hook.diagnostics.back();
            if (d.nodeId != e.node) {
                std::printf("  [%s] %.*s: node '%s' (%s)\n", std::string(graph::toString(m)).c_str(),
                            static_cast<int>(e.fn.size()), e.fn.data(), d.nodeId.c_str(), d.message.c_str());
            }
            CYBRYD_CHECK(d.nodeId == e.node);
            CYBRYD_CHECK(d.runtimeName == "nodal");
            CYBRYD_CHECK(d.virtualPath == "graphs/errors.cygraph");
            CYBRYD_CHECK(d.code.rfind("nodal:", 0) == 0);
            CYBRYD_CHECK(e.text.empty() || d.message.find(e.text) != std::string::npos);
        }
        CYBRYD_CHECK(show(f.invoke(h.value(), "fine")) == "3"); // the graph still runs
        codes.push_back(std::move(c));
    }
    if (codes.size() == 2) {
        CYBRYD_CHECK(codes[0] == codes[1]);
    }
}

// --- Live editing ---------------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_LiveEditKeepsVariables) {
    for (const Execution m : modes()) {
        GraphHost f(mode(m));
        CYBRYD_REQUIRE(f.ok);
        const auto h = loadFrom(f, conformance::kFullProfile, "live.v1");
        CYBRYD_REQUIRE(h.ok());
        const cysigyr::ScriptModuleHandle module = h.value().moduleHandle;
        CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "1");
        CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "2");
        // Edited in game: no restart, the variables stay.
        CYBRYD_REQUIRE(reload(f, h.value(), "live.v2").ok());
        CYBRYD_CHECK(f.nodal->execution(module).value() == Execution::Interpreted); // a live edit runs interpreted
        CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "12");
        if (kHaveTranspiledMode) {
            // Back to transpiled once the edit is done, variables kept; and back again.
            CYBRYD_REQUIRE(f.nodal->setExecution(module, Execution::Transpiled).ok());
            CYBRYD_CHECK(f.nodal->execution(module).value() == Execution::Transpiled);
            CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "22");
            CYBRYD_CHECK(f.invoke(h.value(), "__cybryd_get").failed()); // hidden exports stay hidden
            CYBRYD_REQUIRE(f.nodal->setExecution(module, Execution::Interpreted).ok());
            CYBRYD_CHECK(show(f.invoke(h.value(), "get")) == "22");
        }
    }
}

CYBRYD_TEST(Graph_LiveEditStaysTranspiled) {
    if (!kHaveTranspiledMode) {
        return;
    }
    graph::NodalRuntimeOptions o = mode(Execution::Transpiled);
    o.liveEditInterprets = false;
    GraphHost f(o);
    CYBRYD_REQUIRE(f.ok);
    const auto h = loadFrom(f, conformance::kFullProfile, "live.v1");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "1");
    CYBRYD_REQUIRE(reload(f, h.value(), "live.v2").ok());
    CYBRYD_CHECK(f.nodal->execution(h.value().moduleHandle).value() == Execution::Transpiled);
    CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "11");

    // A graph may choose its own mode.
    std::string interpreted = testGraph("live.v1");
    interpreted.insert(interpreted.find("\"version\": 1,") + 13, " \"execution\": \"interpreted\",");
    const auto h2 = f.load(conformance::kFullProfile, "graphs/chosen.cygraph", interpreted);
    CYBRYD_REQUIRE(h2.ok());
    CYBRYD_CHECK(f.nodal->execution(h2.value().moduleHandle).value() == Execution::Interpreted);
}

/// Writes the text of a graph with functions of many nodes.
class GraphText {
public:
    explicit GraphText(std::string variables = {}) : variables_(std::move(variables)) {}

    GraphText& function(std::string_view name, std::string_view params = {}) {
        close();
        prefix_ = std::string(name) + "_"; // an id is used once in the whole graph
        functions_ += (functions_.empty() ? "" : ",\n") + ("{\"name\": \"" + std::string(name) + "\", \"params\": [") +
                      std::string(params) + "], ";
        return *this;
    }
    GraphText& node(std::string_view id, std::string_view rest) {
        nodes_ += (nodes_.empty() ? "{\"id\": \"" : ",\n{\"id\": \"") + prefix_ + std::string(id) + "\", \"kind\": " +
                  std::string(rest) + "}";
        return *this;
    }
    GraphText& link(std::string_view from, std::string_view to) {
        links_ += (links_.empty() ? "{\"from\": \"" : ",\n{\"from\": \"") + prefix_ + std::string(from) +
                  "\", \"to\": \"" + prefix_ + std::string(to) + "\"}";
        return *this;
    }
    [[nodiscard]] std::string text() {
        close();
        return "{\"format\": \"cybryd.graph\", \"version\": 1, \"variables\": [" + variables_ + "],\n\"functions\": [" +
               functions_ + "]}";
    }

private:
    void close() {
        if (!nodes_.empty()) {
            functions_ += "\"nodes\": [" + nodes_ + "],\n\"links\": [" + links_ + "]}";
            nodes_.clear();
            links_.clear();
        }
    }
    std::string variables_;
    std::string functions_;
    std::string prefix_;
    std::string nodes_;
    std::string links_;
};

long long msSince(std::chrono::steady_clock::time_point start) {
    return static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

// A graph file with thousands of nodes in a row, or inside one another, is refused or runs: it never ends the process.
CYBRYD_TEST(Graph_DeepGraphs) {
    const auto id = [](char c, int i) { return c + std::to_string(i); };
    // A chain of `length` additions, the first one from the parameter.
    const auto chain = [&](int length) {
        GraphText g;
        g.function("main", R"({"name": "x", "type": "number"})").node("in", "\"entry\"").node("out", "\"return\"");
        g.link("in.then", "out.exec");
        for (int i = 0; i < length; ++i) {
            g.node(id('n', i), R"("op", "op": "add", "inputs": {"b": 1})");
            g.link(i == 0 ? std::string("in.x") : id('n', i - 1) + ".value", id('n', i) + ".a");
        }
        return g.link(id('n', length - 1) + ".value", "out.value").text();
    };
    // `depth` branches, each one in the "true" of the one before.
    const auto nested = [&](int depth) {
        GraphText g;
        g.function("main").node("in", "\"entry\"").node("out", R"("return", "inputs": {"value": 7})");
        g.link("in.then", "b0.exec");
        for (int i = 0; i < depth; ++i) {
            g.node(id('b', i), R"("branch", "inputs": {"cond": true})");
            g.link(id('b', i) + ".true", i + 1 < depth ? id('b', i + 1) + ".exec" : std::string("out.exec"));
        }
        return g.text();
    };
    // Each level reads the one before twice, on the right of an "and", where its value is not kept: 2^levels.
    const auto doubling = [&](int levels) {
        GraphText g;
        g.function("main", R"({"name": "x", "type": "boolean"})").node("in", "\"entry\"").node("out", "\"return\"");
        g.link("in.then", "out.exec");
        for (int i = 0; i < levels; ++i) {
            const std::string before = i == 0 ? std::string("in.x") : id('y', i - 1) + ".value";
            g.node(id('p', i), R"("op", "op": "and", "inputs": {"a": true})").link(before, id('p', i) + ".b");
            g.node(id('q', i), R"("op", "op": "and", "inputs": {"a": true})").link(before, id('q', i) + ".b");
            g.node(id('y', i), R"("op", "op": "eq")");
            g.link(id('p', i) + ".value", id('y', i) + ".a").link(id('q', i) + ".value", id('y', i) + ".b");
        }
        return g.link(id('y', levels - 1) + ".value", "out.value").text();
    };
    for (const Execution m : modes()) {
        std::printf("  -- %s\n", std::string(graph::toString(m)).c_str());
        GraphHost f(mode(m));
        CYBRYD_REQUIRE(f.ok);
        f.hook.verbose = false;
        const auto coded = [&](std::string_view code) {
            const bool found = !f.hook.diagnostics.empty() && f.hook.diagnostics.front().code == code;
            f.hook.diagnostics.clear();
            return found;
        };
        const auto start = std::chrono::steady_clock::now();
        const auto fits = f.load(conformance::kFullProfile, "graphs/128.cygraph", chain(128));
        CYBRYD_REQUIRE(fits.ok());
        CYBRYD_CHECK(show(f.invoke(fits.value(), "main", {Variant(1.0)})) == "129");
        for (const int length : {129, 5000, 50000}) {
            CYBRYD_CHECK(f.load(conformance::kFullProfile, "graphs/chain.cygraph", chain(length)).failed());
            CYBRYD_CHECK(f.hook.diagnostics.size() == 1);
            CYBRYD_CHECK(coded("nodal:depth"));
        }
        const auto blocks = f.load(conformance::kFullProfile, "graphs/nested.cygraph", nested(20000));
        if (m == Execution::Interpreted) {
            CYBRYD_CHECK(blocks.ok() && show(f.invoke(blocks.value(), "main")) == "7");
        } else {
            CYBRYD_CHECK(blocks.failed());
            CYBRYD_CHECK(coded("nodal:transpile"));
        }
        const auto twice = f.load(conformance::kFullProfile, "graphs/doubling.cygraph", doubling(60));
        if (m == Execution::Interpreted) {
            CYBRYD_REQUIRE(twice.ok());
            const Result<Variant> r = f.invoke(twice.value(), "main", {Variant(true)});
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::Timeout);
        } else {
            CYBRYD_CHECK(twice.failed());
            CYBRYD_CHECK(coded("nodal:transpile"));
        }
        std::printf("  %lld ms\n", msSince(start));
        CYBRYD_CHECK(msSince(start) < 20000);
    }
}

// All that a graph holds counts: its strings, its objects, the values of its calls. What it let go does not.
CYBRYD_TEST(Graph_MemoryLimit) {
    GraphText g(R"({"name": "s", "type": "string", "value": "ab"}, {"name": "o"}, {"name": "n", "type": "number", "value": 0},
        {"name": "v0", "type": "string"}, {"name": "v1", "type": "string"}, {"name": "v2", "type": "string"},
        {"name": "v3", "type": "string"})");
    const auto join = [&g](const std::string& prefix, std::string_view a, std::string_view b, std::string_view into) {
        g.node(prefix + "a", "\"var.get\", \"variable\": \"" + std::string(a) + "\"");
        g.node(prefix + "b", "\"var.get\", \"variable\": \"" + std::string(b) + "\"");
        g.node(prefix + "c", R"("op", "op": "concat")");
        g.node(prefix, "\"var.set\", \"variable\": \"" + std::string(into) + "\"");
        g.link(prefix + "a.value", prefix + "c.a").link(prefix + "b.value", prefix + "c.b");
        g.link(prefix + "c.value", prefix + ".value");
    };
    // grow(n): s doubles n times. 2 << n bytes.
    g.function("grow", R"({"name": "n", "type": "number"})").node("in", "\"entry\"");
    g.node("reset", R"("var.set", "variable": "s", "inputs": {"value": "ab"})");
    g.node("loop", R"("for", "inputs": {"first": 1})").node("out", R"("return", "inputs": {"value": 7})");
    join("d", "s", "s", "s");
    g.link("in.then", "reset.exec").link("reset.then", "loop.exec").link("in.n", "loop.last");
    g.link("loop.body", "d.exec").link("loop.done", "out.exec");
    // spread(): four more strings, each as large as s.
    g.function("spread").node("in", "\"entry\"").node("out", R"("return", "inputs": {"value": 7})");
    std::string last = "in";
    for (int i = 0; i < 4; ++i) {
        const std::string k = std::to_string(i);
        g.node("k" + k, R"("op", "op": "concat", "inputs": {"b": "x"})").node("s" + k, R"("var.get", "variable": "s")");
        g.node("w" + k, "\"var.set\", \"variable\": \"v" + k + "\"");
        g.link("s" + k + ".value", "k" + k + ".a").link("k" + k + ".value", "w" + k + ".value");
        g.link(last + ".then", "w" + k + ".exec");
        last = "w" + k;
    }
    g.link(last + ".then", "out.exec");
    // work(): joins s and a letter for ever, and keeps nothing.
    g.function("work").node("in", "\"entry\"").node("loop", R"("while", "inputs": {"cond": true})");
    g.node("s", R"("var.get", "variable": "s")").node("c", R"("op", "op": "concat", "inputs": {"b": "x"})");
    g.node("w", R"("var.set", "variable": "v0")");
    g.link("s.value", "c.a").link("c.value", "w.value").link("in.then", "loop.exec").link("loop.body", "w.exec");
    // hoard(): makes objects for ever.
    g.function("hoard").node("in", "\"entry\"").node("loop", R"("while", "inputs": {"cond": true})");
    g.node("new", R"("new", "type": "Counter")").node("w", R"("var.set", "variable": "o")");
    g.link("in.then", "loop.exec").link("loop.body", "new.exec").link("new.then", "w.exec").link("new.result", "w.value");
    // take(text): keeps what C++ gives.
    g.function("take", R"({"name": "text", "type": "string"})").node("in", "\"entry\"");
    g.node("w", R"("var.set", "variable": "v1")").node("out", R"("return", "inputs": {"value": 7})");
    g.link("in.then", "w.exec").link("w.then", "out.exec").link("in.text", "w.value");
    // clear()
    g.function("clear").node("in", "\"entry\"").node("out", R"("return", "inputs": {"value": 7})");
    last = "in";
    for (const std::string v : {"s", "v0", "v1", "v2", "v3", "o"}) {
        g.node("c_" + v, "\"var.set\", \"variable\": \"" + v + "\", \"inputs\": {\"value\": null}");
        g.link(last + ".then", "c_" + v + ".exec");
        last = "c_" + v;
    }
    g.link(last + ".then", "out.exec");
    const std::string source = g.text();
    for (const Execution m : modes()) {
        std::printf("  -- %s\n", std::string(graph::toString(m)).c_str());
        GraphHost f(mode(m));
        CYBRYD_REQUIRE(f.ok);
        f.hook.verbose = false;
        const auto h = f.load(conformance::kFullProfile, "graphs/memory.cygraph", source);
        for (const auto& d : f.hook.diagnostics) {
            std::printf("  %s: %s\n", d.nodeId.c_str(), d.message.c_str());
        }
        CYBRYD_REQUIRE(h.ok());
        cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
        limits.maxMemoryBytes = 4 * 1024 * 1024;
        limits.maxExecutionTimeUs = 0; // the memory alone, then the instructions alone
        f.host.scriptHost().setContextLimits(f.host.contextOf(conformance::kFullProfile).value(), limits);
        const auto start = std::chrono::steady_clock::now();
        const auto full = [&](std::string_view name, std::initializer_list<Variant> args = {}) {
            const Result<Variant> r = f.invoke(h.value(), name, args);
            const bool out = r.failed() && r.status().code() == ErrorCode::OutOfMemory;
            if (!out) {
                std::printf("  %.*s: %s\n", static_cast<int>(name.size()), name.data(),
                            r.ok() ? "succeeded" : r.status().message());
            }
            return out && show(f.invoke(h.value(), "clear")) == "7";
        };
        CYBRYD_CHECK(full("grow", {Variant(24.0)}));                             // 32 MiB
        CYBRYD_CHECK(show(f.invoke(h.value(), "grow", {Variant(19.0)})) == "7"); // 1 MiB
        CYBRYD_CHECK(full("spread"));                                            // 5 MiB
        CYBRYD_CHECK(full("hoard"));
        const std::string large(5 * 1024 * 1024, 'x');
        CYBRYD_CHECK(full("take", {Variant(std::string_view(large))}));
        const std::string small(1024 * 1024, 'x');
        int kept = 0;
        for (int i = 0; i < 50; ++i) {
            kept += show(f.invoke(h.value(), "take", {Variant(std::string_view(small))})) == "7" ? 1 : 0;
            kept += show(f.invoke(h.value(), "grow", {Variant(18.0)})) == "7" ? 1 : 0;
        }
        // In a VM what was let go counts until it is collected: there the memory may run out first.
        const Result<Variant> r = f.invoke(h.value(), "work");
        if (m == Execution::Interpreted) {
            CYBRYD_CHECK(kept == 100);
            CYBRYD_CHECK(show(f.invoke(h.value(), "grow", {Variant(18.0)})) == "7");
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::Timeout);
        } else {
            CYBRYD_CHECK(r.failed() && (r.status().code() == ErrorCode::Timeout || r.status().code() == ErrorCode::OutOfMemory));
        }
        std::printf("  %lld ms\n", msSince(start));
        CYBRYD_CHECK(msSince(start) < 20000);
    }
}

// Without Luau, a graph runs interpreted only: asking for transpiled execution is refused, the graph keeps running.
CYBRYD_TEST(Graph_TranspiledNeedsLuau) {
    if (kHaveTranspiledMode) {
        return;
    }
    GraphHost f(mode(Execution::Transpiled));
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    CYBRYD_CHECK(loadFrom(f, conformance::kFullProfile, "live.v1").status().code() == ErrorCode::NotSupported);
    GraphHost g;
    CYBRYD_REQUIRE(g.ok);
    g.hook.verbose = false;
    const auto h = loadFrom(g, conformance::kFullProfile, "live.v1");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(g.nodal->setExecution(h.value().moduleHandle, Execution::Transpiled).code() == ErrorCode::NotSupported);
    CYBRYD_CHECK(g.nodal->execution(h.value().moduleHandle).value() == Execution::Interpreted);
    CYBRYD_CHECK(show(g.invoke(h.value(), "inc")) == "1");
}

CYBRYD_TEST(Graph_LiveEditPolicy) {
    graph::NodalRuntimeOptions o{};
    o.liveEdit = graph::LiveEditPolicy::ProfileRight;
    GraphHost f(o);
    CYBRYD_REQUIRE(f.ok);
    ApiProfileDesc on{};
    on.name = "live.on";
    on.rights = ProfileRights::LiveEditing;
    ApiProfileDesc off{};
    off.name = "live.off";
    CYBRYD_REQUIRE(f.host.defineProfile(on).ok());
    CYBRYD_REQUIRE(f.host.defineProfile(off).ok());
    const auto shipped = loadFrom(f, "live.off", "live.v1");
    const auto editable = loadFrom(f, "live.on", "live.v1");
    CYBRYD_REQUIRE(shipped.ok() && editable.ok());
    CYBRYD_CHECK(show(f.invoke(shipped.value(), "inc")) == "1");
    CYBRYD_CHECK(show(f.invoke(editable.value(), "inc")) == "1");
    CYBRYD_CHECK(reload(f, shipped.value(), "live.v2").code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(show(f.invoke(shipped.value(), "inc")) == "2"); // unchanged
    CYBRYD_CHECK(reload(f, editable.value(), "live.v2").ok());
    CYBRYD_CHECK(show(f.invoke(editable.value(), "inc")) == "11");
}

// --- Debugging ------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_Breakpoints) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = loadFrom(f, conformance::kFullProfile, "live.v1");
    CYBRYD_REQUIRE(h.ok());
    cysigyr::ScriptBreakpoint bp{};
    bp.virtualPath = "graphs/live.v1.cygraph";
    bp.nodeId = "inc_bump";
    f.host.scriptHost().addBreakpoint(bp);

    CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "1");
    CYBRYD_CHECK(f.hook.hits == std::vector<std::string>{"inc_bump"});

    // Step over: the next node of the flow stops too.
    f.hook.hits.clear();
    f.hook.actions = {cysigyr::ScriptDebugAction::StepOver, cysigyr::ScriptDebugAction::Continue};
    CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "2");
    CYBRYD_CHECK((f.hook.hits == std::vector<std::string>{"inc_bump", "inc_ret"}));

    // Abort: the call is cancelled before the node runs.
    f.hook.hits.clear();
    f.hook.actions = {cysigyr::ScriptDebugAction::Abort};
    CYBRYD_CHECK(f.invoke(h.value(), "inc").status().code() == ErrorCode::Cancelled);
    CYBRYD_CHECK(show(f.invoke(h.value(), "get")) == "2");

    f.host.scriptHost().clearBreakpoints();
    f.hook.hits.clear();
    CYBRYD_CHECK(show(f.invoke(h.value(), "inc")) == "3");
    CYBRYD_CHECK(f.hook.hits.empty());
}

// --- Compiler -------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Graph_Compiler) {
    GraphHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto context = f.host.contextOf(conformance::kFullProfile);
    CYBRYD_REQUIRE(context.ok());
    const NodalLanguage language;
    const std::string source = *language.source("engine_object");
    CompileInput input{};
    input.virtualPath = "graphs/engine_object.cygraph";
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    input.context = context.value();
    const auto out = f.host.compile(graph::kRuntimeName, input);
    CYBRYD_REQUIRE(out.ok());
    CYBRYD_CHECK(!out.value().hasErrors());
    CYBRYD_CHECK(!out.value().artifact.empty());
    CYBRYD_CHECK(!out.value().sourceMap.empty());
    const std::string broken = *language.source("load_error");
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(broken.data()), broken.size());
    const auto bad = f.host.compile(graph::kRuntimeName, input);
    CYBRYD_REQUIRE(bad.ok());
    CYBRYD_REQUIRE(bad.value().hasErrors());
    CYBRYD_CHECK(bad.value().diagnostics[0].nodeId == "boom");
}

int main() { return cybryd::test::runAll("cybryd_graph_tests"); }
