// CyBryd - tests/HostileTests.cpp
// The same hostile scripts in every language of the build (tests/hostile), against one host. Whatever a script does,
// the host keeps running and nothing the script held is used after it is gone; run under AddressSanitizer
// (CYBRYD_SANITIZE_ADDRESS) to see the second half.
//
// The scripts call Gate.act(n), and each test decides what it does:
//   hostile.*  leave(), leaveAndFail()  act(1), then act(2) or the refused act(9)
//              cling(c), listen(c), lend(c)  the same with a connection and a function given to C++
//              probe(bits, how) uses the object of a handle given by its bits (languages that see handles)
//              tie(c) connects to c.changed and returns the id; cut(c, id) disconnects that id
//   start.*    code that runs when the script is loaded: gives C++ a function (Gate.keep), makes a Counter and
//              connects to its signal (act(3)), then calls act(7)
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <clocale>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace cybryd;
using conformance::Counter;

namespace {

/// What Gate.act(n) does. act(9) is always refused.
std::function<Status(i32)> gAct;
cysigyr::ScriptFunction<i32(i32)> gKept; ///< by Gate.keep
u64 gSerial = 0;                         ///< what Gate.serial() returns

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
    static i32 weigh(Counter* c) { return c != nullptr ? c->value : -1; }
    static u64 serial() { return gSerial; }
    static std::string text(u32 length) { return std::string(length, 'x'); }
    static bool same(u64 id) { return id == gSerial; }
};

} // namespace

CYSIGYR_DECLARE_TYPE_NAME(Gate, "cybryd.tests.Gate");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Counter*, "cybryd.tests.CounterPointer"); // Gate::weigh

namespace {

struct Language {
    std::string label;
    std::string runtime;
    std::string extension; ///< of its scripts
    std::function<Result<std::unique_ptr<IBrydRuntime>>()> make;
    cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource;
    bool starts = true;              ///< a script of it runs code when it is loaded (start.*)
    [[nodiscard]] bool seesHandles() const { return extension == ".wasm" || extension == ".cs"; } ///< has probe
    [[nodiscard]] bool disconnects() const { return kind != cysigyr::ScriptSourceKind::GraphJson; } ///< has tie and cut
    bool reloadsWhileRunning = true; ///< an interpreted graph refuses: its variables live on in the new version

    /// The hostile script `name`, empty when the language has none.
    [[nodiscard]] std::string file(std::string_view name) const {
#if defined(CYBRYD_TEST_HOSTILE_WASM)
        if (extension == ".wasm") {
            return name == "hostile" || name == "misuse" || name == "numbers" ? CYBRYD_TEST_HOSTILE_WASM : "";
        }
#endif
        if ((name == "escape" && extension != ".luau" && extension != ".lua" && extension != ".as" && extension != ".cs") ||
            (name == "misuse" && extension == ".cygraph")) {
            return {};
        }
        return name == "start" && !starts ? std::string()
                                          : std::string(CYBRYD_TEST_HOSTILE_DIR) + "/" + std::string(name) + extension;
    }
};

std::vector<Language> languages() {
    std::vector<Language> list;
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    list.push_back({"luau", std::string(luau::kRuntimeName), ".luau", [] { return luau::createLuauRuntime(); }});
#endif
#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT
    list.push_back(
        {"luajit", std::string(luajit::kRuntimeName), ".lua", [] { return luajit::createLuaJitRuntime(); }});
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
    list.push_back({"angelscript", std::string(angelscript::kRuntimeName), ".as",
                    [] { return angelscript::createAngelScriptRuntime(); }});
#endif
#if defined(CYBRYD_WITH_WASM) && CYBRYD_WITH_WASM && defined(CYBRYD_TEST_HOSTILE_WASM)
    for (const std::string_view engine : wasm::availableEngines()) {
        list.push_back({"wasm " + std::string(engine), std::string(wasm::kRuntimeName), ".wasm",
                        [name = std::string(engine)] {
                            wasm::WasmRuntimeOptions options;
                            options.engine = name;
                            return wasm::createWasmRuntime(options);
                        },
                        cysigyr::ScriptSourceKind::PrecompiledBytecode, false});
    }
#endif
#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP && !defined(__ANDROID__)
    list.push_back(
        {"csharp", std::string(csharp::kRuntimeName), ".cs", [] { return csharp::createCSharpRuntime(); }});
#endif
#if defined(CYBRYD_WITH_PYTHON) && CYBRYD_WITH_PYTHON
    list.push_back(
        {"python", std::string(python::kRuntimeName), ".py", [] { return python::createPythonRuntime(); }});
#endif
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH
    list.push_back({"graph", std::string(graph::kRuntimeName), ".cygraph",
                    [] { return std::unique_ptr<IBrydRuntime>(graph::createNodalRuntime()); },
                    cysigyr::ScriptSourceKind::GraphJson, false, false});
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    list.push_back({"graph transpiled", std::string(graph::kRuntimeName), ".cygraph",
                    [] {
                        graph::NodalRuntimeOptions options;
                        options.execution = graph::Execution::Transpiled;
                        options.liveEditInterprets = false;
                        return std::unique_ptr<IBrydRuntime>(graph::createNodalRuntime(options));
                    },
                    cysigyr::ScriptSourceKind::GraphJson, false});
#endif
#endif
    return list;
}

class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    bool quiet = false; ///< for the tests that make thousands of errors
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        if (quiet) {
            return;
        }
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

