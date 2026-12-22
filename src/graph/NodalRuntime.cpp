// CyBryd - graph/NodalRuntime.cpp
// The "nodal" runtime: the graph interpreter, transpiled graphs run by a Luau runtime of its own, live editing and
// node breakpoints. See NodalRuntime.h for the contract and Graph.h for the semantics both modes share.
//
// Interpreter
//   Values are those of Luau: every number is an f64; a number crosses to C++ as i64 when it is an integer within
//   2^53, as f64 otherwise (as the Luau runtime does); an integer of C++ beyond 2^53 stays one (sdk/Numbers.h).
//   Objects are ObjectHandles: a script holds one reference per object it has seen (GraphScript::held); when no call
//   of the script is running, the references that no variable keeps are released.
//   A function call is an Activation: frame slots for the outputs of exec nodes, a cache of pure values that is
//   cleared for every node that runs, and a stack of the while / for loops in progress.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/graph/NodalRuntime.h"

#include "cybryd/graph/Palette.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/Numbers.h"
#include "cybryd/sdk/ScriptLink.h"
#include "cybryd/sdk/DebugAdapter.h"
#include "cybryd/sdk/Trace.h"

#include "Program.h"
#include "Transpiler.h"

#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
#include "cybryd/luau/LuauRuntime.h"
#endif

#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cybryd::graph {
namespace {

using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using detail::Function;
using detail::Input;
using detail::kNone;
using detail::Node;
using detail::Op;
using detail::Program;
using Clock = std::chrono::steady_clock;

constexpr double kMaxExactInteger = 9007199254740992.0; // 2^53
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
constexpr std::string_view kInnerRuntimeName = "nodal.luau";
constexpr std::string_view kInnerPrefix = "nodal:";
#endif
constexpr const char* kScriptError = "Graph script error (see the diagnostics)";

// --- Values -------------------------------------------------------------------------------------------------------

/// What the graphs of one context hold, against ScriptLimits::maxMemoryBytes: their long strings, the objects they keep
/// alive, the values of their calls in progress.
struct Memory {
    u64 bytes = 0;
    u64 limit = 0; ///< 0: none

    [[nodiscard]] bool fits(u64 more) const noexcept { return limit == 0 || (more <= limit && bytes <= limit - more); }
};

/// Counts something for as long as it lives.
class Charge {
public:
    explicit Charge(std::shared_ptr<Memory> memory) noexcept : memory_(std::move(memory)) {}
    ~Charge() { memory_->bytes -= bytes_; }
    Charge(const Charge&) = delete;
    Charge& operator=(const Charge&) = delete;

    void add(u64 bytes) noexcept {
        bytes_ += bytes;
        memory_->bytes += bytes;
    }

private:
    std::shared_ptr<Memory> memory_;
    u64 bytes_ = 0;
};

/// A long string: all the values that carry it share it, so that a graph holds it, and pays for it, once.
struct Text {
    Text(std::string s, std::shared_ptr<Memory> memory) : string(std::move(s)), charge(std::move(memory)) {
        charge.add(string.size());
    }
    std::string string;
    Charge charge;
};

struct Value {
    Variant v;                        ///< nil, boolean, f64, short string, math value, function
    u64 object = 0;                   ///< ObjectHandle bits when the value is an object
    std::shared_ptr<const Text> text; ///< a string of kLongText characters or more (`v` is void)

    [[nodiscard]] bool isObject() const noexcept { return object != 0; }
    [[nodiscard]] bool isNil() const noexcept {
        return object == 0 && text == nullptr && v.kind() == cysigyr::VariantKind::Void;
    }
};

constexpr usize kLongText = 64;
/// What an object a graph keeps alive counts for: its place in the object table and in the graph (its own size is C++'s).
constexpr u64 kObjectCost = 128;
/// The pure nodes that may be under evaluation at once in a context, all its calls in progress included.
constexpr u32 kMaxPureNesting = 4 * detail::kMaxDataDepth;
/// Characters copied or compared that count as one node.
constexpr usize kCharactersPerStep = 64;

Value number(f64 d) { return Value{Variant(d), 0, nullptr}; }

bool truthy(const Value& v) {
    if (v.isObject() || v.text != nullptr) {
        return true;
    }
    if (v.v.kind() == cysigyr::VariantKind::Void) {
        return false;
    }
    if (v.v.kind() == cysigyr::VariantKind::Bool) {
        return v.v.asBool().value_or(false);
    }
    return true;
}

std::optional<f64> asNumber(const Value& v) {
    if (v.isObject() || v.v.kind() != cysigyr::VariantKind::F64) {
        return std::nullopt;
    }
    return v.v.asF64();
}

std::optional<std::string_view> asString(const Value& v) {
    if (v.text != nullptr) {
        return v.text->string;
    }
    if (v.isObject() || v.v.kind() != cysigyr::VariantKind::OwnedString) {
        return std::nullopt;
    }
    return v.v.asStringView();
}

std::string typeName(const Value& v) {
    using K = cysigyr::VariantKind;
    if (v.isObject()) {
        return "object";
    }
    if (v.text != nullptr) {
        return "string";
    }
    if (Integer64::of(v.v)) {
        return "Int64";
    }
    switch (v.v.kind()) {
    case K::Void:
        return "nil";
    case K::Bool:
        return "boolean";
    case K::F64:
        return "number";
    case K::OwnedString:
        return "string";
    case K::Vec2f:
        return "Vec2";
    case K::Vec3f:
        return "vector";
    case K::Vec4f:
        return "Vec4";
    case K::Quatf:
        return "Quat";
    case K::DVec3:
        return "DVec3";
    case K::Callable:
        return "function";
    default:
        break;
    }
    return "value";
}

/// A value as a debugger shows it.
std::string display(const Value& v) {
    using K = cysigyr::VariantKind;
    if (v.isObject()) {
        return "object #" + std::to_string(v.object);
    }
    if (const auto text = asString(v)) {
        return "\"" + std::string(*text) + "\"";
    }
    if (const auto large = Integer64::of(v.v)) {
        return large->text();
    }
    const auto num = [](f64 d) {
        char text[32];
        const auto r = std::to_chars(text, text + sizeof text, d);
        return std::string(text, r.ptr);
    };
    switch (v.v.kind()) {
    case K::Void:
        return "nil";
    case K::Bool:
        return v.v.asBool().value_or(false) ? "true" : "false";
    case K::F64:
        return num(v.v.asF64().value_or(0.0));
    case K::Vec2f: {
        const auto x = v.v.extract<cysigyr::Vec2f>();
        return x.ok() ? "Vec2(" + num(x.value().x) + ", " + num(x.value().y) + ")" : "Vec2";
    }
    case K::Vec3f: {
        const auto x = v.v.extract<cysigyr::Vec3f>();
        return x.ok() ? "vector(" + num(x.value().x) + ", " + num(x.value().y) + ", " + num(x.value().z) + ")" : "vector";
    }
    case K::Callable:
        return "function";
    default:
        break;
    }
    return typeName(v);
}

bool equal(const Value& a, const Value& b) {
    using K = cysigyr::VariantKind;
    if (a.isObject() || b.isObject()) {
        return a.object == b.object;
    }
    if (a.text != nullptr || b.text != nullptr) {
        return a.text == b.text || asString(a) == asString(b);
    }
    if (const auto x = Integer64::of(a.v), y = Integer64::of(b.v); x || y) {
        return x == y;
    }
    if (a.v.kind() != b.v.kind()) {
        return false;
    }
    switch (a.v.kind()) {
    case K::Void:
        return true;
    case K::Bool:
        return a.v.asBool() == b.v.asBool();
    case K::F64:
        return a.v.asF64().value_or(0.0) == b.v.asF64().value_or(0.0);
    case K::OwnedString:
        return a.v.asStringView() == b.v.asStringView();
    case K::Vec2f: {
        const auto x = a.v.tryGet<cysigyr::Vec2f>().value_or(cysigyr::Vec2f{});
        const auto y = b.v.tryGet<cysigyr::Vec2f>().value_or(cysigyr::Vec2f{});
        return x.x == y.x && x.y == y.y;
    }
    case K::Vec3f: {
        const auto x = a.v.tryGet<cysigyr::Vec3f>().value_or(cysigyr::Vec3f{});
        const auto y = b.v.tryGet<cysigyr::Vec3f>().value_or(cysigyr::Vec3f{});
        return x.x == y.x && x.y == y.y && x.z == y.z;
    }
    case K::Vec4f: {
        const auto x = a.v.tryGet<cysigyr::Vec4f>().value_or(cysigyr::Vec4f{});
        const auto y = b.v.tryGet<cysigyr::Vec4f>().value_or(cysigyr::Vec4f{});
        return x.x == y.x && x.y == y.y && x.z == y.z && x.w == y.w;
    }
    case K::Quatf: {
        const auto x = a.v.tryGet<cysigyr::Quatf>().value_or(cysigyr::Quatf{});
        const auto y = b.v.tryGet<cysigyr::Quatf>().value_or(cysigyr::Quatf{});
        return x.x == y.x && x.y == y.y && x.z == y.z && x.w == y.w;
    }
    case K::DVec3: {
        const auto x = a.v.tryGet<cysigyr::DVec3>().value_or(cysigyr::DVec3{});
        const auto y = b.v.tryGet<cysigyr::DVec3>().value_or(cysigyr::DVec3{});
        return x.x == y.x && x.y == y.y && x.z == y.z;
    }
    case K::Callable: {
        const auto x = a.v.tryGet<ScriptCallable>();
        const auto y = b.v.tryGet<ScriptCallable>();
        return x && y && x->target() == y->target();
    }
    default:
        break;
    }
    return false;
}

/// Component `index` (x y z w) of a math value.
std::optional<f64> component(const Value& v, u32 index) {
    using K = cysigyr::VariantKind;
    if (v.isObject()) {
        return std::nullopt;
    }
    switch (v.v.kind()) {
    case K::Vec2f: {
        const auto x = v.v.tryGet<cysigyr::Vec2f>().value_or(cysigyr::Vec2f{});
        const f32 c[] = {x.x, x.y};
        return index < 2 ? std::optional<f64>(c[index]) : std::nullopt;
    }
    case K::Vec3f: {
        const auto x = v.v.tryGet<cysigyr::Vec3f>().value_or(cysigyr::Vec3f{});
        const f32 c[] = {x.x, x.y, x.z};
        return index < 3 ? std::optional<f64>(c[index]) : std::nullopt;
    }
    case K::Vec4f: {
        const auto x = v.v.tryGet<cysigyr::Vec4f>().value_or(cysigyr::Vec4f{});
        const f32 c[] = {x.x, x.y, x.z, x.w};
        return std::optional<f64>(c[index & 3u]);
    }
    case K::Quatf: {
        const auto x = v.v.tryGet<cysigyr::Quatf>().value_or(cysigyr::Quatf{});
        const f32 c[] = {x.x, x.y, x.z, x.w};
        return std::optional<f64>(c[index & 3u]);
    }
    case K::DVec3: {
        const auto x = v.v.tryGet<cysigyr::DVec3>().value_or(cysigyr::DVec3{});
        const f64 c[] = {x.x, x.y, x.z};
        return index < 3 ? std::optional<f64>(c[index]) : std::nullopt;
    }
    default:
        break;
    }
    return std::nullopt;
}

// --- Scripts --------------------------------------------------------------------------------------------------------

struct InnerScript {
    std::string path; ///< the graph's path
    std::shared_ptr<const TranspiledGraph> code;
};

struct GraphScript {
    ScriptModuleHandle handle;
    std::string path;
    ScriptContextId context = kDefaultContext;
    ModuleId owner = cysigyr::kDefaultModuleId;
    Graph graph;
    std::shared_ptr<const Program> program;
    std::optional<Binder> binder;
    Execution mode = Execution::Interpreted;
    u64 generation = 1;
    u32 active = 0; ///< calls of this script in progress (interpreted)
    std::unique_ptr<GraphScript> dropped; ///< itself, once unloaded while it runs: its last call ends it

