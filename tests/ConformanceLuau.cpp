// CyBryd - tests/ConformanceLuau.cpp
// The conformance suite against the Luau runtime (scripts in tests/conformance/luau), then Luau-specific tests:
// bytecode, quotas, isolation between scripts, values, math values, call depth and the .d.luau generator.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/luau/LuauDefinitions.h"
#include "cybryd/luau/LuauRuntime.h"

#include "Luau/Parser.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#ifndef CYBRYD_LUAU_CONFORMANCE_DIR
#error "CYBRYD_LUAU_CONFORMANCE_DIR must name tests/conformance/luau"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

class LuauLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return luau::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return luau::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        std::ifstream file(std::string(CYBRYD_LUAU_CONFORMANCE_DIR) + "/" + std::string(caseId) + ".luau",
                           std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
};

/// Prints what the runtime reports (useful when a case fails).
class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        ++diagnostics;
        lastLine = d.line;
        lastCode = d.code;
        if (verbose) {
            std::printf("  [diag] %s:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.message.c_str(), d.code.c_str());
        }
    }
    void onLimitExceeded(std::string_view, std::string_view reason) noexcept override {
        ++limits;
        if (verbose) {
            std::printf("  [limit] %.*s\n", static_cast<int>(reason.size()), reason.data());
        }
    }

    bool verbose = true;
    int diagnostics = 0;
    int limits = 0;
    u32 lastLine = 0;
    std::string lastCode;
};

struct LuauHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    bool ok = false;

    explicit LuauHost(const luau::LuauRuntimeOptions& options = {}) {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(luau::createLuauRuntime(options)).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~LuauHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view path, const std::string& source,
                                           cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = kind;
        return host.loadScript(profile, r, luau::kRuntimeName);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }
};

i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        return -999999;
    }
    if (auto v = r.value().extract<i64>(); v.ok()) {
        return v.value();
    }
    return -999998;
}

} // namespace

CYBRYD_TEST(Luau_Conformance) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    const LuauLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

CYBRYD_TEST(Luau_PrecompiledBytecode) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = "function main() return Math.add(1, 2) end";
    CompileInput input{};
    input.virtualPath = "tests/bytecode.luau";
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    const auto compiled = f.host.compile(luau::kRuntimeName, input);
    CYBRYD_REQUIRE(compiled.ok());
    CYBRYD_REQUIRE(!compiled.value().hasErrors());
    const std::string bytecode(reinterpret_cast<const char*>(compiled.value().artifact.data()),
                               compiled.value().artifact.size());
    const auto h = f.load(conformance::kFullProfile, "tests/bytecode.luau", bytecode,
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "main")) == 3);

    const std::string broken = "local x = = 1";
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(broken.data()), broken.size());
    const auto failed = f.host.compile(luau::kRuntimeName, input);
    CYBRYD_REQUIRE(failed.ok());
    CYBRYD_REQUIRE(failed.value().hasErrors());
    CYBRYD_CHECK(failed.value().diagnostics[0].line == 1);
    CYBRYD_CHECK(failed.value().diagnostics[0].virtualPath == "tests/bytecode.luau");
}

CYBRYD_TEST(Luau_BytecodeRefusedWhenDisabled) {
    luau::LuauRuntimeOptions options{};
    options.allowBytecode = false;
    LuauHost f(options);
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/raw.luau", std::string("\x06garbage", 8),
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(h.status().code() == ErrorCode::PermissionDenied);
}

CYBRYD_TEST(Luau_MemoryQuota) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/memory.luau",
                          "function grow() return #string.rep('x', 64 * 1024 * 1024) end\n"
                          "function small() return 5 end");
    CYBRYD_REQUIRE(h.ok());
    const int before = f.hook.limits;
    CYBRYD_CHECK(f.invoke(h.value(), "grow").status().code() == ErrorCode::OutOfMemory);
    CYBRYD_CHECK(f.hook.limits == before + 1);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "small")) == 5); // the VM survives
}