    Stage(const Language& lang, std::string_view script) : language(lang) {
        std::printf("  -- %s\n", lang.label.c_str());
        std::ifstream file(lang.file(script), std::ios::binary);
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
                               type.template method<&Gate::weigh>("weigh", {"counter"})
                                   .flags(cysigyr::MethodFlags::ScriptCallable);
                               type.template method<&Gate::serial>("serial").flags(cysigyr::MethodFlags::ScriptCallable);
                               type.template method<&Gate::text>("text", {"length"})
                                   .flags(cysigyr::MethodFlags::ScriptCallable);
                               type.template method<&Gate::same>("same", {"id"})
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

    /// For the tests that make a script wait on purpose: the time it waits counts as its own.
    void withoutTimeLimit() {
        cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
        limits.maxExecutionTimeUs = 0;
        host.scriptHost().setContextLimits(host.contextOf(conformance::kFullProfile).value(), limits);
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

/// Runs `test` once per language that has the hostile script `script`; `test` stops at the first failed
/// CYBRYD_REQUIRE.
void forEachLanguage(std::string_view script, void (*test)(Stage&)) {
    for (const Language& lang : languages()) {
        if (lang.file(script).empty()) {
            continue;
        }
        Stage stage(lang, script);
        CYBRYD_REQUIRE(stage.ok);
        const int before = cybryd::test::failureCount();
        test(stage);
        if (cybryd::test::failureCount() != before) {
            std::printf("  ^^ %s failed\n", lang.label.c_str());
        }
    }
}

/// Ends the process when a script held it for too long: a limit that does not work must not hang the tests.
class Watchdog {
public:
    explicit Watchdog(std::string what, std::chrono::seconds limit = std::chrono::seconds(20))
        : thread_([this, what = std::move(what), limit] {
              std::unique_lock lock(mutex_);
              if (!done_.wait_for(lock, limit, [this] { return over_; })) {
                  std::printf("  STUCK: %s\n", what.c_str());
                  std::fflush(stdout);
                  std::_Exit(3);
              }
          }) {}
    ~Watchdog() {
        {
            std::scoped_lock lock(mutex_);
            over_ = true;
        }
        done_.notify_all();
        thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable done_;
    bool over_ = false;
    std::thread thread_;
};

bool gone(const Result<Variant>& r) { return r.failed() && r.status().code() == ErrorCode::NotFound; }

} // namespace

// A new version that fails when its code runs leaves the old one as it was, with its connections and functions; what
// the failed version gave to C++ goes with it.
CYBRYD_TEST(Hostile_ReloadThatFailsKeepsTheOldVersion) {
    forEachLanguage("start", [](Stage& s) {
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
    forEachLanguage("start", [](Stage& s) {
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

// A script unloaded by the C++ function it is calling: that call goes on to its end, then nothing of the script is left.
CYBRYD_TEST(Hostile_UnloadedWhileItRuns) {
    forEachLanguage("hostile", [](Stage& s) {
        const usize objects = s.host.objects().liveCount();
        cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        int after = 0;
        gAct = [&](i32 what) {
            after += what == 2 ? 1 : 0;
            return what == 1 ? s.host.scriptHost().unloadScript(h) : Status::success();
        };
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
        CYBRYD_CHECK(after == 1);
        CYBRYD_CHECK(gone(s.invoke(h, "leave")));

        // The same, with an error afterwards: it comes back as an error.
        h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        CYBRYD_CHECK(s.invoke(h, "leaveAndFail").failed());
        CYBRYD_CHECK(gone(s.invoke(h, "leave")));

        // What the script gives C++ after it was unloaded dies with the call.
        h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        {
            Counter c{};
            c.value = 6;
            int late = 0;
            gAct = [&](i32 what) {
                late += what == 3 ? 1 : 0;
                return what == 1 ? s.host.scriptHost().unloadScript(h) : Status::success();
            };
            CYBRYD_CHECK(asInt(s.invoke(h, "cling", {Variant::fromPtr(&c)})) == 7);
            (void)c.add(1);
            CYBRYD_CHECK(late == 0);
            CYBRYD_CHECK(c.fire() == -1);
            CYBRYD_CHECK(gone(s.invoke(h, "leave")));
            s.host.tick(0.0f);
        }
        CYBRYD_CHECK(s.host.scriptHost().findRuntime(s.language.runtime)->stats().loadedModules == 0);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects);
    });
}

// The same from a function of the script that C++ calls: a signal callback, then a stored function.
CYBRYD_TEST(Hostile_UnloadedByItsCallback) {
    forEachLanguage("hostile", [](Stage& s) {
        Counter c{};
        cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        int after = 0;
        gAct = [&](i32 what) {
            after += what == 2 ? 1 : 0;
            return what == 1 ? s.host.scriptHost().unloadScript(h) : Status::success();
        };
        CYBRYD_CHECK(s.invoke(h, "listen", {Variant::fromPtr(&c)}).ok());
        (void)c.add(1);
        CYBRYD_CHECK(after == 1);
        (void)c.add(1);
        CYBRYD_CHECK(after == 1);
        CYBRYD_CHECK(gone(s.invoke(h, "leave")));

        h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        CYBRYD_CHECK(s.invoke(h, "lend", {Variant::fromPtr(&c)}).ok());
        CYBRYD_CHECK(c.fire() == c.value + 1);
        CYBRYD_CHECK(after == 2);
        CYBRYD_CHECK(c.fire() == -1);
        CYBRYD_CHECK(gone(s.invoke(h, "leave")));
        s.host.tick(0.0f);
    });
}

// Unloaded by an inner call while an outer one of the same script still runs.
CYBRYD_TEST(Hostile_UnloadedInANestedCall) {
    forEachLanguage("hostile", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        int depth = 0;
        int after = 0;
        gAct = [&](i32 what) {
            if (what == 2) {
                ++after;
                return Status::success();
            }
            if (++depth < 3) {
                CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
                return Status::success();
            }
            return s.host.scriptHost().unloadScript(h);
        };
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
        CYBRYD_CHECK(after == 3);
        CYBRYD_CHECK(gone(s.invoke(h, "leave")));
        s.host.tick(0.0f);
    });
}

// Another thread calls a function of the script while the script runs, so it waits; the script is unloaded meanwhile.
// The call that waited finds the script gone, whether the runtime is still there or not.
CYBRYD_TEST(Hostile_UnloadedWhileAnotherThreadCalls) {
    forEachLanguage("hostile", [](Stage& s) {
        s.withoutTimeLimit();
        for (const bool shutdown : {false, true}) {
            Counter c{};
            const cysigyr::HostScriptHandle h = s.load();
            CYBRYD_REQUIRE(h.isValid());
            CYBRYD_REQUIRE(s.invoke(h, "lend", {Variant::fromPtr(&c)}).ok());
            const auto lent = c.stored; // this thread's own reference on the script's function
            std::atomic<bool> calling{false};
            std::optional<Result<i32>> late;
            std::thread other;
            gAct = [&](i32 what) {
                if (what != 1 || other.joinable()) {
                    return Status::success();
                }
                other = std::thread([&] {
                    calling = true;
                    late.emplace(lent(1));
                });
                while (!calling) {
                    std::this_thread::yield();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(30)); // it is waiting for the script by now
                return s.host.scriptHost().unloadScript(h);
            };
            CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
            if (shutdown) {
                s.host.scriptHost().setDebugHook(nullptr);
                s.host.shutdown();
            }
            CYBRYD_REQUIRE(other.joinable());
            other.join();
            CYBRYD_CHECK(late && late->failed() && late->status().code() == ErrorCode::InvalidState);
            CYBRYD_CHECK(lent(1).failed());
        }
    });
}

// A script undoes the connections it made, never those of the engine or of another script: ids are numbers in a row,
// which it can count.
CYBRYD_TEST(Hostile_CannotUndoForeignConnections) {
    forEachLanguage("hostile", [](Stage& s) {
        if (!s.language.disconnects()) {
            return;
        }
        Counter c{};
        int engine = 0;
        int scripts = 0;
        gAct = [&](i32 what) {
            scripts += what == 3 ? 1 : 0;
            return Status::success();
        };
        const auto engineId = c.changed.connect([&](i32) { ++engine; });
        const cysigyr::HostScriptHandle victim = s.load();
        const cysigyr::HostScriptHandle thief = s.load();
        CYBRYD_REQUIRE(victim.isValid() && thief.isValid());
        const i64 theirs = asInt(s.invoke(victim, "tie", {Variant::fromPtr(&c)}));
        CYBRYD_REQUIRE(theirs > 0);
        for (const i64 id : {static_cast<i64>(engineId), theirs, theirs + 1, i64{0}}) {
            const Result<Variant> r = s.invoke(thief, "cut", {Variant::fromPtr(&c), Variant(id)});
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::PermissionDenied);
        }
        (void)c.add(1);
        CYBRYD_CHECK(engine == 1);
        CYBRYD_CHECK(scripts == 1);

        // Its own connection, once.
        const i64 mine = asInt(s.invoke(thief, "tie", {Variant::fromPtr(&c)}));
        CYBRYD_CHECK(asInt(s.invoke(thief, "cut", {Variant::fromPtr(&c), Variant(mine)})) == 1);
        CYBRYD_CHECK(s.invoke(thief, "cut", {Variant::fromPtr(&c), Variant(mine)}).failed());
        // On another object the id means nothing.
        Counter other{};
        const i64 again = asInt(s.invoke(thief, "tie", {Variant::fromPtr(&c)}));
        CYBRYD_CHECK(s.invoke(thief, "cut", {Variant::fromPtr(&other), Variant(again)}).failed());
        (void)c.add(1);
        CYBRYD_CHECK(engine == 2);
        CYBRYD_CHECK(scripts == 3);
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(thief).ok());
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(victim).ok());
        (void)c.add(1);
        CYBRYD_CHECK(engine == 3);
        CYBRYD_CHECK(scripts == 3);
        CYBRYD_CHECK(c.changed.disconnect(engineId));
        s.host.objects().onObjectDestroying(&other);
        s.host.objects().onObjectDestroying(&c);
    });
}

// Errors leave nothing behind: a script that failed ten thousand times in a row works as before.
CYBRYD_TEST(Hostile_SurvivesErrorsInARow) {
    forEachLanguage("hostile", [](Stage& s) {
        const usize objects = s.host.objects().liveCount();
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        Counter c{};
        CYBRYD_CHECK(s.invoke(h, "lend", {Variant::fromPtr(&c)}).ok());
        bool refuse = true;
        gAct = [&](i32) { return refuse ? Status(ErrorCode::Unavailable, "refused") : Status::success(); };
        s.hook.quiet = true;
        int failures = 0;
        for (int i = 0; i < 10000; ++i) {
            const Result<Variant> r = s.invoke(h, "leaveAndFail");
            failures += r.failed() && r.status().code() == ErrorCode::Unavailable ? 1 : 0;
        }
        CYBRYD_CHECK(failures == 10000);
        failures = 0;
        for (int i = 0; i < 10000; ++i) { // the same through a function the script gave
            failures += c.stored(1).failed() ? 1 : 0;
        }
        CYBRYD_CHECK(failures == 10000);
        s.hook.quiet = false;
        refuse = false;
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
        CYBRYD_CHECK(c.stored(1).valueOr(-1) == 2);
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        s.host.objects().onObjectDestroying(&c);
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects);
    });
}

// A whole number of 64 bits, an identifier say, goes through a script as it is: a double holds those up to 2^53 only.
CYBRYD_TEST(Hostile_NumbersKeepTheirValue) {
    forEachLanguage("numbers", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        for (const u64 id : {u64{5}, u64{1} << 53, (u64{1} << 53) + 1, u64{1} << 60, (u64{1} << 63) - 1, u64{1} << 63, ~u64{0}}) {
            gSerial = id;
            const Result<Variant> fetched = s.invoke(h, "fetch");
            const bool same = fetched.ok() && fetched.value().asU64() == id;
            const i64 known = asInt(s.invoke(h, "known", {Variant(id)}));
            CYBRYD_CHECK(same && known == 1);
            if (!same || known != 1) {
                std::printf("  %llu: %llu, %d\n", static_cast<unsigned long long>(id),
                            static_cast<unsigned long long>(fetched.ok() ? fetched.value().asU64().value_or(0) : 0),
                            static_cast<int>(known));
            }
        }
        for (const i64 n : {i64{0}, i64{-5}, -(i64{1} << 53), -(i64{1} << 53) - 1, (i64{1} << 53) + 1, std::numeric_limits<i64>::max(),
                            std::numeric_limits<i64>::min()}) {
            const Result<Variant> back = s.invoke(h, "echo", {Variant(n)});
            CYBRYD_CHECK(back.ok() && back.value().asI64() == n);
        }
    });
}

// What a script does with such a number, and what it cannot do.
CYBRYD_TEST(Hostile_LargeNumbersAreValues) {
    forEachLanguage("numbers", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const Variant big(static_cast<u64>((u64{1} << 53) + 1));
        const Variant bigger(~u64{0});
        if (s.language.runtime == "luau" || s.language.runtime == "luajit" || s.language.runtime == "csharp") {
            CYBRYD_CHECK(asInt(s.invoke(h, "large")) == 0);
        } else if (s.language.extension == ".cygraph") {
            CYBRYD_CHECK(s.invoke(h, "below", {big, bigger}).valueOr(Variant()).asBool() == true);
            CYBRYD_CHECK(s.invoke(h, "below", {bigger, big}).valueOr(Variant()).asBool() == false);
            CYBRYD_CHECK(s.invoke(h, "below", {Variant(i64{1}), Variant(i64{2})}).valueOr(Variant()).asBool() == true);
            CYBRYD_CHECK(s.invoke(h, "below", {Variant(i64{1}), big}).failed()); // no answer, rather than a wrong one
            CYBRYD_CHECK(s.invoke(h, "plus", {big}).failed());
            CYBRYD_CHECK(asInt(s.invoke(h, "plus", {Variant(i64{4})})) == 5);
        }
    });
}

