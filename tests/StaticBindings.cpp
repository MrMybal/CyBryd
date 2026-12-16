// CyBryd - tests/StaticBindings.cpp
// Static bindings generated at build time by cybrydc_conformance (cybryd_add_static_bindings, conf_static.h):
//   - they match the fixtures' metadata and attach to the expected members;
//   - the conformance suite passes with them, for every runtime of the build;
//   - scripts get the same results and the same errors with and without them;
//   - runtimes really take them (a hand-made binding with a visible effect);
//   - the gain, measured per call kind and runtime (printed).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "conf_static.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

using namespace cybryd;
using conformance::Body;
using conformance::Counter;
using conformance::DerivedCounter;

namespace {

constexpr std::string_view kBenchProfile = "bench";

struct Runtime {
    std::string_view name;
    std::string_view extension;
    const char* dir;
};

const std::vector<Runtime>& runtimes() {
    static const std::vector<Runtime> list = {
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
        {luau::kRuntimeName, luau::kExtension, CYBRYD_LUAU_CONFORMANCE_DIR},
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
        {angelscript::kRuntimeName, angelscript::kExtension, CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR},
#endif
    };
    return list;
}

class FileLanguage final : public conformance::IConformanceLanguage {
public:
    explicit FileLanguage(const Runtime& rt) : rt_(rt) {}
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return rt_.name; }
    [[nodiscard]] std::string_view extension() const noexcept override { return rt_.extension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        std::ifstream file(std::string(rt_.dir) + "/" + std::string(caseId) + std::string(rt_.extension), std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

private:
    Runtime rt_;
};

/// A host with the fixtures and every runtime; `fast`: with the generated static bindings.
struct Host {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;

    explicit Host(bool fast) {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() && registerEnabledRuntimes(host).ok();
        ApiProfileDesc bench;
        bench.name = std::string(kBenchProfile);
        bench.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}, {"conf.extra", *ApiVersionRange::parse("^1.0")}};
        bench.limits = cysigyr::ScriptLimits::unlimited();
        ok = ok && host.defineProfile(std::move(bench)).ok();
        if (fast) {
            ok = ok && conf_static_register(host).ok();
        }
    }
    ~Host() { host.shutdown(); }

    Result<cysigyr::HostScriptHandle> load(const Runtime& rt, const std::string& source,
                                           std::string_view profile = conformance::kFullProfile) {
        cysigyr::ScriptLoadRequest r{};
        const std::string path = "static/test" + std::string(rt.extension);
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        return host.loadScript(profile, r, rt.name);
    }

    Result<Variant> call(cysigyr::HostScriptHandle script, std::string_view fn, std::initializer_list<Variant> args) {
        const std::vector<Variant> list(args);
        return host.scriptHost().invokeExport(script, fn, cysokl::Span<const Variant>(list.data(), list.size()));
    }
};

std::string equivalenceScript(std::string_view runtime) {
    if (runtime == "luau") {
        return R"(
function run(c, d, b)
    local acc = 0
    for i = 1, 50 do
        acc = acc + c:add(i) + c:add(i, 2)
    end
    c.value = 5
    acc = acc + c.value + c.id
    acc = acc + Math.add(3, 4) + Math.lerp(0, 10, 0.25) + Extra.ping()
    d:add(21)
    acc = acc + d:doubleValue() + d.value
    b.position = vector.create(1, 2, 3)
    local o = b:offset(vector.create(0.5, 0.25, 0.125))
    acc = acc + o.x + o.y + o.z + b.position.z
    b.mode = Mode.Walk
    acc = acc + b:cycle() + b.mode
    b.size = Vec2.new(3, 4)
    acc = acc + b.size.x * b.size.y
    b.world = DVec3.new(1e12, 0.5, 0.25)
    acc = acc + b.world.y + (b.world.x - 1e12)
    b.color = Vec4.new(1, 2, 3, 4)
    acc = acc + b.color.w
    b.rotation = Quat.new(0, 0, 0.6, 0.8)
    acc = acc + b.rotation.z
    return acc
end
function fractional(c) return c:add(2.5) end
function huge(c) return c:add(3e9) end
function text(c) return c:add("x") end
function boolean(c) return c:add(true) end
function readOnly(c) c.id = 3 end
function tooMany(c) return c:add(1, 2, 3) end
function tooFew(c) return c:add() end
function fractionalField(c) c.value = 1.5 return c.value end
function negativeMode(b) b.mode = -1 return b.mode end
function staticOnObject(c) return Counter.add(c, 4) end
)";
    }
    return R"(
