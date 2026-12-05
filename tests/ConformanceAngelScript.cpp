// CyBryd - tests/ConformanceAngelScript.cpp
// The conformance suite against the AngelScript runtime (scripts in tests/conformance/angelscript), then
// AngelScript-specific tests: compile-time profile checks, bytecode, quotas, call depth, isolation, math values,
// error lines and the declarations generator.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/angelscript/AngelScriptDeclarations.h"
#include "cybryd/angelscript/AngelScriptRuntime.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#ifndef CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR
#error "CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR must name tests/conformance/angelscript"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

class AngelScriptLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return angelscript::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return angelscript::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        std::ifstream file(std::string(CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR) + "/" + std::string(caseId) + ".as",
                           std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
};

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

struct AsHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    bool ok = false;

    explicit AsHost(const angelscript::AngelScriptRuntimeOptions& options = {}) {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(angelscript::createAngelScriptRuntime(options)).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~AsHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view path, const std::string& source,
                                           cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = kind;
        return host.loadScript(profile, r, angelscript::kRuntimeName);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }

    Result<CompileOutput> compile(std::string_view profile, std::string_view path, const std::string& source) {
        CompileInput input{};
        input.virtualPath = path;
        input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        auto context = host.contextOf(profile);
        if (context.failed()) {
            return context.status();
        }
        input.context = context.value();
        return host.compile(angelscript::kRuntimeName, input);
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

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

} // namespace

CYBRYD_TEST(AngelScript_Conformance) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    const AngelScriptLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

CYBRYD_TEST(AngelScript_PrecompiledBytecode) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = "int main() { Counter@ c = Counter(); c.adminReset(); return Math::add(1, 2); }";
    const auto compiled = f.compile(conformance::kFullProfile, "tests/bytecode.as", source);
    CYBRYD_REQUIRE(compiled.ok());
    CYBRYD_REQUIRE(!compiled.value().hasErrors());
    CYBRYD_REQUIRE(!compiled.value().artifact.empty());
    const std::string bytecode(reinterpret_cast<const char*>(compiled.value().artifact.data()),
                               compiled.value().artifact.size());
    const auto h = f.load(conformance::kFullProfile, "tests/bytecode.as", bytecode,
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "main")) == 3);

    // The same bytecode needs adminReset, which the sandbox profile does not register.
    f.hook.verbose = false;
    const auto refused = f.load(conformance::kSandboxProfile, "tests/bytecode.as", bytecode,
                                cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(refused.status().code() == ErrorCode::InvalidData);

    // Compiling against the sandbox reports the error with its line.
    const auto checked = f.compile(conformance::kSandboxProfile, "tests/bytecode.as", "int main() {\n  Counter@ c = Counter();\n  c.adminReset();\n  return 1;\n}\n");
    CYBRYD_REQUIRE(checked.ok());
    CYBRYD_REQUIRE(checked.value().hasErrors());
    CYBRYD_CHECK(checked.value().artifact.empty());
    bool lineThree = false;
    for (const cysigyr::ScriptDiagnostic& d : checked.value().diagnostics) {
        lineThree = lineThree || (d.severity == cysigyr::ScriptDiagnosticSeverity::Error && d.line == 3 &&
                                  d.virtualPath == "tests/bytecode.as");
    }
    CYBRYD_CHECK(lineThree);
}

CYBRYD_TEST(AngelScript_BytecodeRefusedWhenDisabled) {
    angelscript::AngelScriptRuntimeOptions options{};
    options.allowBytecode = false;
    AsHost f(options);
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/raw.as", std::string("garbage", 7),
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(h.status().code() == ErrorCode::PermissionDenied);
}

CYBRYD_TEST(AngelScript_TimeQuota) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/spin.as",
                          "void spin() { while (true) {} }\n"
                          "void guarded() { try { while (true) {} } catch {} while (true) {} }\n");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(f.invoke(h.value(), "spin").status().code() == ErrorCode::Timeout);
    // A script cannot swallow the limit with try/catch: the call is aborted.
    CYBRYD_CHECK(f.invoke(h.value(), "guarded").status().code() == ErrorCode::Timeout);
    const auto stats = f.host.findRuntime(angelscript::kRuntimeName)->stats();
    CYBRYD_CHECK(stats.limitViolations >= 2);
}

CYBRYD_TEST(AngelScript_CallDepth) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/depth.as",
                          "int down(int n) { if (n == 0) return 0; return 1 + down(n - 1); }\n"
                          "int shallow() { return down(20); }\n"
                          "int deep() { return down(1000); }\n");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20);
    CYBRYD_CHECK(f.invoke(h.value(), "deep").status().code() == ErrorCode::Overflow);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20); // the next call starts afresh
}