// A number that does not fit the type a script declares fails the call: it is not cut to fit.
CYBRYD_TEST(Hostile_NumbersAreNotCut) {
    forEachLanguage("numbers", [](Stage& s) {
        const bool typed = s.language.runtime == "angelscript" || s.language.runtime == "csharp";
        if (!typed && s.language.runtime != "wasm") {
            return; // its parameters have no type
        }
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        struct Case {
            const char* name;
            Variant value;
            std::optional<i64> expected; ///< nullopt: refused
        };
        const auto check = [&](std::initializer_list<Case> cases) {
            for (const Case& c : cases) {
                const Result<Variant> r = s.invoke(h, c.name, {c.value});
                const bool right = c.expected ? r.ok() && asInt(r) == *c.expected
                                              : r.failed() && (r.status().code() == ErrorCode::OutOfRange ||
                                                               r.status().code() == ErrorCode::InvalidArgument);
                CYBRYD_CHECK(right);
                if (!right) {
                    std::printf("  %s(%g) gave %lld: %s\n", c.name, c.value.asF64().value_or(-1.0),
                                static_cast<long long>(r.ok() ? asInt(r) : -1), r.failed() ? r.status().message() : "ok");
                }
            }
        };
        const bool wasm = !typed;
        check({{"whole", Variant(i64{2147483647}), 2147483647},
               {"whole", Variant(i64{-2147483648}), -2147483648},
               {"whole", Variant((i64{1} << 32) + 5), std::nullopt},
               {"whole", Variant(-(i64{1} << 31) - 1), std::nullopt},
               {"whole", Variant(~u64{0}), std::nullopt},
               {"whole", Variant(4e9), wasm ? std::optional<i64>(-294967296) : std::nullopt}, // i32 is unsigned as well there
               {"whole", Variant(1e19), std::nullopt},
               {"whole", Variant(-7.0), -7},
               {"whole", Variant(std::numeric_limits<f64>::quiet_NaN()), std::nullopt},
               {"whole", Variant(true), 1},
               {"echo", Variant(1e300), std::nullopt},
               {"echo", Variant(-1e300), std::nullopt},
               {"real", Variant(1e300), std::nullopt},
               {"real", Variant(2.0), 2},
               {"real", Variant(i64{3}), 3}});
        if (typed) {
            check({{"tiny", Variant(i64{127}), 127},
                   {"tiny", Variant(i64{-128}), -128},
                   {"tiny", Variant(i64{300}), std::nullopt},
                   {"tiny", Variant(i64{-129}), std::nullopt},
                   {"small", Variant(i64{65535}), 65535},
                   {"small", Variant(i64{65536}), std::nullopt},
                   {"small", Variant(i64{-1}), std::nullopt},
                   {"small", Variant(1.5), std::nullopt},
                   {"echo", Variant(~u64{0}), std::nullopt},
                   {"natural", Variant(i64{-1}), std::nullopt},
                   {"natural", Variant(1.5), std::nullopt},
                   {"natural", Variant(1e20), std::nullopt},
                   {"natural", Variant(i64{9}), 9}});
        }
        if (s.language.runtime == "csharp") {
            check({{"choice", Variant(i64{255}), 255}, {"choice", Variant(i64{256}), std::nullopt}});
            const Result<Variant> largest = s.invoke(h, "largest");
            CYBRYD_CHECK(largest.ok() && largest.value().asU64() == ~u64{0});
        }
    });
}

/// The process in a language that writes 1,5, when the machine has one.
class DecimalComma {
public:
    DecimalComma() : before_(std::setlocale(LC_ALL, nullptr)) {
        for (const char* name : {"fr-FR", "fr_FR.UTF-8", "de_DE.UTF-8", "fr_FR", "de_DE"}) {
            if (std::setlocale(LC_ALL, name) != nullptr && std::localeconv()->decimal_point[0] == ',') {
                set_ = true;
                return;
            }
        }
        std::printf("  no language with a decimal comma here\n");
    }
    ~DecimalComma() { std::setlocale(LC_ALL, before_.c_str()); }
    DecimalComma(const DecimalComma&) = delete;
    DecimalComma& operator=(const DecimalComma&) = delete;
    [[nodiscard]] bool isSet() const noexcept { return set_; }

private:
    std::string before_;
    bool set_ = false;
};

