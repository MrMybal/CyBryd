// CyBryd - tests/DebugTests.cpp
// Debugging (P7): the asynchronous model of CySigyr in each runtime (a stopped thread parks while the test inspects
// it from another thread: stack, scopes, variables, evaluate, steps, pause, abort, exception stops), then the Debug
// Adapter Protocol server (CyBryd::Debug) driven like an editor would, over in-process streams and loopback TCP.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"

#if defined(CYBRYD_WITH_DEBUG) && CYBRYD_WITH_DEBUG
#include "../src/core/Json.h"
#include "cybryd/debug/DapServer.h"
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace cybryd;
using cysigyr::ScriptDebugAction;
using cysigyr::ScriptStopReason;
using namespace std::chrono_literals;

namespace {

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
constexpr bool kLuau = true;
#else
constexpr bool kLuau = false;
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
constexpr bool kAngelScript = true;
#else
constexpr bool kAngelScript = false;
#endif
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH
constexpr bool kGraph = true;
#else
constexpr bool kGraph = false;
#endif

constexpr std::string_view kLuauPath = "debug/sample.luau";
constexpr std::string_view kLuauSource = R"(local counter = 0
local function add(a, b)
    local sum = a + b
    return sum
end
function run(n)
    local t = { name = "box", size = 3 }
    local total = add(n, t.size)
    counter = counter + total
    return total * 2
end
)";

constexpr std::string_view kAsPath = "debug/sample.as";
constexpr std::string_view kAsSource = R"(int counter = 0;
class Box {
    string name = "box";
    int size = 3;
}
int add(int a, int b) {
    int sum = a + b;
    return sum;
}
int run(int n) {
    Box box;
    int total = add(n, box.size);
    counter += total;
    return total * 2;
}
int fail(int n) {
    array<int> values = {1, 2, 3};
    return values[n];
}
)";

/// The asynchronous hook a debugger implements: records the stops, the test resumes them.
class AsyncHook final : public cysigyr::IScriptDebugHook {
public:
    struct Stop {
        std::string runtime;
        cysigyr::ScriptThreadId thread = 0;
        ScriptStopReason reason = ScriptStopReason::Breakpoint;
        u32 breakpointId = 0;
        std::string message;
    };

    ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                   cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return ScriptDebugAction::Continue;
    }
    [[nodiscard]] bool supportsAsyncStops() const noexcept override { return true; }
    void onStopped(const cysigyr::ScriptStopEvent& e) noexcept override {
        std::scoped_lock lock(mutex_);
        stops_.push_back(Stop{std::string(e.runtimeName), e.thread, e.reason, e.breakpointId, std::string(e.message)});
        ++stopCount;
        ready_.notify_all();
    }
    void onContinued(std::string_view, cysigyr::ScriptThreadId) noexcept override {
        std::scoped_lock lock(mutex_);
        ++continued;
    }

    std::optional<Stop> wait(std::chrono::milliseconds timeout = 10s) {
        std::unique_lock lock(mutex_);
        if (!ready_.wait_for(lock, timeout, [&] { return !stops_.empty(); })) {
            return std::nullopt;
        }
        Stop s = stops_.front();
        stops_.pop_front();
        return s;
    }

    int stopCount = 0;
    int continued = 0;

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Stop> stops_;
};

struct DebugHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    AsyncHook hook;
    bool ok = false;

    DebugHost() {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok();
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
        luau::LuauRuntimeOptions lo{};
        lo.debugLevel = 2; // locals
        ok = ok && host.registerRuntime(luau::createLuauRuntime(lo)).ok();
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
        ok = ok && host.registerRuntime(angelscript::createAngelScriptRuntime()).ok();
#endif
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH
        ok = ok && host.registerRuntime(graph::createNodalRuntime()).ok();
#endif
        host.scriptHost().setDebugHook(&hook);
    }
    ~DebugHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view path, std::string_view source, std::string_view runtime) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = cysigyr::ScriptSourceKind::TextSource;
        return host.loadScript(conformance::kFullProfile, r, runtime);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::vector<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.data(), args.size()));
    }

    cysigyr::IScriptRuntime& runtime(std::string_view name) { return *host.scriptHost().findRuntime(name); }

    std::vector<cysigyr::ScriptBreakpointStatus> breakAt(std::string_view path, std::vector<u32> lines,
                                                         std::vector<std::string> nodes = {}) {
        std::vector<cysigyr::ScriptBreakpoint> list;
        u32 id = 1;
        for (const u32 line : lines) {
            cysigyr::ScriptBreakpoint bp{};
            bp.virtualPath = std::string(path);
            bp.line = line;
            bp.id = id++;
            list.push_back(bp);
        }
        for (const std::string& node : nodes) {
            cysigyr::ScriptBreakpoint bp{};
            bp.virtualPath = std::string(path);
            bp.nodeId = node;
            bp.id = id++;
            list.push_back(bp);
        }
        auto r = host.scriptHost().setSourceBreakpoints(path, cysokl::Span<const cysigyr::ScriptBreakpoint>(list.data(), list.size()));
        return r.ok() ? r.value() : std::vector<cysigyr::ScriptBreakpointStatus>{};
    }
};