    // Interpreted
    std::vector<Value> variables;
    std::unordered_set<u64> held;
    ConnectionList connections;
    std::vector<ScriptCallable> callables; ///< per function, made on first use

    // Transpiled
    ScriptModuleHandle inner{};
    std::string innerPath;
    std::shared_ptr<const TranspiledGraph> code;
};

class NodalRuntime;

struct FunctionTarget {
    ScriptLink<NodalRuntime>::Ref runtime;
    u64 script = 0;
    u32 function = 0;
    u64 generation = 0;
};

Result<Variant> callTarget(void* target, cysokl::Span<const Variant> args) noexcept;
void destroyTarget(void* target) noexcept { delete static_cast<FunctionTarget*>(target); }
std::string_view describeTarget(const void*) noexcept { return "graph function"; }
constexpr cysigyr::ScriptCallableOps kFunctionOps{&callTarget, &destroyTarget, &describeTarget};

class MappingHook final : public cysigyr::IScriptDebugHook {
public:
    explicit MappingHook(NodalRuntime& runtime) noexcept : runtime_(runtime) {}
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& diagnostic) noexcept override;
    void onLimitExceeded(std::string_view runtimeName, std::string_view reason) noexcept override;

private:
    NodalRuntime& runtime_;
};

struct Prepared {
    Graph graph;
    std::shared_ptr<const Program> program;
    std::shared_ptr<const ApiSurface> surface;
};

// --- The runtime ----------------------------------------------------------------------------------------------------

class Activation;

class NodalRuntime final : public INodalRuntime {
public:
    explicit NodalRuntime(const NodalRuntimeOptions& options) : options_(options), mappingHook_(*this) {}
    ~NodalRuntime() override { shutdown(); }