// An editor speaks the language of its user, often one that writes 1,5: a script does not change with it.
CYBRYD_TEST(Hostile_NumbersInAnyLanguage) {
    const DecimalComma comma;
    if (!comma.isSet()) {
        return;
    }
    forEachLanguage("numbers", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        if (s.language.extension == ".wasm") {
            return; // its numbers are never text
        }
        const Result<Variant> r = s.invoke(h, "half");
        CYBRYD_CHECK(r.ok() && r.value().asF64() == (s.language.extension == ".cygraph" ? 0.5 : 0.0));
        std::printf("  %s, %g\n", r.status().message(), r.valueOr(Variant()).asF64().value_or(-1.0));
    });
}

// Two runs of a game give the same world: a replay, or a comparison between machines, needs it.
CYBRYD_TEST(Hostile_TheSameAtEachRun) {
    static std::map<std::string, std::string> before;
    before.clear();
    for (int run = 0; run < 4; ++run) {
        forEachLanguage("numbers", [](Stage& s) {
            const std::string& runtime = s.language.runtime;
            if (runtime != "luau" && runtime != "luajit") {
                return; // no random numbers and no unordered tables in the others, or those of .NET and Python
            }
            const cysigyr::HostScriptHandle h = s.load();
            if (s.language.extension == ".cygraph") {
                return;
            }
            CYBRYD_REQUIRE(h.isValid());
            const Result<Variant> r = s.invoke(h, "draw");
            CYBRYD_REQUIRE(r.ok());
            const std::string now(r.value().asStringView().value_or(std::string_view{}));
            CYBRYD_CHECK(now.size() > 200);
            const auto [first, isFirst] = before.emplace(runtime, now);
            CYBRYD_CHECK(first->second == now);
            if (first->second != now) {
                std::printf("  %s\n  %s\n", first->second.substr(0, 110).c_str(), now.substr(0, 110).c_str());
            }
        });
    }
}

// What is no connection undoes none: not the nearest one either.
CYBRYD_TEST(Hostile_DisconnectsOnlyAConnection) {
    forEachLanguage("hostile", [](Stage& s) {
        const std::string& runtime = s.language.runtime;
        if (runtime != "luau" && runtime != "luajit" && runtime != "python") {
            return; // a connection is an integer there: see Hostile_NumbersAreNotCut
        }
        int calls = 0;
        gAct = [&](i32) { return ++calls, Status::success(); };
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        Counter c{};
        const f64 id = s.invoke(h, "tie", {Variant::fromPtr(&c)}).valueOr(Variant()).asF64().value_or(0.0);
        CYBRYD_REQUIRE(id > 0.0);
        s.hook.quiet = true;
        constexpr f64 kInfinity = std::numeric_limits<f64>::infinity();
        for (const f64 wrong : {id + 0.5, -id, -0.5, 0.0, 1e300, -1e300, kInfinity, -kInfinity, kInfinity - kInfinity,
                                18446744073709551616.0 + id}) {
            CYBRYD_CHECK(s.invoke(h, "cut", {Variant::fromPtr(&c), Variant(wrong)}).failed());
            calls = 0;
            c.changed.emit(1);
            CYBRYD_CHECK(calls == 1);
            if (calls != 1) {
                std::printf("  %g undid %g\n", wrong, id);
                return;
            }
        }
        for (const Variant& wrong : {Variant(~u64{0}), Variant(i64{-9007199254740995}), Variant("x"), Variant()}) {
            CYBRYD_CHECK(s.invoke(h, "cut", {Variant::fromPtr(&c), wrong}).failed());
        }
        CYBRYD_CHECK(s.invoke(h, "cut", {Variant::fromPtr(&c), Variant(static_cast<i64>(id))}).ok());
        calls = 0;
        c.changed.emit(1);
        CYBRYD_CHECK(calls == 0);
        s.host.objects().onObjectDestroying(&c);
    });
}

// The strings of C++ that a module left there count: it cannot fill the memory of the host with them.
CYBRYD_TEST(Hostile_WasmStringsAreCounted) {
    forEachLanguage("hostile", [](Stage& s) {
        if (s.language.extension != ".wasm") {
            return;
        }
        cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
        limits.maxExecutionTimeUs = 0;
        limits.maxInstructions = 0;
        limits.maxMemoryBytes = 32u << 20;
        s.host.scriptHost().setContextLimits(s.host.contextOf(conformance::kFullProfile).value(), limits);
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const Result<Variant> left = s.invoke(h, "hoard", {Variant(i64{0}), Variant(i64{400})}); // 400 MiB
        CYBRYD_CHECK(left.failed() && left.status().code() == ErrorCode::OutOfMemory);
        CYBRYD_CHECK(asInt(s.invoke(h, "hoard", {Variant(i64{0}), Variant(i64{20})})) == 20); // forgotten with the call
        CYBRYD_CHECK(asInt(s.invoke(h, "hoard", {Variant(i64{1}), Variant(i64{400})})) == 400);
        CYBRYD_CHECK(asInt(s.invoke(h, "hoard", {Variant(i64{2}), Variant(i64{400})})) == 400);
        s.hook.quiet = true;
        CYBRYD_CHECK(s.invoke(h, "hoard", {Variant(i64{3}), Variant(i64{3})}).failed()); // each only once
    });
}

// What a script found in the API is looked up again when the API changed, wherever the new one is in memory.
CYBRYD_TEST(Hostile_ReferencesFollowTheApi) {
    forEachLanguage("numbers", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const Watchdog watch(s.language.label, std::chrono::seconds(60));
        s.hook.quiet = true;
        const cysigyr::ScriptContextId context = s.host.contextOf(conformance::kFullProfile).value();
        const ModuleId gate = ModuleId::fromName("cybryd.tests.gate");
        gSerial = 7;
        constexpr int kTurns = 300;
        int right = 0;
        int back = 0; // how often a new API is where an old one was
        for (int i = 0; i < kTurns; ++i) {
            const bool found = asInt(s.invoke(h, "fetch")) == 7; // finds Gate.serial
            const void* const first = s.host.surface(context).value().get();
            (void)s.reg.unregisterModule(gate);
            (void)s.invoke(h, "echo", {Variant(i64{1})}); // a second API, that the script does not look at
            CYBRYD_REQUIRE(s.installGate());
            (void)s.reg.unregisterModule(gate);
            const bool refused = s.invoke(h, "fetch").failed(); // a third, without Gate
            back += s.host.surface(context).value().get() == first ? 1 : 0;
            right += found && refused ? 1 : 0;
            CYBRYD_REQUIRE(s.installGate());
        }
        std::printf("  %d of %d, %d at the same place\n", right, kTurns, back);
        CYBRYD_CHECK(right == kTurns);
    });
}

// The host gets the code of the error that ended the call, not that of one the script caught before.
CYBRYD_TEST(Hostile_CaughtErrorsAreOver) {
    forEachLanguage("hostile", [](Stage& s) {
        const bool lua = s.language.runtime == "luau" || s.language.runtime == "luajit";
        if (!lua && s.language.runtime != "angelscript" && s.language.runtime != "csharp" && s.language.runtime != "python") {
            return; // nothing catches an error in a graph, nor a trap in a module
        }
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        for (const i64 how : {i64{0}, i64{1}, i64{2}}) { // caught; caught and thrown again; a recursion caught
            if (how == 2 && !lua) {
                continue;
            }
            const Result<Variant> r = s.invoke(h, "swallow", {Variant(how)});
            CYBRYD_CHECK(r.failed());
            std::printf("  %d: %s\n", static_cast<int>(how), r.status().message());
            CYBRYD_CHECK(r.status().code() == (how == 1 ? ErrorCode::PermissionDenied : ErrorCode::Internal));
        }
    });
}