/// A script call on its own thread (it parks when it stops). Never left stopped: the destructor aborts it.
class Background {
public:
    Background(DebugHost& f, std::function<Result<Variant>()> call)
        : f_(f), future_(std::async(std::launch::async, std::move(call))) {}
    ~Background() {
        while (future_.valid() && future_.wait_for(20ms) != std::future_status::ready) {
            for (const std::string& name : f_.host.scriptHost().runtimeNames()) {
                (void)f_.runtime(name).debugResume(cysigyr::kAllScriptThreads, ScriptDebugAction::Abort);
            }
        }
    }
    Background(const Background&) = delete;
    Background& operator=(const Background&) = delete;

    Result<Variant> get() { return future_.get(); }

private:
    DebugHost& f_;
    std::future<Result<Variant>> future_;
};

double number(const Result<Variant>& r) {
    if (r.failed()) {
        return std::nan("");
    }
    if (auto d = r.value().asF64()) {
        return *d;
    }
    if (auto i = r.value().asI64()) {
        return static_cast<double>(*i);
    }
    return std::nan("");
}

const cysigyr::ScriptDebugVariable* find(const std::vector<cysigyr::ScriptDebugVariable>& list, std::string_view name) {
    for (const auto& v : list) {
        if (v.name == name) {
            return &v;
        }
    }
    return nullptr;
}

std::string valueOf(const std::vector<cysigyr::ScriptDebugVariable>& list, std::string_view name) {
    const auto* v = find(list, name);
    return v != nullptr ? v->value : std::string("<missing>");
}

/// The variables of the scope `scopeName` of the innermost frame of a stopped thread.
std::vector<cysigyr::ScriptDebugVariable> scopeVariables(cysigyr::IScriptRuntime& rt, cysigyr::ScriptThreadId thread,
                                                         std::string_view scopeName, u32 frame = 0) {
    auto frames = rt.stackTrace(thread, 0, 0);
    if (frames.failed() || frames.value().size() <= frame) {
        return {};
    }
    auto scopes = rt.scopes(frames.value()[frame].frameId);
    if (scopes.failed()) {
        return {};
    }
    for (const auto& s : scopes.value()) {
        if (s.name == scopeName) {
            auto vars = rt.variables(s.variablesReference, 0, 0);
            return vars.ok() ? vars.value() : std::vector<cysigyr::ScriptDebugVariable>{};
        }
    }
    return {};
}

std::string topFunction(cysigyr::IScriptRuntime& rt, cysigyr::ScriptThreadId thread) {
    auto frames = rt.stackTrace(thread, 0, 0);
    return frames.ok() && !frames.value().empty() ? frames.value()[0].functionName : std::string();
}

u32 topLine(cysigyr::IScriptRuntime& rt, cysigyr::ScriptThreadId thread) {
    auto frames = rt.stackTrace(thread, 0, 0);
    return frames.ok() && !frames.value().empty() ? frames.value()[0].line : 0u;
}

std::string evaluate(cysigyr::IScriptRuntime& rt, cysigyr::ScriptThreadId thread, std::string_view expression) {
    auto frames = rt.stackTrace(thread, 0, 0);
    if (frames.failed() || frames.value().empty()) {
        return "<no frame>";
    }
    auto v = rt.evaluate(frames.value()[0].frameId, expression);
    return v.ok() ? v.value().value : "<" + std::string(v.status().message()) + ">";
}

[[maybe_unused]] std::optional<std::string> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

} // namespace

// --- Every runtime --------------------------------------------------------------------------------------------------