    // --- IBrydRuntime -------------------------------------------------------------------------------------------

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
        compiler_ = createGraphCompiler(host);
        link_.emplace(mutex_, *this);
    }
    void closeDebugger() noexcept override { debug_.close(); }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return &paletteTarget(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        return C::HotReload | C::InstructionQuotas | C::ExecutionContexts | C::Breakpoints | C::NodeDebugging |
               C::AsyncDebugging | C::Pause | C::ExceptionBreakpoints | C::Evaluate | C::Variables;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The nodal runtime must be registered through BrydHost");
        }
        registry_ = &registry;
        return Status::success();
    }

    void shutdown() noexcept override {
        debug_.close(); // a thread parked at a breakpoint holds the lock: release it first
        std::scoped_lock lock(*mutex_);
        for (auto& [id, script] : scripts_) {
            drop(std::move(script));
        }
        scripts_.clear();
        (void)tracker_.invalidateAll();
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        if (luau_ != nullptr) {
            luau_->shutdown();
            luau_.reset();
        }
#endif
        inner_.clear();
        budgets_.clear();
        link_.reset(); // a call that waits for the lock finds the runtime gone
        std::scoped_lock index(indexMutex_);
        nodeIndex_.clear();
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        const trace::CallScope traced(trace_.site("load", request.virtualPath));
        CY_TRY_ASSIGN(Prepared prepared, prepare(request));
        auto script = std::make_unique<GraphScript>();
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(request.virtualPath);
        script->context = request.context;
        script->owner = request.ownerModule;
        const Execution mode = prepared.program->hasExecution ? prepared.program->execution : options_.execution;
        install(*script, std::move(prepared));
        if (mode == Execution::Transpiled) {
            CY_TRY(startTranspiled(*script, false));
            script->mode = Execution::Transpiled;
        } else {
            resetVariables(*script);
        }
        const ScriptModuleHandle handle = script->handle;
        indexNodes(*script);
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        GraphScript* s = find(handle);
        if (s == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown graph");
        }
        if (s->active != 0) {
            return Status(ErrorCode::InvalidState, "A graph cannot be reloaded while it runs");
        }
        if (options_.liveEdit == LiveEditPolicy::ProfileRight) {
            CY_TRY_ASSIGN(const std::shared_ptr<const ApiSurface> surface, host_->surface(s->context));
            if (!surface->profile().has(ProfileRights::LiveEditing)) {
                report(diagnostic(*s, {}, {}, "nodal:live-edit",
                                  "live editing is not a right of the profile '" + surface->profile().desc.name + "'"));
                return Status(ErrorCode::PermissionDenied, "Live editing is not a right of this graph's profile");
            }
        }
        cysigyr::ScriptLoadRequest r = request;
        r.context = s->context;
        const trace::CallScope traced(trace_.site("reload", request.virtualPath));
        CY_TRY_ASSIGN(Prepared prepared, prepare(r));
        Execution target = prepared.program->hasExecution ? prepared.program->execution : s->mode;
        if (s->mode == Execution::Transpiled && options_.liveEditInterprets) {
            target = Execution::Interpreted;
        }
        return replace(*s, std::move(prepared), target);
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown graph");
        }
        {
            std::scoped_lock index(indexMutex_);
            nodeIndex_.erase(it->first);
        }
        std::unique_ptr<GraphScript> script = std::move(it->second);
        scripts_.erase(it);
        drop(std::move(script));
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        {
            std::scoped_lock lock(*mutex_);
            (void)tracker_.prune();
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
            if (luau_ != nullptr) {
                luau_->tick(deltaSeconds);
            }
#else
            (void)deltaSeconds;
#endif
        }
        if constexpr (trace::kEnabled) {
            trace::publishStats(kRuntimeName, stats());
        }
    }

    [[nodiscard]] Result<Variant> invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                               cysokl::Span<const Variant> args) override {
        std::scoped_lock lock(*mutex_);
        GraphScript* s = find(handle);
        if (s == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown graph");
        }
        if (exportName.starts_with("__")) {
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        const trace::CallScope traced(trace_.site(exportName, s->path));
        invocations_.fetch_add(1, std::memory_order_relaxed);
        if (s->mode == Execution::Transpiled) {
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
            return luau_->invokeExport(s->inner, exportName, args);
#endif
        }
        const u32 fn = s->program->findFunction(exportName);
        if (fn == kNone || !s->program->functions[fn].exported) {
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        return invoke(*s, fn, args);
    }

    void setLimits(const cysigyr::ScriptLimits& limits) noexcept override {
        std::scoped_lock lock(*mutex_);
        limits_[kDefaultContext] = limits;
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        if (luau_ != nullptr) {
            luau_->setLimits(limits);
        }
#endif
    }

    void setContextLimits(ScriptContextId context, const cysigyr::ScriptLimits& limits) override {
        std::scoped_lock lock(*mutex_);
        limits_[context] = limits;
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        if (luau_ != nullptr) {
            luau_->setContextLimits(context, limits);
        }
#endif
    }

    void clearContextLimits(ScriptContextId context) noexcept override {
        std::scoped_lock lock(*mutex_);
        if (context != kDefaultContext) {
            limits_.erase(context);
            if (const auto it = budgets_.find(context); it != budgets_.end() && it->second.depth == 0) {
                budgets_.erase(it);
            }
        }
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        if (luau_ != nullptr) {
            luau_->clearContextLimits(context);
        }
#endif
    }

    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override {
        hook_.store(hook, std::memory_order_release);
        debug_.setHook(hook);
    }

    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override {
        if (bp.nodeId.empty()) {
            return; // line breakpoints belong to text languages
        }
        debug_.addBreakpoint(bp);
    }

    void clearBreakpoints() noexcept override { debug_.clearBreakpoints(); }

    // --- Asynchronous debugging (never under mutex_: a stopped graph thread holds it) ---------------------------

    [[nodiscard]] Status debugResume(cysigyr::ScriptThreadId thread, cysigyr::ScriptDebugAction action) override {
        return debug_.resume(thread, action);
    }
    [[nodiscard]] Status debugPause(cysigyr::ScriptThreadId thread) override { return debug_.pause(thread); }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugThread>> debugThreads() override { return debug_.threads(); }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptStackFrame>> stackTrace(cysigyr::ScriptThreadId thread, u32 startFrame,
                                                                            u32 maxFrames) override {
        return debug_.stackTrace(thread, startFrame, maxFrames);
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugScope>> scopes(u64 frameId) override;
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugVariable>> variables(u64 variablesReference, u32 start,
                                                                              u32 count) override;
    [[nodiscard]] Result<cysigyr::ScriptDebugVariable> evaluate(u64 frameId, std::string_view expression) override;
    [[nodiscard]] Result<std::vector<cysigyr::ScriptBreakpointStatus>> setSourceBreakpoints(
        std::string_view virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint> breakpoints) override {
        std::scoped_lock index(indexMutex_);
        const auto bindNode = [&](std::string_view node) {
            for (const auto& [handle, entry] : nodeIndex_) {
                if (entry.first == virtualPath && entry.second.contains(std::string(node))) {
                    return true;
                }
            }
            return false;
        };
        return debug_.setSourceBreakpoints(virtualPath, breakpoints, nullptr, bindNode);
    }
    [[nodiscard]] Status setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode mode) override {
        debug_.setExceptionBreakMode(mode);
        return Status::success();
    }

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        // Interpreted graphs rebuild their program against the new surface on their next call.
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        std::scoped_lock lock(*mutex_);
        if (luau_ != nullptr) {
            luau_->onModuleUnregistered(moduleId);
        }
#else
        (void)moduleId;
#endif
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        cysigyr::ScriptRuntimeStats s{};
        {
            std::scoped_lock lock(*mutex_);
            s.loadedModules = scripts_.size();
        }
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        s.limitViolations = violations_.load(std::memory_order_relaxed);
        return s;
    }

    // --- INodalRuntime ------------------------------------------------------------------------------------------

    [[nodiscard]] Result<Execution> execution(ScriptModuleHandle handle) const override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown graph");
        }
        return it->second->mode;
    }

    [[nodiscard]] Status setExecution(ScriptModuleHandle handle, Execution mode) override {
        std::scoped_lock lock(*mutex_);
        GraphScript* s = find(handle);
        if (s == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown graph");
        }
        if (s->active != 0) {
            return Status(ErrorCode::InvalidState, "A graph cannot change mode while it runs");
        }
        if (s->mode == mode) {
            return Status::success();
        }
        Prepared same{s->graph, s->program, s->program->surface};
        return replace(*s, std::move(same), mode);
    }

    // --- Used by activations, callables and the mapping hook ------------------------------------------------------

    struct Budget {
        u32 depth = 0;
        u64 steps = 0;
        bool hit = false;
        ErrorCode code = ErrorCode::Timeout;
        Clock::time_point deadline{};
        cysigyr::ScriptLimits limits{};
        u32 pure = 0; ///< pure nodes under evaluation
        std::shared_ptr<Memory> memory = std::make_shared<Memory>(); ///< outlives it with the values that count in it
    };

    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }

    Budget& budget(const GraphScript& s) { return budgets_[s.context]; }

    /// Counts a node, or work worth `cost` of them.
    Status step(Budget& b, u64 cost = 1) {
        if (b.hit) {
            return limitStatus(b);
        }
        const u64 before = b.steps;
        b.steps += cost;
        if (b.limits.maxInstructions != 0 && b.steps > b.limits.maxInstructions) {
            return limitHit(b, ErrorCode::Timeout, "instruction budget");
        }
        if (b.limits.maxExecutionTimeUs != 0 && (before >> 6u) != (b.steps >> 6u) && Clock::now() > b.deadline) {
            return limitHit(b, ErrorCode::Timeout, "time budget");
        }
        if (!b.memory->fits(0)) {
            return limitHit(b, ErrorCode::OutOfMemory, "memory");
        }
        return Status::success();
    }

    /// Before a string of `size` characters is copied or made: the work and the memory it takes.
    Status admit(const GraphScript& s, usize size) {
        Budget& b = budgets_[s.context];
        if (b.depth == 0) { // between two calls: a graph loads, its variables move to another version
            b.memory->limit = limitsFor(s.context).maxMemoryBytes;
            return b.memory->fits(size) ? Status::success()
                                        : Status(ErrorCode::OutOfMemory, "Graph exceeded its memory limit");
        }
        if (!b.memory->fits(size)) {
            return limitHit(b, ErrorCode::OutOfMemory, "memory");
        }
        return size >= kCharactersPerStep ? step(b, size / kCharactersPerStep) : Status::success();
    }

    Result<Value> makeString(const GraphScript& s, std::string_view a, std::string_view b = {}) {
        const usize size = a.size() + b.size();
        if (size >= kLongText) {
            CY_TRY(admit(s, size));
        }
        std::string text;
        text.reserve(size);
        text += a;
        text += b;
        return stringValue(s, std::move(text));
    }

    Value stringValue(const GraphScript& s, std::string text) {
        if (text.size() < kLongText) {
            return Value{Variant::fromOwnedString(text), 0, nullptr};
        }
        return Value{Variant(), 0, std::make_shared<const Text>(std::move(text), budgets_[s.context].memory)};
    }

    /// A literal of the graph, or its default.
    Result<Value> literal(const GraphScript& s, const Variant& v) {
        if (const auto text = v.asStringView(); text && text->size() >= kLongText) {
            return makeString(s, *text);
        }
        return Value{v, 0, nullptr};
    }

    /// Before an exec node runs: breakpoints, stepping and pause requests.
    Status maybeStop(const GraphScript& s, const Node& n) {
        if (!debug_.armed()) {
            return Status::success();
        }
        const cysigyr::ScriptThreadId thread = DebugAdapter::currentThread();
        const DebugLocation where{s.path, 0, n.id, static_cast<u32>(frames_.size())};
        const std::optional<DebugStop> why = debug_.check(thread, where);
        if (!why) {
            return Status::success();
        }
        return stopHere(thread, where, *why);
    }

    /// A node failed: the debugger may want to see it before the call unwinds.
    void maybeStopOnError(const GraphScript& s, const Node& n, const Status& status, std::string_view message) {
        const ErrorCode code = status.code();
        if (!debug_.breaksOnErrors() || code == ErrorCode::Cancelled || code == ErrorCode::Timeout ||
            code == ErrorCode::OutOfMemory) {
            return;
        }
        const DebugLocation where{s.path, 0, n.id, static_cast<u32>(frames_.size())};
        (void)stopHere(DebugAdapter::currentThread(), where,
                       DebugStop{cysigyr::ScriptStopReason::Exception, 0, std::string(message)});
    }

    Status stopHere(cysigyr::ScriptThreadId thread, const DebugLocation& where, const DebugStop& why) {
        const auto parkedAt = Clock::now();
        const cysigyr::ScriptDebugAction action = debug_.stop(thread, where, why, [&] {
            return std::vector<cysigyr::ScriptStackFrame>(frames_.rbegin(), frames_.rend());
        });
        const auto parked = Clock::now() - parkedAt; // time stopped in the debugger is not the script's
        for (auto& [context, b] : budgets_) {
            if (b.depth != 0) {
                b.deadline += parked;
            }
        }
        if (action == cysigyr::ScriptDebugAction::Abort) {
            return Status(ErrorCode::Cancelled, "Graph run aborted by the debugger");
        }
        return Status::success();
    }

    void leaveFrame() noexcept {
        if (frames_.empty()) {
            debug_.finished(DebugAdapter::currentThread());
        }
    }

    /// The node ids of a graph, for breakpoints bound by setSourceBreakpoints (read without mutex_).
    void indexNodes(const GraphScript& s) {
        std::unordered_set<std::string> ids;
        for (const GraphFunction& f : s.graph.functions) {
            for (const GraphNode& n : f.nodes) {
                ids.insert(n.id);
            }
        }
        std::scoped_lock index(indexMutex_);
        nodeIndex_[s.handle.value()] = {s.path, std::move(ids)};
    }

    std::vector<cysigyr::ScriptStackFrame>& frames() noexcept { return frames_; }
    std::vector<Activation*>& activations() noexcept { return activations_; }

    /// A C++ value entering a script.
    Result<Value> fromCpp(GraphScript& s, const Variant& v) {
        using K = cysigyr::VariantKind;
        switch (v.kind()) {
        case K::TypedPtr:
        case K::ConstTypedPtr: {
            CY_TRY_ASSIGN(Binder::Wrapped w, s.binder->wrapResult(v, Ownership::Engine));
            if (!w.handle.isValid()) {
                return Value{};
            }
            adopt(s, w.handle);
            return Value{Variant(), w.handle.bits(), nullptr};
        }
        case K::Void:
        case K::Bool:
        case K::I8:
        case K::I16:
        case K::I32:
        case K::I64:
        case K::U8:
        case K::U16:
        case K::U32:
        case K::U64:
        case K::F32:
        case K::F64:
        case K::StringView:
        case K::OwnedString:
        case K::Name:
        case K::Enum:
        case K::Vec2f:
        case K::Vec3f:
        case K::Vec4f:
        case K::Quatf:
        case K::DVec3:
        case K::Callable:
            if (const auto text = v.asStringView(); text && text->size() >= kLongText) {
                return makeString(s, *text);
            }
            return Value{detail::normalizeLiteral(v), 0, nullptr};
        default:
            break;
        }
        return Status(ErrorCode::NotSupported, "This C++ value cannot cross to a graph yet");
    }

    /// A script value leaving for C++.
    Result<Variant> toCpp(GraphScript& s, const Value& v) {
        if (v.isObject()) {
            return s.binder->objectArg(ObjectHandle::fromBits(v.object));
        }
        if (v.text != nullptr) {
            CY_TRY(admit(s, v.text->string.size()));
            return Variant::fromOwnedString(v.text->string);
        }
        if (v.v.kind() == cysigyr::VariantKind::F64) {
            const f64 d = v.v.asF64().value_or(0.0);
            if (std::floor(d) == d && std::abs(d) <= kMaxExactInteger) {
                return Variant(static_cast<i64>(d));
            }
        }
        return v.v;
    }

    /// One reference per object per script: an extra one is given back.
    void adopt(GraphScript& s, ObjectHandle h) {
        if (!s.held.insert(h.bits()).second) {
            (void)host_->objects().release(h);
            return;
        }
        budgets_[s.context].memory->bytes += kObjectCost; // the next node checks it
    }

    /// Gives back an object that `adopt` took.
    void giveBack(const GraphScript& s, u64 bits) noexcept {
        (void)host_->objects().release(ObjectHandle::fromBits(bits));
        if (const auto it = budgets_.find(s.context); it != budgets_.end()) {
            it->second.memory->bytes -= std::min(it->second.memory->bytes, kObjectCost);
        }
    }

    Result<ScriptCallable> callableFor(GraphScript& s, u32 function) {
        if (s.callables.size() < s.program->functions.size()) {
            s.callables.resize(s.program->functions.size());
        }
        ScriptCallable& c = s.callables[function];
        if (c.isNull() || !c.isValid()) {
            auto* target = new FunctionTarget{link_->ref(), s.handle.value(), function, s.generation};
            CY_TRY_ASSIGN(c, tracker_.make(s.handle, kFunctionOps, target)); // destroys target on failure
        }
        return c;
    }

    Status connect(GraphScript& s, const ExposedType& type, std::string_view signal, ObjectHandle self,
                   ScriptCallable handler) {
        const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, s.handle);
        return s.connections.connect(*s.binder, type, signal, self, std::move(handler), owner).status();
    }

    /// Under the lock (see callTarget).
    Result<Variant> callFunction(const FunctionTarget& target, cysokl::Span<const Variant> args) {
        GraphScript* s = find(ScriptModuleHandle(target.script));
        if (s == nullptr) {
            s = findRunning(target.script); // unloaded, but its last call is not over
        }
        if (s == nullptr || s->generation != target.generation || s->mode != Execution::Interpreted ||
            target.function >= s->program->functions.size()) {
            return Status(ErrorCode::InvalidState, "This graph function belongs to a graph that was reloaded or unloaded");
        }
        const trace::CallScope traced(trace_.site(s->program->functions[target.function].name, s->path));
        return invoke(*s, target.function, args);
    }

    void innerDiagnostic(cysigyr::ScriptDiagnostic d) {
        if (const auto it = inner_.find(d.virtualPath); it != inner_.end()) {
            d.virtualPath = it->second.path;
            if (it->second.code != nullptr) {
                d.nodeId = std::string(it->second.code->nodeAt(d.line));
            }
            d.line = 0;
            d.column = 0;
            if (d.code.starts_with("luau:")) {
                d.code = "nodal:" + d.code.substr(5);
            }
        }
        d.runtimeName = std::string(kRuntimeName);
        report(d);
    }

    void innerLimit(std::string_view reason) {
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
    }