double run(Counter@ c, DerivedCounter@ d, Body@ b) {
    double acc = 0;
    for (int i = 1; i <= 50; i++) acc += c.add(i) + c.add(i, 2);
    c.value = 5;
    acc += c.value + c.id;
    acc += Math::add(3, 4) + Math::lerp(0, 10, 0.25f) + Extra::ping();
    d.add(21);
    acc += d.doubleValue() + d.value;
    b.position = Vec3(1, 2, 3);
    Vec3 o = b.offset(Vec3(0.5f, 0.25f, 0.125f));
    acc += o.x + o.y + o.z + b.position.z;
    b.mode = Mode::Walk;
    acc += int(b.cycle()) + int(b.mode);
    b.size = Vec2(3, 4);
    acc += b.size.x * b.size.y;
    b.world = DVec3(1e12, 0.5, 0.25);
    acc += b.world.y + (b.world.x - 1e12);
    b.color = Vec4(1, 2, 3, 4);
    acc += b.color.w;
    b.rotation = Quat(0, 0, 0.6f, 0.8f);
    acc += b.rotation.z;
    return acc;
}
int negativeMode(Body@ b) { b.mode = Mode(-1); return int(b.mode); }
int nullObject() { Counter@ c = null; return c.add(1); }
)";
}

std::string benchScript(std::string_view runtime) {
    if (runtime == "luau") {
        return R"(
function loop(n) local s = 0 for i = 1, n do s = s + i end return s end
function method(c, n) for i = 1, n do c:add(1) end return c.value end
function statics(n) local s = 0 for i = 1, n do s = s + Math.add(i, 1) end return s end
function field(c, n) local s = 0 for i = 1, n do s = s + c.value end return s end
function vec(b, n) local v = vector.create(0, 0, 0) for i = 1, n do v = b:offset(v) end return v.x end
)";
    }
    return R"(
int64 loop(int n) { int64 s = 0; for (int i = 0; i < n; i++) s += i; return s; }
int method(Counter@ c, int n) { for (int i = 0; i < n; i++) c.add(1); return c.value; }
int64 statics(int n) { int64 s = 0; for (int i = 0; i < n; i++) s += Math::add(i, 1); return s; }
int64 field(Counter@ c, int n) { int64 s = 0; for (int i = 0; i < n; i++) s += c.value; return s; }
float vec(Body@ b, int n) { Vec3 v(0, 0, 0); for (int i = 0; i < n; i++) v = b.offset(v); return v.x; }
)";
}

/// Same outcome: both failed with the same code, or both succeeded with equal values.
bool sameOutcome(const Result<Variant>& a, const Result<Variant>& b) {
    if (a.ok() != b.ok()) {
        return false;
    }
    if (!a.ok()) {
        return a.status().code() == b.status().code();
    }
    const auto x = a.value().asF64();
    const auto y = b.value().asF64();
    if (x || y) {
        return x && y && *x == *y;
    }
    return a.value().kind() == b.value().kind();
}

std::string describe(const Result<Variant>& r) {
    if (r.ok()) {
        const auto v = r.value().asF64();
        return v ? std::to_string(*v) : std::string("(value)");
    }
    return std::string("error ") + cysokl::toString(r.status().code());
}

} // namespace