// The host shuts down while a script is stopped at a breakpoint, whichever runtime goes first: the stopped call holds
// the script lock of all of them. It is aborted.
CYBRYD_TEST(Debug_ShutdownWhileStopped) {
    if constexpr (!kLuau || !kAngelScript) {
        return;
    }
    for (const bool luau : {true, false}) {
        DebugHost f;
        CYBRYD_REQUIRE(f.ok);
        const std::string_view path = luau ? kLuauPath : kAsPath;
        const auto h = f.load(path, luau ? kLuauSource : kAsSource, luau ? "luau" : "angelscript");
        CYBRYD_REQUIRE(h.ok());
        CYBRYD_REQUIRE(f.breakAt(path, {8}).size() == 1);
        Background call(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{4})}); });
        CYBRYD_REQUIRE(f.hook.wait().has_value());
        auto shutdown = std::async(std::launch::async, [&] { f.host.shutdown(); });
        if (shutdown.wait_for(10s) != std::future_status::ready) {
            std::printf("  FAIL the shutdown waits for the stopped %s script\n", luau ? "Luau" : "AngelScript");
            std::_Exit(1); // its thread cannot be joined
        }
        CYBRYD_CHECK(call.get().failed());
    }
}

// --- Luau -----------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Debug_LuauAsync) {
    if constexpr (!kLuau) {
        return;
    }
    DebugHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kLuauPath, kLuauSource, "luau");
    CYBRYD_REQUIRE(h.ok());
    cysigyr::IScriptRuntime& rt = f.runtime("luau");
    CYBRYD_CHECK(cysokl::hasAny(rt.capabilities(), cysigyr::ScriptRuntimeCapabilities::AsyncDebugging));

    const auto statuses = f.breakAt(kLuauPath, {8});
    CYBRYD_REQUIRE(statuses.size() == 1);
    CYBRYD_CHECK(statuses[0].verified);

    Background call(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{4})}); });
    auto stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->runtime == "luau");
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Breakpoint);
    CYBRYD_CHECK(stop->breakpointId == 1);
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "run");
    CYBRYD_CHECK(topLine(rt, stop->thread) == 8);
    auto threads = rt.debugThreads();
    CYBRYD_REQUIRE(threads.ok());
    CYBRYD_CHECK(!threads.value().empty());

    // Locals, a table expanded, upvalues, evaluate.
    const auto locals = scopeVariables(rt, stop->thread, "Locals");
    CYBRYD_CHECK(valueOf(locals, "n") == "4");
    const auto* t = find(locals, "t");
    CYBRYD_REQUIRE(t != nullptr);
    CYBRYD_REQUIRE(t->variablesReference != 0);
    const auto fields = rt.variables(t->variablesReference, 0, 0);
    CYBRYD_REQUIRE(fields.ok());
    CYBRYD_CHECK(valueOf(fields.value(), "name") == "\"box\"");
    CYBRYD_CHECK(valueOf(fields.value(), "size") == "3");
    const auto upvalues = scopeVariables(rt, stop->thread, "Upvalues");
    CYBRYD_CHECK(valueOf(upvalues, "counter") == "0");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "t.size") == "3");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "n") == "4");
    CYBRYD_CHECK(rt.evaluate(0, "n").failed());

    // Step into add, out of it, over the next line, continue.
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepInto).ok());
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Step);
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "add");
    CYBRYD_CHECK(topLine(rt, stop->thread) == 3);
    CYBRYD_CHECK(rt.stackTrace(stop->thread, 0, 0).value().size() == 2);
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepOut).ok());
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "run");
    if (topLine(rt, stop->thread) == 8) { // back in the middle of line 8: one more step to the next line
        CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepOver).ok());
        stop = f.hook.wait();
        CYBRYD_REQUIRE(stop.has_value());
    }
    CYBRYD_CHECK(topLine(rt, stop->thread) == 9);
    CYBRYD_CHECK(valueOf(scopeVariables(rt, stop->thread, "Locals"), "total") == "7");
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Continue).ok());
    CYBRYD_CHECK(number(call.get()) == 14.0);
    CYBRYD_CHECK(rt.stackTrace(stop->thread, 0, 0).failed()); // resumed: nothing to inspect

    // Pause before a call: it stops at its first line. Abort cancels the call.
    f.host.scriptHost().clearBreakpoints();
    (void)f.breakAt(kLuauPath, {});
    CYBRYD_REQUIRE(rt.debugPause(cysigyr::kAllScriptThreads).ok());
    Background paused(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{1})}); });
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Pause);
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Abort).ok());
    CYBRYD_CHECK(paused.get().status().code() == ErrorCode::Cancelled);

    // Without breakpoints the script runs freely.
    const int before = f.hook.stopCount;
    CYBRYD_CHECK(number(f.invoke(h.value(), "run", {Variant(i64{1})})) == 8.0);
    CYBRYD_CHECK(f.hook.stopCount == before);
}