CYBRYD_TEST(Luau_TimeQuota) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/spin.luau",
                          "function spin() while true do end end\n"
                          "function guarded() local ok = pcall(function() while true do end end) while true do end end");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(f.invoke(h.value(), "spin").status().code() == ErrorCode::Timeout);
    // A script cannot swallow the limit with pcall: the budget stays spent.
    CYBRYD_CHECK(f.invoke(h.value(), "guarded").status().code() == ErrorCode::Timeout);
    const auto stats = f.host.findRuntime(luau::kRuntimeName)->stats();
    CYBRYD_CHECK(stats.limitViolations >= 2);
}

CYBRYD_TEST(Luau_CallDepth) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/depth.luau",
                          "local function down(n) if n == 0 then return 0 end return 1 + down(n - 1) end\n"
                          "function shallow() return down(20) end\n"
                          "function deep() return down(1000) end\n"
                          "function guarded() local ok = pcall(down, 1000) return ok end");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20);
    CYBRYD_CHECK(f.invoke(h.value(), "deep").status().code() == ErrorCode::Overflow);
    const auto guarded = f.invoke(h.value(), "guarded");
    CYBRYD_REQUIRE(guarded.ok());
    CYBRYD_CHECK(!guarded.value().extract<bool>().value()); // caught by the script, unlike the time budget
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20); // the next call starts afresh
}

CYBRYD_TEST(Luau_ScriptsAreIsolated) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto a = f.load(conformance::kFullProfile, "tests/a.luau", "shared = 1\nfunction get() return shared end");
    const auto b = f.load(conformance::kFullProfile, "tests/b.luau",
                          "function get() return shared end\n"
                          "function patch() math.floor = nil end\n"
                          "function patchType() Counter.new = nil end");
    CYBRYD_REQUIRE(a.ok() && b.ok());
    CYBRYD_CHECK(asInt(f.invoke(a.value(), "get")) == 1);
    const auto fromB = f.invoke(b.value(), "get");
    CYBRYD_REQUIRE(fromB.ok());
    CYBRYD_CHECK(fromB.value().kind() == cysigyr::VariantKind::Void);
    CYBRYD_CHECK(f.invoke(b.value(), "patch").failed());     // builtins are read-only
    CYBRYD_CHECK(f.invoke(b.value(), "patchType").failed()); // so are the API types
}

CYBRYD_TEST(Luau_ValuesAndIdentity) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/values.luau",
                          "return {\n"
                          "  vec = function() return vector.create(1, 2, 3) end,\n"
                          "  same = function(a, b) return rawequal(a, b) end,\n"
                          "  text = function(s) return s .. '!' end,\n"
                          "  name = function(c) return tostring(c) end,\n"
                          "  unbind = function(c)\n"
                          "    local id = c.changed:connect(function() end)\n"
                          "    c.changed:disconnect(id)\n"
                          "  end,\n"
                          "  secret = function(c) return c.secret end,\n"
                          "}\n");
    CYBRYD_REQUIRE(h.ok());
    const auto v = f.invoke(h.value(), "vec");
    CYBRYD_REQUIRE(v.ok());
    const auto vec = v.value().tryGet<cysigyr::Vec3f>();
    CYBRYD_REQUIRE(vec.has_value());
    CYBRYD_CHECK(vec->x == 1.0f && vec->y == 2.0f && vec->z == 3.0f);

    Counter c{};
    const Variant arg = Variant::fromPtr(&c);
    const auto same = f.invoke(h.value(), "same", {arg, arg});
    CYBRYD_REQUIRE(same.ok());
    CYBRYD_CHECK(same.value().extract<bool>().value()); // one object, one userdata

    const auto text = f.invoke(h.value(), "text", {Variant(std::string_view("hi"))});
    CYBRYD_REQUIRE(text.ok());
    CYBRYD_CHECK(text.value().asStringView().value_or("") == "hi!");

    const auto name = f.invoke(h.value(), "name", {arg});
    CYBRYD_REQUIRE(name.ok());
    CYBRYD_CHECK(name.value().asStringView().value_or("").starts_with("Counter#"));

    CYBRYD_CHECK(f.invoke(h.value(), "unbind", {arg}).ok());
    CYBRYD_CHECK(c.changed.listenerCount() == 0);

    f.hook.verbose = false;
    CYBRYD_CHECK(f.invoke(h.value(), "secret", {arg}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.invoke(h.value(), "missing").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
}

CYBRYD_TEST(Luau_RuntimeErrorHasLine) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kFullProfile, "tests/error.luau", "function main()\n  error('boom')\nend");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(f.invoke(h.value(), "main").failed());
    CYBRYD_CHECK(f.hook.lastLine == 2);
    CYBRYD_CHECK(f.hook.lastCode == "luau:runtime");
}

