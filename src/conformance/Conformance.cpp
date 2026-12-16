// CyBryd - conformance/Conformance.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/conformance/Conformance.h"

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cybryd::conformance {
namespace {

constexpr std::array<std::string_view, 17> kCaseIds{
    "load_and_invoke", "static_call",         "method_call_defaults", "engine_object",
    "visibility",      "dead_object",         "script_owned_object",  "inheritance",
    "callable_roundtrip", "callable_invalidated", "hot_reload",       "signal_bind",
    "math_values",     "method_refusal",      "load_error",           "context_limits",
    "unknown_profile",
};

struct Outcome {
    CaseOutcome outcome = CaseOutcome::Passed;
    std::string detail;
};

Outcome pass() { return {}; }
Outcome fail(std::string detail) { return {CaseOutcome::Failed, std::move(detail)}; }
Outcome skip(std::string detail) { return {CaseOutcome::Skipped, std::move(detail)}; }

std::string describe(const Status& status) {
    return std::string(cysokl::toString(status.code())) + ": " + status.message();
}

std::optional<i64> asInt(const Variant& v) {
    if (auto i = v.extract<i64>(); i.ok()) {
        return i.value();
    }
    if (auto f = v.extract<f64>(); f.ok() && std::floor(f.value()) == f.value()) {
        return static_cast<i64>(f.value());
    }
    return std::nullopt;
}

/// Records what the runtime reports while loading.
class DiagnosticRecorder final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& diagnostic) noexcept override { diagnostics.push_back(diagnostic); }

    std::vector<cysigyr::ScriptDiagnostic> diagnostics;
};

class Runner {
public:
    Runner(BrydHost& host, const IConformanceLanguage& language) : host_(host), language_(language) {}

    ConformanceReport run() {
        ConformanceReport report{};
        report.runtimeName = std::string(language_.runtimeName());
        runtime_ = host_.scriptHost().findRuntime(language_.runtimeName());
        Status setup = runtime_ != nullptr ? installFixtures(host_)
                                           : Status(ErrorCode::NotFound, "Runtime is not registered in the host");
        for (const std::string_view id : kCaseIds) {
            Outcome o = setup.ok() ? runCase(id) : fail("setup: " + describe(setup));
            report.cases.push_back({std::string(id), o.outcome, std::move(o.detail)});
            host_.tick(0.0f); // collects what the case released
        }
        return report;
    }

private:
    /// A script loaded for one case, unloaded when the case ends.
    class Script {
    public:
        Script(Runner& runner, cysigyr::HostScriptHandle handle) noexcept : runner_(&runner), handle_(handle) {}
        Script(Script&& other) noexcept : runner_(other.runner_), handle_(std::exchange(other.handle_, {})) {}
        Script& operator=(Script&&) = delete;
        ~Script() { (void)unload(); }

        Result<Variant> invoke(std::string_view name, std::initializer_list<Variant> args = {}) const {
            return runner_->host_.scriptHost().invokeExport(handle_, name,
                                                            cysokl::Span<const Variant>(args.begin(), args.size()));
        }
        Status unload() {
            if (!handle_.isValid()) {
                return Status::success();
            }
            return runner_->host_.scriptHost().unloadScript(std::exchange(handle_, {}));
        }
        [[nodiscard]] cysigyr::HostScriptHandle handle() const noexcept { return handle_; }

    private:
        Runner* runner_;
        cysigyr::HostScriptHandle handle_;
    };

    std::string virtualPath(std::string_view caseId) const {
        return "conformance/" + std::string(caseId) + std::string(language_.extension());
    }

    static cysigyr::ScriptLoadRequest request(const std::string& path, const std::string& source) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = cysigyr::ScriptSourceKind::TextSource;
        return r;
    }

    /// Loads the case's script under `profile`. Skipped outcome when the language has no source for it.
    Result<Script> load(std::string_view caseId, std::string_view profile, std::optional<Outcome>& skipped) {
        const std::optional<std::string> source = language_.source(caseId);
        if (!source) {
            skipped = skip("no source for this case");
            return Status(ErrorCode::NotFound, "No source");
        }
        const std::string path = virtualPath(caseId);
        CY_TRY_ASSIGN(const cysigyr::HostScriptHandle handle,
                      host_.loadScript(profile, request(path, *source), language_.runtimeName()));
        return Script(*this, handle);
    }

