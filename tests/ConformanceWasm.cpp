// CyBryd - tests/ConformanceWasm.cpp
// The Wasm runtime, once per engine of the build: the conformance suite (modules compiled from
// tests/conformance/wasm/*.c), the P4 acceptance (C and Rust modules calling cy.math through the generated guest
// bindings, checked against the same calls made natively), then the loader, traps, messages, strings, memory and
// time limits, hot reload and the validator.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/wasm/WasmRuntime.h"

#include "wasm/CyMath.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#ifndef CYBRYD_WASM_MODULE_DIR
#error "CYBRYD_WASM_MODULE_DIR must name the directory of the compiled test modules"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

std::optional<std::string> readModule(std::string_view name) {
    std::ifstream file(std::string(CYBRYD_WASM_MODULE_DIR) + "/" + std::string(name) + ".wasm", std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

class WasmLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return wasm::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return wasm::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        return readModule(caseId);
    }
};

class RecordingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        codes.push_back(d.code);
        messages.push_back(d.message);
        std::printf("  [diag] %s: %s (%s)\n", d.virtualPath.c_str(), d.message.c_str(), d.code.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view reason) noexcept override {
        ++limits;
        std::printf("  [limit] %.*s\n", static_cast<int>(reason.size()), reason.data());
    }

    [[nodiscard]] bool has(std::string_view code) const {
        for (const std::string& c : codes) {
            if (c == code) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] bool mentions(std::string_view text) const {
        for (const std::string& m : messages) {
            if (m.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
    void clear() {
        codes.clear();
        messages.clear();
        limits = 0;
    }

    std::vector<std::string> codes;
    std::vector<std::string> messages;
    int limits = 0;
};

struct WasmHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    RecordingHook hook;
    bool ok = false;

    explicit WasmHost(std::string_view engine) {
        wasm::WasmRuntimeOptions options;
        options.engine = std::string(engine);
        auto runtime = wasm::createWasmRuntime(options);
        ok = runtime.ok() && host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             cymath::install(host).ok() && host.registerRuntime(std::move(runtime).value()).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~WasmHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view module) {
        const std::optional<std::string> bytes = readModule(module);
        if (!bytes) {
            return Status(ErrorCode::NotFound, "No such test module");
        }
        return loadBytes(profile, "tests/" + std::string(module) + ".wasm", *bytes);
    }

    Result<cysigyr::HostScriptHandle> loadBytes(std::string_view profile, const std::string& path,
                                                const std::string& bytes) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
        r.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        return host.loadScript(profile, r, wasm::kRuntimeName);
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

f64 asFloat(const Result<Variant>& r) {
    if (r.failed()) {
        return -999999.0;
    }
    return r.value().extract<f64>().valueOr(-999998.0);
}

bool near(f64 a, f64 b, f64 eps = 1e-6) { return std::abs(a - b) <= eps; }

std::vector<std::string_view> engines() {
    std::vector<std::string_view> list = wasm::availableEngines();
    std::printf("  engines:");
    for (const std::string_view e : list) {
        std::printf(" %.*s", static_cast<int>(e.size()), e.data());
    }
    std::printf("\n");
    return list;
}

/// The acceptance module `module` (math_c or math_rust) on one engine.
void checkCyMath(std::string_view engine, std::string_view module) {
    std::printf("  -- %.*s on %.*s\n", static_cast<int>(module.size()), module.data(), static_cast<int>(engine.size()),
                engine.data());
    WasmHost f(engine);
    CYBRYD_REQUIRE(f.ok);
    f.host.tick(0.0f);
    const usize baseline = f.host.objects().liveCount();
    auto loaded = f.load(cymath::kProfile, module);
    CYBRYD_REQUIRE(loaded.ok());
    const cysigyr::HostScriptHandle h = loaded.value();

    using cymath::VecMath;
    const cysigyr::Vec3f a{1.0f, 2.0f, 3.0f};
    const cysigyr::Vec3f b{4.0f, 5.0f, 6.0f};
    CYBRYD_CHECK(asFloat(f.invoke(h, "dot")) == static_cast<f64>(VecMath::dot(a, b)));
    CYBRYD_CHECK(asFloat(f.invoke(h, "cross_length")) == static_cast<f64>(VecMath::length(VecMath::cross(a, b))));

    // The same steps natively, on a reference transform.
    const cysigyr::Quatf quarter{0.0f, 0.0f, 0.70710678f, 0.70710678f};
    cymath::Transform expected;
    expected.scale = 2.0f;
    expected.translate({1.0f, 2.0f, 3.0f});
    expected.rotation = quarter;
    const cysigyr::Vec3f n = VecMath::normalize(expected.apply({1.0f, 0.0f, 0.0f}));
    const f32 pipeline = VecMath::dot(n, VecMath::axis(cymath::Axis::Y)) + static_cast<f32>(VecMath::clampi(7, 0, 5)) +
                         VecMath::lerp(0.0f, 10.0f, 0.25f) + expected.position.z;
    cymath::Transform t;
    const Result<Variant> got = f.invoke(h, "pipeline", {Variant::fromPtr(&t)});
    CYBRYD_CHECK(got.ok());
    CYBRYD_CHECK(near(asFloat(got), static_cast<f64>(pipeline)));
    CYBRYD_CHECK(t.position == expected.position && t.rotation == expected.rotation && t.scale == expected.scale);

    CYBRYD_CHECK(asFloat(f.invoke(h, "distance")) == 5.0);
    CYBRYD_CHECK(asInt(f.invoke(h, "fresh")) == 1);
    const Result<Variant> rotated = f.invoke(h, "rotated");
    CYBRYD_CHECK(rotated.ok());
    if (rotated.ok()) {
        const std::optional<cysigyr::Vec3f> r = rotated.value().tryGet<cysigyr::Vec3f>();
        const cysigyr::Vec3f want = VecMath::rotate(quarter, VecMath::axis(cymath::Axis::X));
        CYBRYD_CHECK(r.has_value() && *r == want);
    }

    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h).ok());
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == baseline);
}

} // namespace