private:
    friend class Activation;

    GraphScript* find(ScriptModuleHandle handle) const noexcept {
        const auto it = scripts_.find(handle.value());
        return it != scripts_.end() ? it->second.get() : nullptr;
    }

    /// The script with this handle among those that run, unloaded or not.
    GraphScript* findRunning(u64 handle) const noexcept;

    cysigyr::ScriptLimits limitsFor(ScriptContextId context) const {
        if (const auto it = limits_.find(context); it != limits_.end()) {
            return it->second;
        }
        if (const auto it = limits_.find(kDefaultContext); it != limits_.end()) {
            return it->second;
        }
        return cysigyr::ScriptLimits::sandboxed();
    }

    Status limitStatus(const Budget& b) const {
        switch (b.code) {
        case ErrorCode::Overflow:
            return Status(ErrorCode::Overflow, "Graph exceeded its call depth limit");
        case ErrorCode::OutOfMemory:
            return Status(ErrorCode::OutOfMemory, "Graph exceeded its memory limit");
        default:
            return Status(ErrorCode::Timeout, "Graph exceeded its execution limits");
        }
    }

    Status limitHit(Budget& b, ErrorCode code, std::string_view reason) {
        b.hit = true;
        b.code = code;
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
        return limitStatus(b);
    }

    void report(const cysigyr::ScriptDiagnostic& d) const {
        trace::logDiagnostic(d);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onDiagnostic(d);
        }
    }

    static cysigyr::ScriptDiagnostic diagnostic(std::string_view path, std::string_view function, std::string_view node,
                                                std::string_view code, std::string_view message) {
        cysigyr::ScriptDiagnostic d{};
        d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
        d.runtimeName = std::string(kRuntimeName);
        d.virtualPath = std::string(path);
        d.nodeId = std::string(node);
        d.code = std::string(code);
        d.message = function.empty() ? std::string(message) : "function '" + std::string(function) + "': " + std::string(message);
        return d;
    }

    static cysigyr::ScriptDiagnostic diagnostic(const GraphScript& s, std::string_view function, std::string_view node,
                                                std::string_view code, std::string_view message) {
        return diagnostic(s.path, function, node, code, message);
    }

    void reportIssues(std::string_view path, const std::vector<GraphIssue>& issues) const {
        for (const GraphIssue& i : issues) {
            report(diagnostic(path, i.function, i.nodeId, i.code, i.message));
        }
    }

    /// Parses and checks a graph against the request's context.
    Result<Prepared> prepare(const cysigyr::ScriptLoadRequest& request) {
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The nodal runtime is not attached to a BrydHost");
        }
        if (request.kind == cysigyr::ScriptSourceKind::PrecompiledBytecode) {
            return Status(ErrorCode::NotSupported, "Graphs are loaded from their JSON (TextSource or GraphJson)");
        }
        const std::string_view text(reinterpret_cast<const char*>(request.payload.data()), request.payload.size());
        std::vector<GraphIssue> issues;
        Result<Graph> graph = Graph::parse(text, &issues);
        if (graph.failed()) {
            reportIssues(request.virtualPath, issues);
            return graph.status();
        }
        CY_TRY_ASSIGN(std::shared_ptr<const ApiSurface> surface, host_->surface(request.context));
        std::unique_ptr<Program> program = detail::buildProgram(graph.value(), *surface, issues);
        if (!issues.empty()) {
            reportIssues(request.virtualPath, issues);
            return Status(ErrorCode::InvalidData, "Invalid graph (see the diagnostics)");
        }
        program->surface = surface;
        return Prepared{std::move(graph).value(), std::shared_ptr<const Program>(std::move(program)), std::move(surface)};
    }

    void install(GraphScript& s, Prepared prepared) {
        s.graph = std::move(prepared.graph);
        s.program = std::move(prepared.program);
        s.binder.emplace(*host_, std::move(prepared.surface));
    }

    void resetVariables(GraphScript& s) {
        s.variables.clear();
        for (const detail::Variable& v : s.program->variables) {
            const auto text = v.initial.asStringView();
            s.variables.push_back(text ? stringValue(s, std::string(*text)) : Value{v.initial, 0, nullptr});
        }
    }

    /// Rebuilds the program when the profile's surface changed (a C++ module or library went away, for example).
    Status refreshProgram(GraphScript& s) {
        CY_TRY(s.binder->refresh());
        if (s.binder->sharedSurface() == s.program->surface) {
            return Status::success();
        }
        std::vector<GraphIssue> issues;
        std::unique_ptr<Program> program = detail::buildProgram(s.graph, *s.binder->sharedSurface(), issues);
        if (!issues.empty()) {
            reportIssues(s.path, issues);
            return Status(ErrorCode::InvalidState, "The graph no longer matches its profile (see the diagnostics)");
        }
        program->surface = s.binder->sharedSurface();
        s.program = std::shared_ptr<const Program>(std::move(program));
        return Status::success();
    }

    Result<Variant> invoke(GraphScript& s, u32 function, cysokl::Span<const Variant> args);

    /// Releases the references no variable keeps (no call of the script is running).
    void sweep(GraphScript& s) {
        std::unordered_set<u64> keep;
        for (const Value& v : s.variables) {
            if (v.isObject()) {
                keep.insert(v.object);
            }
        }
        for (auto it = s.held.begin(); it != s.held.end();) {
            if (!keep.contains(*it)) {
                giveBack(s, *it);
                it = s.held.erase(it);
            } else {
                ++it;
            }
        }
    }

    /// Takes a script out of service. What it gave C++ (functions, connections) goes now, and so does the rest unless
    /// it is running: unloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<GraphScript> script) noexcept {
        teardownInterpreted(*script, /*keepObjects=*/script->active != 0);
        teardownTranspiled(*script);
        if (script->active != 0) {
            GraphScript& s = *script;
            s.dropped = std::move(script);
        }
    }

    /// Releases connections and callables, and the object references unless `keepObjects`.
    void teardownInterpreted(GraphScript& s, bool keepObjects) noexcept {
        s.connections.clear(*s.binder);
        (void)tracker_.invalidateModule(s.handle);
        s.callables.clear();
        if (!keepObjects) {
            for (const u64 h : s.held) {
                giveBack(s, h);
            }
            s.held.clear();
            s.variables.clear();
        }
    }

    void teardownTranspiled(GraphScript& s) noexcept {
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        if (s.inner.isValid() && luau_ != nullptr) {
            (void)luau_->unloadScript(s.inner);
        }
#endif
        if (!s.innerPath.empty()) {
            inner_.erase(s.innerPath);
        }
        s.inner = {};
        s.code.reset();
    }