// --- AngelScript ----------------------------------------------------------------------------------------------------

CYBRYD_TEST(Debug_AngelScriptAsync) {
    if constexpr (!kAngelScript) {
        return;
    }
    DebugHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kAsPath, kAsSource, "angelscript");
    CYBRYD_REQUIRE(h.ok());
    cysigyr::IScriptRuntime& rt = f.runtime("angelscript");
    CYBRYD_CHECK(cysokl::hasAny(rt.capabilities(), cysigyr::ScriptRuntimeCapabilities::AsyncDebugging));

    const auto statuses = f.breakAt(kAsPath, {12});
    CYBRYD_REQUIRE(statuses.size() == 1);
    CYBRYD_CHECK(statuses[0].verified);

    Background call(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{4})}); });
    auto stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->runtime == "angelscript");
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Breakpoint);
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "run");
    CYBRYD_CHECK(topLine(rt, stop->thread) == 12);

    const auto locals = scopeVariables(rt, stop->thread, "Locals");
    CYBRYD_CHECK(valueOf(locals, "n") == "4");
    const auto* box = find(locals, "box");
    CYBRYD_REQUIRE(box != nullptr);
    CYBRYD_CHECK(box->value == "Box");
    CYBRYD_REQUIRE(box->variablesReference != 0);
    const auto members = rt.variables(box->variablesReference, 0, 0);
    CYBRYD_REQUIRE(members.ok());
    CYBRYD_CHECK(valueOf(members.value(), "name") == "\"box\"");
    CYBRYD_CHECK(valueOf(members.value(), "size") == "3");
    CYBRYD_CHECK(valueOf(scopeVariables(rt, stop->thread, "Globals"), "counter") == "0");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "box.size") == "3");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "counter") == "0");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "nothing").starts_with("<"));

    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepInto).ok());
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Step);
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "add");
    CYBRYD_CHECK(topLine(rt, stop->thread) == 7);
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepOut).ok());
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "run");
    if (topLine(rt, stop->thread) == 12) { // back in the middle of line 12: one more step to the next line
        CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepOver).ok());
        stop = f.hook.wait();
        CYBRYD_REQUIRE(stop.has_value());
    }
    CYBRYD_CHECK(topLine(rt, stop->thread) == 13);
    CYBRYD_CHECK(valueOf(scopeVariables(rt, stop->thread, "Locals"), "total") == "7");
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Continue).ok());
    CYBRYD_CHECK(number(call.get()) == 14.0);

    // Abort at a breakpoint cancels the call.
    Background aborted(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{1})}); });
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Abort).ok());
    CYBRYD_CHECK(aborted.get().status().code() == ErrorCode::Cancelled);
    (void)f.breakAt(kAsPath, {});

    // An exception stops where it is raised, the stack still there.
    f.host.scriptHost().setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode::All);
    Background failing(f, [&] { return f.invoke(h.value(), "fail", {Variant(i64{5})}); });
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->reason == ScriptStopReason::Exception);
    CYBRYD_CHECK(!stop->message.empty());
    CYBRYD_CHECK(topFunction(rt, stop->thread) == "fail");
    CYBRYD_CHECK(topLine(rt, stop->thread) == 18);
    const auto failLocals = scopeVariables(rt, stop->thread, "Locals");
    const auto* values = find(failLocals, "values");
    CYBRYD_REQUIRE(values != nullptr);
    CYBRYD_CHECK(values->value == "array[3]");
    const auto items = rt.variables(values->variablesReference, 0, 0);
    CYBRYD_REQUIRE(items.ok());
    CYBRYD_CHECK(items.value().size() == 3);
    CYBRYD_CHECK(valueOf(items.value(), "[2]") == "3");
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Continue).ok());
    const auto failed = failing.get();
    CYBRYD_CHECK(failed.failed() && failed.status().code() != ErrorCode::Cancelled);
    f.host.scriptHost().setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode::Never);
    CYBRYD_CHECK(f.invoke(h.value(), "fail", {Variant(i64{5})}).failed()); // no stop now
}

// --- Nodal ----------------------------------------------------------------------------------------------------------