#define CYBRYD_CONF_LOAD(var, caseId, profile)                                                                  \
    std::optional<Outcome> var##Skipped;                                                                        \
    auto var##Loaded = load(caseId, profile, var##Skipped);                                                     \
    if (var##Skipped) {                                                                                         \
        return std::move(*var##Skipped);                                                                        \
    }                                                                                                           \
    if (var##Loaded.failed()) {                                                                                 \
        return fail("load: " + describe(var##Loaded.status()));                                                 \
    }                                                                                                           \
    Script var = std::move(var##Loaded).value()

    static Outcome expectInt(std::string_view what, const Result<Variant>& r, i64 expected) {
        if (r.failed()) {
            return fail(std::string(what) + " failed: " + describe(r.status()));
        }
        const std::optional<i64> v = asInt(r.value());
        if (!v || *v != expected) {
            return fail(std::string(what) + " returned " + (v ? std::to_string(*v) : std::string("a non-integer")) +
                        ", expected " + std::to_string(expected));
        }
        return pass();
    }

    Outcome runCase(std::string_view id) {
        if (id == "load_and_invoke") return loadAndInvoke();
        if (id == "static_call") return staticCall();
        if (id == "method_call_defaults") return methodCallDefaults();
        if (id == "engine_object") return engineObject();
        if (id == "visibility") return visibility();
        if (id == "dead_object") return deadObject();
        if (id == "script_owned_object") return scriptOwnedObject();
        if (id == "inheritance") return inheritance();
        if (id == "callable_roundtrip") return callableRoundtrip();
        if (id == "callable_invalidated") return callableInvalidated();
        if (id == "hot_reload") return hotReload();
        if (id == "signal_bind") return signalBind();
        if (id == "math_values") return mathValues();
        if (id == "method_refusal") return methodRefusal();
        if (id == "load_error") return loadError();
        if (id == "context_limits") return contextLimits();
        if (id == "unknown_profile") return unknownProfile();
        return fail("unknown case");
    }

    Outcome loadAndInvoke() {
        CYBRYD_CONF_LOAD(s, "load_and_invoke", kFullProfile);
        return expectInt("main()", s.invoke("main"), 42);
    }

    Outcome staticCall() {
        CYBRYD_CONF_LOAD(s, "static_call", kFullProfile);
        if (Outcome o = expectInt("main()", s.invoke("main"), 42); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        const Result<Variant> lerp = s.invoke("lerp");
        if (lerp.failed()) {
            return fail("lerp() failed: " + describe(lerp.status()));
        }
        const auto v = lerp.value().extract<f64>();
        if (v.failed() || std::abs(v.value() - 5.0) > 1e-5) {
            return fail("lerp() did not return 5");
        }
        return pass();
    }

    Outcome methodCallDefaults() {
        CYBRYD_CONF_LOAD(s, "method_call_defaults", kFullProfile);
        return expectInt("main()", s.invoke("main"), 11);
    }

    Outcome engineObject() {
        const usize baseline = host_.objects().liveCount();
        Counter c{};
        c.value = 5;
        {
            CYBRYD_CONF_LOAD(s, "engine_object", kFullProfile);
            if (Outcome o = expectInt("main(c)", s.invoke("main", {Variant::fromPtr(&c)}), 7);
                o.outcome != CaseOutcome::Passed) {
                return o;
            }
            if (c.value != 16) {
                return fail("c.value is " + std::to_string(c.value) + " after main(c), expected 16");
            }
            if (Status u = s.unload(); u.failed()) {
                return fail("unload: " + describe(u));
            }
        }
        if (host_.objects().liveCount() != baseline) {
            return fail("the engine object is still referenced after the script was unloaded");
        }
        return pass();
    }

    Outcome visibility() {
        struct Expected {
            std::string_view profile;
            bool writeId, readSecret, callHidden, callAdmin, useExtra, useUntagged;
        };
        constexpr std::array<Expected, 3> table{{
            {kDefaultProfileName, false, false, false, false, true, true},
            {kFullProfile, false, false, false, true, true, false},
            {kSandboxProfile, false, false, false, false, false, false},
        }};
        if (language_.source("visibility.writeId")) {
            return visibilityPerProbe(table);
        }
        for (const Expected& e : table) {
            Counter c{};
            CYBRYD_CONF_LOAD(s, "visibility", e.profile);
            const Variant arg = Variant::fromPtr(&c);
            const std::pair<std::string_view, bool> probes[] = {
                {"writeId", e.writeId},     {"readSecret", e.readSecret}, {"callHidden", e.callHidden},
                {"callAdmin", e.callAdmin}, {"useExtra", e.useExtra},     {"useUntagged", e.useUntagged},
            };
            for (const auto& [name, allowed] : probes) {
                const bool takesObject = name != "useExtra" && name != "useUntagged";
                const Result<Variant> r = takesObject ? s.invoke(name, {arg}) : s.invoke(name);
                if (r.ok() != allowed) {
                    return fail(std::string(e.profile) + ": " + std::string(name) + (allowed ? " was refused (" + describe(r.status()) + ")" : " was allowed"));
                }
            }
            if (c.id != 7) {
                return fail(std::string(e.profile) + ": the read-only field was written");
            }
        }
        return pass();
    }

    /// Visibility for statically typed languages: one script per probe, see Conformance.h.
    template <typename Table>
    Outcome visibilityPerProbe(const Table& table) {
        for (const auto& e : table) {
            Counter c{};
            const Variant arg = Variant::fromPtr(&c);
            const std::pair<std::string_view, bool> probes[] = {
                {"writeId", e.writeId},     {"readSecret", e.readSecret}, {"callHidden", e.callHidden},
                {"callAdmin", e.callAdmin}, {"useExtra", e.useExtra},     {"useUntagged", e.useUntagged},
            };
            for (const auto& [name, allowed] : probes) {
                const std::string caseId = "visibility." + std::string(name);
                const std::string where = std::string(e.profile) + ": " + std::string(name);
                const std::optional<std::string> source = language_.source(caseId);
                if (!source) {
                    return fail("no source for " + caseId);
                }
                const std::string path = virtualPath(caseId);
                auto loaded = host_.loadScript(e.profile, request(path, *source), language_.runtimeName());
                if (loaded.failed()) {
                    if (allowed) {
                        return fail(where + " did not load (" + describe(loaded.status()) + ")");
                    }
                    if (loaded.status().code() != ErrorCode::InvalidData) {
                        return fail(where + " failed to load for another reason than a compile error (" +
                                    describe(loaded.status()) + ")");
                    }
                    continue;
                }
                Script s(*this, loaded.value());
                const bool takesObject = name != "useExtra" && name != "useUntagged";
                const Result<Variant> r = takesObject ? s.invoke(name, {arg}) : s.invoke(name);
                if (r.ok() != allowed) {
                    return fail(where + (allowed ? " was refused (" + describe(r.status()) + ")" : " was allowed"));
                }
            }
            if (c.id != 7) {
                return fail(std::string(e.profile) + ": the read-only field was written");
            }
        }
        return pass();
    }

    Outcome deadObject() {
        CYBRYD_CONF_LOAD(s, "dead_object", kFullProfile);
        auto* c = new Counter(); // after the load: a skipped or failed load returns early
        if (Result<Variant> r = s.invoke("keep", {Variant::fromPtr(c)}); r.failed()) {
            delete c;
            return fail("keep(c) failed: " + describe(r.status()));
        }
        host_.objects().onObjectDestroying(c); // what the engine's destroy hook does (ObjectLifetimeContract.md)
        delete c;
        if (Result<Variant> r = s.invoke("poke"); r.ok()) {
            return fail("poke() succeeded on a destroyed object");
        }
        if (Status u = s.unload(); u.failed()) {
            return fail("unload: " + describe(u));
        }
        return pass();
    }

    Outcome scriptOwnedObject() {
        host_.tick(0.0f);
        const usize baseline = host_.objects().liveCount();
        CYBRYD_CONF_LOAD(s, "script_owned_object", kFullProfile);
        if (Result<Variant> r = s.invoke("make"); r.failed()) {
            return fail("make() failed: " + describe(r.status()));
        }
        if (host_.objects().liveCount() != baseline + 1) {
            return fail("make() did not leave exactly one live object");
        }
        if (Status u = s.unload(); u.failed()) {
            return fail("unload: " + describe(u));
        }
        host_.tick(0.0f);
        if (host_.objects().liveCount() != baseline || host_.objects().pendingDestroyCount() != 0) {
            return fail("the script-owned object survived the unload and a tick");
        }
        return pass();
    }

    Outcome inheritance() {
        CYBRYD_CONF_LOAD(s, "inheritance", kFullProfile);
        return expectInt("main()", s.invoke("main"), 8);
    }

    Outcome callableRoundtrip() {
        Counter c{};
        c.value = 41;
        CYBRYD_CONF_LOAD(s, "callable_roundtrip", kFullProfile);
        return expectInt("main(c)", s.invoke("main", {Variant::fromPtr(&c)}), 42);
    }

    Outcome callableInvalidated() {
        Counter c{};
        c.value = 21;
        CYBRYD_CONF_LOAD(s, "callable_invalidated", kFullProfile);
        if (Result<Variant> r = s.invoke("arm", {Variant::fromPtr(&c)}); r.failed()) {
            return fail("arm(c) failed: " + describe(r.status()));
        }
        if (const i32 v = c.fire(); v != 42) {
            return fail("the stored callable returned " + std::to_string(v) + ", expected 42");
        }
        if (Status u = s.unload(); u.failed()) {
            return fail("unload: " + describe(u));
        }
        if (c.stored.callable().isValid()) {
            return fail("the stored callable is still valid after its script was unloaded");
        }
        if (c.fire() != -1) {
            return fail("the stored callable still runs after its script was unloaded");
        }
        return pass();
    }

    Outcome hotReload() {
        const std::optional<std::string> v2 = language_.source("hot_reload.v2");
        if (!v2) {
            return skip("no source for hot_reload.v2");
        }
        if (!cysokl::hasAny(runtime_->capabilities(), cysigyr::ScriptRuntimeCapabilities::HotReload)) {
            return skip("runtime without HotReload");
        }
        CYBRYD_CONF_LOAD(s, "hot_reload", kFullProfile);
        if (Outcome o = expectInt("version()", s.invoke("version"), 1); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        const std::string path = virtualPath("hot_reload");
        cysigyr::ScriptLoadRequest r = request(path, *v2);
        const Result<ScriptContextId> context = host_.contextOf(kFullProfile);
        if (context.failed()) {
            return fail("contextOf: " + describe(context.status()));
        }
        r.context = context.value();
        if (Status st = host_.scriptHost().hotReloadScript(s.handle(), r); st.failed()) {
            return fail("hotReloadScript: " + describe(st));
        }
        return expectInt("version() after reload", s.invoke("version"), 2);
    }

    Outcome signalBind() {
        Counter c{};
        CYBRYD_CONF_LOAD(s, "signal_bind", kFullProfile);
        if (Result<Variant> r = s.invoke("bind", {Variant::fromPtr(&c)}); r.failed()) {
            return fail("bind(c) failed: " + describe(r.status()));
        }
        (void)c.add(5);
        if (Outcome o = expectInt("last()", s.invoke("last"), 5); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        if (Status u = s.unload(); u.failed()) {
            return fail("unload: " + describe(u));
        }
        if (c.changed.listenerCount() != 0) {
            return fail("the signal connection survived the unload");
        }
        (void)c.add(1); // must not reach the unloaded script
        return pass();
    }

    Outcome mathValues() {
        Body b{};
        CYBRYD_CONF_LOAD(s, "math_values", kFullProfile);
        const Variant arg = Variant::fromPtr(&b);
        if (Result<Variant> r = s.invoke("write", {arg}); r.failed()) {
            return fail("write(b) failed: " + describe(r.status()));
        }
        const bool written = b.position == cysigyr::Vec3f{1.0f, 2.0f, 3.0f} && b.size == cysigyr::Vec2f{5.0f, 6.0f} &&
                             b.color == cysigyr::Vec4f{0.25f, 0.5f, 0.75f, 1.0f} &&
                             b.rotation == cysigyr::Quatf{0.0f, 0.0f, 0.6f, 0.8f} &&
                             b.world == cysigyr::DVec3{4e12 + 0.5, -2.0, 3.0} && b.mode == Mode::Run &&
                             b.tag.view() == "hero";
        if (!written) {
            return fail("write(b) did not set every field to the expected value");
        }

        b.world = {1e12 + 0.25, 0.0, 0.0};
        const Result<Variant> world = s.invoke("world", {arg});
        if (world.failed() || world.value().extract<f64>().valueOr(0.0) != 1e12 + 0.25) {
            return fail("world(b) lost f64 precision or failed");
        }
        if (Outcome o = expectInt("size(b)", s.invoke("size", {arg}), 11); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        const Result<Variant> w = s.invoke("rotation", {arg});
        if (w.failed() || std::abs(w.value().extract<f64>().valueOr(0.0) - 0.8) > 1e-6) {
            return fail("rotation(b) did not return 0.8");
        }
        b.mode = Mode::Walk;
        if (Outcome o = expectInt("mode(b)", s.invoke("mode", {arg}), 1); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        if (Outcome o = expectInt("cycle(b)", s.invoke("cycle", {arg}), 2); o.outcome != CaseOutcome::Passed) {
            return o;
        }
        if (b.mode != Mode::Run) {
            return fail("cycle(b) did not change the C++ object");
        }
        const Result<Variant> offset = s.invoke("offset", {arg});
        if (offset.failed() || offset.value().tryGet<cysigyr::Vec3f>() != cysigyr::Vec3f{2.0f, 3.0f, 4.0f}) {
            return fail("offset(b) did not return the Vec3f (2, 3, 4)");
        }
        b.tag = cysokl::Name("hero");
        const Result<Variant> tag = s.invoke("tag", {arg});
        if (tag.failed() || tag.value().asStringView().value_or("") != "hero") {
            return fail("tag(b) did not return \"hero\"");
        }
        return pass();
    }

    /// A call that fails because the C++ method refused (it returned a failed Status or Result<T>) fails the export;
    /// the method's message reaches the host, in the status of the call or in a diagnostic of the runtime (a runtime
    /// that reports script errors as diagnostics). The object is unchanged and the script goes on working.
    Outcome methodRefusal() {
        Counter c{};
        c.value = 5;
        CYBRYD_CONF_LOAD(s, "method_refusal", kFullProfile);
        const Variant arg = Variant::fromPtr(&c);
        DiagnosticRecorder recorder;
        host_.scriptHost().setDebugHook(&recorder);
        struct UnsetHook { // as load_error does: the hook is left unset afterwards
            cysigyr::ScriptHost& host;
            ~UnsetHook() { host.setDebugHook(nullptr); }
        } unset{host_.scriptHost()};
        const auto reported = [&](const Status& status, std::string_view message) {
            if (std::string_view(status.message()).find(message) != std::string_view::npos) {
                return true;
            }
            for (const cysigyr::ScriptDiagnostic& d : recorder.diagnostics) {
                if (d.message.find(message) != std::string::npos) {
                    return true;
                }
            }
            return false;
        };
        const auto refused = [&](std::string_view what, const Result<Variant>& r, std::string_view message,
                                 i32 value) -> std::optional<Outcome> {
            if (r.ok()) {
                return fail(std::string(what) + " succeeded: the C++ method refused it");
            }
            if (!reported(r.status(), message)) {
                return fail(std::string(what) + " failed without the method's message (" + describe(r.status()) + ")");
            }
            if (c.value != value) {
                return fail(std::string(what) + " changed the counter to " + std::to_string(c.value));
            }
            return std::nullopt;
        };
        if (Outcome o = expectInt("take(c, 2)", s.invoke("take", {arg, Variant(i32{2})}), 3);
            o.outcome != CaseOutcome::Passed) {
            return o;
        }
        if (auto o = refused("take(c, 10)", s.invoke("take", {arg, Variant(i32{10})}), Counter::kTakeRefusal, 3)) {
            return std::move(*o);
        }
        if (Outcome o = expectInt("check(c, 1)", s.invoke("check", {arg, Variant(i32{1})}), 1);
            o.outcome != CaseOutcome::Passed) {
            return o;
        }
        if (auto o = refused("check(c, 100)", s.invoke("check", {arg, Variant(i32{100})}), Counter::kCheckRefusal, 3)) {
            return std::move(*o);
        }
        // The script survives its refusals.
        if (Outcome o = expectInt("take(c, 1)", s.invoke("take", {arg, Variant(i32{1})}), 2);
            o.outcome != CaseOutcome::Passed) {
            return o;
        }
        return pass();
    }

    Outcome loadError() {
        const std::optional<std::string> source = language_.source("load_error");
        if (!source) {
            return skip("no source for this case");
        }
        DiagnosticRecorder recorder;
        host_.scriptHost().setDebugHook(&recorder);
        const std::string path = virtualPath("load_error");
        auto loaded = host_.loadScript(kFullProfile, request(path, *source), language_.runtimeName());
        host_.scriptHost().setDebugHook(nullptr);
        if (loaded.ok()) {
            (void)host_.scriptHost().unloadScript(loaded.value());
            return fail("the broken script loaded");
        }
        for (const cysigyr::ScriptDiagnostic& d : recorder.diagnostics) {
            if (d.severity == cysigyr::ScriptDiagnosticSeverity::Error && d.virtualPath == path) {
                return pass();
            }
        }
        return fail("no error diagnostic for " + path + " reached the debug hook");
    }

    Outcome contextLimits() {
        if (!cysokl::hasAny(runtime_->capabilities(), cysigyr::ScriptRuntimeCapabilities::InstructionQuotas)) {
            return skip("runtime without InstructionQuotas");
        }
        CYBRYD_CONF_LOAD(s, "context_limits", kSandboxProfile);
        if (s.invoke("spin").ok()) {
            return fail("spin() returned under sandbox limits");
        }
        return pass();
    }

    Outcome unknownProfile() {
        const std::optional<std::string> source = language_.source("load_and_invoke");
        if (!source) {
            return skip("no source for load_and_invoke");
        }
        const std::string path = virtualPath("load_and_invoke");
        auto loaded = host_.loadScript("conf.undefined", request(path, *source), language_.runtimeName());
        if (loaded.ok()) {
            (void)host_.scriptHost().unloadScript(loaded.value());
            return fail("a script loaded under an undefined profile");
        }
        if (loaded.status().code() != ErrorCode::NotFound) {
            return fail("expected not_found, got " + describe(loaded.status()));
        }
        return pass();
    }

#undef CYBRYD_CONF_LOAD

    BrydHost& host_;
    const IConformanceLanguage& language_;
    cysigyr::IScriptRuntime* runtime_ = nullptr;
};

} // namespace

std::span<const std::string_view> caseIds() noexcept { return kCaseIds; }

std::string ConformanceReport::toString() const {
    std::string out;
    for (const CaseResult& c : cases) {
        switch (c.outcome) {
        case CaseOutcome::Passed: out += "[PASS] "; break;
        case CaseOutcome::Failed: out += "[FAIL] "; break;
        case CaseOutcome::Skipped: out += "[SKIP] "; break;
        }
        out += c.id;
        if (!c.detail.empty()) {
            out += ": " + c.detail;
        }
        out += '\n';
    }
    out += runtimeName + ": " + std::to_string(count(CaseOutcome::Passed)) + " passed, " +
           std::to_string(count(CaseOutcome::Failed)) + " failed, " + std::to_string(count(CaseOutcome::Skipped)) +
           " skipped\n";
    return out;
}

ConformanceReport runConformance(BrydHost& host, const IConformanceLanguage& language) {
    return Runner(host, language).run();
}

} // namespace cybryd::conformance