// No script escapes its limits: neither by catching their error, nor inside a function of its standard library.
CYBRYD_TEST(Hostile_CannotEscapeTheLimits) {
    forEachLanguage("escape", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const ScriptContextId context = s.host.contextOf(conformance::kFullProfile).value();
        cysigyr::ScriptLimits none = cysigyr::ScriptLimits::trustedGameplay();
        none.maxExecutionTimeUs = 0;
        none.maxInstructions = 0;
        none.maxMemoryBytes = 0;
        s.host.scriptHost().setContextLimits(context, none);
        CYBRYD_REQUIRE(asInt(s.invoke(h, "prepare")) == 1);
        bool endless = true;
        for (const std::string_view name :
             {"loop", "caught", "caughtOnce", "caughtTwice", "caughtByHandler", "resumed", "wrapped", "sort", "reverse",
              "pattern", "patternMatch", "patternGmatch", "patternGsub", "patternScan", "patternBalance", "patternCapture",
              "patternLong", "patternClass", "plainFind", "plainLoop",
              "finite", // from here, attacks that may end by themselves when nothing is quadratic any more
              "plainFindLast", "findOf", "findNotOf", "findLastOf", "findLastNotOf", "splitEmpty", "splitLong",
              "splitMany", "move", "insertFar", "insertFront", "removeFront", "sortBig", "concatEmpty", "nextOfNothing",
              "pairsOfNothing", "findInTable", "cloneTable", "createTable", "fillBuffer", "maxn", "copyArray",
              "reverseArray", "copyString", "joinString"}) {
            endless = endless && name != "finite" && !(name == "plainFind" && s.language.runtime == "angelscript");
            for (const bool timed : {true, false}) { // by the clock alone, then by the instructions alone
                if (!timed && s.language.runtime == "luajit" && (name == "nextOfNothing" || name == "pairsOfNothing")) {
                    continue; // known: the holes of a table count as one instruction, only the clock sees them
                }
                cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
                limits.maxExecutionTimeUs = timed ? 50'000 : 0;
                limits.maxInstructions = timed ? 0 : 2'000'000;
                limits.maxMemoryBytes = 512u << 20u;
                s.host.scriptHost().setContextLimits(context, limits);
                const Watchdog watchdog(s.language.label + " " + std::string(name) + (timed ? ", timed" : ", counted"));
                const auto start = std::chrono::steady_clock::now();
                const Result<Variant> r = s.invoke(h, "attack", {Variant::fromOwnedString(name)});
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start).count();
                if (r.ok() && asInt(r) == -1) {
                    break; // not in this language
                }
                std::printf("  %.*s: %lld ms\n", static_cast<int>(name.size()), name.data(), static_cast<long long>(ms));
                CYBRYD_CHECK(!endless || (r.failed() && r.status().code() == ErrorCode::Timeout));
                CYBRYD_CHECK(ms < 5000); // far above the limit: a slow machine is no failure, a lost limit is
                CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7);
            }
        }
    });
}

// WebAssembly has no library: what a module does without calling the host is out of sight of every host function.
CYBRYD_TEST(Hostile_ModulesRunUnderTheLimits) {
    forEachLanguage("hostile", [](Stage& s) {
        if (s.language.extension != ".wasm") {
            return;
        }
        static constexpr std::array<const char*, 7> names{"loop", "recursion", "fill", "copy", "fills in a row", "grow", "nested"};
        for (usize how = 0; how < names.size(); ++how) {
            for (const bool timed : {true, false}) {
                const cysigyr::HostScriptHandle h = s.load(); // memory that has grown stays so
                CYBRYD_REQUIRE(h.isValid());
                cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
                limits.maxExecutionTimeUs = timed ? 50'000 : 0;
                limits.maxInstructions = timed ? 0 : 10'000'000;
                s.host.scriptHost().setContextLimits(s.host.contextOf(conformance::kFullProfile).value(), limits);
                const Watchdog watchdog(s.language.label + " " + names[how] + (timed ? ", timed" : ", counted"));
                Counter c{};
                const auto start = std::chrono::steady_clock::now();
                const Result<Variant> r =
                    s.invoke(h, "attackWith", {Variant(static_cast<i64>(how)), Variant::fromPtr(&c)});
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start).count();
                std::printf("  %s, %s: %lld ms\n", names[how], timed ? "timed" : "counted", static_cast<long long>(ms));
                CYBRYD_CHECK((r.failed() && r.status().code() == ErrorCode::Timeout) || how == 4 || how == 5);
                CYBRYD_CHECK(ms < 5000);
                CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7);
                s.host.objects().onObjectDestroying(&c);
                CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
            }
        }
    });
}

#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP && !defined(__ANDROID__)
// .NET stops no thread, counts the memory of no script, and ends the process when the stack is full: a script stops at
// the checkpoints its compiler put in it.
CYBRYD_TEST(Hostile_CSharpRunsUnderTheLimits) {
    forEachLanguage("escape", [](Stage& s) {
        if (s.language.extension != ".cs") {
            return;
        }
        s.hook.quiet = true;
        cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const ScriptContextId context = s.host.contextOf(conformance::kFullProfile).value();
        const auto attack = [&](std::string_view name, ErrorCode expected, cysigyr::ScriptLimits limits) {
            s.host.scriptHost().setContextLimits(context, limits);
            const Watchdog watchdog("csharp " + std::string(name));
            const auto start = std::chrono::steady_clock::now();
            const Result<Variant> r = s.invoke(h, "attack", {Variant::fromOwnedString(name)});
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - start).count();
            std::printf("  %.*s: %lld ms\n", static_cast<int>(name.size()), name.data(), static_cast<long long>(ms));
            CYBRYD_CHECK(r.failed() && r.status().code() == expected);
            CYBRYD_CHECK(ms < 5000);
            CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7);
        };
        cysigyr::ScriptLimits none = cysigyr::ScriptLimits::trustedGameplay();
        none.maxExecutionTimeUs = 0;
        none.maxInstructions = 0;
        none.maxMemoryBytes = 0;
        for (const std::string_view name :
             {"wrapped", "emptyWhile", "emptyFor", "emptyDo", "nested", "gotoBack", "gotoFromCatch", "gotoCase",
              "property", "iterator", "foreach", "predicate", "query", "local", "delegate", "async", "asyncForgotten",
              "dispose", "hostCalls", "hostCallsCaught", "library", "initializer"}) {
            cysigyr::ScriptLimits limits = none;
            limits.maxExecutionTimeUs = 50'000;
            attack(name, ErrorCode::Timeout, limits);
            limits = none;
            limits.maxInstructions = name == "library" || name == "predicate" ? 20 : 2'000'000; // each turn takes long
            attack(name, ErrorCode::Timeout, limits);
        }
        for (const std::string_view name :
             {"deep", "deepCaught", "deepProperty", "deepIndexer", "deepLambda", "deepLocal", "deepOperator",
              "deepConversion", "deepText", "deepEquals", "deepNew", "deepNewByBase", "deepIterator", "deepAsync",
              "deepMutual"}) {
            attack(name, ErrorCode::Overflow, none);
        }
        cysigyr::ScriptLimits small = none;
        small.maxMemoryBytes = 64u << 20u;
        for (const std::string_view name :
             {"bytes", "objects", "text", "bytesCaught", "oneArray", "kept", "keptObjects", "kept"}) {
            attack(name, ErrorCode::OutOfMemory, small);
            CYBRYD_CHECK(!name.starts_with("kept") || s.invoke(h, "drop").ok());
        }
        // What nothing holds is not the script's any more, and what it lets go of comes back to it.
        for (int i = 0; i < 2; ++i) {
            CYBRYD_CHECK(asInt(s.invoke(h, "garbage")) >= 2048);
        }
        for (int round = 0; round < 2; ++round) {
            int calls = 0;
            ErrorCode code = ErrorCode::Ok;
            while (code == ErrorCode::Ok && calls < 1000) {
                ++calls;
                const Result<Variant> r = s.invoke(h, "keep", {Variant(static_cast<i64>(1u << 20u))});
                code = r.failed() ? r.status().code() : ErrorCode::Ok;
            }
            std::printf("  kept across calls: refused after %d MiB\n", calls);
            CYBRYD_CHECK(code == ErrorCode::OutOfMemory && calls > 56 && calls < 80); // of 64
            CYBRYD_CHECK(s.invoke(h, "drop").ok());
        }
        s.hook.quiet = false;
    });
}