CYBRYD_TEST(Debug_NodalAsync) {
    if constexpr (!kGraph) {
        return;
    }
#if defined(CYBRYD_TEST_GRAPHS_DIR)
    DebugHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto source = readFile(std::string(CYBRYD_TEST_GRAPHS_DIR) + "/live.v1.cygraph");
    CYBRYD_REQUIRE(source.has_value());
    const auto h = f.load("graphs/live.v1.cygraph", *source, "nodal");
    CYBRYD_REQUIRE(h.ok());
    cysigyr::IScriptRuntime& rt = f.runtime("nodal");
    const auto statuses = f.breakAt("graphs/live.v1.cygraph", {}, {"inc_bump", "missing"});
    CYBRYD_REQUIRE(statuses.size() == 2);
    CYBRYD_CHECK(statuses[0].verified);
    CYBRYD_CHECK(!statuses[1].verified);

    Background call(f, [&] { return f.invoke(h.value(), "inc"); });
    auto stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(stop->runtime == "nodal");
    const auto frames = rt.stackTrace(stop->thread, 0, 0);
    CYBRYD_REQUIRE(frames.ok() && !frames.value().empty());
    CYBRYD_CHECK(frames.value()[0].nodeId == "inc_bump");
    CYBRYD_CHECK(valueOf(scopeVariables(rt, stop->thread, "Graph variables"), "count") == "0");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "count") == "0");
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::StepOver).ok());
    stop = f.hook.wait();
    CYBRYD_REQUIRE(stop.has_value());
    CYBRYD_CHECK(rt.stackTrace(stop->thread, 0, 0).value()[0].nodeId == "inc_ret");
    CYBRYD_CHECK(evaluate(rt, stop->thread, "count") == "1");
    CYBRYD_REQUIRE(rt.debugResume(stop->thread, ScriptDebugAction::Continue).ok());
    CYBRYD_CHECK(number(call.get()) == 1.0);
#endif
}

// --- DAP ------------------------------------------------------------------------------------------------------------

#if defined(CYBRYD_WITH_DEBUG) && CYBRYD_WITH_DEBUG

namespace {

/// The editor's side of a session: requests, and the responses and events read back.
class Client {
public:
    explicit Client(debug::IDapStream& stream) : stream_(stream), reader_(stream) {}

    i64 send(std::string_view command, std::string_view arguments = "{}") {
        const i64 seq = seq_++;
        const std::string body = "{\"seq\":" + std::to_string(seq) + ",\"type\":\"request\",\"command\":\"" +
                                 std::string(command) + "\",\"arguments\":" + std::string(arguments) + "}";
        (void)debug::writeDapMessage(stream_, body);
        return seq;
    }

    /// The response to request `seq` (events read meanwhile are kept).
    json::Value response(i64 seq) {
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (isResponse(*it, seq)) {
                json::Value v = std::move(*it);
                pending_.erase(it);
                return v;
            }
        }
        for (;;) {
            std::optional<json::Value> v = read();
            if (!v) {
                return {};
            }
            if (isResponse(*v, seq)) {
                return *v;
            }
            pending_.push_back(std::move(*v));
        }
    }

    json::Value request(std::string_view command, std::string_view arguments = "{}") {
        return response(send(command, arguments));
    }

    /// The next event `name` (its body, copied).
    json::Value event(std::string_view name) {
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (isEvent(*it, name)) {
                json::Value v = std::move(*it);
                pending_.erase(it);
                return body(v);
            }
        }
        for (;;) {
            std::optional<json::Value> v = read();
            if (!v) {
                return {};
            }
            if (isEvent(*v, name)) {
                return body(*v);
            }
            pending_.push_back(std::move(*v));
        }
    }

    static bool success(const json::Value& response) {
        const json::Value* s = response.find("success");
        return s != nullptr && s->boolean;
    }
    /// The body of a message (a reference into it: keep the message).
    static const json::Value& body(const json::Value& message) {
        static const json::Value none{};
        const json::Value* b = message.find("body");
        return b != nullptr ? *b : none;
    }

private:
    std::optional<json::Value> read() {
        auto message = reader_.next();
        if (message.failed() || !message.value()) {
            return std::nullopt;
        }
        auto doc = json::parse(*message.value());
        if (doc.failed()) {
            return std::nullopt;
        }
        return doc.value();
    }
    static bool isResponse(const json::Value& v, i64 seq) {
        const json::Value* type = v.find("type");
        const json::Value* req = v.find("request_seq");
        return type != nullptr && type->string == "response" && req != nullptr && static_cast<i64>(req->number) == seq;
    }
    static bool isEvent(const json::Value& v, std::string_view name) {
        const json::Value* type = v.find("type");
        const json::Value* event = v.find("event");
        return type != nullptr && type->string == "event" && event != nullptr && event->string == name;
    }

    debug::IDapStream& stream_;
    debug::DapReader reader_;
    i64 seq_ = 1;
    std::deque<json::Value> pending_;
};