CYBRYD_TEST(Wasm_Engines) {
    const std::vector<std::string_view> list = engines();
    CYBRYD_CHECK(!list.empty());
    wasm::WasmRuntimeOptions options;
    options.engine = "no-such-engine";
    const auto runtime = wasm::createWasmRuntime(options);
    CYBRYD_CHECK(runtime.failed() && runtime.status().code() == ErrorCode::NotFound);
    const auto byDefault = wasm::createWasmRuntime();
    CYBRYD_REQUIRE(byDefault.ok());
    CYBRYD_CHECK(byDefault.value()->runtimeName() == wasm::kRuntimeName);
}

CYBRYD_TEST(Wasm_Conformance) {
    for (const std::string_view engine : engines()) {
        std::printf("  -- conformance on %.*s\n", static_cast<int>(engine.size()), engine.data());
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        const WasmLanguage language;
        const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
        std::printf("%s", report.toString().c_str());
        CYBRYD_CHECK(report.allPassed());
        CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
        f.host.tick(0.0f);
        CYBRYD_CHECK(f.host.objects().liveCount() == 0);
        CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
    }
}

CYBRYD_TEST(Wasm_CyMath_C) {
    for (const std::string_view engine : engines()) {
        checkCyMath(engine, "math_c");
    }
}

CYBRYD_TEST(Wasm_CyMath_Rust) {
#if CYBRYD_WASM_HAVE_RUST
    for (const std::string_view engine : engines()) {
        checkCyMath(engine, "math_rust");
    }
#else
    std::printf("  skipped: no Rust toolchain for wasm32 in this build\n");
#endif
}

CYBRYD_TEST(Wasm_GuestBindings) {
    WasmHost f(wasm::availableEngines().front());
    CYBRYD_REQUIRE(f.ok);
    CodegenOptions options;
    options.name = "cy_math";
    const Result<CodegenOutput> out = f.host.generate(wasm::kGuestTarget, cymath::kProfile, options);
    CYBRYD_REQUIRE(out.ok());
    CYBRYD_REQUIRE(out.value().files.size() == 2);
    const std::string& c = out.value().files[0].content;
    const std::string& rust = out.value().files[1].content;
    CYBRYD_CHECK(out.value().files[0].path == "cy_math.h" && out.value().files[1].path == "cy_math.rs");
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    CYBRYD_CHECK(has(c, "static inline float VecMath_dot(cy_vec3 a, cy_vec3 b)"));
    CYBRYD_CHECK(has(c, "static inline cy_object Transform_new(void)"));
    CYBRYD_CHECK(has(c, "static inline void Transform_set_scale(cy_object self, float value)"));
    CYBRYD_CHECK(has(c, "#define Axis_Z INT64_C(2)"));
    CYBRYD_CHECK(has(rust, "pub mod VecMath {"));
    CYBRYD_CHECK(has(rust, "pub fn dot(a: cybryd::Vec3, b: cybryd::Vec3) -> f32"));
    CYBRYD_CHECK(has(rust, "pub const Z: i64 = 2;"));
    CYBRYD_CHECK(out.value().notes.empty());

    // The conformance profile: callables and string results have no typed wrapper and are listed.
    const Result<CodegenOutput> conf = f.host.generate(wasm::kGuestTarget, conformance::kFullProfile);
    CYBRYD_REQUIRE(conf.ok());
    bool applyListed = false;
    for (const std::string& note : conf.value().notes) {
        applyListed = applyListed || note.find("Counter.apply") != std::string::npos;
    }
    CYBRYD_CHECK(applyListed);
    CYBRYD_CHECK(has(conf.value().files[0].content, "Counter_connect_changed"));
}