CYBRYD_TEST(Static_Registered) {
    Host h(true);
    CYBRYD_REQUIRE(h.ok);
    std::printf("  %zu generated bindings\n", conf_static_bindings().size());
    auto surface = h.host.surface(*h.host.contextOf(conformance::kFullProfile));
    CYBRYD_REQUIRE(surface.ok());
    const ApiSurface& s = *surface.value();
    CYBRYD_CHECK(s.staticMismatches().empty());
    std::printf("  %zu members of conf.full use them\n", s.staticBindingCount());
    const ExposedType* counter = s.findType("Counter");
    const ExposedType* body = s.findType("Body");
    const ExposedType* math = s.findType("Math");
    CYBRYD_REQUIRE(counter != nullptr && body != nullptr && math != nullptr);
    CYBRYD_CHECK(s.findMethod(*counter, "add")->fast != nullptr);
    CYBRYD_CHECK(s.findMethod(*counter, "fire")->fast != nullptr);
    CYBRYD_CHECK(s.findMethod(*counter, "apply")->fast == nullptr);
    CYBRYD_CHECK(s.findMethod(*math, "lerp")->fast != nullptr);
    CYBRYD_CHECK(s.findField(*counter, "value")->fastGet != nullptr && s.findField(*counter, "value")->fastSet != nullptr);
    CYBRYD_CHECK(s.findField(*counter, "id")->fastGet != nullptr && s.findField(*counter, "id")->fastSet == nullptr);
    CYBRYD_CHECK(s.findField(*body, "world")->fastSet != nullptr);
    CYBRYD_CHECK(s.findField(*body, "tag")->fastGet == nullptr);
    // Unregistering brings the dynamic path back (the surface is rebuilt).
    conf_static_unregister(h.host);
    auto rebuilt = h.host.surface(*h.host.contextOf(conformance::kFullProfile));
    CYBRYD_REQUIRE(rebuilt.ok());
    CYBRYD_CHECK(rebuilt.value()->staticBindingCount() == 0);
}