/// Joins the serving thread even when a check failed early (stops the session first).
class Joiner {
public:
    Joiner(std::thread& thread, std::function<void()> stop) : thread_(thread), stop_(std::move(stop)) {}
    ~Joiner() {
        if (thread_.joinable()) {
            stop_();
            thread_.join();
        }
    }
    Joiner(const Joiner&) = delete;
    Joiner& operator=(const Joiner&) = delete;

private:
    std::thread& thread_;
    std::function<void()> stop_;
};

const json::Value& at(const json::Value& v, std::string_view key) {
    static const json::Value none{};
    const json::Value* m = v.find(key);
    return m != nullptr ? *m : none;
}

i64 integer(const json::Value& v, std::string_view key) { return static_cast<i64>(at(v, key).number); }

const json::Value* named(const json::Value& array, std::string_view name) {
    for (const json::Value& item : array.array) {
        if (at(item, "name").string == name) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

CYBRYD_TEST(Debug_DapFraming) {
    auto pair = debug::createMemoryStreams();
    CYBRYD_REQUIRE(debug::writeDapMessage(*pair.first, "{\"a\":1}").ok());
    CYBRYD_REQUIRE(debug::writeDapMessage(*pair.first, "{\"b\":\"\xc3\xa9\"}").ok());
    debug::DapReader reader(*pair.second);
    auto one = reader.next();
    CYBRYD_REQUIRE(one.ok() && one.value().has_value());
    CYBRYD_CHECK(*one.value() == "{\"a\":1}");
    auto two = reader.next();
    CYBRYD_REQUIRE(two.ok() && two.value().has_value());
    CYBRYD_CHECK(*two.value() == "{\"b\":\"\xc3\xa9\"}");
    const std::string bad = "Content-Length: x\r\n\r\n{}";
    CYBRYD_REQUIRE(pair.first->write(bad.data(), bad.size()).ok());
    CYBRYD_CHECK(reader.next().status().code() == ErrorCode::InvalidData);
    pair.first->close();
    debug::DapReader ended(*pair.second);
    auto end = ended.next();
    CYBRYD_CHECK(end.ok() && !end.value().has_value());
}

CYBRYD_TEST(Debug_DapSessionLuau) {
    if constexpr (!kLuau) {
        return;
    }
    DebugHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kLuauPath, kLuauSource, "luau");
    CYBRYD_REQUIRE(h.ok());

    debug::DapServerOptions options{};
    options.forward = &f.hook;
    debug::DapServer server(f.host, options);
    auto pair = debug::createMemoryStreams();
    Status served = Status::success();
    std::thread serving([&] { served = server.serve(*pair.first); });
    Joiner joiner(serving, [&] { server.stop(); });
    Client client(*pair.second);

    const json::Value init = client.request("initialize", R"({"adapterID":"cybryd","linesStartAt1":true})");
    CYBRYD_REQUIRE(Client::success(init));
    CYBRYD_CHECK(at(Client::body(init), "supportsConfigurationDoneRequest").boolean);
    CYBRYD_CHECK(at(Client::body(init), "exceptionBreakpointFilters").array.size() == 2);
    CYBRYD_CHECK(client.event("initialized").isObject());
    CYBRYD_CHECK(Client::success(client.request("launch", R"({"sourceRoot":"C:\\proj","stopOnEntry":false})")));
    const json::Value set = client.request(
        "setBreakpoints", R"({"source":{"path":"C:\\proj\\debug\\sample.luau"},"breakpoints":[{"line":8},{"line":9,"condition":"n > 1"}]})");
    CYBRYD_REQUIRE(Client::success(set));
    const auto& bps = at(Client::body(set), "breakpoints").array;
    CYBRYD_REQUIRE(bps.size() == 2);
    CYBRYD_CHECK(at(bps[0], "verified").boolean);
    CYBRYD_CHECK(!at(bps[1], "verified").boolean); // conditions are not supported
    CYBRYD_CHECK(Client::success(client.request("setExceptionBreakpoints", R"({"filters":[]})")));
    CYBRYD_CHECK(Client::success(client.request("configurationDone")));

    Background call(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{4})}); });
    const json::Value stopped = client.event("stopped");
    CYBRYD_CHECK(at(stopped, "reason").string == "breakpoint");
    CYBRYD_CHECK(at(stopped, "hitBreakpointIds").array.size() == 1);
    const i64 thread = integer(stopped, "threadId");
    CYBRYD_CHECK(thread > 1);

    const json::Value threads = client.request("threads");
    CYBRYD_CHECK(at(Client::body(threads), "threads").array.size() >= 2);
    const json::Value trace = client.request("stackTrace", "{\"threadId\":" + std::to_string(thread) + "}");
    CYBRYD_REQUIRE(Client::success(trace));
    const auto& frames = at(Client::body(trace), "stackFrames").array;
    CYBRYD_REQUIRE(!frames.empty());
    CYBRYD_CHECK(at(frames[0], "name").string == "run");
    CYBRYD_CHECK(integer(frames[0], "line") == 8);
    CYBRYD_CHECK(at(at(frames[0], "source"), "path").string == "C:/proj/debug/sample.luau");
    const std::string frameId = std::to_string(integer(frames[0], "id"));

    const json::Value scopes = client.request("scopes", "{\"frameId\":" + frameId + "}");
    CYBRYD_REQUIRE(Client::success(scopes));
    const json::Value* locals = named(at(Client::body(scopes), "scopes"), "Locals");
    CYBRYD_REQUIRE(locals != nullptr);
    const json::Value vars = client.request(
        "variables", "{\"variablesReference\":" + std::to_string(integer(*locals, "variablesReference")) + "}");
    CYBRYD_REQUIRE(Client::success(vars));
    const json::Value* n = named(at(Client::body(vars), "variables"), "n");
    CYBRYD_REQUIRE(n != nullptr);
    CYBRYD_CHECK(at(*n, "value").string == "4");
    const json::Value* t = named(at(Client::body(vars), "variables"), "t");
    CYBRYD_REQUIRE(t != nullptr);
    CYBRYD_CHECK(integer(*t, "variablesReference") != 0);
    const json::Value eval =
        client.request("evaluate", "{\"expression\":\"t.name\",\"frameId\":" + frameId + ",\"context\":\"watch\"}");
    CYBRYD_REQUIRE(Client::success(eval));
    CYBRYD_CHECK(at(Client::body(eval), "result").string == "\"box\"");
    CYBRYD_CHECK(!Client::success(client.request("evaluate", "{\"expression\":\"x\"}")));

    CYBRYD_CHECK(Client::success(client.request("next", "{\"threadId\":" + std::to_string(thread) + "}")));
    const json::Value stepped = client.event("stopped");
    CYBRYD_CHECK(at(stepped, "reason").string == "step");
    CYBRYD_CHECK(Client::success(client.request("continue", "{\"threadId\":" + std::to_string(thread) + "}")));
    CYBRYD_CHECK(number(call.get()) == 14.0);

    // Pause on thread 1 (every script thread): the next call stops.
    CYBRYD_CHECK(Client::success(client.request("pause", R"({"threadId":1})")));
    Background paused(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{1})}); });
    const json::Value pausedEvent = client.event("stopped");
    CYBRYD_CHECK(at(pausedEvent, "reason").string == "pause");
    CYBRYD_CHECK(!Client::success(client.request("frobnicate")));

    // Disconnect with a thread stopped: it continues, the breakpoints go, the previous hook is back.
    CYBRYD_CHECK(Client::success(client.request("disconnect")));
    serving.join();
    CYBRYD_CHECK(served.ok());
    CYBRYD_CHECK(number(paused.get()) == 8.0);
    const int before = f.hook.stopCount;
    CYBRYD_CHECK(number(f.invoke(h.value(), "run", {Variant(i64{4})})) == 14.0);
    CYBRYD_CHECK(f.hook.stopCount == before);
}