#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
    Status ensureLuau() {
        if (luau_ != nullptr) {
            return Status::success();
        }
        if (registry_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The nodal runtime is not initialized");
        }
        luau::LuauRuntimeOptions options{};
        options.runtimeName = std::string(kInnerRuntimeName);
        options.allowBytecode = false;
        std::unique_ptr<IBrydRuntime> rt = luau::createLuauRuntime(options);
        rt->attach(*host_);
        CY_TRY(rt->initialize(*registry_));
        rt->setDebugHook(&mappingHook_);
        for (const auto& [context, limits] : limits_) {
            if (context == kDefaultContext) {
                rt->setLimits(limits);
            } else {
                rt->setContextLimits(context, limits);
            }
        }
        luau_ = std::move(rt);
        return Status::success();
    }
#endif

    /// Transpiles the script's program and loads it (or hot reloads it when `reload`).
    Status startTranspiled(GraphScript& s, bool reload) {
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
        CY_TRY(ensureLuau());
        std::vector<GraphIssue> issues;
        TranspileOptions options{};
        options.sourcePath = s.path;
        Result<TranspiledGraph> code = detail::transpile(*s.program, options, issues);
        if (code.failed()) {
            reportIssues(s.path, issues);
            return code.status();
        }
        auto shared = std::make_shared<const TranspiledGraph>(std::move(code).value());
        const std::string innerPath = std::string(kInnerPrefix) + std::to_string(s.handle.value());
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = innerPath;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(shared->luau.data()), shared->luau.size());
        r.kind = cysigyr::ScriptSourceKind::TextSource;
        r.ownerModule = s.owner;
        r.context = s.context;
        const auto previous = inner_.find(innerPath);
        std::optional<InnerScript> saved;
        if (previous != inner_.end()) {
            saved = previous->second;
        }
        inner_[innerPath] = InnerScript{s.path, shared};
        if (reload) {
            if (Status st = luau_->hotReloadScript(s.inner, r); st.failed()) {
                if (saved) {
                    inner_[innerPath] = *saved;
                }
                return st;
            }
        } else {
            Result<ScriptModuleHandle> h = luau_->loadScript(r);
            if (h.failed()) {
                if (saved) {
                    inner_[innerPath] = *saved;
                } else {
                    inner_.erase(innerPath);
                }
                return h.status();
            }
            s.inner = h.value();
        }
        s.innerPath = innerPath;
        s.code = std::move(shared);
        return Status::success();
#else
        (void)reload;
        report(diagnostic(s, {}, {}, "nodal:transpile", "this build has no Luau: transpiled graphs cannot run"));
        return Status(ErrorCode::NotSupported, "This build has no Luau: transpiled graphs cannot run");
#endif
    }

    /// The values of the script's variables, by name (functions are not carried).
    std::vector<std::pair<std::string, Value>> takeVariables(GraphScript& s) {
        std::vector<std::pair<std::string, Value>> out;
        for (usize i = 0; i < s.program->variables.size(); ++i) {
            const std::string& name = s.program->variables[i].name;
            Value v{};
            if (s.mode == Execution::Interpreted) {
                if (i < s.variables.size()) {
                    v = s.variables[i];
                }
            } else {
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
                const Variant key = Variant::fromOwnedString(name);
                Result<Variant> r = luau_->invokeExport(s.inner, "__cybryd_get", cysokl::Span<const Variant>(&key, 1));
                if (r.failed()) {
                    continue;
                }
                Result<Value> value = fromCpp(s, r.value());
                if (value.failed()) {
                    continue;
                }
                v = std::move(value).value();
#endif
            }
            if (v.v.kind() == cysigyr::VariantKind::Callable) {
                v = Value{};
            }
            out.emplace_back(name, std::move(v));
        }
        return out;
    }

    void putVariables(GraphScript& s, const std::vector<std::pair<std::string, Value>>& values) {
        for (const auto& [name, value] : values) {
            const u32 i = s.program->findVariable(name);
            if (i == kNone) {
                continue;
            }
            const detail::PinType t = s.program->variables[i].type;
            const bool fits = t.kind == detail::VType::Any || value.isNil() ||
                              (t.kind == detail::VType::Object) == value.isObject();
            if (!fits) {
                continue;
            }
            if (s.mode == Execution::Interpreted) {
                s.variables[i] = value;
            } else {
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
                Result<Variant> v = toCpp(s, value);
                if (v.ok()) {
                    const Variant args[] = {Variant::fromOwnedString(name), std::move(v).value()};
                    (void)luau_->invokeExport(s.inner, "__cybryd_set", cysokl::Span<const Variant>(args, 2));
                }
#endif
            }
        }
    }

    /// New program and/or mode for a loaded script; the variables keep their values. On failure the script keeps
    /// running its previous version.
    Status replace(GraphScript& s, Prepared prepared, Execution target) {
        std::vector<std::pair<std::string, Value>> carried = takeVariables(s);
        if (target == Execution::Interpreted) {
            teardownInterpreted(s, /*keepObjects=*/true);
            if (s.mode == Execution::Transpiled) {
                teardownTranspiled(s);
            }
            install(s, std::move(prepared));
            s.mode = Execution::Interpreted;
            ++s.generation;
            resetVariables(s);
            putVariables(s, carried);
            sweep(s);
            return Status::success();
        }
        // Transpiled: load the new code before dropping the old state.
        GraphScript next{};
        next.handle = s.handle;
        next.path = s.path;
        next.context = s.context;
        next.owner = s.owner;
        next.inner = s.inner;
        install(next, std::move(prepared));
        if (Status st = startTranspiled(next, /*reload=*/s.mode == Execution::Transpiled); st.failed()) {
            return st;
        }
        teardownInterpreted(s, /*keepObjects=*/true);
        s.graph = std::move(next.graph);
        indexNodes(s);
        s.program = std::move(next.program);
        s.binder = std::move(next.binder);
        s.inner = next.inner;
        s.innerPath = next.innerPath;
        s.code = std::move(next.code);
        s.mode = Execution::Transpiled;
        ++s.generation;
        putVariables(s, carried);
        carried.clear();
        s.variables.clear();
        sweep(s); // the Luau VM holds its own references now
        return Status::success();
    }

    NodalRuntimeOptions options_;
    BrydHost* host_ = nullptr;
    cysigyr::TypeRegistry* registry_ = nullptr;
    std::unique_ptr<IScriptCompiler> compiler_;
    CallableTracker tracker_;
    MappingHook mappingHook_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::optional<ScriptLink<NodalRuntime>> link_; ///< how the functions graphs gave C++ reach the runtime
    std::unordered_map<u64, std::unique_ptr<GraphScript>> scripts_;
    u64 nextHandle_ = 0;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::unordered_map<ScriptContextId, Budget> budgets_;
    DebugAdapter debug_{std::string(kRuntimeName)};
    trace::SiteCache trace_{std::string(kRuntimeName)};
    std::vector<cysigyr::ScriptStackFrame> frames_;
    std::vector<Activation*> activations_; ///< parallel to frames_
    std::mutex indexMutex_;
    std::unordered_map<u64, std::pair<std::string, std::unordered_set<std::string>>> nodeIndex_;
    std::unordered_map<std::string, InnerScript> inner_;
