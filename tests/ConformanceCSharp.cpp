// CyBryd - tests/ConformanceCSharp.cpp
// The C# runtime (CoreCLR): the conformance suite (sources of tests/conformance/csharp compiled with Roslyn at load),
// precompiled assemblies (cybrydc compile, then a load from the image), the typed bindings of `cs.guest` compiled
// with a script, exceptions, messages and strings, hot reload, unloading, and a benchmark of calls.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/csharp/CSharpRuntime.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#ifndef CYBRYD_CSHARP_CONFORMANCE_DIR
#error "CYBRYD_CSHARP_CONFORMANCE_DIR must name tests/conformance/csharp"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

std::optional<std::string> readSource(std::string_view name) {
    std::ifstream file(std::string(CYBRYD_CSHARP_CONFORMANCE_DIR) + "/" + std::string(name) + ".cs", std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

class CSharpLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return csharp::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return csharp::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override { return readSource(caseId); }
};

class RecordingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        diagnostics.push_back(d);
        std::printf("  [diag] %s:%u:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.column, d.message.c_str(),
                    d.code.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}

    [[nodiscard]] const cysigyr::ScriptDiagnostic* find(std::string_view code) const {
        for (const cysigyr::ScriptDiagnostic& d : diagnostics) {
            if (d.code == code) {
                return &d;
            }
        }
        return nullptr;
    }
    [[nodiscard]] bool mentions(std::string_view text) const {
        for (const cysigyr::ScriptDiagnostic& d : diagnostics) {
            if (d.message.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
    void clear() { diagnostics.clear(); }

    std::vector<cysigyr::ScriptDiagnostic> diagnostics;
};

struct CSharpHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    RecordingHook hook;
    bool ok = false;

    CSharpHost() {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(csharp::createCSharpRuntime()).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~CSharpHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, const std::string& path, const std::string& bytes,
                                           cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
        r.kind = kind;
        return host.loadScript(profile, r, csharp::kRuntimeName);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }

    Result<CompileOutput> compile(std::string_view profile, const std::string& path, const std::string& source) {
        CompileInput input{};
        input.virtualPath = path;
        input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        input.context = host.contextOf(profile).value();
        return host.compile(csharp::kRuntimeName, input);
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

bool available() {
    std::string why;
    if (csharp::managedRuntimeAvailable({}, &why)) {
        return true;
    }
    std::printf("  .NET is not available: %s\n", why.c_str());
    return false;
}

} // namespace

CYBRYD_TEST(CSharp_Runtime) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    IBrydRuntime* runtime = f.host.findRuntime(csharp::kRuntimeName);
    CYBRYD_REQUIRE(runtime != nullptr);
    CYBRYD_CHECK(runtime->fileExtension() == ".cs");
    CYBRYD_CHECK(runtime->compiler() != nullptr && runtime->codegen() != nullptr);
}

CYBRYD_TEST(CSharp_Conformance) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    const CSharpLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

CYBRYD_TEST(CSharp_PrecompiledAssembly) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    // cybrydc compile: an assembly with its diagnostics, loaded later without the compiler.
    const Result<CompileOutput> out =
        f.compile(conformance::kFullProfile, "tests/engine_object.cs", *readSource("engine_object"));
    CYBRYD_REQUIRE(out.ok());
    CYBRYD_CHECK(!out.value().hasErrors());
    CYBRYD_REQUIRE(out.value().artifact.size() > 512);
    const std::string image(reinterpret_cast<const char*>(out.value().artifact.data()), out.value().artifact.size());
    CYBRYD_CHECK(image.compare(0, 2, "MZ") == 0);
    auto s = f.load(conformance::kFullProfile, "tests/engine_object.dll", image,
                    cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_REQUIRE(s.ok());
    Counter c{};
    c.id = 7;
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "main", {Variant::fromPtr(&c)})) == 7);
    CYBRYD_CHECK(c.value == 11);

    // Errors carry their position and the Roslyn code.
    const Result<CompileOutput> bad = f.compile(conformance::kFullProfile, "tests/bad.cs",
                                                "public static class S {\n  public static int f() => undefinedName;\n}\n");
    CYBRYD_REQUIRE(bad.ok());
    CYBRYD_CHECK(bad.value().hasErrors() && bad.value().artifact.empty());
    bool located = false;
    for (const cysigyr::ScriptDiagnostic& d : bad.value().diagnostics) {
        located = located || (d.line == 2 && d.column > 0 && d.code == "csharp:CS0103" && d.virtualPath == "tests/bad.cs");
    }
    CYBRYD_CHECK(located);

    // Not an assembly.
    f.hook.clear();
    auto garbage = f.load(conformance::kFullProfile, "tests/garbage.dll", "not an assembly",
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(garbage.failed() && garbage.status().code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(f.hook.find("csharp:image") != nullptr);
}

CYBRYD_TEST(CSharp_ExceptionsMessagesStrings) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = R"(using System;
using CyBryd;

public static class Script
{
    public static int boom() => throw new InvalidOperationException("kaboom");
    public static int ok() => 1;
    public static void say() => Cy.Log("hello from C#");
    public static void refuse() => throw Cy.Fail("refused by the script");
    public static string concat(string a, string b = "?") => a + "+" + b;
    public static long caught(CyObject c)
    {
        try { Cy.Get(Cy.Field(Cy.Type("Counter"), "secret"), c); return 0; }
        catch (CyException e) { return e.Code; }
    }
    public static long uncaught(CyObject c) => Cy.Get(Cy.Field(Cy.Type("Counter"), "secret"), c).AsLong();
    public static double sum(double a, float b, int c, bool d) => a + b + c + (d ? 1000 : 0);
    [CyExport("renamed")] public static int Original() => 5;
    [CyHidden] public static int hidden() => 6;
}
)";
    auto s = f.load(conformance::kFullProfile, "tests/messages.cs", source);
    CYBRYD_REQUIRE(s.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(s.value(), "boom").failed());
    const cysigyr::ScriptDiagnostic* boom = f.hook.find("csharp:exception");
    CYBRYD_CHECK(boom != nullptr && boom->message.find("kaboom") != std::string::npos && boom->line == 6);
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "ok")) == 1); // the script survives an exception
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(s.value(), "say").ok());
    CYBRYD_CHECK(f.hook.find("csharp:log") != nullptr && f.hook.mentions("hello from C#"));
    f.hook.clear();
    const Result<Variant> refused = f.invoke(s.value(), "refuse");
    CYBRYD_CHECK(refused.failed() && refused.status().code() == ErrorCode::Cancelled);
    CYBRYD_CHECK(f.hook.find("csharp:fail") != nullptr && f.hook.mentions("refused by the script"));
    const Result<Variant> joined =
        f.invoke(s.value(), "concat", {Variant::fromOwnedString("ab"), Variant::fromOwnedString("cd")});
    CYBRYD_CHECK(joined.ok() && joined.value().asStringView().value_or("") == "ab+cd");
    const Result<Variant> defaulted = f.invoke(s.value(), "concat", {Variant::fromOwnedString("x")});
    CYBRYD_CHECK(defaulted.ok() && defaulted.value().asStringView().value_or("") == "x+?");
    CYBRYD_CHECK(f.invoke(s.value(), "concat", {Variant(i64{3})}).failed()); // wrong type
    CYBRYD_CHECK(f.invoke(s.value(), "concat").failed());                     // missing argument
    Counter c{};
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "caught", {Variant::fromPtr(&c)})) ==
                 static_cast<i64>(ErrorCode::PermissionDenied));
    const Result<Variant> uncaught = f.invoke(s.value(), "uncaught", {Variant::fromPtr(&c)});
    CYBRYD_CHECK(uncaught.failed() && uncaught.status().code() == ErrorCode::PermissionDenied);
    const Result<Variant> sum = f.invoke(s.value(), "sum", {Variant(0.5), Variant(0.25), Variant(i64{2}), Variant(true)});
    CYBRYD_CHECK(sum.ok() && sum.value().asF64().value_or(0) == 1002.75);
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "renamed")) == 5);
    CYBRYD_CHECK(f.invoke(s.value(), "Original").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.invoke(s.value(), "hidden").status().code() == ErrorCode::NotFound);

    // Two exports with one name refuse the script.
    f.hook.clear();
    auto twice = f.load(conformance::kFullProfile, "tests/twice.cs",
                        "public static class A { public static int f() => 1; }\n"
                        "public static class B { public static int f() => 2; }\n");
    CYBRYD_CHECK(twice.failed() && f.hook.find("csharp:export") != nullptr);
}

