// CyBryd - tests/HostileTests.cpp
// The same hostile scripts in every language of the build (tests/hostile), against one host. Whatever a script does,
// the host keeps running and nothing the script held is used after it is gone; run under AddressSanitizer
// (CYBRYD_SANITIZE_ADDRESS) to see the second half.
//
// The scripts call Gate.act(n), and each test decides what it does:
//   start.*  code that runs when the script is loaded: gives C++ a function (Gate.keep), makes a Counter and
//            connects to its signal (act(3)), then calls act(7)
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"

#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace cybryd;
using conformance::Counter;

namespace {

/// What Gate.act(n) does. act(9) is always refused.
std::function<Status(i32)> gAct;
cysigyr::ScriptFunction<i32(i32)> gKept; ///< by Gate.keep

struct Gate {
    static Result<i32> act(i32 what) {
        if (what == 9) {
            return Status(ErrorCode::PermissionDenied, "the gate stays closed");
        }
        if (gAct) {
            CY_TRY(gAct(what));
        }
        return what;
    }
    static void keep(cysigyr::ScriptFunction<i32(i32)> fn) { gKept = std::move(fn); }
};

} // namespace

CYSIGYR_DECLARE_TYPE_NAME(Gate, "cybryd.tests.Gate");

namespace {

struct Language {
    std::string label;
    std::string runtime;
    std::string file;
    std::function<Result<std::unique_ptr<IBrydRuntime>>()> make;
    cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource;
};

std::vector<Language> languages() {
    std::vector<Language> list;
    const std::string dir = std::string(CYBRYD_TEST_HOSTILE_DIR) + "/start";
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    list.push_back({"luau", std::string(luau::kRuntimeName), dir + ".luau", [] { return luau::createLuauRuntime(); }});
#endif
#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT
    list.push_back(
        {"luajit", std::string(luajit::kRuntimeName), dir + ".lua", [] { return luajit::createLuaJitRuntime(); }});
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
    list.push_back({"angelscript", std::string(angelscript::kRuntimeName), dir + ".as",
                    [] { return angelscript::createAngelScriptRuntime(); }});
#endif
#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP && !defined(__ANDROID__)
    list.push_back(
        {"csharp", std::string(csharp::kRuntimeName), dir + ".cs", [] { return csharp::createCSharpRuntime(); }});
#endif
#if defined(CYBRYD_WITH_PYTHON) && CYBRYD_WITH_PYTHON
    list.push_back(
        {"python", std::string(python::kRuntimeName), dir + ".py", [] { return python::createPythonRuntime(); }});
#endif
    return list;
}

class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        std::printf("  [diag] %s:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.message.c_str(), d.code.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}
};

/// One host with one language and its hostile script.
struct Stage {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    const Language& language;
    std::string source;
    bool ok = false;

    explicit Stage(const Language& lang) : language(lang) {
        std::printf("  -- %s\n", lang.label.c_str());
        std::ifstream file(lang.file, std::ios::binary);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        source = bytes.str();
        auto runtime = lang.make();
        ok = file.good() && runtime.ok() && host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             installGate() && host.registerRuntime(std::move(runtime).value()).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~Stage() {
        gAct = nullptr;
        gKept = {};
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    bool installGate() {
        cysigyr::ModuleRegistrationScope scope(reg, ModuleId::fromName("cybryd.tests.gate"),
                                               /*autoUnregisterOnDestroy=*/false);
        return scope
            .reflect<Gate>("cybryd.tests.Gate",
                           [](auto& type) {
                               type.flags(cysigyr::TypeFlags::Namespace)
                                   .scriptAttribute(cysigyr::script_attr::kName, "Gate")
                                   .scriptAttribute(cysigyr::script_attr::kLibrary, "conf.core");
                               type.template method<&Gate::act>("act", {"what"})
                                   .flags(cysigyr::MethodFlags::ScriptCallable);
                               type.template method<&Gate::keep>("keep", {"fn"})
                                   .flags(cysigyr::MethodFlags::ScriptCallable);
                           })
            .ok();
    }

    [[nodiscard]] cysigyr::ScriptLoadRequest request() const {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = "tests/hostile";
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = language.kind;
        r.context = host.contextOf(conformance::kFullProfile).value();
        return r;
    }

    cysigyr::HostScriptHandle load() {
        auto h = host.loadScript(conformance::kFullProfile, request(), language.runtime);
        if (h.failed()) {
            std::printf("  load: %s\n", h.status().message());
            return {};
        }
        return h.value();
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }
};

i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        std::printf("  call failed: %s\n", r.status().message());
        return -999;
    }
    if (auto v = r.value().extract<i64>(); v.ok()) {
        return v.value();
    }
    return static_cast<i64>(r.value().extract<f64>().valueOr(-998.0));
}

/// Runs `test` once per language; `test` stops at the first failed CYBRYD_REQUIRE.
void forEachLanguage(void (*test)(Stage&)) {
    for (const Language& lang : languages()) {
        Stage stage(lang);
        CYBRYD_REQUIRE(stage.ok);
        const int before = cybryd::test::failureCount();
        test(stage);
        if (cybryd::test::failureCount() != before) {
            std::printf("  ^^ %s failed\n", lang.label.c_str());
        }
    }
}

} // namespace