CYBRYD_TEST(Wasm_Loader) {
    for (const std::string_view engine : engines()) {
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        auto badAbi = f.load(conformance::kFullProfile, "case_bad_abi");
        CYBRYD_CHECK(badAbi.failed() && badAbi.status().code() == ErrorCode::VersionMismatch);
        CYBRYD_CHECK(f.hook.has("wasm:abi"));
        f.hook.clear();
        auto foreign = f.load(conformance::kFullProfile, "case_foreign_import");
        CYBRYD_CHECK(foreign.failed() && foreign.status().code() == ErrorCode::InvalidData);
        CYBRYD_CHECK(f.hook.has("wasm:link"));
        f.hook.clear();
        auto garbage = f.loadBytes(conformance::kFullProfile, "tests/garbage.wasm", std::string("not a module"));
        CYBRYD_CHECK(garbage.failed() && garbage.status().code() == ErrorCode::InvalidData);
        CYBRYD_CHECK(f.hook.has("wasm:parse"));
        f.hook.clear();
        // A truncated module: the header is right, the engine refuses the rest.
        std::optional<std::string> bytes = readModule("load_and_invoke");
        CYBRYD_REQUIRE(bytes.has_value());
        bytes->resize(bytes->size() - 3);
        auto truncated = f.loadBytes(conformance::kFullProfile, "tests/truncated.wasm", *bytes);
        CYBRYD_CHECK(truncated.failed() && truncated.status().code() == ErrorCode::InvalidData);
        CYBRYD_CHECK(!f.hook.codes.empty());
    }
}

CYBRYD_TEST(Wasm_TrapsMessagesStrings) {
    for (const std::string_view engine : engines()) {
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        auto trap = f.load(conformance::kFullProfile, "case_trap");
        CYBRYD_REQUIRE(trap.ok());
        CYBRYD_CHECK(f.invoke(trap.value(), "boom").failed());
        CYBRYD_CHECK(f.hook.has("wasm:trap"));
        CYBRYD_CHECK(asInt(f.invoke(trap.value(), "ok")) == 1); // the instance survives a trap

        auto messages = f.load(conformance::kFullProfile, "case_messages");
        CYBRYD_REQUIRE(messages.ok());
        f.hook.clear();
        CYBRYD_CHECK(f.invoke(messages.value(), "say").ok());
        CYBRYD_CHECK(f.hook.has("wasm:log") && f.hook.mentions("hello from wasm"));
        f.hook.clear();
        CYBRYD_CHECK(f.invoke(messages.value(), "refuse").failed());
        CYBRYD_CHECK(f.hook.has("wasm:fail") && f.hook.mentions("refused by the guest"));
        const Result<Variant> joined =
            f.invoke(messages.value(), "concat", {Variant::fromOwnedString("ab"), Variant::fromOwnedString("cd")});
        CYBRYD_CHECK(joined.ok() && joined.value().asStringView().value_or("") == "ab+cd");
        CYBRYD_CHECK(f.invoke(messages.value(), "concat", {Variant(i64{3})}).ok());
    }
}

// A module built from C or Rust keeps a stack in its linear memory; a trap leaves the frames of the functions it ended
// there, and the host takes them back.
CYBRYD_TEST(Wasm_TrapsGiveTheStackBack) {
    for (const std::string_view engine : engines()) {
        for (const std::string_view module : {"case_stack", "case_stack_stripped"}) {
            WasmHost f(engine);
            CYBRYD_REQUIRE(f.ok);
            auto h = f.load(conformance::kFullProfile, module);
            CYBRYD_REQUIRE(h.ok());
            for (int i = 0; i < 100; ++i) {
                CYBRYD_CHECK(f.invoke(h.value(), "crash").failed());
            }
            CYBRYD_CHECK(asInt(f.invoke(h.value(), "steady")) == 1023);
        }
    }
}

CYBRYD_TEST(Wasm_MemoryLimit) {
    for (const std::string_view engine : engines()) {
        std::printf("  -- %.*s\n", static_cast<int>(engine.size()), engine.data());
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        // conf.sandbox: 16 MiB (256 pages); conf.full: 128 MiB.
        auto sandboxed = f.load(conformance::kSandboxProfile, "case_grow");
        CYBRYD_REQUIRE(sandboxed.ok());
        CYBRYD_CHECK(asInt(f.invoke(sandboxed.value(), "grow", {Variant(i64{300})})) == -1);
        CYBRYD_CHECK(asInt(f.invoke(sandboxed.value(), "grow", {Variant(i64{10})})) > 0);
        auto full = f.load(conformance::kFullProfile, "case_grow");
        CYBRYD_REQUIRE(full.ok());
        CYBRYD_CHECK(asInt(f.invoke(full.value(), "grow", {Variant(i64{300})})) > 0);
    }
}