#if defined(CYBRYD_GRAPH_HAS_LUAU) && CYBRYD_GRAPH_HAS_LUAU
    std::unique_ptr<IBrydRuntime> luau_;
#endif
};

// --- One call of a graph function -------------------------------------------------------------------------------------

class Activation {
    friend class NodalRuntime; // debugValues, for the debugger

public:
    Activation(NodalRuntime& rt, GraphScript& s, std::shared_ptr<const Program> program, u32 function)
        : rt_(rt), s_(s), budget_(rt.budget(s)), program_(std::move(program)), f_(program_->functions[function]),
          charge_(budget_.memory) {}

    u32 failed = kNone;
    std::string message;

    [[nodiscard]] const Function& function() const noexcept { return f_; }

    Result<Value> run(const std::vector<Value>& params) {
        if (f_.entry == kNone) {
            return Value{};
        }
        auto& frames = rt_.frames();
        cysigyr::ScriptStackFrame frame{};
        frame.functionName = f_.name;
        frame.virtualPath = s_.path;
        frames.push_back(std::move(frame));
        frameIndex_ = frames.size() - 1;
        // The frame goes whatever ends the body, an allocation that failed included.
        struct Leave {
            NodalRuntime& rt;
            usize depth;
            ~Leave() {
                rt.frames().resize(depth);
                rt.activations().resize(depth);
                rt.leaveFrame();
            }
        } leave{rt_, frameIndex_};
        rt_.activations().push_back(this);
        return body(params);
    }

private:
    struct Loop {
        u32 node = kNone;
        f64 i = 0.0;
        f64 last = 0.0;
    };

    Result<Value> body(const std::vector<Value>& params) {
        const u64 own = (u64{f_.slotCount} + f_.nodes.size()) * sizeof(Value) + f_.nodes.size() * sizeof(u32);
        if (!budget_.memory->fits(own)) {
            const Status st = rt_.limitHit(budget_, ErrorCode::OutOfMemory, "memory");
            return fail(f_.entry, st);
        }
        charge_.add(own);
        slots_.assign(f_.slotCount, Value{});
        mark_.assign(f_.nodes.size(), 0);
        cache_.assign(f_.nodes.size(), Value{});
        const Node& entry = f_.nodes[f_.entry];
        for (usize i = 0; i < entry.outputs.size(); ++i) {
            slots_[entry.slots[i]] = i < params.size() ? params[i] : Value{};
        }
        std::vector<Loop> loops;
        u32 cur = entry.next[0];
        for (;;) {
            if (cur == kNone) {
                if (loops.empty()) {
                    return Value{};
                }
                const u32 index = loops.back().node;
                const Node& n = f_.nodes[index];
                if (Status st = enter(index, false); st.failed()) {
                    return st;
                }
                if (n.kind == NodeKind::While) {
                    Result<Value> c = input(n, 0);
                    if (c.failed()) {
                        return fail(index, c.status());
                    }
                    if (truthy(c.value())) {
                        cur = n.next[0];
                    } else {
                        loops.pop_back();
                        cur = n.next[1];
                    }
                } else {
                    Loop& l = loops.back();
                    l.i += 1.0;
                    if (l.i <= l.last) {
                        slots_[n.slots[0]] = number(l.i);
                        cur = n.next[0];
                    } else {
                        loops.pop_back();
                        cur = n.next[1];
                    }
                }
                continue;
            }
            const u32 index = cur;
            const Node& n = f_.nodes[index];
            if (Status st = enter(index, true); st.failed()) {
                return st;
            }
            cur = kNone;
            switch (n.kind) {
            case NodeKind::Return: {
                if (n.inputs[0].from == Input::From::Nothing) {
                    return Value{};
                }
                Result<Value> v = input(n, 0);
                if (v.failed()) {
                    return fail(index, v.status());
                }
                return v;
            }
            case NodeKind::VarSet: {
                Result<Value> v = input(n, 0);
                if (v.failed()) {
                    return fail(index, v.status());
                }
                s_.variables[n.index] = v.value();
                slots_[n.slots[0]] = std::move(v).value();
                cur = n.next[0];
                break;
            }
            case NodeKind::Branch: {
                Result<Value> c = input(n, 0);
                if (c.failed()) {
                    return fail(index, c.status());
                }
                cur = truthy(c.value()) ? n.next[0] : n.next[1];
                break;
            }
            case NodeKind::While: {
                Result<Value> c = input(n, 0);
                if (c.failed()) {
                    return fail(index, c.status());
                }
                if (truthy(c.value())) {
                    loops.push_back(Loop{index, 0.0, 0.0});
                    cur = n.next[0];
                } else {
                    cur = n.next[1];
                }
                break;
            }
            case NodeKind::For: {
                Result<Value> a = input(n, 0);
                if (a.failed()) {
                    return fail(index, a.status());
                }
                Result<Value> b = input(n, 1);
                if (b.failed()) {
                    return fail(index, b.status());
                }
                const std::optional<f64> first = asNumber(a.value());
                const std::optional<f64> last = asNumber(b.value());
                if (!first || !last) {
                    return fail(index, scriptError("number expected for 'for' " + std::string(!first ? "first" : "last") +
                                                   ", got " + typeName(!first ? a.value() : b.value())));
                }
                if (*first <= *last) {
                    loops.push_back(Loop{index, *first, *last});
                    slots_[n.slots[0]] = number(*first);
                    cur = n.next[0];
                } else {
                    cur = n.next[1];
                }
                break;
            }
            case NodeKind::Call: {
                Result<Value> r = call(n);
                if (r.failed()) {
                    return fail(index, r.status());
                }
                if (n.hasResult) {
                    slots_[n.slots[0]] = std::move(r).value();
                }
                cur = n.next[0];
                break;
            }
            case NodeKind::Set: {
                Result<ObjectHandle> self = object(n);
                if (self.failed()) {
                    return fail(index, self.status());
                }
                Result<Value> v = input(n, 1);
                if (v.failed()) {
                    return fail(index, v.status());
                }
                Result<Variant> cpp = rt_.toCpp(s_, v.value());
                if (cpp.failed()) {
                    return fail(index, api(cpp.status()));
                }
                if (Status st = s_.binder->set(*n.type, n.member, self.value(), cpp.value()); st.failed()) {
                    return fail(index, api(st));
                }
                cur = n.next[0];
                break;
            }
            case NodeKind::New: {
                Result<ObjectHandle> h = s_.binder->construct(*n.type);
                if (h.failed()) {
                    return fail(index, api(h.status()));
                }
                rt_.adopt(s_, h.value());
                slots_[n.slots[0]] = Value{Variant(), h.value().bits(), nullptr};
                cur = n.next[0];
                break;
            }
            case NodeKind::Connect: {
                Result<ObjectHandle> self = object(n);
                if (self.failed()) {
                    return fail(index, self.status());
                }
                Result<Value> handler = input(n, 1);
                if (handler.failed()) {
                    return fail(index, handler.status());
                }
                std::optional<ScriptCallable> fn = handler.value().isObject()
                                                       ? std::nullopt
                                                       : handler.value().v.tryGet<ScriptCallable>();
                if (!fn || fn->isNull()) {
                    return fail(index, scriptError("connect needs a function, got " + typeName(handler.value())));
                }
                if (Status st = rt_.connect(s_, *n.type, n.member, self.value(), std::move(*fn)); st.failed()) {
                    return fail(index, api(st));
                }
                cur = n.next[0];
                break;
            }
            case NodeKind::Fail: {
                Result<Value> m = input(n, 0);
                if (m.failed()) {
                    return fail(index, m.status());
                }
                const std::optional<std::string_view> text = asString(m.value());
                return fail(index, scriptError(text ? std::string(*text) : "graph failure (" + typeName(m.value()) + ")"));
            }
            default:
                break;
            }
        }
    }

    /// A node starts running: budget, breakpoint, fresh pure values.
    Status enter(u32 index, bool fresh) {
        ++gen_;
        touched_.clear();
        rt_.frames()[frameIndex_].nodeId = f_.nodes[index].id;
        if (Status st = rt_.step(budget_, 1 + f_.nodes[index].id.size() / kCharactersPerStep); st.failed()) {
            return fail(index, st);
        }
        if (fresh) {
            if (Status st = rt_.maybeStop(s_, f_.nodes[index]); st.failed()) {
                message = st.message();
                return fail(index, st);
            }
        }
        return Status::success();
    }

    Status fail(u32 index, Status status) {
        const bool first = failed == kNone;
        if (first) {
            failed = index;
        }
        if (message.empty()) {
            message = status.message() != nullptr ? status.message() : "error";
        }
        if (first) {
            rt_.maybeStopOnError(s_, f_.nodes[index], status, message);
        }
        return status;
    }