CYBRYD_TEST(AngelScript_ScriptsAreIsolated) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto a = f.load(conformance::kFullProfile, "tests/a.as", "int shared = 1;\nint get() { return shared; }");
    const auto b = f.load(conformance::kFullProfile, "tests/b.as", "int get() { return shared; }");
    CYBRYD_REQUIRE(a.ok());
    CYBRYD_CHECK(b.status().code() == ErrorCode::InvalidData); // b does not see a's globals
    CYBRYD_CHECK(asInt(f.invoke(a.value(), "get")) == 1);
}

CYBRYD_TEST(AngelScript_ValuesAndIdentity) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/values.as",
                          "bool same(Counter@ a, Counter@ b) { return a is b; }\n"
                          "string text(string s) { return s + '!'; }\n"
                          "string textRef(const string &in s) { return s + '?'; }\n"
                          "float sumRef(const Vec3 &in v) { return v.x + v.y + v.z; }\n"
                          "int unbind(Counter@ c) { uint64 id = c.changed.connect(function(v) {}); c.changed.disconnect(id); return 1; }\n"
                          "int asBase(DerivedCounter@ d) { Counter@ c = d; DerivedCounter@ back = cast<DerivedCounter>(c); return back is d ? 1 : 0; }\n"
                          "int notDerived(Counter@ c) { return cast<DerivedCounter>(c) is null ? 1 : 0; }\n"
                          "int nullAccess() { Counter@ c; return c.value; }\n");
    CYBRYD_REQUIRE(h.ok());
    Counter c{};
    const Variant arg = Variant::fromPtr(&c);
    const auto same = f.invoke(h.value(), "same", {arg, arg});
    CYBRYD_REQUIRE(same.ok());
    CYBRYD_CHECK(same.value().extract<bool>().value()); // one object, one AngelScript object

    const auto text = f.invoke(h.value(), "text", {Variant(std::string_view("hi"))});
    CYBRYD_REQUIRE(text.ok());
    CYBRYD_CHECK(text.value().asStringView().value_or("") == "hi!");
    // Parameters by reference keep a pointer to the argument: it lives until the call returns.
    const auto textRef = f.invoke(h.value(), "textRef", {Variant::fromOwnedString("a string longer than any small-string buffer")});
    CYBRYD_REQUIRE(textRef.ok());
    CYBRYD_CHECK(textRef.value().asStringView().value_or("") == "a string longer than any small-string buffer?");
    const auto sumRef = f.invoke(h.value(), "sumRef", {Variant::fromValue(cysigyr::Vec3f{1.0f, 2.0f, 3.0f})});
    CYBRYD_REQUIRE(sumRef.ok());
    CYBRYD_CHECK(sumRef.value().tryGet<f32>().value_or(0.0f) == 6.0f);

    CYBRYD_CHECK(asInt(f.invoke(h.value(), "unbind", {arg})) == 1);
    CYBRYD_CHECK(c.changed.listenerCount() == 0);

    conformance::DerivedCounter d{};
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "asBase", {Variant::fromPtr(&d)})) == 1);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "notDerived", {arg})) == 1);

    f.hook.verbose = false;
    const int before = f.hook.diagnostics;
    CYBRYD_CHECK(f.invoke(h.value(), "nullAccess").failed());
    CYBRYD_CHECK(f.hook.diagnostics == before + 1);
    CYBRYD_CHECK(f.hook.lastLine == 8);
    CYBRYD_CHECK(f.hook.lastCode == "angelscript:runtime");
    CYBRYD_CHECK(f.invoke(h.value(), "missing").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
}