CYBRYD_TEST(Wasm_InstructionBudget) {
    for (const std::string_view engine : engines()) {
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        auto spin = f.load(conformance::kSandboxProfile, "context_limits");
        CYBRYD_REQUIRE(spin.ok());
        const Result<Variant> r = f.invoke(spin.value(), "spin");
        CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::Timeout);
        CYBRYD_CHECK(f.hook.limits > 0 && f.hook.has("wasm:limit"));
        // The next call gets a fresh budget.
        auto other = f.load(conformance::kSandboxProfile, "load_and_invoke");
        CYBRYD_REQUIRE(other.ok());
        CYBRYD_CHECK(asInt(f.invoke(other.value(), "main")) == 42);
    }
}

CYBRYD_TEST(Wasm_HotReloadKeepsOldVersionOnFailure) {
    for (const std::string_view engine : engines()) {
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        auto s = f.load(conformance::kFullProfile, "hot_reload");
        CYBRYD_REQUIRE(s.ok());
        CYBRYD_CHECK(asInt(f.invoke(s.value(), "version")) == 1);
        const std::string garbage = "still not a module";
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = "tests/hot_reload.wasm";
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(garbage.data()), garbage.size());
        r.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        r.context = f.host.contextOf(conformance::kFullProfile).value();
        CYBRYD_CHECK(f.host.scriptHost().hotReloadScript(s.value(), r).failed());
        CYBRYD_CHECK(asInt(f.invoke(s.value(), "version")) == 1);
    }
}

CYBRYD_TEST(Wasm_Validator) {
    WasmHost f(wasm::availableEngines().front());
    CYBRYD_REQUIRE(f.ok);
    const auto compile = [&](std::string_view module) -> Result<CompileOutput> {
        const std::optional<std::string> bytes = readModule(module);
        if (!bytes) {
            return Status(ErrorCode::NotFound, "No such test module");
        }
        const std::string path = "tests/" + std::string(module) + ".wasm"; // virtualPath is a view
        CompileInput input{};
        input.virtualPath = path;
        input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(bytes->data()), bytes->size());
        input.context = f.host.contextOf(cymath::kProfile).value();
        return f.host.compile(wasm::kRuntimeName, input);
    };
    const Result<CompileOutput> good = compile("math_c");
    CYBRYD_REQUIRE(good.ok());
    CYBRYD_CHECK(!good.value().hasErrors());
    CYBRYD_CHECK(good.value().artifact.size() == readModule("math_c")->size());
    // The validator checks without running code: imports, exports, the engine's validation (not cy_abi_version).
    const Result<CompileOutput> bad = compile("case_foreign_import");
    CYBRYD_CHECK(bad.ok() && bad.value().hasErrors());
}

/// Not a pass/fail check: ns per loop iteration of guest code, and per call into C++, for each engine.
CYBRYD_TEST(Wasm_Benchmark) {
    for (const std::string_view engine : engines()) {
        WasmHost f(engine);
        CYBRYD_REQUIRE(f.ok);
        // No limits: timings must not depend on the budget (sanitizer builds are much slower).
        ApiProfileDesc bench{};
        bench.name = "bench";
        bench.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
        bench.limits = cysigyr::ScriptLimits::unlimited();
        CYBRYD_REQUIRE(f.host.defineProfile(std::move(bench)).ok());
        auto s = f.load("bench", "case_bench");
        CYBRYD_REQUIRE(s.ok());
        const auto time = [&](std::string_view name, i64 n) {
            const auto start = std::chrono::steady_clock::now();
            const Result<Variant> r = f.invoke(s.value(), name, {Variant(n)});
            const auto ns = std::chrono::duration<f64, std::nano>(std::chrono::steady_clock::now() - start).count();
            CYBRYD_CHECK(r.ok());
            return ns / static_cast<f64>(n);
        };
        (void)time("compute", 1000); // warm-up (Wasmtime compiles lazily)
        const f64 compute = time("compute", 1'000'000);
        const f64 calls = time("calls", 100'000);
        std::printf("  %-9.*s guest loop %6.2f ns/iter   host call %7.1f ns/call\n", static_cast<int>(engine.size()),
                    engine.data(), compute, calls);
    }
}

int main() { return cybryd::test::runAll("cybryd_wasm_tests"); }