// The checkpoints of the limits change nothing a script can see: what the forms of C# do, the place of its errors.
CYBRYD_TEST(CSharp_Checkpoints) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = *readSource("forms");
    auto s = f.load(conformance::kFullProfile, "tests/forms.cs", source);
    CYBRYD_REQUIRE(s.ok());
    CYBRYD_CHECK(f.hook.find("csharp:checkpoints") == nullptr); // "the checkpoints do not fit in this script"
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "check")) == 0);

    const auto place = [&](std::string_view what) { // line and column, from 1
        const usize at = source.find(what);
        const usize start = source.rfind('\n', at) + 1;
        return std::pair(static_cast<u32>(std::ranges::count(std::string_view(source).substr(0, at), '\n') + 1),
                         static_cast<u32>(at - start + 1));
    };
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(s.value(), "fail", {Variant(i64{3})}).failed());
    const cysigyr::ScriptDiagnostic* d = f.hook.find("csharp:exception");
    CYBRYD_CHECK(d != nullptr && std::pair(d->line, d->column) == place("throw new InvalidOperationException(\"here\")"));

    // An assembly of another compiler (CyBryd's own) has no checkpoint: it says so.
    std::ifstream file(std::string(CYBRYD_TEST_CSHARP_DIR) + "/CyBryd.Compiler.dll", std::ios::binary);
    std::ostringstream image;
    image << file.rdbuf();
    if (file) {
        f.hook.clear();
        CYBRYD_CHECK(f.load(conformance::kFullProfile, "tests/foreign.dll", image.str(),
                            cysigyr::ScriptSourceKind::PrecompiledBytecode).ok());
        CYBRYD_CHECK(f.hook.find("csharp:checkpoints") != nullptr);
    }
}