CYBRYD_TEST(Luau_MathApi) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/math.luau",
                          "local function near(a, b) return math.abs(a - b) < 1e-5 end\n"
                          "return {\n"
                          "  check = function()\n"
                          "    local a, b = Vec2.new(1, 2), Vec2.new(3, 5)\n"
                          "    local s = a + b\n"
                          "    assert(s.x == 4 and s.y == 7)\n"
                          "    assert((b - a) == Vec2.new(2, 3))\n"
                          "    assert((a * 2) == Vec2.new(2, 4) and (2 * a) == Vec2.new(2, 4))\n"
                          "    assert((b / 2).y == 2.5 and (-a).x == -1)\n"
                          "    assert(Vec2.new(3, 4):length() == 5 and a:dot(b) == 13)\n"
                          "    assert(near(Vec2.new(3, 4):normalized().x, 0.6))\n"
                          "    assert(typeof(a) == 'Vec2' and tostring(a) == 'Vec2(1, 2)')\n"
                          "    assert(not pcall(function() a.x = 3 end))\n"
                          "    assert(not pcall(function() return a.z end))\n"
                          "    assert(Vec4.new(1, 2, 3, 4).w == 4 and Vec4.new() == Vec4.new(0, 0, 0, 0))\n"
                          "    local q = Quat.fromAxisAngle(vector.create(0, 0, 1), math.pi / 2)\n"
                          "    local r = q * vector.create(1, 0, 0)\n"
                          "    assert(near(r.x, 0) and near(r.y, 1) and near(r.z, 0))\n"
                          "    local qq = q * q:conjugate()\n"
                          "    assert(near(qq.w, 1) and near(qq.z, 0))\n"
                          "    assert(Quat.identity == Quat.new() and near((q * q):rotate(vector.create(1, 0, 0)).x, -1))\n"
                          "    local d = DVec3.new(1e15 + 0.5, 0, 0)\n"
                          "    assert(d.x == 1e15 + 0.5 and (d + DVec3.new(0.25, 0, 0)).x == 1e15 + 0.75)\n"
                          "    assert(near(d:toVector().x / 1e15, 1) and DVec3.fromVector(vector.create(1, 2, 3)).z == 3)\n"
                          "    assert(Mode.Idle == 0 and Mode.Walk == 1 and Mode.Run == 2)\n"
                          "    assert(not pcall(function() return Mode.Fly end))\n"
                          "    assert(not pcall(function() Mode.Walk = 5 end))\n"
                          "    return true\n"
                          "  end,\n"
                          "  twice = function(v) return v * 2 end,\n"
                          "}\n");
    CYBRYD_REQUIRE(h.ok());
    const auto checked = f.invoke(h.value(), "check");
    CYBRYD_REQUIRE(checked.ok());
    CYBRYD_CHECK(checked.value().extract<bool>().value());

    const auto twice = f.invoke(h.value(), "twice", {Variant(cysigyr::Vec4f{1.0f, 2.0f, 3.0f, 4.0f})});
    CYBRYD_REQUIRE(twice.ok());
    CYBRYD_CHECK((twice.value().tryGet<cysigyr::Vec4f>() == cysigyr::Vec4f{2.0f, 4.0f, 6.0f, 8.0f}));
    const auto far = f.invoke(h.value(), "twice", {Variant(cysigyr::DVec3{1e15 + 0.5, 1.0, 2.0})});
    CYBRYD_REQUIRE(far.ok());
    CYBRYD_CHECK((far.value().tryGet<cysigyr::DVec3>() == cysigyr::DVec3{2e15 + 1.0, 2.0, 4.0}));
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
}