CYBRYD_TEST(AngelScript_MathApi) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/math.as",
                          "bool near(double a, double b) { return abs(a - b) < 1e-5; }\n"
                          "double abs(double x) { return x < 0 ? -x : x; }\n"
                          "bool check() {\n"
                          "  Vec2 a(1, 2), b(3, 5);\n"
                          "  Vec2 s = a + b;\n"
                          "  if (s.x != 4 || s.y != 7) return false;\n"
                          "  if (!(b - a == Vec2(2, 3)) || !(a * 2 == Vec2(2, 4)) || !(2 * a == Vec2(2, 4))) return false;\n"
                          "  if ((b / 2).y != 2.5f || (-a).x != -1) return false;\n"
                          "  if (Vec2(3, 4).length() != 5 || a.dot(b) != 13) return false;\n"
                          "  if (!near(Vec2(3, 4).normalized().x, 0.6)) return false;\n"
                          "  Quat q = Quat::fromAxisAngle(Vec3(0, 0, 1), 3.14159265f / 2);\n"
                          "  Vec3 r = q * Vec3(1, 0, 0);\n"
                          "  if (!near(r.x, 0) || !near(r.y, 1) || !near(r.z, 0)) return false;\n"
                          "  if (!(Quat::identity() == Quat())) return false;\n"
                          "  if (!near((q * q).rotate(Vec3(1, 0, 0)).x, -1)) return false;\n"
                          "  DVec3 d(1e15 + 0.5, 0, 0);\n"
                          "  if (d.x != 1e15 + 0.5 || (d + DVec3(0.25, 0, 0)).x != 1e15 + 0.75) return false;\n"
                          "  if (DVec3::fromVec3(Vec3(1, 2, 3)).z != 3) return false;\n"
                          "  if (Vec3(1, 0, 0).cross(Vec3(0, 1, 0)).z != 1) return false;\n"
                          "  if (int(Mode::Run) != 2) return false;\n"
                          "  return true;\n"
                          "}\n"
                          "Vec4 twice(Vec4 v) { return v * 2; }\n"
                          "DVec3 far(DVec3 v) { return v * 2; }\n");
    CYBRYD_REQUIRE(h.ok());
    const auto checked = f.invoke(h.value(), "check");
    CYBRYD_REQUIRE(checked.ok());
    CYBRYD_CHECK(checked.value().extract<bool>().value());
    const auto twice = f.invoke(h.value(), "twice", {Variant(cysigyr::Vec4f{1.0f, 2.0f, 3.0f, 4.0f})});
    CYBRYD_REQUIRE(twice.ok());
    CYBRYD_CHECK((twice.value().tryGet<cysigyr::Vec4f>() == cysigyr::Vec4f{2.0f, 4.0f, 6.0f, 8.0f}));
    const auto far = f.invoke(h.value(), "far", {Variant(cysigyr::DVec3{1e15 + 0.5, 1.0, 2.0})});
    CYBRYD_REQUIRE(far.ok());
    CYBRYD_CHECK((far.value().tryGet<cysigyr::DVec3>() == cysigyr::DVec3{2e15 + 1.0, 2.0, 4.0}));
}

CYBRYD_TEST(AngelScript_Declarations) {
    AsHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto fullContext = f.host.contextOf(conformance::kFullProfile);
    const auto sandboxContext = f.host.contextOf(conformance::kSandboxProfile);
    CYBRYD_REQUIRE(fullContext.ok() && sandboxContext.ok());
    const std::string full = angelscript::generateDeclarations(*f.host.surface(fullContext.value()).value());
    const std::string sandbox = angelscript::generateDeclarations(*f.host.surface(sandboxContext.value()).value());
    std::ofstream("conf.full.as.predefined", std::ios::binary) << full; // left in the working directory, to look at

    CYBRYD_CHECK(contains(full, "class Counter {\n    Counter();\n"));
    CYBRYD_CHECK(contains(full, "    int get_value() const property;\n    void set_value(int value) property;\n"));
    CYBRYD_CHECK(contains(full, "    int get_id() const property;\n"));
    CYBRYD_CHECK(!contains(full, "set_id"));
    CYBRYD_CHECK(contains(full, "    int add(int amount, int times = 1);\n"));
    CYBRYD_CHECK(contains(full, "    int apply(fn_int_int@ fn);\n"));
    CYBRYD_CHECK(contains(full, "funcdef int fn_int_int(int);\n"));
    CYBRYD_CHECK(contains(full, "funcdef void fn_void_int(int);\n"));
    CYBRYD_CHECK(contains(full, "    Signal_int@ get_changed() const property;\n"));
    CYBRYD_CHECK(contains(full, "class DerivedCounter {\n    DerivedCounter();\n    Counter@ opImplCast();\n"));
    CYBRYD_CHECK(contains(full, "    DerivedCounter@ opCast();\n"));
    CYBRYD_CHECK(contains(full, "namespace Math {\n    int add(int a, int b);\n    float lerp(float a, float b, float t);\n}\n"));
    CYBRYD_CHECK(contains(full, "enum Mode : int32 {\n    Idle = 0,\n"));
    CYBRYD_CHECK(contains(full, "    Mode get_mode() const property;\n"));
    CYBRYD_CHECK(contains(full, "    Vec3 offset(Vec3 by);\n"));
    CYBRYD_CHECK(contains(full, "    string get_tag() const property;\n"));
    CYBRYD_CHECK(contains(full, "adminReset"));
    CYBRYD_CHECK(!contains(full, "secret"));
    CYBRYD_CHECK(!contains(full, "hiddenMethod"));
    CYBRYD_CHECK(!contains(sandbox, "namespace Extra"));
    CYBRYD_CHECK(!contains(sandbox, "adminReset"));
}

int main() { return cybryd::test::runAll("cybryd_conformance_angelscript"); }