CYBRYD_TEST(CSharp_HotReloadAndUnload) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    auto s = f.load(conformance::kFullProfile, "tests/hot_reload.cs", *readSource("hot_reload"));
    CYBRYD_REQUIRE(s.ok());
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "version")) == 1);
    const std::string broken = "public static class Script { public static int version() => ; }";
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = "tests/hot_reload.cs";
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(broken.data()), broken.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    r.context = f.host.contextOf(conformance::kFullProfile).value();
    CYBRYD_CHECK(f.host.scriptHost().hotReloadScript(s.value(), r).failed());
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "version")) == 1); // the old version keeps running

    // Many loads and unloads: each script's context is collectible, objects and callables are released.
    const std::string source = *readSource("callable_invalidated");
    for (int i = 0; i < 20; ++i) {
        Counter c{};
        auto t = f.load(conformance::kFullProfile, "tests/loop.cs", source);
        CYBRYD_REQUIRE(t.ok());
        CYBRYD_CHECK(f.invoke(t.value(), "arm", {Variant::fromPtr(&c)}).ok());
        CYBRYD_CHECK(c.fire() == 2 * c.value);
        CYBRYD_CHECK(f.host.scriptHost().unloadScript(t.value()).ok());
        CYBRYD_CHECK(c.fire() == -1);
    }
    f.host.tick(0.0f);
}

CYBRYD_TEST(CSharp_GuestBindings) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    CodegenOptions options;
    options.name = "conf_bindings";
    const Result<CodegenOutput> out = f.host.generate(csharp::kGuestTarget, conformance::kFullProfile, options);
    CYBRYD_REQUIRE(out.ok());
    CYBRYD_REQUIRE(out.value().files.size() == 1);
    const std::string& cs = out.value().files[0].content;
    CYBRYD_CHECK(out.value().files[0].path == "conf_bindings.cs");
    const auto has = [&](std::string_view part) { return cs.find(part) != std::string::npos; };
    CYBRYD_CHECK(has("namespace ConfBindings;"));
    CYBRYD_CHECK(has("public readonly struct Counter : IEquatable<Counter>"));
    CYBRYD_CHECK(has("public enum Mode : long"));
    CYBRYD_CHECK(has("public static class Math"));
    CYBRYD_CHECK(has("public long ConnectChanged(Delegate listener)"));

    // The bindings compile with a script that uses them.
    const std::string script = cs + R"(
public static class Script
{
    public static long main(CyObject obj)
    {
        var c = new Counter(obj);
        c.value = c.value + 1;
        c.add(10, 2);
        var made = Counter.New();
        made.add(3, 1);
        long cycled = (long)Mode.Run;
        Func<int, int> twice = x => x * 2;
        return c.value * 1000 + Math.add(40, 2) + made.value * 100 + cycled * 10000 + c.apply(twice) * 1000000;
    }
}
)";
    auto s = f.load(conformance::kFullProfile, "tests/bindings.cs", script);
    if (s.failed()) {
        std::printf("%s\n", script.c_str());
    }
    CYBRYD_REQUIRE(s.ok());
    Counter c{};
    c.value = 4;
    // value 4 -> 5 -> 5 + 10 * 2 = 25; apply(twice) = 50; Mode.Run = 2
    CYBRYD_CHECK(asInt(f.invoke(s.value(), "main", {Variant::fromPtr(&c)})) ==
                 25 * 1000 + 42 + 3 * 100 + 2 * 10000 + 50 * 1000000);
    CYBRYD_CHECK(c.value == 25);
}