    /// What a debugger sees of this call: 1 = the parameters, 2 = the outputs of the nodes that ran, 3 = the graph's
    /// variables. Runs on the stopped thread.
    std::vector<cysigyr::ScriptDebugVariable> debugValues(u64 kind) const {
        std::vector<cysigyr::ScriptDebugVariable> out;
        const auto add = [&out](std::string name, const Value& v) {
            cysigyr::ScriptDebugVariable d{};
            d.name = std::move(name);
            d.value = display(v);
            d.typeName = typeName(v);
            out.push_back(std::move(d));
        };
        if (kind == 1 && f_.entry != kNone) {
            const Node& entry = f_.nodes[f_.entry];
            for (usize i = 0; i < entry.outputs.size(); ++i) {
                add(entry.outputs[i], slots_[entry.slots[i]]);
            }
        } else if (kind == 2) {
            for (const Node& n : f_.nodes) {
                if (n.kind == NodeKind::Entry) {
                    continue;
                }
                for (usize i = 0; i < n.slots.size(); ++i) {
                    if (n.outputRead[i] && !slots_[n.slots[i]].isNil()) {
                        add(n.id + "." + n.outputs[i], slots_[n.slots[i]]);
                    }
                }
            }
        } else if (kind == 3) {
            for (usize i = 0; i < program_->variables.size() && i < s_.variables.size(); ++i) {
                add(program_->variables[i].name, s_.variables[i]);
            }
        }
        return out;
    }

    Status scriptError(std::string text) {
        message = std::move(text);
        return Status(ErrorCode::Internal, kScriptError);
    }

    Status api(Status status) {
        message = status.message() != nullptr ? status.message() : "API call failed";
        return status;
    }

    Result<Value> input(const Node& n, u32 i) {
        const Input& in = n.inputs[i];
        switch (in.from) {
        case Input::From::Nothing:
            return Value{};
        case Input::From::Literal:
        case Input::From::Default:
            return rt_.literal(s_, in.literal);
        case Input::From::Node:
            break;
        }
        const Node& p = f_.nodes[in.node];
        if (p.exec) {
            return slots_[p.slots[in.pin]];
        }
        return pure(in.node);
    }

    Result<Value> pure(u32 index) {
        if (mark_[index] == gen_) {
            return cache_[index];
        }
        if (Status st = rt_.step(budget_); st.failed()) {
            return fail(index, st);
        }
        // Evaluated by recursion: a pure method that calls a graph back would put one chain on top of the other.
        struct Nesting {
            u32& depth;
            ~Nesting() { --depth; }
        } nesting{++budget_.pure};
        if (nesting.depth > kMaxPureNesting) {
            return fail(index, rt_.limitHit(budget_, ErrorCode::Overflow, "call depth"));
        }
        Result<Value> r = evaluate(f_.nodes[index]);
        if (r.failed()) {
            return fail(index, r.status());
        }
        mark_[index] = gen_;
        cache_[index] = r.value();
        touched_.push_back(index);
        return r;
    }

    Result<Value> evaluate(const Node& n) {
        switch (n.kind) {
        case NodeKind::Const:
        case NodeKind::Enum:
            return rt_.literal(s_, n.constant);
        case NodeKind::VarGet:
            return s_.variables[n.index];
        case NodeKind::Function: {
            CY_TRY_ASSIGN(ScriptCallable c, rt_.callableFor(s_, n.index));
            return Value{Variant(std::move(c)), 0, nullptr};
        }
        case NodeKind::Get: {
            CY_TRY_ASSIGN(const ObjectHandle self, object(n));
            Result<Variant> v = s_.binder->get(*n.type, n.member, self);
            if (v.failed()) {
                return api(v.status());
            }
            Result<Value> value = rt_.fromCpp(s_, v.value());
            if (value.failed()) {
                return api(value.status());
            }
            return value;
        }
        case NodeKind::Call:
            return call(n);
        case NodeKind::Make: {
            f64 c[4] = {0, 0, 0, 0};
            for (u32 k = 0; k < n.inputs.size(); ++k) {
                CY_TRY_ASSIGN(const Value v, input(n, k));
                const std::optional<f64> d = asNumber(v);
                if (!d) {
                    return scriptError("number expected for make, got " + typeName(v));
                }
                c[k] = *d;
            }
            const auto f = [&c](u32 k) { return static_cast<f32>(c[k]); };
            switch (n.math) {
            case detail::MathKind::Vec2:
                return Value{Variant(cysigyr::Vec2f{f(0), f(1)}), 0, nullptr};
            case detail::MathKind::Vec3:
                return Value{Variant(cysigyr::Vec3f{f(0), f(1), f(2)}), 0, nullptr};
            case detail::MathKind::Vec4:
                return Value{Variant(cysigyr::Vec4f{f(0), f(1), f(2), f(3)}), 0, nullptr};
            case detail::MathKind::Quat:
                return Value{Variant(cysigyr::Quatf{f(0), f(1), f(2), f(3)}), 0, nullptr};
            case detail::MathKind::DVec3:
                return Value{Variant(cysigyr::DVec3{c[0], c[1], c[2]}), 0, nullptr};
            }
            return Value{};
        }
        case NodeKind::Component: {
            CY_TRY_ASSIGN(const Value v, input(n, 0));
            const std::optional<f64> d = component(v, n.index);
            if (!d) {
                return scriptError("attempt to index " + typeName(v) + " with '" + n.member + "'");
            }
            return number(*d);
        }
        case NodeKind::Op:
            return op(n);
        default:
            break;
        }
        return Value{};
    }

    Result<Value> op(const Node& n) {
        if (n.op == Op::And || n.op == Op::Or) {
            CY_TRY_ASSIGN(Value a, input(n, 0));
            if ((n.op == Op::And) != truthy(a)) {
                return a;
            }
            const usize mark = touched_.size();
            Result<Value> b = input(n, 1);
            for (usize k = mark; k < touched_.size(); ++k) {
                mark_[touched_[k]] = 0; // pure values met only on the lazy side are not kept
            }
            touched_.resize(mark);
            return b;
        }
        CY_TRY_ASSIGN(const Value a, input(n, 0));
        if (n.op == Op::Not) {
            return Value{Variant(!truthy(a)), 0, nullptr};
        }
        if (n.op == Op::Neg) {
            const std::optional<f64> x = asNumber(a);
            if (!x) {
                return scriptError("attempt to perform arithmetic (neg) on " + typeName(a));
            }
            return number(-*x);
        }
        CY_TRY_ASSIGN(const Value b, input(n, 1));
        if (a.text != nullptr && b.text != nullptr && a.text != b.text && n.op >= Op::Eq && n.op <= Op::Ge) { // compared below
            CY_TRY(rt_.step(budget_, std::min(a.text->string.size(), b.text->string.size()) / kCharactersPerStep));
        }
        switch (n.op) {
        case Op::Eq:
            return Value{Variant(equal(a, b)), 0, nullptr};
        case Op::Ne:
            return Value{Variant(!equal(a, b)), 0, nullptr};
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge: {
            const bool swap = n.op == Op::Gt || n.op == Op::Ge;
            const Value& l = swap ? b : a;
            const Value& r = swap ? a : b;
            const bool orEqual = n.op == Op::Le || n.op == Op::Ge;
            if (const auto x = asNumber(l), y = asNumber(r); x && y) {
                return Value{Variant(orEqual ? *x <= *y : *x < *y), 0, nullptr};
            }
            if (const auto x = asString(l), y = asString(r); x && y) {
                return Value{Variant(orEqual ? *x <= *y : *x < *y), 0, nullptr};
            }
            if (const auto x = Integer64::of(l.v), y = Integer64::of(r.v); x && y) {
                return Value{Variant(orEqual ? !(*y < *x) : *x < *y), 0, nullptr};
            }
            return scriptError("attempt to compare " + typeName(l) + (orEqual ? " <= " : " < ") + typeName(r));
        }
        case Op::Concat: {
            const auto x = asString(a);
            const auto y = asString(b);
            if (!x || !y) {
                return scriptError("attempt to concatenate " + typeName(a) + " with " + typeName(b));
            }
            return rt_.makeString(s_, *x, *y);
        }
        default:
            break;
        }
        const auto x = asNumber(a);
        const auto y = asNumber(b);
        static constexpr std::string_view names[] = {"add", "sub", "mul", "div", "mod", "pow"};
        if (!x || !y) {
            return scriptError("attempt to perform arithmetic (" + std::string(names[static_cast<u32>(n.op)]) + ") on " +
                               typeName(a) + " and " + typeName(b));
        }
        switch (n.op) {
        case Op::Add:
            return number(*x + *y);
        case Op::Sub:
            return number(*x - *y);
        case Op::Mul:
            return number(*x * *y);
        case Op::Div:
            return number(*x / *y);
        case Op::Mod:
            return number(*x - std::floor(*x / *y) * *y);
        case Op::Pow:
            return number(std::pow(*x, *y));
        default:
            break;
        }
        return Value{};
    }

    Result<ObjectHandle> object(const Node& n) {
        CY_TRY_ASSIGN(const Value v, input(n, 0));
        if (!v.isObject()) {
            return scriptError("attempt to use " + typeName(v) + " as a " + std::string(n.type->scriptName) + " ('" +
                               n.member + "')");
        }
        return ObjectHandle::fromBits(v.object);
    }