CYBRYD_TEST(Debug_DapTcpAngelScriptAndNodes) {
    if constexpr (!kAngelScript) {
        return;
    }
    DebugHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kAsPath, kAsSource, "angelscript");
    CYBRYD_REQUIRE(h.ok());

    auto listener = debug::DapListener::listen(0);
    CYBRYD_REQUIRE(listener.ok());
    CYBRYD_CHECK(listener.value()->port() != 0);
    debug::DapServer server(f.host);
    Status served = Status::success();
    std::thread serving([&] {
        auto stream = listener.value()->accept();
        if (stream.ok()) {
            served = server.serve(*stream.value());
        } else {
            served = stream.status();
        }
    });
    Joiner joiner(serving, [&] {
        listener.value()->close();
        server.stop();
    });
    auto connection = debug::connectTcp(listener.value()->port());
    CYBRYD_REQUIRE(connection.ok());
    Client client(*connection.value());

    CYBRYD_REQUIRE(Client::success(client.request("initialize")));
    CYBRYD_CHECK(Client::success(client.request("attach")));
    const json::Value set =
        client.request("setBreakpoints", R"({"source":{"path":"debug/sample.as"},"breakpoints":[{"line":12}]})");
    CYBRYD_REQUIRE(Client::success(set));
    CYBRYD_CHECK(at(at(Client::body(set), "breakpoints").array[0], "verified").boolean);
    CYBRYD_CHECK(Client::success(client.request("setExceptionBreakpoints", R"({"filters":["uncaught"]})")));
    CYBRYD_CHECK(Client::success(client.request("configurationDone")));

    {
        Background call(f, [&] { return f.invoke(h.value(), "run", {Variant(i64{4})}); });
        const json::Value stopped = client.event("stopped");
        const std::string thread = std::to_string(integer(stopped, "threadId"));
        const json::Value trace = client.request("stackTrace", "{\"threadId\":" + thread + ",\"levels\":1}");
        CYBRYD_REQUIRE(Client::success(trace));
        CYBRYD_CHECK(at(at(Client::body(trace), "stackFrames").array[0], "name").string == "run");
        CYBRYD_CHECK(integer(Client::body(trace), "totalFrames") == 1);
        CYBRYD_CHECK(Client::success(client.request("stepIn", "{\"threadId\":" + thread + "}")));
        CYBRYD_CHECK(at(client.event("stopped"), "reason").string == "step");
        CYBRYD_CHECK(Client::success(client.request("continue", "{\"threadId\":" + thread + "}")));
        CYBRYD_CHECK(number(call.get()) == 14.0);
    }
    {
        // An uncaught script error stops with its message.
        Background failing(f, [&] { return f.invoke(h.value(), "fail", {Variant(i64{9})}); });
        const json::Value stopped = client.event("stopped");
        CYBRYD_CHECK(at(stopped, "reason").string == "exception");
        CYBRYD_CHECK(!at(stopped, "text").string.empty());
        CYBRYD_CHECK(Client::success(
            client.request("continue", "{\"threadId\":" + std::to_string(integer(stopped, "threadId")) + "}")));
        CYBRYD_CHECK(failing.get().failed());
    }