/// Parse errors of a definition file, one per line ("" when it parses).
std::string parseDefinitions(const std::string& text) {
    Luau::Allocator allocator;
    Luau::AstNameTable names(allocator);
    Luau::ParseOptions options;
    options.allowDeclarationSyntax = true;
    const Luau::ParseResult result = Luau::Parser::parse(text.data(), text.size(), names, allocator, options);
    std::string errors;
    for (const Luau::ParseError& e : result.errors) {
        errors += std::to_string(e.getLocation().begin.line + 1) + ": " + e.getMessage() + "\n";
    }
    return errors;
}

std::string definitionsFor(BrydHost& host, std::string_view profile) {
    const auto context = host.contextOf(profile);
    if (context.failed()) {
        return {};
    }
    const auto surface = host.surface(context.value());
    return surface.ok() ? luau::generateDefinitions(*surface.value()) : std::string();
}

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

CYBRYD_TEST(Luau_Definitions) {
    LuauHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string full = definitionsFor(f.host, conformance::kFullProfile);
    const std::string sandbox = definitionsFor(f.host, conformance::kSandboxProfile);
    CYBRYD_REQUIRE(!full.empty() && !sandbox.empty());
    std::ofstream("conf.full.d.luau", std::ios::binary) << full; // left in the working directory, to look at
    const std::string fullErrors = parseDefinitions(full);
    if (!fullErrors.empty()) {
        std::printf("%s", fullErrors.c_str());
    }
    CYBRYD_CHECK(fullErrors.empty());
    CYBRYD_CHECK(parseDefinitions(sandbox).empty());

    CYBRYD_CHECK(contains(full, "declare extern type Counter with\n"));
    CYBRYD_CHECK(contains(full, "declare extern type DerivedCounter extends Counter with\n"));
    CYBRYD_CHECK(contains(full, "    read id: number\n"));
    CYBRYD_CHECK(contains(full, "    function add(self, amount: number, times: number?): number\n"));
    CYBRYD_CHECK(contains(full, "    function apply(self, fn: (number) -> number): number\n"));
    CYBRYD_CHECK(contains(full, "    read changed: { connect: (self: any, fn: (value: number) -> ()) -> number"));
    CYBRYD_CHECK(contains(full, "declare Counter: {\n    new: () -> Counter,\n"));
    CYBRYD_CHECK(contains(full, "    add: (a: number, b: number) -> number,\n"));
    CYBRYD_CHECK(contains(full, "type Mode = number\n"));
    CYBRYD_CHECK(contains(full, "    mode: Mode\n"));
    CYBRYD_CHECK(contains(full, "    size: Vec2\n"));
    CYBRYD_CHECK(contains(full, "    world: DVec3\n"));
    CYBRYD_CHECK(contains(full, "    tag: string\n"));
    CYBRYD_CHECK(contains(full, "    function offset(self, by: vector): vector\n"));
    CYBRYD_CHECK(contains(full, "declare Extra: {"));
    CYBRYD_CHECK(contains(full, "adminReset"));
    CYBRYD_CHECK(!contains(full, "secret"));
    CYBRYD_CHECK(!contains(full, "hiddenMethod"));
    CYBRYD_CHECK(!contains(full, "Untagged"));
    // The sandbox profile has neither conf.extra nor the editor API.
    CYBRYD_CHECK(!contains(sandbox, "Extra"));
    CYBRYD_CHECK(!contains(sandbox, "adminReset"));
    CYBRYD_CHECK(contains(sandbox, "declare extern type Counter with\n"));
    // A broken file is caught by the check itself.
    CYBRYD_CHECK(!parseDefinitions("declare extern type Broken with\n    x: \nend\n").empty());
}

int main() { return cybryd::test::runAll("cybryd_conformance_luau"); }