    Result<Value> call(const Node& n) {
        ObjectHandle self{};
        usize first = 0;
        if (n.instance) {
            CY_TRY_ASSIGN(self, object(n));
            first = 1;
        }
        std::vector<Variant> args;
        args.reserve(n.inputs.size());
        Charge copies(budget_.memory); // C++ gets long strings of its own
        for (usize i = first; i < n.inputs.size(); ++i) {
            if (n.inputs[i].from == Input::From::Default) {
                break;
            }
            CY_TRY_ASSIGN(const Value v, input(n, static_cast<u32>(i)));
            Result<Variant> cpp = rt_.toCpp(s_, v);
            if (cpp.failed()) {
                return api(cpp.status());
            }
            copies.add(v.text != nullptr ? v.text->string.size() : 0);
            args.push_back(std::move(cpp).value());
        }
        Result<Variant> r = s_.binder->call(*n.type, *n.method, self, std::span<const Variant>(args.data(), args.size()));
        if (r.failed()) {
            return api(r.status());
        }
        Result<Value> v = rt_.fromCpp(s_, r.value());
        if (v.failed()) {
            return api(v.status());
        }
        return v;
    }

    NodalRuntime& rt_;
    GraphScript& s_;
    NodalRuntime::Budget& budget_;
    std::shared_ptr<const Program> program_;
    const Function& f_;
    Charge charge_; ///< the arrays below
    usize frameIndex_ = 0;
    std::vector<Value> slots_;
    std::vector<u32> mark_;
    std::vector<Value> cache_;
    std::vector<u32> touched_;
    u32 gen_ = 0;
};

GraphScript* NodalRuntime::findRunning(u64 handle) const noexcept {
    for (const Activation* a : activations_) {
        if (a->s_.handle.value() == handle) {
            return &a->s_;
        }
    }
    return nullptr;
}

Result<Variant> NodalRuntime::invoke(GraphScript& s, u32 function, cysokl::Span<const Variant> args) {
    Budget& b = budgets_[s.context];
    if (b.depth == 0) {
        b.limits = limitsFor(s.context);
        b.steps = 0;
        b.hit = false;
        b.code = ErrorCode::Timeout;
        b.pure = 0;
        b.memory->limit = b.limits.maxMemoryBytes;
        b.deadline = Clock::now() + std::chrono::microseconds(b.limits.maxExecutionTimeUs);
    }
    struct Scope {
        Budget& budget;
        GraphScript& script;
        NodalRuntime& rt;
        ~Scope() {
            const ScriptContextId context = script.context;
            if (--script.active == 0) {
                if (script.dropped != nullptr) {
                    rt.drop(std::move(script.dropped));
                } else {
                    rt.sweep(script);
                }
            }
            if (--budget.depth == 0 && context != kDefaultContext && !rt.limits_.contains(context)) {
                rt.budgets_.erase(context); // released by the call (clearContextLimits)
            }
        }
    };
    ++b.depth;
    ++s.active;
    Scope scope{b, s, *this};
    if (s.active == 1) {
        CY_TRY(refreshProgram(s));
    }
    if (b.limits.maxCallDepth != 0 && b.depth > b.limits.maxCallDepth) {
        return limitHit(b, ErrorCode::Overflow, "call depth");
    }
    std::vector<Value> params;
    params.reserve(args.size());
    for (const Variant& a : args) {
        CY_TRY_ASSIGN(Value v, fromCpp(s, a));
        params.push_back(std::move(v));
    }
    Activation activation(*this, s, s.program, function);
    // An allocation that fails ends the graph, not the process.
    Result<Value> r = [&]() -> Result<Value> {
        try {
            return activation.run(params);
        } catch (const std::bad_alloc&) {
            return limitHit(b, ErrorCode::OutOfMemory, "memory");
        }
    }();
    if (r.failed()) {
        const Function& f = activation.function();
        const std::string node = activation.failed != kNone ? f.nodes[activation.failed].id : std::string();
        const bool limit = b.hit;
        report(diagnostic(s, f.name, node, limit ? "nodal:limit" : "nodal:runtime",
                          activation.message.empty() ? std::string(r.status().message() ? r.status().message() : "error")
                                                     : activation.message));
        return r.status();
    }
    return toCpp(s, r.value());
}

// --- Inspection of a stopped graph (on its thread) ------------------------------------------------------------------

Result<std::vector<cysigyr::ScriptDebugScope>> NodalRuntime::scopes(u64 frameId) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    std::vector<cysigyr::ScriptDebugScope> out;
    static constexpr std::pair<u64, std::string_view> kinds[] = {{1, "Inputs"}, {2, "Node outputs"}, {3, "Graph variables"}};
    for (const auto& [kind, name] : kinds) {
        cysigyr::ScriptDebugScope scope{};
        scope.name = std::string(name);
        scope.variablesReference = debug_.addReference(DebugReference{frame.first, kind, frame.second, {}});
        out.push_back(std::move(scope));
    }
    return out;
}

Result<std::vector<cysigyr::ScriptDebugVariable>> NodalRuntime::variables(u64 variablesReference, u32 start, u32 count) {
    const std::optional<DebugReference> ref = debug_.reference(variablesReference);
    if (!ref) {
        return Status(ErrorCode::NotFound, "Unknown variables reference (the thread resumed)");
    }
    std::vector<cysigyr::ScriptDebugVariable> all;
    Status st = debug_.runOnStopped(ref->thread, [&] {
        if (ref->b < activations_.size()) {
            all = activations_[activations_.size() - 1 - ref->b]->debugValues(ref->a);
        }
    });
    CY_TRY(st);
    std::vector<cysigyr::ScriptDebugVariable> out;
    for (usize i = start; i < all.size() && (count == 0 || out.size() < count); ++i) {
        out.push_back(std::move(all[i]));
    }
    return out;
}

Result<cysigyr::ScriptDebugVariable> NodalRuntime::evaluate(u64 frameId, std::string_view expression) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    std::optional<cysigyr::ScriptDebugVariable> found;
    Status st = debug_.runOnStopped(frame.first, [&] {
        if (frame.second >= activations_.size()) {
            return;
        }
        const Activation& a = *activations_[activations_.size() - 1 - frame.second];
        for (const u64 kind : {u64{1}, u64{2}, u64{3}}) {
            for (cysigyr::ScriptDebugVariable& v : a.debugValues(kind)) {
                if (!found && v.name == expression) {
                    found = std::move(v);
                }
            }
        }
    });
    CY_TRY(st);
    if (!found) {
        return Status(ErrorCode::NotFound, "A graph evaluates names only: a parameter, 'node.pin' or a graph variable");
    }
    found->name = std::string(expression);
    return *found;
}

Result<Variant> callTarget(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const FunctionTarget*>(target);
    return t->runtime.use("The graph runtime of this function is gone",
                          [&](NodalRuntime& runtime) { return runtime.callFunction(*t, args); });
}

void MappingHook::onDiagnostic(const cysigyr::ScriptDiagnostic& diagnostic) noexcept { runtime_.innerDiagnostic(diagnostic); }

void MappingHook::onLimitExceeded(std::string_view, std::string_view reason) noexcept { runtime_.innerLimit(reason); }

// --- The compiler -----------------------------------------------------------------------------------------------------

class GraphCompiler final : public IScriptCompiler {
public:
    explicit GraphCompiler(BrydHost& host) noexcept : host_(host) {}

    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::OnDevice | CompilerCapabilities::TypeCheck |
               CompilerCapabilities::SourceMaps;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::TextSource;
        const std::string_view text(reinterpret_cast<const char*>(input.source.data()), input.source.size());
        std::vector<GraphIssue> issues;
        Result<Graph> graph = Graph::parse(text, &issues);
        if (graph.ok()) {
            CY_TRY_ASSIGN(const std::shared_ptr<const ApiSurface> surface, host_.surface(input.context));
            std::unique_ptr<Program> program = detail::buildProgram(graph.value(), *surface, issues);
            if (issues.empty()) {
                TranspileOptions options{};
                options.sourcePath = std::string(input.virtualPath);
                Result<TranspiledGraph> code = detail::transpile(*program, options, issues);
                if (code.ok()) {
                    const std::string& luau = code.value().luau;
                    out.artifact.resize(luau.size());
                    for (usize i = 0; i < luau.size(); ++i) {
                        out.artifact[i] = static_cast<std::byte>(luau[i]);
                    }
                    out.sourceMap = std::move(code).value().sourceMap;
                }
            }
        }
        for (const GraphIssue& i : issues) {
            cysigyr::ScriptDiagnostic d{};
            d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
            d.runtimeName = std::string(kRuntimeName);
            d.virtualPath = std::string(input.virtualPath);
            d.nodeId = i.nodeId;
            d.code = i.code;
            d.message = i.function.empty() ? i.message : "function '" + i.function + "': " + i.message;
            out.diagnostics.push_back(std::move(d));
        }
        return out;
    }

private:
    BrydHost& host_;
};

} // namespace

std::unique_ptr<INodalRuntime> createNodalRuntime(const NodalRuntimeOptions& options) {
    return std::make_unique<NodalRuntime>(options);
}

INodalRuntime* findNodalRuntime(BrydHost& host) { return dynamic_cast<INodalRuntime*>(host.findRuntime(kRuntimeName)); }

std::unique_ptr<IScriptCompiler> createGraphCompiler(BrydHost& host) { return std::make_unique<GraphCompiler>(host); }

} // namespace cybryd::graph