// Several hosts on several threads: the one that is stopped is the one that went over its limit.
CYBRYD_TEST(Hostile_CSharpLimitsHoldForTheirScript) {
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&wrong, t] {
            for (const Language& lang : languages()) {
                if (lang.extension != ".cs") {
                    continue;
                }
                Stage s(lang, "escape");
                s.hook.quiet = true;
                const cysigyr::HostScriptHandle h = s.load();
                cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
                limits.maxInstructions = 0;
                limits.maxExecutionTimeUs = t % 2 == 0 ? 10'000 : 5'000'000;
                limits.maxMemoryBytes = 64u << 20u;
                s.host.scriptHost().setContextLimits(s.host.contextOf(conformance::kFullProfile).value(), limits);
                const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
                for (int i = 0; std::chrono::steady_clock::now() < end; ++i) {
                    const Result<Variant> r =
                        t % 2 == 0 ? s.invoke(h, "attack", {Variant::fromOwnedString(i % 2 == 0 ? "loop" : "kept")})
                                   : s.invoke(h, i % 2 == 0 ? "work" : "garbage");
                    const bool right = t % 2 != 0 ? r.ok()
                                                  : r.failed() && (r.status().code() == ErrorCode::Timeout ||
                                                                   (i % 2 != 0 && r.status().code() == ErrorCode::OutOfMemory));
                    if (!right && wrong++ < 5) {
                        std::printf("  thread %d, call %d: %s\n", t, i, r.ok() ? "went through" : r.status().message());
                    }
                    if (t % 2 == 0 && i % 2 != 0) {
                        wrong += s.invoke(h, "drop").ok() ? 0 : 1;
                    }
                }
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    CYBRYD_CHECK(wrong == 0);
}
#endif

// The standard library of a language, and what CyBryd adds to it, given arguments they cannot use: dates that do not
// exist, formats that mean nothing, sizes and addresses out of range. Each call works or fails; the C library of
// Windows ends the process for some of them.
CYBRYD_TEST(Hostile_MisusesItsLibrary) {
    forEachLanguage("misuse", [](Stage& s) {
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        s.hook.quiet = true;
        int calls = 0;
        int refused = 0;
        for (;; ++calls) {
            const Watchdog watchdog(s.language.label + " misuse " + std::to_string(calls));
            const Result<Variant> r = s.invoke(h, "misuse", {Variant(static_cast<i64>(calls))});
            if (r.ok() && asInt(r) == -1) {
                break;
            }
            refused += r.failed() ? 1 : 0;
        }
        s.hook.quiet = false;
        std::printf("  %d calls, %d refused\n", calls, refused);
        CYBRYD_CHECK(calls > 20 && refused > 0 && refused < calls);
        CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7);
    });
}

// What a script runs while it is loaded runs under the limits too: its top level, the initializers of its global variables.
CYBRYD_TEST(Hostile_LoadsUnderTheLimits) {
    forEachLanguage("escape", [](Stage& s) {
        const ScriptContextId context = s.host.contextOf(conformance::kFullProfile).value();
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const std::string good = s.source;
        s.source += s.language.runtime == "angelscript" ? "\nint stuck() { forever(); return 1; }\nint value = stuck();\n"
                    : s.language.runtime == "csharp"
                        ? "\nstatic class Start { [ModuleInitializer] internal static void Run() => Script.forever(); }\n"
                        : "\nforever()\n";
        for (const bool timed : {true, false}) {
            cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
            limits.maxExecutionTimeUs = timed ? 50'000 : 0;
            limits.maxInstructions = timed ? 0 : 2'000'000;
            s.host.scriptHost().setContextLimits(context, limits);
            const Watchdog watchdog(s.language.label + (timed ? " load, timed" : " load, counted"));
            const auto loaded = s.host.loadScript(conformance::kFullProfile, s.request(), s.language.runtime);
            CYBRYD_CHECK(loaded.failed() && loaded.status().code() == ErrorCode::Timeout);
            const Status reloaded = s.host.scriptHost().hotReloadScript(h, s.request());
            CYBRYD_CHECK(reloaded.failed() && reloaded.code() == ErrorCode::Timeout);
            CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7); // the version that works stays
        }
        s.source = good;
        CYBRYD_CHECK(s.load().isValid());
    });
}

#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
// The arrays of AngelScript call the script back: to compare, copy, create or destroy an element. One that changes the
// array from there is refused or works, and never makes the array point outside of itself.
CYBRYD_TEST(Hostile_ChangesAnArrayInUse) {
    static const Language language{"angelscript", std::string(angelscript::kRuntimeName), ".as",
                                   [] { return angelscript::createAngelScriptRuntime(); }};
    const Watchdog watchdog("angelscript arrays");
    Stage s(language, "reenter");
    CYBRYD_REQUIRE(s.ok);
    const cysigyr::HostScriptHandle h = s.load();
    CYBRYD_REQUIRE(h.isValid());
    cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::trustedGameplay();
    limits.maxExecutionTimeUs = 0; // slow with a sanitizer
    limits.maxInstructions = 0;
    s.host.scriptHost().setContextLimits(s.host.contextOf(conformance::kFullProfile).value(), limits);
    CYBRYD_CHECK(asInt(s.invoke(h, "sorts")) == 1);
    s.hook.quiet = true;
    int attacks = 0;
    for (;; ++attacks) {
        const Result<Variant> r = s.invoke(h, "attack", {Variant(static_cast<i64>(attacks))});
        if (r.ok() && asInt(r) == -1) {
            break;
        }
        const Result<Variant> whole = s.invoke(h, "whole");
        if (whole.failed() || asInt(whole) != 1) {
            std::printf("  attack %d: %s\n", attacks, whole.failed() ? whole.status().message() : "not whole");
            CYBRYD_CHECK(false);
        }
    }
    s.hook.quiet = false;
    CYBRYD_CHECK(attacks == 120);
}