#if defined(CYBRYD_WITH_GRAPH) && CYBRYD_WITH_GRAPH && defined(CYBRYD_TEST_GRAPHS_DIR)
    {
        // Node breakpoints for graphs (cybryd/setNodeBreakpoints).
        const auto source = readFile(std::string(CYBRYD_TEST_GRAPHS_DIR) + "/live.v1.cygraph");
        CYBRYD_REQUIRE(source.has_value());
        const auto g = f.load("graphs/live.v1.cygraph", *source, "nodal");
        CYBRYD_REQUIRE(g.ok());
        const json::Value set2 = client.request(
            "cybryd/setNodeBreakpoints", R"({"source":{"path":"graphs/live.v1.cygraph"},"nodes":["inc_bump"]})");
        CYBRYD_REQUIRE(Client::success(set2));
        CYBRYD_CHECK(at(at(Client::body(set2), "breakpoints").array[0], "verified").boolean);
        Background call(f, [&] { return f.invoke(g.value(), "inc"); });
        const json::Value stopped = client.event("stopped");
        const std::string thread = std::to_string(integer(stopped, "threadId"));
        const json::Value trace = client.request("stackTrace", "{\"threadId\":" + thread + "}");
        CYBRYD_CHECK(at(at(Client::body(trace), "stackFrames").array[0], "name").string.ends_with("[inc_bump]"));
        CYBRYD_CHECK(Client::success(client.request("continue", "{\"threadId\":" + thread + "}")));
        CYBRYD_CHECK(number(call.get()) == 1.0);
    }
#endif
    CYBRYD_CHECK(Client::success(client.request("disconnect")));
    serving.join();
    CYBRYD_CHECK(served.ok());
}

#endif // CYBRYD_WITH_DEBUG

int main() { return cybryd::test::runAll("cybryd_debug_tests"); }