// A new version that fails when its code runs leaves the old one as it was, with its connections and functions; what
// the failed version gave to C++ goes with it.
CYBRYD_TEST(Hostile_ReloadThatFailsKeepsTheOldVersion) {
    forEachLanguage([](Stage& s) {
        const usize objects = s.host.objects().liveCount();
        int calls = 0;
        gAct = [&](i32 what) {
            calls += what == 3 ? 1 : 0;
            return Status::success();
        };
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 6);
        auto first = gKept;
        CYBRYD_CHECK(first(1).valueOr(-1) == 101);
        CYBRYD_CHECK(s.invoke(h, "bump").ok());
        CYBRYD_CHECK(calls == 1);

        gAct = [&](i32 what) {
            calls += what == 3 ? 1 : 0;
            return what == 7 ? Status(ErrorCode::Unavailable, "the new version fails") : Status::success();
        };
        CYBRYD_CHECK(s.host.scriptHost().hotReloadScript(h, s.request()).failed());
        CYBRYD_CHECK(gKept(1).failed()); // the failed version's
        CYBRYD_CHECK(first(1).valueOr(-1) == 101);
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 6);
        calls = 0;
        CYBRYD_CHECK(s.invoke(h, "bump").ok());
        CYBRYD_CHECK(calls == 1);

        // A version that reloads its own script while it starts is refused, and the old one stays too.
        ErrorCode nested = ErrorCode::Ok;
        gAct = [&](i32 what) {
            if (what != 7) {
                return Status::success();
            }
            const Status st = s.host.scriptHost().hotReloadScript(h, s.request());
            nested = st.code();
            return st;
        };
        CYBRYD_CHECK(s.host.scriptHost().hotReloadScript(h, s.request()).failed());
        CYBRYD_CHECK(nested == ErrorCode::InvalidState);
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 6);
        CYBRYD_CHECK(first(1).valueOr(-1) == 101);
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects + 1); // the old version's own counter
        first = {};
        gKept = {};
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects);
    });
}

// A new version that starts well replaces the old one, and what it gave to C++ while it started keeps working.
CYBRYD_TEST(Hostile_ReloadKeepsWhatTheNewVersionGave) {
    forEachLanguage([](Stage& s) {
        const usize objects = s.host.objects().liveCount();
        int calls = 0;
        gAct = [&](i32 what) {
            calls += what == 3 ? 1 : 0;
            return Status::success();
        };
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        auto first = gKept;
        CYBRYD_CHECK(s.host.scriptHost().hotReloadScript(h, s.request()).ok());
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 6);
        CYBRYD_CHECK(first(1).failed()); // the old version's
        CYBRYD_CHECK(gKept(1).valueOr(-1) == 101);
        CYBRYD_CHECK(s.invoke(h, "bump").ok());
        CYBRYD_CHECK(calls == 1); // the new version's connection, not the old one's
        first = {};
        gKept = {};
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects);
    });
}

int main() { return cybryd::test::runAll("cybryd_hostile_tests"); }