// The destructors of script classes run where the script is not called: when it is unloaded, when what C++ held is
// released, when the garbage is collected, when the engine closes.
CYBRYD_TEST(Hostile_DestructorsRunUnderTheLimits) {
    static const Language language{"angelscript", std::string(angelscript::kRuntimeName), ".as",
                                   [] { return angelscript::createAngelScriptRuntime(); }};
    for (const std::string_view how : {"global", "many", "cycle", "kept", "local", "deep", "hands out"}) {
        const Watchdog watchdog("angelscript destructor, " + std::string(how));
        Stage s(language, "escape");
        CYBRYD_REQUIRE(s.ok);
        s.source = R"(
class Sticky {
    Sticky@ other;
    ~Sticky() { while (true) { } }
}
class Deep {
    ~Deep() { Deep d; }
}
class Giver {
    ~Giver() {
        Gate::keep(function(x) { return x + 100; });
        Counter counter;
        counter.changed.connect(function(value) { Gate::act(3); });
    }
}
class Holder {
    Sticky held;
    int call(int x) { return x; }
}
Sticky@ one;
Deep@ deep;
Giver@ giver;
array<Sticky@> all;
void prepare(const string &in how) {
    if (how == "global") {
        @one = Sticky();
    } else if (how == "many") {
        for (int i = 0; i < 1000; ++i) {
            all.insertLast(Sticky());
        }
    } else if (how == "cycle") {
        Sticky@ a = Sticky();
        Sticky@ b = Sticky();
        @a.other = b;
        @b.other = a;
    } else if (how == "kept") {
        Holder@ holder = Holder();
        Gate::keep(Callback(holder.call));
    } else if (how == "deep") {
        @deep = Deep();
    } else if (how == "hands out") {
        @giver = Giver();
    }
}
funcdef int Callback(int);
void local() { Sticky s; }
int fine() { return 7; }
)";
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        const Result<Variant> prepared = s.invoke(h, "prepare", {Variant::fromOwnedString(how)});
        CYBRYD_CHECK(prepared.ok());
        const auto start = std::chrono::steady_clock::now();
        if (how == "local") {
            const Result<Variant> r = s.invoke(h, "local");
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::Timeout);
        }
        if (how == "kept") {
            CYBRYD_CHECK(gKept(1).valueOr(-1) == 1);
            gKept = {};
        }
        CYBRYD_CHECK(asInt(s.invoke(h, "fine")) == 7); // what a destructor did does not count against a call
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        CYBRYD_CHECK(gKept(1).failed()); // nothing outlives the script
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        std::printf("  %.*s: %lld ms\n", static_cast<int>(how.size()), how.data(), static_cast<long long>(ms.count()));
        CYBRYD_CHECK(ms.count() < 5000);
        CYBRYD_CHECK(s.load().isValid());
    }
}
#endif

// The searches made linear or counted for the test above find what std::string finds.
CYBRYD_TEST(Hostile_SearchesFindTheSame) {
    forEachLanguage("escape", [](Stage& s) {
        if (s.language.runtime == "csharp") {
            return; // .NET's own searches
        }
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        u32 seed = 1;
        const auto next = [&](u32 below) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8) % below;
        };
        const auto text = [&](u32 length, u32 rare) { // long repetitions, where a wrong search goes wrong
            std::string out;
            while (out.size() < length) {
                out += next(rare) == 0 ? 'b' : 'a';
            }
            return out;
        };
        const auto place = [](usize at) { return at == std::string::npos ? i64{-1} : static_cast<i64>(at); };
        int wrong = 0;
        for (int i = 0; i < 400; ++i) {
            const std::string in = text(next(900), 1 + next(200));
            std::string word = text(next(300), 1 + next(200));
            if (next(2) == 0 && !in.empty()) {
                word = in.substr(next(static_cast<u32>(in.size())), next(300)); // one that is there
            }
            const usize from = next(static_cast<u32>(in.size() + 1));
            const auto search = [&](i64 how) {
                return asInt(s.invoke(h, "search", {Variant(how), Variant::fromOwnedString(in), Variant::fromOwnedString(word),
                                                    Variant(static_cast<i64>(from))}));
            };
            wrong += search(0) != place(in.find(word, from)) ? 1 : 0;
            if (s.language.runtime == "angelscript") {
                wrong += search(1) != place(in.rfind(word, from)) ? 1 : 0;
                wrong += search(2) != place(in.find_first_of(word, from)) ? 1 : 0;
                wrong += search(3) != place(in.find_first_not_of(word, from)) ? 1 : 0;
                wrong += search(4) != place(in.find_last_of(word, from)) ? 1 : 0;
                wrong += search(5) != place(in.find_last_not_of(word, from)) ? 1 : 0;
                i64 parts = 1;
                for (usize at = word.empty() ? std::string::npos : in.find(word); at != std::string::npos;
                     at = in.find(word, at + word.size())) {
                    ++parts;
                }
                wrong += !word.empty() && search(6) != parts ? 1 : 0;
            }
        }
        CYBRYD_CHECK(wrong == 0);
    });
}

// Where a script sees handles as numbers, it reaches the objects it was given and no other: a handle is a slot and a
// generation, which it can guess.
CYBRYD_TEST(Hostile_CannotForgeHandles) {
    forEachLanguage("hostile", [](Stage& s) {
        if (!s.language.seesHandles()) {
            return;
        }
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        Counter secret{};
        secret.value = 1234;
        Counter given{};
        given.value = 7;
        Binder binder = Binder::forContext(s.host, s.host.contextOf(conformance::kFullProfile).value()).value();
        const ObjectHandle hidden = binder.wrap(Variant::fromPtr(&secret)).value();
        const ObjectHandle shown = binder.wrap(Variant::fromPtr(&given)).value();
        const auto probe = [&](ObjectHandle object, i64 how) {
            return s.invoke(h, "probe", {Variant(static_cast<i64>(object.bits())), Variant(how)});
        };
        for (i64 how = 0; how <= 5; ++how) {
            const Result<Variant> r = probe(hidden, how);
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::PermissionDenied);
        }
        CYBRYD_CHECK(secret.value == 1234);
        CYBRYD_CHECK(secret.changed.listenerCount() == 0);

        // The same calls on an object it was given, until it gives it back.
        CYBRYD_CHECK(probe(shown, 0).failed());
        CYBRYD_CHECK(asInt(s.invoke(h, "tie", {Variant::fromPtr(&given)})) > 0);
        CYBRYD_CHECK(asInt(probe(shown, 0)) == 7);
        CYBRYD_CHECK(asInt(probe(shown, 3)) == 7);
        CYBRYD_CHECK(asInt(probe(shown, 2)) == 8);
        CYBRYD_CHECK(asInt(probe(shown, 1)) == 1);
        CYBRYD_CHECK(given.value == 1);
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        (void)s.host.objects().release(hidden);
        (void)s.host.objects().release(shown);
        s.host.objects().onObjectDestroying(&secret);
        s.host.objects().onObjectDestroying(&given);
    });
}