/// Not a pass/fail check: ns per call from C++ into C#, and from C# into C++.
CYBRYD_TEST(CSharp_Benchmark) {
    CYBRYD_REQUIRE(available());
    CSharpHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = R"(using CyBryd;
public static class Script
{
    public static long compute(long n) { long s = 0; for (long i = 0; i < n; ++i) s += i ^ (s >> 3); return s; }
    public static long calls(long n)
    {
        CyRef add = Cy.Method(Cy.Type("Math"), "add");
        long s = 0;
        for (long i = 0; i < n; ++i) s = Cy.CallStatic(add, s, 1).AsLong();
        return s;
    }
    public static long nothing() => 0;
}
)";
    // No time budget: the measured calls run long on purpose, and slower on a loaded machine.
    ApiProfileDesc bench{};
    bench.name = "cs.bench";
    bench.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
    bench.limits = cysigyr::ScriptLimits::trustedGameplay();
    bench.limits.maxExecutionTimeUs = 0;
    CYBRYD_REQUIRE(f.host.defineProfile(std::move(bench)).ok());
    auto s = f.load("cs.bench", "tests/bench.cs", source);
    CYBRYD_REQUIRE(s.ok());
    const auto time = [&](std::string_view name, i64 n, i64 repeat) {
        const auto start = std::chrono::steady_clock::now();
        for (i64 r = 0; r < repeat; ++r) {
            const Result<Variant> result = n != 0 ? f.invoke(s.value(), name, {Variant(n)}) : f.invoke(s.value(), name);
            CYBRYD_CHECK(result.ok());
        }
        const auto ns = std::chrono::duration<f64, std::nano>(std::chrono::steady_clock::now() - start).count();
        return ns / static_cast<f64>(std::max<i64>(n, 1) * repeat);
    };
    (void)time("compute", 1000, 1); // JIT warm-up
    (void)time("calls", 1000, 1);
    (void)time("nothing", 0, 100);
    const f64 compute = time("compute", 1'000'000, 1);
    const f64 calls = time("calls", 100'000, 1);
    const f64 into = time("nothing", 0, 20'000);
    std::printf("  C# loop %6.2f ns/iter   C# -> C++ %7.1f ns/call   C++ -> C# %7.1f ns/call\n", compute, calls, into);
}

// The .NET installation named with forward slashes, as a host that writes portable paths names it: CoreCLR starts
// (on Windows it did not: E_INVALIDARG, no load_assembly delegate). .NET starts once per process, so this case runs in
// a process of its own (its own ctest test, with CYBRYD_TEST_FILTER naming it) and is skipped in the others.
CYBRYD_TEST(CSharp_RootWithForwardSlashes) {
#ifndef CYBRYD_TEST_DOTNET_ROOT
    std::printf("  skipped: the .NET installation is not known to this build\n");
#else
    if (cybryd::test::testFilter() != "CSharp_RootWithForwardSlashes") {
        std::printf("  skipped: runs in a process of its own\n");
        return;
    }
    std::string root = CYBRYD_TEST_DOTNET_ROOT;
    for (char& c : root) {
        if (c == '\\') {
            c = '/';
        }
    }
    std::printf("  dotnetRoot = %s\n", root.c_str());
    csharp::CSharpRuntimeOptions options;
    options.dotnetRoot = root;
    cysigyr::TypeRegistry reg;
    BrydHost host;
    RecordingHook hook;
    CYBRYD_REQUIRE(host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
                   host.registerRuntime(csharp::createCSharpRuntime(options)).ok());
    host.scriptHost().setDebugHook(&hook);
    const std::string source = "public static class Script { public static int main() => 42; }";
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = "tests/root.cs";
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    const auto loaded = host.loadScript(conformance::kFullProfile, r, csharp::kRuntimeName);
    if (loaded.failed()) {
        std::printf("  load: %s\n", loaded.status().message()); // the diagnostics are printed by the hook
    }
    CYBRYD_REQUIRE(loaded.ok());
    const auto r42 = host.scriptHost().invokeExport(loaded.value(), "main", cysokl::Span<const Variant>());
    CYBRYD_CHECK(r42.ok() && r42.value().extract<i64>().valueOr(0) == 42);
    host.scriptHost().setDebugHook(nullptr);
    host.shutdown();
#endif
}

int main() { return cybryd::test::runAll("cybryd_csharp_tests"); }