// A method that refuses (cysokl::Result<T> / cysokl::Status, CySigyr 0.2.2) has a static binding too: the generated
// function gives back the value, or the method's failure as its Status.
CYBRYD_TEST(Static_MethodRefusal) {
    Host h(true);
    CYBRYD_REQUIRE(h.ok);
    auto surface = h.host.surface(*h.host.contextOf(conformance::kFullProfile));
    CYBRYD_REQUIRE(surface.ok());
    const ApiSurface& s = *surface.value();
    const ExposedType* counter = s.findType("Counter");
    CYBRYD_REQUIRE(counter != nullptr);
    const StaticBinding* take = s.findMethod(*counter, "take")->fast;
    const StaticBinding* check = s.findMethod(*counter, "check")->fast;
    CYBRYD_REQUIRE(take != nullptr && check != nullptr);
    CYBRYD_CHECK(take->result == StaticKind::I32);
    CYBRYD_CHECK(check->result == StaticKind::Void);

    Counter c{};
    c.value = 5;
    StaticValue arg = StaticValue::ofI64(2);
    StaticValue result{};
    CYBRYD_CHECK(take->fn(&c, &arg, &result).ok());
    CYBRYD_CHECK(result.to<i32>() == 3 && c.value == 3);
    arg = StaticValue::ofI64(10);
    const Status refused = take->fn(&c, &arg, &result);
    CYBRYD_CHECK(refused.code() == ErrorCode::OutOfRange);
    CYBRYD_CHECK(std::string_view(refused.message()) == Counter::kTakeRefusal);
    CYBRYD_CHECK(c.value == 3);
    arg = StaticValue::ofI64(1);
    CYBRYD_CHECK(check->fn(&c, &arg, nullptr).ok());
    arg = StaticValue::ofI64(100);
    const Status below = check->fn(&c, &arg, nullptr);
    CYBRYD_CHECK(below.code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(std::string_view(below.message()) == Counter::kCheckRefusal);
}

CYBRYD_TEST(Static_Conformance) {
    Host h(true);
    CYBRYD_REQUIRE(h.ok);
    for (const Runtime& rt : runtimes()) {
        const FileLanguage language(rt);
        const auto report = conformance::runConformance(h.host, language);
        std::printf("%s", report.toString().c_str());
        CYBRYD_CHECK(report.allPassed());
    }
}

CYBRYD_TEST(Static_SameResults) {
    for (const Runtime& rt : runtimes()) {
        Host dyn(false);
        Host fast(true);
        CYBRYD_REQUIRE(dyn.ok && fast.ok);
        const std::string source = equivalenceScript(rt.name);
        auto ds = dyn.load(rt, source);
        auto fs = fast.load(rt, source);
        CYBRYD_REQUIRE(ds.ok() && fs.ok());

        Counter dc{};
        Counter fc{};
        DerivedCounter dd{};
        DerivedCounter fd{};
        Body db{};
        Body fb{};
        const auto dr = dyn.call(ds.value(), "run", {Variant::fromPtr(&dc), Variant::fromPtr(&dd), Variant::fromPtr(&db)});
        const auto fr = fast.call(fs.value(), "run", {Variant::fromPtr(&fc), Variant::fromPtr(&fd), Variant::fromPtr(&fb)});
        std::printf("  %.*s run: dynamic %s, static %s\n", static_cast<int>(rt.name.size()), rt.name.data(), describe(dr).c_str(),
                    describe(fr).c_str());
        CYBRYD_CHECK(dr.ok() && sameOutcome(dr, fr));
        CYBRYD_CHECK(dc.value == fc.value && dd.value == fd.value);
        CYBRYD_CHECK(db.position == fb.position && db.size == fb.size && db.color == fb.color &&
                     db.rotation == fb.rotation && db.world == fb.world && db.mode == fb.mode);

        // Edge cases: whatever the dynamic path does (convert or refuse), the static one does the same.
        const std::vector<std::string_view> counterCases =
            rt.name == "luau" ? std::vector<std::string_view>{"fractional", "huge", "text", "boolean", "readOnly",
                                                              "tooMany", "tooFew", "fractionalField", "staticOnObject"}
                              : std::vector<std::string_view>{};
        for (const std::string_view fn : counterCases) {
            Counter a{};
            Counter b{};
            const auto x = dyn.call(ds.value(), fn, {Variant::fromPtr(&a)});
            const auto y = fast.call(fs.value(), fn, {Variant::fromPtr(&b)});
            std::printf("    %.*s: dynamic %s, static %s\n", static_cast<int>(fn.size()), fn.data(), describe(x).c_str(), describe(y).c_str());
            CYBRYD_CHECK(sameOutcome(x, y));
            CYBRYD_CHECK(a.value == b.value);
        }
        {
            Body a{};
            Body b{};
            const auto x = dyn.call(ds.value(), "negativeMode", {Variant::fromPtr(&a)});
            const auto y = fast.call(fs.value(), "negativeMode", {Variant::fromPtr(&b)});
            std::printf("    negativeMode: dynamic %s, static %s\n", describe(x).c_str(), describe(y).c_str());
            CYBRYD_CHECK(sameOutcome(x, y) && a.mode == b.mode);
        }
        if (rt.name == "angelscript") {
            const auto x = dyn.call(ds.value(), "nullObject", {});
            const auto y = fast.call(fs.value(), "nullObject", {});
            std::printf("    nullObject: dynamic %s, static %s\n", describe(x).c_str(), describe(y).c_str());
            CYBRYD_CHECK(!x.ok() && sameOutcome(x, y));
        }
    }
}

CYBRYD_TEST(Static_PathTaken) {
    // Hand-made bindings with a visible effect, signed like generated ones: scripts must see the effect.
    Host h(false);
    CYBRYD_REQUIRE(h.ok);
    const cysigyr::TypeMeta* math = h.reg.findType("cybryd.conformance.Math");
    const cysigyr::TypeMeta* counter = h.reg.findType("cybryd.conformance.Counter");
    CYBRYD_REQUIRE(math != nullptr && counter != nullptr);
    const auto addSig = staticSignatureText(h.reg, *math->findMethod("add"));
    const auto valueSig = staticSignatureText(h.reg, *counter->findField("value"), StaticMember::Get);
    CYBRYD_REQUIRE(addSig && valueSig);
    static const StaticKind params[] = {StaticKind::I32, StaticKind::I32};
    static const StaticValue defaults[] = {StaticValue{}, StaticValue{}};
    static StaticBinding bindings[2];
    bindings[0] = {"cybryd.conformance.Math", "add", StaticMember::Method, staticSignature(*addSig), StaticKind::I32,
                   params, defaults, 2, 2,
                   [](void*, const StaticValue* a, StaticValue* r) noexcept {
                       r->store(a[0].to<i32>() + a[1].to<i32>() + 1000);
                       return Status::success();
                   }};
    bindings[1] = {"cybryd.conformance.Counter", "value", StaticMember::Get, staticSignature(*valueSig), StaticKind::I32,
                   nullptr, nullptr, 0, 0,
                   [](void*, const StaticValue*, StaticValue* r) noexcept {
                       r->store(777);
                       return Status::success();
                   }};
    CYBRYD_REQUIRE(h.host.staticBindings().add(bindings).ok());
    for (const Runtime& rt : runtimes()) {
        const std::string source = rt.name == "luau" ? "function f(c) return Math.add(1, 2) + c.value end"
                                                     : "int f(Counter@ c) { return Math::add(1, 2) + c.value; }";
        auto script = h.load(rt, source);
        CYBRYD_REQUIRE(script.ok());
        Counter c{};
        const auto r = h.call(script.value(), "f", {Variant::fromPtr(&c)});
        std::printf("  %.*s: %s\n", static_cast<int>(rt.name.size()), rt.name.data(), describe(r).c_str());
        CYBRYD_CHECK(r.ok() && r.value().asF64() == 1003.0 + 777.0);
    }
    h.host.staticBindings().remove(bindings);
}

CYBRYD_TEST(Static_Gain) {
    using Clock = std::chrono::steady_clock;
#if defined(NDEBUG)
    constexpr i64 kCalls = 200000;
#else
    constexpr i64 kCalls = 20000;
#endif
    std::printf("  ns per call (%lld calls, loop overhead removed)\n", static_cast<long long>(kCalls));
    std::printf("  %-12s %-8s %10s %10s %8s\n", "runtime", "call", "dynamic", "static", "gain");
    for (const Runtime& rt : runtimes()) {
        Host dyn(false);
        Host fast(true);
        CYBRYD_REQUIRE(dyn.ok && fast.ok);
        const std::string source = benchScript(rt.name);
        auto ds = dyn.load(rt, source, kBenchProfile);
        auto fs = fast.load(rt, source, kBenchProfile);
        CYBRYD_REQUIRE(ds.ok() && fs.ok());

        const auto timeIt = [&](Host& h, cysigyr::HostScriptHandle script, std::string_view fn, bool withObject,
                                Variant object, Result<Variant>& out) {
            // Best of three runs.
            double best = 1e300;
            for (int run = 0; run < 3; ++run) {
                const auto start = Clock::now();
                out = withObject ? h.call(script, fn, {object, Variant(kCalls)}) : h.call(script, fn, {Variant(kCalls)});
                const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
                best = ns < best ? ns : best;
            }
            return best;
        };
        Result<Variant> r1 = Variant();
        Result<Variant> r2 = Variant();
        const double dynLoop = timeIt(dyn, ds.value(), "loop", false, Variant(), r1);
        const double fastLoop = timeIt(fast, fs.value(), "loop", false, Variant(), r2);
        struct Case {
            const char* fn;
            int object; // 0 none, 1 counter, 2 body
        };
        for (const Case& c : {Case{"method", 1}, Case{"statics", 0}, Case{"field", 1}, Case{"vec", 2}}) {
            Counter dc{};
            Counter fc{};
            Body db{};
            Body fb{};
            const Variant dobj = c.object == 1 ? Variant::fromPtr(&dc) : Variant::fromPtr(&db);
            const Variant fobj = c.object == 1 ? Variant::fromPtr(&fc) : Variant::fromPtr(&fb);
            const double d = timeIt(dyn, ds.value(), c.fn, c.object != 0, dobj, r1);
            const double f = timeIt(fast, fs.value(), c.fn, c.object != 0, fobj, r2);
            CYBRYD_CHECK(r1.ok() && r2.ok() && sameOutcome(r1, r2));
            const double dPer = (d - dynLoop) / static_cast<double>(kCalls);
            const double fPer = (f - fastLoop) / static_cast<double>(kCalls);
            std::printf("  %-12.*s %-8s %10.1f %10.1f %7.2fx\n", static_cast<int>(rt.name.size()), rt.name.data(), c.fn,
                        dPer, fPer, fPer > 0.0 ? dPer / fPer : 0.0);
        }
    }
}

int main() { return cybryd::test::runAll("cybryd_static_tests"); }