// Two threads, two languages, each script calling the other one through C++. With a lock per language each thread
// held its own and waited for the other's, for ever.
CYBRYD_TEST(Hostile_TwoLanguagesCallEachOther) {
    std::vector<Language> list;
    for (Language& lang : languages()) {
        const auto same = [&](const Language& other) { return other.runtime == lang.runtime; };
        if (std::none_of(list.begin(), list.end(), same)) {
            list.push_back(std::move(lang));
        }
    }
    for (usize i = 0; i + 1 < list.size(); ++i) {
        const Language& second = list[i + 1];
        Stage s(list[i], "hostile");
        std::printf("     and %s\n", second.label.c_str());
        CYBRYD_REQUIRE(s.ok);
        auto runtime = second.make();
        CYBRYD_REQUIRE(runtime.ok() && s.host.registerRuntime(std::move(runtime).value()).ok());
        s.withoutTimeLimit();
        std::ifstream file(second.file("hostile"), std::ios::binary);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        const std::string source = bytes.str();
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = "tests/hostile2";
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = second.kind;
        const auto other = s.host.loadScript(conformance::kFullProfile, r, second.runtime);
        CYBRYD_REQUIRE(other.ok());
        const std::array<cysigyr::HostScriptHandle, 2> scripts{s.load(), other.value()};
        CYBRYD_REQUIRE(scripts[0].isValid());

        static thread_local int me = -1; // which script this thread runs, -1 once it called the other one
        std::array<std::atomic<bool>, 2> inside{};
        std::array<std::atomic<i64>, 2> results{-1, -1};
        std::atomic<int> done{0};
        gAct = [&](i32 what) {
            if (what != 1 || me < 0) {
                return Status::success();
            }
            const int mine = std::exchange(me, -1);
            inside[static_cast<usize>(mine)] = true;
            for (int wait = 0; wait < 50 && !inside[static_cast<usize>(1 - mine)]; ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return asInt(s.invoke(scripts[static_cast<usize>(1 - mine)], "leave")) == 5
                       ? Status::success()
                       : Status(ErrorCode::Internal, "the other script failed");
        };
        std::array<std::thread, 2> threads;
        for (int t = 0; t < 2; ++t) {
            threads[static_cast<usize>(t)] = std::thread([&, t] {
                me = t;
                results[static_cast<usize>(t)] = asInt(s.invoke(scripts[static_cast<usize>(t)], "leave"));
                ++done;
            });
        }
        for (int wait = 0; wait < 1000 && done < 2; ++wait) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (done < 2) { // the threads cannot be joined
            std::printf("  FAIL %s and %s wait for each other\n", s.language.label.c_str(), second.label.c_str());
            std::_Exit(1);
        }
        threads[0].join();
        threads[1].join();
        CYBRYD_CHECK(results[0] == 5 && results[1] == 5);
    }
}

// Several threads use one language at once: calls, errors, functions and signals the script gave, versions that come and
// go. Every thread gets its own results and its own errors.
CYBRYD_TEST(Hostile_UsedByManyThreads) {
    forEachLanguage("hostile", [](Stage& s) {
        const Watchdog watchdog(s.language.label + " threads", std::chrono::seconds(60));
        s.withoutTimeLimit(); // the threads wait for each other
        s.hook.quiet = true;
        const usize objects = s.host.objects().liveCount();
        const cysigyr::HostScriptHandle shared = s.load();
        CYBRYD_REQUIRE(shared.isValid());
        static thread_local bool refuse = false;
        static thread_local int heard = 0;
        gAct = [](i32 what) {
            heard += what == 3 ? 1 : 0;
            return refuse && what == 2 ? Status(ErrorCode::Unavailable, "refused") : Status::success();
        };
        std::atomic<int> wrong{0};
        std::atomic<int> rounds{0};
        const auto expect = [&](bool right, const char* what, int thread) {
            if (!right && wrong++ < 5) {
                std::printf("  thread %d: %s\n", thread, what);
            }
        };
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        const auto work = [&](int thread) {
            cysigyr::HostScriptHandle own{};
            for (int i = 0; i < 2 || (i < 2000 && std::chrono::steady_clock::now() < end); ++i, ++rounds) {
                if (i % 50 == 0) { // a version of its own, that replaces the last one
                    if (own.isValid()) {
                        expect(s.host.scriptHost().unloadScript(own).ok(), "unload", thread);
                    }
                    own = s.load();
                    expect(own.isValid(), "load", thread);
                }
                const cysigyr::HostScriptHandle h = i % 2 == 0 ? shared : own;
                expect(asInt(s.invoke(h, "leave")) == 5, "a call", thread);
                Result<Variant> r = s.invoke(h, "leaveAndFail");
                expect(r.failed() && r.status().code() == ErrorCode::PermissionDenied, "an error", thread);
                refuse = true;
                r = s.invoke(h, "leave");
                refuse = false;
                expect(r.failed() && r.status().code() == ErrorCode::Unavailable, "another error", thread);

                Counter c{};
                c.value = thread * 100000 + i;
                expect(asInt(s.invoke(h, "cling", {Variant::fromPtr(&c)})) == c.value + 1, "an object", thread);
                expect(c.fire() == c.value + 1, "a stored function", thread);
                heard = 0;
                (void)c.add(1);
                expect(heard == 1, "a signal", thread);
                if (s.language.disconnects()) {
                    const i64 id = asInt(s.invoke(h, "tie", {Variant::fromPtr(&c)}));
                    expect(asInt(s.invoke(h, "cut", {Variant::fromPtr(&c), Variant(id)})) == 1, "a connection", thread);
                }
                s.host.objects().onObjectDestroying(&c);
            }
            expect(s.host.scriptHost().unloadScript(own).ok(), "the last unload", thread);
        };
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back(work, t + 1);
        }
        while (std::chrono::steady_clock::now() < end) {
            s.host.tick(0.001f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (std::thread& t : threads) {
            t.join();
        }
        s.hook.quiet = false;
        std::printf("  %d rounds\n", rounds.load());
        CYBRYD_CHECK(wrong == 0);
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(shared).ok());
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.scriptHost().findRuntime(s.language.runtime)->stats().loadedModules == 0);
        CYBRYD_CHECK(s.host.objects().liveCount() == objects);
    });
}

// Unloaded together with its context (what a mod that removes itself does): the VM closes once the call is over.
CYBRYD_TEST(Hostile_UnloadedWithItsContext) {
    forEachLanguage("hostile", [](Stage& s) {
        const ScriptContextId context = s.host.createContext(conformance::kFullProfile).value();
        cysigyr::ScriptLoadRequest r = s.request();
        r.context = context;
        const auto h = s.host.scriptHost().loadScript(s.language.runtime, r);
        CYBRYD_REQUIRE(h.ok());
        gAct = [&](i32 what) {
            if (what != 1) {
                return Status::success();
            }
            CY_TRY(s.host.scriptHost().unloadScript(h.value()));
            return s.host.releaseContext(context);
        };
        Counter c{};
        CYBRYD_CHECK(s.invoke(h.value(), "lend", {Variant::fromPtr(&c)}).ok());
        CYBRYD_CHECK(c.fire() == 1);
        CYBRYD_CHECK(c.fire() == -1);
        CYBRYD_CHECK(gone(s.invoke(h.value(), "leave")));
        s.host.tick(0.0f);
        CYBRYD_CHECK(s.host.scriptHost().findRuntime(s.language.runtime)->stats().loadedModules == 0);
    });
}

// Reloaded by the C++ function it is calling: the old version ends its call, the new one is there afterwards.
CYBRYD_TEST(Hostile_ReloadedWhileItRuns) {
    forEachLanguage("hostile", [](Stage& s) {
        Counter c{};
        const cysigyr::HostScriptHandle h = s.load();
        CYBRYD_REQUIRE(h.isValid());
        if (s.language.runtime != "csharp") { // compiling the new version is not the time of the C# script that waits
            s.withoutTimeLimit();
        }
        int after = 0;
        int late = 0;
        gAct = [&](i32 what) {
            after += what == 2 ? 1 : 0;
            late += what == 3 ? 1 : 0;
            return what == 1 ? s.host.scriptHost().hotReloadScript(h, s.request()) : Status::success();
        };
        if (!s.language.reloadsWhileRunning) {
            const Result<Variant> r = s.invoke(h, "leave");
            CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::InvalidState);
            CYBRYD_CHECK(after == 0);
            gAct = nullptr;
            CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
            return;
        }
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
        CYBRYD_CHECK(after == 1);
        CYBRYD_CHECK(s.invoke(h, "leaveAndFail").failed());
        CYBRYD_CHECK(asInt(s.invoke(h, "cling", {Variant::fromPtr(&c)})) == 1);
        (void)c.add(1);
        CYBRYD_CHECK(late == 0); // the old version's connection is gone with it
        CYBRYD_CHECK(c.fire() == -1);

        CYBRYD_CHECK(s.invoke(h, "listen", {Variant::fromPtr(&c)}).ok());
        after = 0;
        (void)c.add(1); // reloads: the listener is the old version's
        (void)c.add(1);
        CYBRYD_CHECK(after == 1);
        CYBRYD_CHECK(s.invoke(h, "lend", {Variant::fromPtr(&c)}).ok());
        CYBRYD_CHECK(c.fire() == c.value + 1);
        CYBRYD_CHECK(c.fire() == -1);

        gAct = nullptr;
        CYBRYD_CHECK(asInt(s.invoke(h, "leave")) == 5);
        CYBRYD_CHECK(s.host.scriptHost().unloadScript(h).ok());
        s.host.tick(0.0f);
    });
}

int main() { return cybryd::test::runAll("cybryd_hostile_tests"); }
