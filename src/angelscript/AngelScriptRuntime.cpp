// CyBryd - angelscript/AngelScriptRuntime.cpp
// The AngelScript runtime. See AngelScriptRuntime.h for the execution model and AsApi.h for the API mapping.
//
// Every registered function is one generic thunk (memberThunk) whose auxiliary pointer is an AsMemberRef of the
// engine's plan; it converts the AngelScript arguments to Variants, calls the Binder and converts the result back.
// A Binder failure becomes a script exception and keeps its Status (ContextEngine::lastStatus) for the host.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/angelscript/AngelScriptRuntime.h"
#include "cybryd/angelscript/AngelScriptDeclarations.h"

#include "AsApi.h"
#include "AsMath.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/BudgetClock.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/ScriptError.h"
#include "cybryd/sdk/ScriptLink.h"
#include "cybryd/sdk/DebugAdapter.h"
#include "cybryd/sdk/Trace.h"

#include <angelscript.h>
#include <nativework.h>
#include <scriptarray/scriptarray.h>
#include <scriptstdstring/scriptstdstring.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cybryd::angelscript {
namespace {

using Clock = std::chrono::steady_clock;
using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using detail::AsMemberRef;

constexpr asPWORD kClassTag = 0x43794272; // user data slot of the type infos registered for exposed classes
constexpr asPWORD kSignalTag = 0x43795367; // ... and for signal types
constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;

class AngelScriptRuntime;
struct ContextEngine;
void engineReleased() noexcept; // see gLiveEngines
struct AsScript;

struct Anchor {
    std::mutex mutex;
    bool alive = true;
    std::vector<asIScriptFunction*> pendingReleases;
};

struct FunctionTarget {
    std::shared_ptr<Anchor> anchor;
    ScriptLink<AsScript>::Ref script;
    asIScriptFunction* function = nullptr;
};

/// One version of a script: a hot reload makes a new one.
struct AsScript {
    explicit AsScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextEngine* ce = nullptr;
    asIScriptModule* module = nullptr;
    ConnectionList connections;
    bool reloading = false; ///< its next version is starting
    u32 running = 0;        ///< calls from C++ into it in progress
    std::unique_ptr<AsScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<AsScript> link; ///< how the functions it gave C++ reach it
};

/// The AngelScript object of a C++ object: one per ObjectHandle and engine, holding one handle reference.
struct Proxy {
    std::atomic<i32> refs{1};
    u64 bits = 0;
    ContextEngine* ce = nullptr;
};

/// `obj.signal`: a short-lived object naming a signal of an object.
struct SignalProxy {
    std::atomic<i32> refs{1};
    u64 objectBits = 0;
    std::string name;
};

enum class VK : u8 {
    Unsupported,
    Void,
    Bool,
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
    Enum,
    String,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    DVec3,
    Object,
    Signal,
    Function,
};

struct TypeKind {
    VK kind = VK::Unsupported;
    int enumSize = 4;
    bool enumUnsigned = false;
};

/// One engine per execution context.
struct ContextEngine {
    AngelScriptRuntime* runtime = nullptr;
    ScriptContextId context = kDefaultContext;
    asIScriptEngine* engine = nullptr;
    std::optional<Binder> binder;
    cysigyr::ScriptLimits limits{};
    std::unique_ptr<detail::AsPlan> plan;
    std::unordered_map<u64, Proxy*> proxies;
    std::shared_ptr<Anchor> anchor = std::make_shared<Anchor>();
    u32 scripts = 0; ///< versions of scripts it holds, those that ended their service but still run included
    int stringType = 0;
    int vec2Type = 0;
    int vec3Type = 0;
    int vec4Type = 0;
    int quatType = 0;
    int dvec3Type = 0;
    u64 nextModule = 0;
    std::vector<cysigyr::ScriptDiagnostic>* collector = nullptr; ///< Set while the compiler builds.

    // State of the current call from C++ (nested calls share it).
    u32 depth = 0;
    bool settle = false; ///< something to collect or close once no call is in progress
    u64 steps = 0;
    BudgetClock clock;
    bool limitHit = false;
    ErrorCode limitCode = ErrorCode::Timeout;
    Status lastStatus{};
    AsScript* current = nullptr;

    void resetBudget() noexcept {
        steps = 0;
        limitHit = false;
        limitCode = ErrorCode::Timeout;
        lastStatus = Status::success();
        clock.start(limits.maxExecutionTimeUs);
    }

    // Debugging: where the line callback last checked, and the context stopped by the debugger.
    asIScriptContext* lastCtx = nullptr;
    int lastLine = 0;
    u32 lastDepth = 0;
    asIScriptContext* stopped = nullptr;
    std::vector<asUINT> stopLevels; ///< the context's stack level of each frame handed to the debugger
};

ContextEngine& ceOf(asIScriptEngine* engine) { return *static_cast<ContextEngine*>(engine->GetUserData()); }
ContextEngine& ceOf(asIScriptGeneric* gen) { return ceOf(gen->GetEngine()); }

/// Raises a script exception that keeps `status` for the host.
void raise(ContextEngine& ce, const Status& status) {
    ce.lastStatus = status;
    if (asIScriptContext* ctx = asGetActiveContext()) {
        ctx->SetException(status.message());
    }
}

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept;

void destroyFunctionTarget(void* target) noexcept {
    auto* t = static_cast<FunctionTarget*>(target);
    try {
        std::scoped_lock lock(t->anchor->mutex);
        if (t->anchor->alive) {
            t->anchor->pendingReleases.push_back(t->function);
        }
    } catch (...) {
        // Out of memory: the function stays referenced until the engine shuts down.
    }
    delete t;
}

std::string_view describeFunctionTarget(const void*) noexcept { return "angelscript function"; }

constexpr cysigyr::ScriptCallableOps kFunctionOps{&callFunctionTarget, &destroyFunctionTarget, &describeFunctionTarget};

// --- Binary streams (bytecode) --------------------------------------------------------------------------------------

class ByteWriter final : public asIBinaryStream {
public:
    int Write(const void* ptr, asUINT size) override {
        const auto* bytes = static_cast<const std::byte*>(ptr);
        out.insert(out.end(), bytes, bytes + size);
        return 0;
    }
    int Read(void*, asUINT) override { return -1; }
    std::vector<std::byte> out;
};

class ByteReader final : public asIBinaryStream {
public:
    explicit ByteReader(cysokl::ByteSpan in) : in_(in) {}
    int Read(void* ptr, asUINT size) override {
        if (size > in_.size() - pos_) {
            std::memset(ptr, 0, size);
            pos_ = in_.size();
            return -1;
        }
        std::memcpy(ptr, in_.data() + pos_, size);
        pos_ += size;
        return 0;
    }
    int Write(const void*, asUINT) override { return -1; }

private:
    cysokl::ByteSpan in_;
    usize pos_ = 0;
};

// --- The runtime --------------------------------------------------------------------------------------------------

class AngelScriptRuntime final : public IBrydRuntime {
public:
    explicit AngelScriptRuntime(const AngelScriptRuntimeOptions& options);
    ~AngelScriptRuntime() override { shutdown(); }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }
    void closeDebugger() noexcept override { debug_.close(); }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return &declarationsTarget(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        return C::HotReload | C::Bytecode | C::InstructionQuotas | C::ExecutionContexts | C::Breakpoints |
               C::AsyncDebugging | C::Pause | C::ExceptionBreakpoints | C::Variables | C::Evaluate | C::Columns;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The AngelScript runtime must be registered through BrydHost");
        }
        return Status::success();
    }

    void shutdown() noexcept override {
        debug_.close(); // parked threads abort and release mutex_
        std::scoped_lock lock(*mutex_);
        for (auto& [id, script] : scripts_) {
            drop(std::move(script));
        }
        scripts_.clear();
        (void)tracker_.invalidateAll();
        for (auto& [id, ce] : engines_) {
            closeEngine(*ce);
        }
        engines_.clear();
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The AngelScript runtime is not attached to a BrydHost");
        }
        CY_TRY_ASSIGN(ContextEngine* ce, contextEngine(request.context));
        const trace::CallScope traced(trace_.site("load", request.virtualPath));
        CY_TRY_ASSIGN(std::unique_ptr<AsScript> script, startNew(*ce, request));
        const ScriptModuleHandle handle = script->handle;
        indexPath(script->path, +1);
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        AsScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown AngelScript script");
        }
        if (request.context != script->ce->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This AngelScript script is already being reloaded");
        }
        const trace::CallScope traced(trace_.site("reload", request.virtualPath));
        // The new version starts beside the old one, which goes once the new one is there: a version that does not
        // compile, or whose global variables fail to initialize, leaves the old one as it was.
        ContextEngine& ce = *script->ce;
        script->reloading = true;
        Result<std::unique_ptr<AsScript>> fresh = startNew(ce, request);
        const auto it = scripts_.find(handle.value()); // an initializer may have unloaded it
        if (it != scripts_.end()) {
            it->second->reloading = false;
        }
        if (fresh.failed()) {
            return fresh.status();
        }
        if (it == scripts_.end()) {
            const ScriptContextId context = ce.context;
            drop(std::move(fresh).value());
            collect(ce);
            closeIfReleased(context);
            return Status(ErrorCode::NotFound, "The AngelScript script was unloaded while its new version started");
        }
        indexPath(it->second->path, -1);
        drop(std::exchange(it->second, std::move(fresh).value()));
        indexPath(it->second->path, +1);
        collect(ce);
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown AngelScript script");
        }
        ContextEngine& ce = *it->second->ce;
        const ScriptContextId context = ce.context;
        indexPath(it->second->path, -1);
        std::unique_ptr<AsScript> script = std::move(it->second);
        scripts_.erase(it);
        drop(std::move(script));
        collect(ce);
        closeIfReleased(context);
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        (void)deltaSeconds;
        std::scoped_lock lock(*mutex_);
        (void)tracker_.prune();
        for (auto& [id, ce] : engines_) {
            dropPendingReleases(*ce);
        }
        if constexpr (trace::kEnabled) {
            trace::publishStats(kRuntimeName, stats()); // mutex_ is recursive
        }
    }

    [[nodiscard]] Result<Variant> invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                               cysokl::Span<const Variant> args) override;

    void setLimits(const cysigyr::ScriptLimits& limits) noexcept override { setContextLimits(kDefaultContext, limits); }

    void setContextLimits(ScriptContextId context, const cysigyr::ScriptLimits& limits) noexcept override {
        std::scoped_lock lock(*mutex_);
        try {
            limits_[context] = limits;
        } catch (...) {
            return;
        }
        std::erase(released_, context);
        refreshLimits();
    }

    void clearContextLimits(ScriptContextId context) noexcept override {
        std::scoped_lock lock(*mutex_);
        limits_.erase(context);
        if (context != kDefaultContext) {
            try {
                released_.push_back(context); // BrydHost::releaseContext: closed once it has no script left
            } catch (...) {
                return;
            }
        }
        refreshLimits();
        closeIfReleased(context);
    }

    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override {
        hook_.store(hook, std::memory_order_release);
        debug_.setHook(hook);
    }

    // --- Debugging (never under mutex_: a stopped thread holds it) -----------------------------------------------

    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override { debug_.addBreakpoint(bp); }
    void clearBreakpoints() noexcept override { debug_.clearBreakpoints(); }
    [[nodiscard]] Status debugResume(cysigyr::ScriptThreadId thread, cysigyr::ScriptDebugAction action) override {
        return debug_.resume(thread, action);
    }
    [[nodiscard]] Status debugPause(cysigyr::ScriptThreadId thread) override { return debug_.pause(thread); }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugThread>> debugThreads() override { return debug_.threads(); }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptStackFrame>> stackTrace(cysigyr::ScriptThreadId thread, u32 startFrame,
                                                                            u32 maxFrames) override {
        return debug_.stackTrace(thread, startFrame, maxFrames);
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptBreakpointStatus>> setSourceBreakpoints(
        std::string_view virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint> breakpoints) override {
        bool loaded = false;
        {
            std::scoped_lock index(indexMutex_);
            loaded = paths_.contains(std::string(virtualPath));
        }
        // AngelScript has no table of executable lines: a line binds as given once its script is loaded.
        return debug_.setSourceBreakpoints(
            virtualPath, breakpoints, [loaded](u32 line) { return loaded ? line : 0u; },
            [](std::string_view) { return false; });
    }
    [[nodiscard]] Status setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode mode) override {
        debug_.setExceptionBreakMode(mode);
        return Status::success();
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugScope>> scopes(u64 frameId) override;
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugVariable>> variables(u64 variablesReference, u32 start,
                                                                              u32 count) override;
    [[nodiscard]] Result<cysigyr::ScriptDebugVariable> evaluate(u64 frameId, std::string_view expression) override;

    [[nodiscard]] DebugAdapter& debug() noexcept { return debug_; }
    void debugAt(ContextEngine& ce, asIScriptContext* ctx);
    void debugError(ContextEngine& ce, asIScriptContext* ctx);

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        (void)moduleId; // members are resolved by name on each call, through the binder refreshed at each call
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        std::scoped_lock lock(*mutex_);
        cysigyr::ScriptRuntimeStats s{};
        s.loadedModules = scripts_.size();
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        s.limitViolations = violations_.load(std::memory_order_relaxed);
        return s;
    }

    // --- Used by the AngelScript side and the compiler ------------------------------------------------------------

    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }
    [[nodiscard]] CallableTracker& tracker() noexcept { return tracker_; }
    [[nodiscard]] std::recursive_mutex& mutex() const noexcept { return *mutex_; }
    [[nodiscard]] const ScriptMutex& scriptMutex() const noexcept { return mutex_; }
    [[nodiscard]] bool attached() const noexcept { return host_ != nullptr; }

    Result<ContextEngine*> contextEngine(ScriptContextId context);
    Result<Variant> callFunction(AsScript& script, const FunctionTarget& target, cysokl::Span<const Variant> args);

    void limitExceeded(ContextEngine& ce, std::string_view reason) noexcept {
        ce.limitHit = true;
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
    }

    void report(const cysigyr::ScriptDiagnostic& diagnostic) const noexcept {
        trace::logDiagnostic(diagnostic);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onDiagnostic(diagnostic);
        }
    }

    /// Releases the script functions C++ dropped (they may keep a discarded module alive).
    void dropPendingReleases(ContextEngine& ce) noexcept {
        std::vector<asIScriptFunction*> functions;
        {
            std::scoped_lock lock(ce.anchor->mutex);
            functions.swap(ce.anchor->pendingReleases);
        }
        if (functions.empty()) {
            return;
        }
        const Cleanup cleanup(ce);
        for (asIScriptFunction* f : functions) {
            f->Release();
        }
    }

    /// Discards a module: its global variables are released now.
    static void discard(ContextEngine& ce, asIScriptModule* module) noexcept {
        const Cleanup cleanup(ce);
        module->Discard();
    }

private:
    /// What AngelScript releases may run the destructors of script classes, outside of any call. They run under a budget
    /// of their own, shared by all that is released at once; the budget and the state of the call under way are put
    /// back afterwards.
    class Cleanup {
    public:
        explicit Cleanup(ContextEngine& ce) noexcept
            : ce_(ce), steps_(ce.steps), clock_(ce.clock), limitHit_(ce.limitHit), limitCode_(ce.limitCode),
              lastStatus_(ce.lastStatus), current_(ce.current) {
            ++ce.depth;
            ce.resetBudget();
            ce.current = nullptr; // no script any more: a destructor cannot connect a signal or hand a function out
        }
        ~Cleanup() {
            --ce_.depth;
            ce_.steps = steps_;
            ce_.clock = clock_;
            ce_.limitHit = limitHit_;
            ce_.limitCode = limitCode_;
            ce_.lastStatus = lastStatus_;
            ce_.current = current_;
        }
        Cleanup(const Cleanup&) = delete;
        Cleanup& operator=(const Cleanup&) = delete;

    private:
        ContextEngine& ce_;
        u64 steps_;
        BudgetClock clock_;
        bool limitHit_;
        ErrorCode limitCode_;
        Status lastStatus_;
        AsScript* current_;
    };

    /// One call from C++ into an engine. The outermost one resets the execution budget and refreshes the API.
    class Entry {
    public:
        Entry(AngelScriptRuntime& runtime, ContextEngine& ce, AsScript& script)
            : runtime_(runtime), ce_(ce), script_(script), previous_(ce.current) {
            if (ce.depth++ == 0) {
                runtime.dropPendingReleases(ce);
                (void)ce.binder->refresh();
                ce.resetBudget();
            }
            ++script.running;
            ce.current = &script;
        }
        ~Entry() {
            --ce_.depth;
            ce_.current = previous_;
            runtime_.left(ce_, script_);
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

    private:
        AngelScriptRuntime& runtime_;
        ContextEngine& ce_;
        AsScript& script_;
        AsScript* previous_;
    };

    AsScript* find(ScriptModuleHandle handle) const noexcept {
        const auto it = scripts_.find(handle.value());
        return it != scripts_.end() ? it->second.get() : nullptr;
    }

    cysigyr::ScriptLimits limitsFor(ScriptContextId context) const {
        if (const auto it = limits_.find(context); it != limits_.end()) {
            return it->second;
        }
        if (const auto it = limits_.find(kDefaultContext); it != limits_.end()) {
            return it->second;
        }
        return cysigyr::ScriptLimits::sandboxed();
    }

    void refreshLimits() noexcept {
        for (auto& [id, ce] : engines_) {
            ce->limits = limitsFor(id);
        }
    }

    Result<asIScriptModule*> build(ContextEngine& ce, AsScript& script, const cysigyr::ScriptLoadRequest& request);
    Status registerApi(ContextEngine& ce);

    /// A new script (or a new version of one), built. Its handle names its callables and connections.
    Result<std::unique_ptr<AsScript>> startNew(ContextEngine& ce, const cysigyr::ScriptLoadRequest& request) {
        auto script = std::make_unique<AsScript>(mutex_);
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(request.virtualPath);
        script->ce = &ce;
        ++ce.scripts;
        Result<asIScriptModule*> module = build(ce, *script, request);
        if (module.failed()) {
            const ScriptContextId context = ce.context;
            drop(std::move(script)); // with what the initializers of its global variables did before one failed
            collect(ce);
            closeIfReleased(context);
            return module.status();
        }
        script->module = module.value();
        return script;
    }

    /// A finished or failed context call, as a Status (the context is still prepared).
    Status failure(ContextEngine& ce, asIScriptContext* ctx, int code, const std::string& path);

    /// Takes a version of a script out of service. What it gave C++ (functions, connections) goes now, and so does the
    /// rest unless the script is running: unloaded or reloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<AsScript> script) noexcept {
        if (script->running == 0) {
            bury(std::move(script));
            return;
        }
        disown(*script);
        AsScript& s = *script;
        s.dropped = std::move(script);
    }

    /// The end of a version of a script that does not run.
    void bury(std::unique_ptr<AsScript> script) noexcept {
        ContextEngine& ce = *script->ce;
        teardown(*script);
        script.reset();
        --ce.scripts;
    }

    /// The end of a call from C++ into a script (see Entry).
    void left(ContextEngine& ce, AsScript& script) noexcept {
        if (--script.running == 0 && script.dropped != nullptr) {
            bury(std::move(script.dropped));
            ce.settle = true;
        }
        if (ce.depth == 0 && ce.settle) {
            collect(ce);
            closeIfReleased(ce.context); // last: the engine may be gone
        }
    }

    /// Undoes the connections of a script and invalidates the functions it gave C++.
    void disown(AsScript& script) noexcept {
        script.connections.clear(*script.ce->binder);
        (void)tracker_.invalidateModule(script.handle);
    }

    void teardown(AsScript& script) noexcept {
        disown(script);
        dropPendingReleases(*script.ce);
        if (script.module != nullptr) {
            discard(*script.ce, script.module);
            script.module = nullptr;
        }
    }

    void collect(ContextEngine& ce) noexcept {
        (void)tracker_.prune();
        dropPendingReleases(ce);
        ce.settle = ce.depth != 0;
        if (ce.engine != nullptr && ce.depth == 0) {
            const Cleanup cleanup(ce);
            ce.engine->GarbageCollect(asGC_FULL_CYCLE);
        }
    }

    /// Closes the engine of a released context (clearContextLimits) once no script of it is left.
    void closeIfReleased(ScriptContextId context) noexcept {
        if (std::find(released_.begin(), released_.end(), context) == released_.end()) {
            return;
        }
        const auto it = engines_.find(context);
        if (it == engines_.end()) {
            std::erase(released_, context);
            return;
        }
        if (it->second->depth != 0) {
            it->second->settle = true;
            return;
        }
        if (it->second->scripts != 0) {
            return;
        }
        closeEngine(*it->second);
        engines_.erase(it);
        std::erase(released_, context);
    }

    void closeEngine(ContextEngine& ce) noexcept {
        dropPendingReleases(ce);
        {
            std::scoped_lock lock(ce.anchor->mutex);
            ce.anchor->alive = false;
            ce.anchor->pendingReleases.clear();
        }
        if (ce.engine != nullptr) {
            const Cleanup cleanup(ce);
            ce.engine->ShutDownAndRelease(); // proxies held by scripts release their handles
            ce.engine = nullptr;
            engineReleased();
        }
    }

    BrydHost* host_ = nullptr;
    AngelScriptRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_;
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextEngine>> engines_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_; ///< contexts whose limits were cleared, engine still open
    std::unordered_map<u64, std::unique_ptr<AsScript>> scripts_; ///< by the handle given when they were loaded
    u64 nextHandle_ = 0;

    DebugAdapter debug_{std::string(kRuntimeName)};
    trace::SiteCache trace_{std::string(kRuntimeName)};

    /// The site of a script function: its name, script and declaration line.
    const void* siteOf(const AsScript& script, asIScriptFunction* function) {
        if constexpr (!trace::kEnabled) {
            return nullptr;
        }
        int line = 0;
        (void)function->GetDeclaredAt(nullptr, &line, nullptr);
        return trace_.site(function->GetName(), script.path, line > 0 ? static_cast<u32>(line) : 0u);
    }
    std::mutex indexMutex_;
    std::unordered_map<std::string, int> paths_; ///< loaded scripts per path, read without mutex_ by the debugger
    std::mutex stopMutex_;
    std::unordered_map<cysigyr::ScriptThreadId, ContextEngine*> stoppedEngines_;

    void indexPath(const std::string& path, int delta) {
        std::scoped_lock index(indexMutex_);
        if ((paths_[path] += delta) <= 0) {
            paths_.erase(path);
        }
    }
    ContextEngine* stoppedEngine(cysigyr::ScriptThreadId thread) {
        std::scoped_lock stop(stopMutex_);
        const auto it = stoppedEngines_.find(thread);
        return it != stoppedEngines_.end() ? it->second : nullptr;
    }
    cysigyr::ScriptDebugAction stopContext(ContextEngine& ce, asIScriptContext* ctx, const DebugLocation& where,
                                           const DebugStop& why);
    void describe(ContextEngine& ce, cysigyr::ScriptThreadId thread, int typeId, void* addr,
                  cysigyr::ScriptDebugVariable& v);
    void inspect(ContextEngine& ce, cysigyr::ScriptThreadId thread, const DebugReference& ref,
                 std::vector<cysigyr::ScriptDebugVariable>& out);

public:
    Result<asIScriptModule*> buildFromRequest(ContextEngine& ce, AsScript& script,
                                              const cysigyr::ScriptLoadRequest& request) {
        return build(ce, script, request);
    }
    Result<Variant> invokeFunction(ContextEngine& ce, AsScript& script, asIScriptFunction* function,
                                   cysokl::Span<const Variant> args);
};

// --- Engine callbacks ---------------------------------------------------------------------------------------------
// asCALL_CDECL callbacks are called by the engine through a `void (*)(void*, void*)` pointer: they are declared
// with exactly that type (calling through a mismatched function type is undefined behaviour, which UBSan reports).

void messageCallback(void* msgArg, void* param) {
    const auto* msg = static_cast<const asSMessageInfo*>(msgArg);
    auto& ce = *static_cast<ContextEngine*>(param);
    cysigyr::ScriptDiagnostic d{};
    d.runtimeName = std::string(kRuntimeName);
    d.virtualPath = msg->section != nullptr ? msg->section : "";
    d.line = msg->row > 0 ? static_cast<u32>(msg->row) : 0u;
    d.column = msg->col > 0 ? static_cast<u32>(msg->col) : 0u;
    d.message = msg->message != nullptr ? msg->message : "";
    d.code = "angelscript:compile";
    switch (msg->type) {
    case asMSGTYPE_ERROR:
        d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
        break;
    case asMSGTYPE_WARNING:
        d.severity = cysigyr::ScriptDiagnosticSeverity::Warning;
        break;
    default:
        d.severity = cysigyr::ScriptDiagnosticSeverity::Info;
        break;
    }
    try {
        if (ce.collector != nullptr) {
            ce.collector->push_back(std::move(d));
        } else {
            ce.runtime->report(d);
        }
    } catch (...) {
        // Out of memory: the diagnostic is lost, the build result still tells the failure.
    }
}

void lineCallback(void* ctxArg, void* param) {
    auto* ctx = static_cast<asIScriptContext*>(ctxArg);
    auto& ce = *static_cast<ContextEngine*>(param);
    if (ce.depth == 0) {
        return;
    }
    if (ce.limitHit) {
        ctx->Abort(); // being stopped: nothing of the script runs until the outermost call has returned
        return;
    }
    ++ce.steps;
    bool exceeded = ce.limits.maxInstructions != 0 && ce.steps > ce.limits.maxInstructions;
    if (!exceeded && ce.limits.maxExecutionTimeUs != 0) {
        exceeded = ce.clock.step();
    }
    if (exceeded) {
        ce.runtime->limitExceeded(ce, "instruction or time budget");
        ctx->Abort();
        return;
    }
    if (ce.limits.maxCallDepth != 0 && ctx->GetCallstackSize() > ce.limits.maxCallDepth) {
        ce.limitCode = ErrorCode::Overflow;
        ce.runtime->limitExceeded(ce, "call depth");
        ctx->Abort();
        return;
    }
    if (ce.runtime->debug().armed()) {
        ce.runtime->debugAt(ce, ctx);
    }
}

/// The add-ons went through that many bytes (a copy, a search, a sort), which no line callback counts. False once the
/// script is over its limits: they stop there, and the script with them.
bool countNativeWork(std::size_t bytes) {
    asIScriptContext* ctx = asGetActiveContext();
    auto* ce = ctx != nullptr ? static_cast<ContextEngine*>(ctx->GetEngine()->GetUserData()) : nullptr;
    if (ce == nullptr || ce->depth == 0) {
        return true;
    }
    if (!ce->limitHit) {
        ce->steps += bytes / 64;
        if ((ce->limits.maxInstructions == 0 || ce->steps <= ce->limits.maxInstructions) &&
            (ce->limits.maxExecutionTimeUs == 0 || !ce->clock.read())) {
            return true;
        }
        ce->runtime->limitExceeded(*ce, "instruction or time budget");
    }
    ctx->Abort();
    return false;
}

/// The script engines alive in the process, whatever the runtime that made them. When the last one is released nothing
/// refers to the string factory of the std::string add-on any more, and it is freed: otherwise it lives until the
/// process ends, and an application that counts what is left allocated when it stops finds it.
std::atomic<int> gLiveEngines{0};

void engineReleased() noexcept {
    if (gLiveEngines.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        ReleaseStdStringFactory();
    }
}

/// AngelScript keeps data for each thread that runs a script; a thread other than the one releasing the last engine
/// must free its own before it ends (asThreadCleanup). Touched before each run: freed when the thread exits.
struct ThreadCleanup {
    ~ThreadCleanup() { (void)asThreadCleanup(); }
};

void cleanupAtThreadExit() noexcept {
    static thread_local ThreadCleanup cleanup;
    (void)cleanup;
}

void exceptionCallback(void* ctxArg, void* param) {
    // AngelScript calls it through void (*)(void*, void*): the parameters are declared so (as for lineCallback).
    auto* ctx = static_cast<asIScriptContext*>(ctxArg);
    auto& ce = *static_cast<ContextEngine*>(param);
    if (ce.depth != 0 && ce.runtime->debug().breaksOnErrors()) {
        ce.runtime->debugError(ce, ctx);
    }
}

// AngelScript takes a context itself to run the initializers of a module's global variables and the destructors of
// script classes. It asks these two functions for it, so that this code too runs under the limits: a context of its own
// making has no line callback.
asIScriptContext* requestContext(asIScriptEngine* engine, void* param) {
    cleanupAtThreadExit();
    asIScriptContext* ctx = engine->CreateContext();
    if (ctx != nullptr) {
        auto* ce = static_cast<ContextEngine*>(param);
        ce->lastCtx = nullptr; // a new context is a new place for the debugger, even at the address of an old one
        (void)ctx->SetLineCallback(asFUNCTION(lineCallback), ce, asCALL_CDECL);
        (void)ctx->SetExceptionCallback(asFUNCTION(exceptionCallback), ce, asCALL_CDECL);
    }
    return ctx;
}

void returnContext(asIScriptEngine* engine, asIScriptContext* ctx, void* param) {
    (void)engine;
    (void)param;
    if (ctx != nullptr) {
        ctx->Release();
    }
}

// --- Objects ------------------------------------------------------------------------------------------------------

void releaseProxy(Proxy* p) noexcept {
    if (p->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) {
        return;
    }
    ContextEngine& ce = *p->ce;
    ce.proxies.erase(p->bits);
    (void)ce.runtime->host().objects().release(ObjectHandle::fromBits(p->bits));
    delete p;
}

/// The proxy of `handle`, which carries one reference that the proxy takes over (or drops when the object already
/// has its proxy). The caller owns one reference of the result.
Proxy* acquireProxy(ContextEngine& ce, ObjectHandle handle) {
    if (const auto it = ce.proxies.find(handle.bits()); it != ce.proxies.end()) {
        (void)ce.runtime->host().objects().release(handle);
        it->second->refs.fetch_add(1, std::memory_order_relaxed);
        return it->second;
    }
    auto proxy = std::make_unique<Proxy>();
    proxy->bits = handle.bits();
    proxy->ce = &ce;
    try {
        ce.proxies.emplace(handle.bits(), proxy.get());
    } catch (...) {
        (void)ce.runtime->host().objects().release(handle);
        throw;
    }
    return proxy.release();
}

void proxyAddRef(asIScriptGeneric* gen) { static_cast<Proxy*>(gen->GetObject())->refs.fetch_add(1, std::memory_order_relaxed); }
void proxyRelease(asIScriptGeneric* gen) { releaseProxy(static_cast<Proxy*>(gen->GetObject())); }

void signalAddRef(asIScriptGeneric* gen) {
    static_cast<SignalProxy*>(gen->GetObject())->refs.fetch_add(1, std::memory_order_relaxed);
}
void signalRelease(asIScriptGeneric* gen) {
    auto* s = static_cast<SignalProxy*>(gen->GetObject());
    if (s->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        delete s;
    }
}

// --- Values -------------------------------------------------------------------------------------------------------

TypeKind classify(ContextEngine& ce, int typeId) {
    switch (typeId) {
    case asTYPEID_VOID: return {VK::Void};
    case asTYPEID_BOOL: return {VK::Bool};
    case asTYPEID_INT8: return {VK::I8};
    case asTYPEID_INT16: return {VK::I16};
    case asTYPEID_INT32: return {VK::I32};
    case asTYPEID_INT64: return {VK::I64};
    case asTYPEID_UINT8: return {VK::U8};
    case asTYPEID_UINT16: return {VK::U16};
    case asTYPEID_UINT32: return {VK::U32};
    case asTYPEID_UINT64: return {VK::U64};
    case asTYPEID_FLOAT: return {VK::F32};
    case asTYPEID_DOUBLE: return {VK::F64};
    default: break;
    }
    asITypeInfo* info = ce.engine->GetTypeInfoById(typeId);
    if (info == nullptr) {
        return {};
    }
    if ((typeId & asTYPEID_MASK_OBJECT) == 0) {
        if ((info->GetFlags() & asOBJ_ENUM) == 0) {
            return {};
        }
        const int underlying = info->GetUnderlyingTypeId();
        const bool isUnsigned = underlying >= asTYPEID_UINT8 && underlying <= asTYPEID_UINT64;
        return {VK::Enum, static_cast<int>(info->GetSize()), isUnsigned};
    }
    const int base = typeId & ~(asTYPEID_OBJHANDLE | asTYPEID_HANDLETOCONST);
    if (base == ce.stringType) return {VK::String};
    if (base == ce.vec2Type) return {VK::Vec2};
    if (base == ce.vec3Type) return {VK::Vec3};
    if (base == ce.vec4Type) return {VK::Vec4};
    if (base == ce.quatType) return {VK::Quat};
    if (base == ce.dvec3Type) return {VK::DVec3};
    if (info->GetFuncdefSignature() != nullptr) return {VK::Function};
    if (info->GetUserData(kClassTag) != nullptr) return {VK::Object};
    if (info->GetUserData(kSignalTag) != nullptr) return {VK::Signal};
    return {};
}

Result<Variant> makeCallable(ContextEngine& ce, asIScriptFunction* function) {
    if (ce.current == nullptr) {
        return Status(ErrorCode::InvalidState, "No script owns this function");
    }
    function->AddRef();
    auto* target = new FunctionTarget{ce.anchor, ce.current->link.ref(), function};
    CY_TRY_ASSIGN(ScriptCallable callable, ce.runtime->tracker().make(ce.current->handle, kFunctionOps, target));
    return Variant(std::move(callable));
}

/// Reads a primitive or a handle at `addr`. Arguments live on AngelScript's stack of 32-bit words, so 64-bit values
/// and pointers there are only 4-byte aligned: they are copied, never dereferenced in place.
template <typename T>
T load(const void* addr) noexcept {
    T v;
    std::memcpy(&v, addr, sizeof(T));
    return v;
}

/// The AngelScript value at `addr` (as GetAddressOfArg / GetAddressOfReturnValue give it) as a Variant.
Result<Variant> fromAs(ContextEngine& ce, int typeId, void* addr) {
    const TypeKind k = classify(ce, typeId);
    switch (k.kind) {
    case VK::Void: return Variant();
    case VK::Bool: return Variant(load<bool>(addr));
    case VK::I8: return Variant(static_cast<i64>(load<i8>(addr)));
    case VK::I16: return Variant(static_cast<i64>(load<i16>(addr)));
    case VK::I32: return Variant(static_cast<i64>(load<i32>(addr)));
    case VK::I64: return Variant(load<i64>(addr));
    case VK::U8: return Variant(static_cast<i64>(load<u8>(addr)));
    case VK::U16: return Variant(static_cast<i64>(load<u16>(addr)));
    case VK::U32: return Variant(static_cast<i64>(load<u32>(addr)));
    case VK::U64: return Variant(load<u64>(addr));
    case VK::F32: return Variant(load<f32>(addr));
    case VK::F64: return Variant(load<f64>(addr));
    case VK::Enum: {
        i64 v = 0;
        switch (k.enumSize) {
        case 1: v = k.enumUnsigned ? i64{load<u8>(addr)} : i64{load<i8>(addr)}; break;
        case 2: v = k.enumUnsigned ? i64{load<u16>(addr)} : i64{load<i16>(addr)}; break;
        case 8: v = load<i64>(addr); break;
        default: v = k.enumUnsigned ? i64{load<u32>(addr)} : i64{load<i32>(addr)}; break;
        }
        return Variant(v);
    }
    case VK::String: return Variant::fromOwnedString(*static_cast<const std::string*>(addr));
    case VK::Vec2: return Variant(load<cysigyr::Vec2f>(addr));
    case VK::Vec3: return Variant(load<cysigyr::Vec3f>(addr));
    case VK::Vec4: return Variant(load<cysigyr::Vec4f>(addr));
    case VK::Quat: return Variant(load<cysigyr::Quatf>(addr));
    case VK::DVec3: return Variant(load<cysigyr::DVec3>(addr));
    case VK::Object: {
        const Proxy* p = load<const Proxy*>(addr);
        if (p == nullptr) {
            return Variant();
        }
        return ce.binder->objectArg(ObjectHandle::fromBits(p->bits));
    }
    case VK::Function: {
        asIScriptFunction* f = load<asIScriptFunction*>(addr);
        if (f == nullptr) {
            return Variant();
        }
        return makeCallable(ce, f);
    }
    case VK::Signal:
    case VK::Unsupported:
        break;
    }
    return Status(ErrorCode::InvalidArgument, "This AngelScript value cannot be passed to C++");
}

std::optional<i64> integerOf(const Variant& v) {
    if (auto i = v.asI64()) {
        return i;
    }
    if (auto e = v.tryGet<cysigyr::EnumValue>()) {
        return e->value;
    }
    if (auto b = v.asBool()) {
        return *b ? 1 : 0;
    }
    if (auto d = v.asF64(); d && std::isfinite(*d)) {
        return static_cast<i64>(*d);
    }
    if (auto u = v.tryGet<u64>()) {
        return static_cast<i64>(*u);
    }
    return std::nullopt;
}

/// Where a converted value goes: a generic function's return, or an argument of a prepared context.
struct ReturnSink {
    asIScriptGeneric* gen;
    void u8v(u8 v) const { gen->SetReturnByte(v); }
    void u16v(u16 v) const { gen->SetReturnWord(v); }
    void u32v(u32 v) const { gen->SetReturnDWord(v); }
    void u64v(u64 v) const { gen->SetReturnQWord(v); }
    void f32v(f32 v) const { gen->SetReturnFloat(v); }
    void f64v(f64 v) const { gen->SetReturnDouble(v); }
    void object(void* p) const { gen->SetReturnObject(p); }
    /// A value object (string, math value): AngelScript copies it at once.
    template <class T>
    void value(T v) const {
        gen->SetReturnObject(&v);
    }
};

/// Value objects given to a prepared context: a parameter by reference (`const string &in`) keeps a pointer to
/// them, so they live until the call returns.
class ArgStorage {
public:
    template <class T>
    T* hold(T v) {
        auto p = std::make_shared<T>(std::move(v));
        T* raw = p.get();
        items_.push_back(std::move(p));
        return raw;
    }

private:
    std::vector<std::shared_ptr<void>> items_;
};

struct ArgSink {
    asIScriptContext* ctx;
    asUINT index;
    ArgStorage* storage;
    void u8v(u8 v) const { ctx->SetArgByte(index, v); }
    void u16v(u16 v) const { ctx->SetArgWord(index, v); }
    void u32v(u32 v) const { ctx->SetArgDWord(index, v); }
    void u64v(u64 v) const { ctx->SetArgQWord(index, v); }
    void f32v(f32 v) const { ctx->SetArgFloat(index, v); }
    void f64v(f64 v) const { ctx->SetArgDouble(index, v); }
    void object(void* p) const { ctx->SetArgObject(index, p); }
    template <class T>
    void value(T v) const {
        ctx->SetArgObject(index, storage->hold(std::move(v)));
    }
};

template <class T>
Status putMath(const Variant& v, const auto& sink) {
    std::optional<T> value = v.tryGet<T>();
    if (!value) {
        return Status(ErrorCode::InvalidArgument, "Expected a math value of another type");
    }
    sink.value(*value);
    return Status::success();
}

/// Converts `v` to the AngelScript type `typeId` and hands it to `sink`.
template <class Sink>
Status toAs(ContextEngine& ce, int typeId, const Variant& v, const Sink& sink) {
    const TypeKind k = classify(ce, typeId);
    switch (k.kind) {
    case VK::Void:
        return Status::success();
    case VK::Bool:
    case VK::I8:
    case VK::U8:
    case VK::I16:
    case VK::U16:
    case VK::I32:
    case VK::U32:
    case VK::I64:
    case VK::U64:
    case VK::Enum: {
        const std::optional<i64> i = integerOf(v);
        if (!i) {
            return Status(ErrorCode::InvalidArgument, "Expected an integer");
        }
        const int size = k.kind == VK::Enum ? k.enumSize
                         : (k.kind == VK::Bool || k.kind == VK::I8 || k.kind == VK::U8) ? 1
                         : (k.kind == VK::I16 || k.kind == VK::U16)                     ? 2
                         : (k.kind == VK::I32 || k.kind == VK::U32)                     ? 4
                                                                                         : 8;
        const u64 bits = static_cast<u64>(*i);
        switch (size) {
        case 1: sink.u8v(k.kind == VK::Bool ? static_cast<u8>(*i != 0) : static_cast<u8>(bits)); break;
        case 2: sink.u16v(static_cast<u16>(bits)); break;
        case 4: sink.u32v(static_cast<u32>(bits)); break;
        default: sink.u64v(bits); break;
        }
        return Status::success();
    }
    case VK::F32:
    case VK::F64: {
        std::optional<f64> d = v.asF64();
        if (!d) {
            if (const std::optional<i64> i = integerOf(v)) {
                d = static_cast<f64>(*i);
            }
        }
        if (!d) {
            return Status(ErrorCode::InvalidArgument, "Expected a number");
        }
        if (k.kind == VK::F32) {
            sink.f32v(static_cast<f32>(*d));
        } else {
            sink.f64v(*d);
        }
        return Status::success();
    }
    case VK::String: {
        std::string text;
        if (const auto name = v.tryGet<cysokl::Name>()) {
            text = std::string(name->view());
        } else if (const auto view = v.asStringView()) {
            text = std::string(*view);
        } else if (v.kind() != cysigyr::VariantKind::Void) {
            return Status(ErrorCode::InvalidArgument, "Expected a string");
        }
        sink.value(std::move(text));
        return Status::success();
    }
    case VK::Vec2: return putMath<cysigyr::Vec2f>(v, sink);
    case VK::Vec3: return putMath<cysigyr::Vec3f>(v, sink);
    case VK::Vec4: return putMath<cysigyr::Vec4f>(v, sink);
    case VK::Quat: return putMath<cysigyr::Quatf>(v, sink);
    case VK::DVec3: return putMath<cysigyr::DVec3>(v, sink);
    case VK::Object: {
        CY_TRY_ASSIGN(Binder::Wrapped wrapped, ce.binder->wrapResult(v, Ownership::Engine));
        if (!wrapped.handle.isValid()) {
            if (wrapped.value.kind() != cysigyr::VariantKind::Void) {
                return Status(ErrorCode::InvalidArgument, "Expected an object");
            }
            sink.object(nullptr);
            return Status::success();
        }
        Proxy* p = acquireProxy(ce, wrapped.handle);
        sink.object(p); // AngelScript takes its own reference
        releaseProxy(p);
        return Status::success();
    }
    case VK::Function:
        if (v.kind() == cysigyr::VariantKind::Void) {
            sink.object(nullptr);
            return Status::success();
        }
        return Status(ErrorCode::NotSupported, "A C++ callable cannot become an AngelScript function yet");
    case VK::Signal:
    case VK::Unsupported:
        break;
    }
    return Status(ErrorCode::NotSupported, "This C++ value cannot cross to AngelScript");
}

// --- Generic thunks -----------------------------------------------------------------------------------------------

struct CollectedArgs {
    std::array<Variant, kMaxArgs> values{};
    usize count = 0;
    [[nodiscard]] std::span<const Variant> span() const noexcept { return {values.data(), count}; }
};

Status collectArgs(ContextEngine& ce, asIScriptGeneric* gen, CollectedArgs& out) {
    const int n = gen->GetArgCount();
    if (n > static_cast<int>(kMaxArgs)) {
        return Status(ErrorCode::InvalidArgument, "Too many arguments");
    }
    for (int i = 0; i < n; ++i) {
        const auto index = static_cast<asUINT>(i);
        CY_TRY_ASSIGN(Variant v, fromAs(ce, gen->GetArgTypeId(index), gen->GetAddressOfArg(index)));
        out.values[out.count++] = std::move(v);
    }
    return Status::success();
}

bool isA(const ApiSurface& surface, const ExposedType& type, std::string_view target) {
    if (type.scriptName == target) {
        return true;
    }
    for (const u32 base : type.bases) {
        if (isA(surface, surface.types()[base], target)) {
            return true;
        }
    }
    return false;
}

// --- Static bindings --------------------------------------------------------------------------------------------
// AngelScript arguments already have the exact declared types, so a member with a static binding always takes it.

StaticValue readStatic(asIScriptGeneric* gen, asUINT index, StaticKind k) {
    const void* addr = gen->GetAddressOfArg(index);
    StaticValue v;
    switch (k) {
    case StaticKind::Bool: v.set(load<bool>(addr)); break;
    case StaticKind::I8: v.set(static_cast<i64>(load<i8>(addr))); break;
    case StaticKind::I16: v.set(static_cast<i64>(load<i16>(addr))); break;
    case StaticKind::I32: v.set(static_cast<i64>(load<i32>(addr))); break;
    case StaticKind::I64: v.set(load<i64>(addr)); break;
    case StaticKind::U8: v.set(static_cast<u64>(load<u8>(addr))); break;
    case StaticKind::U16: v.set(static_cast<u64>(load<u16>(addr))); break;
    case StaticKind::U32: v.set(static_cast<u64>(load<u32>(addr))); break;
    case StaticKind::U64: v.set(load<u64>(addr)); break;
    case StaticKind::F32: v.set(static_cast<f64>(load<f32>(addr))); break;
    case StaticKind::F64: v.set(load<f64>(addr)); break;
    case StaticKind::Vec2: v.set(load<cysigyr::Vec2f>(addr)); break;
    case StaticKind::Vec3: v.set(load<cysigyr::Vec3f>(addr)); break;
    case StaticKind::Vec4: v.set(load<cysigyr::Vec4f>(addr)); break;
    case StaticKind::Quat: v.set(load<cysigyr::Quatf>(addr)); break;
    case StaticKind::DVec3: v.set(load<cysigyr::DVec3>(addr)); break;
    case StaticKind::Void: break;
    }
    return v;
}

template <typename T>
void returnObject(asIScriptGeneric* gen, const StaticValue& v) {
    T value = v.as<T>();
    gen->SetReturnObject(&value); // value types are copied by the engine
}

void returnStatic(asIScriptGeneric* gen, StaticKind k, const StaticValue& v) {
    switch (k) {
    case StaticKind::Void: return;
    case StaticKind::Bool: gen->SetReturnByte(v.as<bool>() ? 1 : 0); return;
    case StaticKind::I8: gen->SetReturnByte(static_cast<asBYTE>(static_cast<i8>(v.as<i64>()))); return;
    case StaticKind::I16: gen->SetReturnWord(static_cast<asWORD>(static_cast<i16>(v.as<i64>()))); return;
    case StaticKind::I32: gen->SetReturnDWord(static_cast<asDWORD>(static_cast<i32>(v.as<i64>()))); return;
    case StaticKind::I64: gen->SetReturnQWord(static_cast<asQWORD>(v.as<i64>())); return;
    case StaticKind::U8: gen->SetReturnByte(static_cast<asBYTE>(v.as<u64>())); return;
    case StaticKind::U16: gen->SetReturnWord(static_cast<asWORD>(v.as<u64>())); return;
    case StaticKind::U32: gen->SetReturnDWord(static_cast<asDWORD>(v.as<u64>())); return;
    case StaticKind::U64: gen->SetReturnQWord(static_cast<asQWORD>(v.as<u64>())); return;
    case StaticKind::F32: gen->SetReturnFloat(static_cast<f32>(v.as<f64>())); return;
    case StaticKind::F64: gen->SetReturnDouble(v.as<f64>()); return;
    case StaticKind::Vec2: returnObject<cysigyr::Vec2f>(gen, v); return;
    case StaticKind::Vec3: returnObject<cysigyr::Vec3f>(gen, v); return;
    case StaticKind::Vec4: returnObject<cysigyr::Vec4f>(gen, v); return;
    case StaticKind::Quat: returnObject<cysigyr::Quatf>(gen, v); return;
    case StaticKind::DVec3: returnObject<cysigyr::DVec3>(gen, v); return;
    }
}

Status callFast(ContextEngine& ce, asIScriptGeneric* gen, const ExposedMethod& method, ObjectHandle self) {
    const StaticBinding& b = *method.fast;
    const auto n = static_cast<usize>(gen->GetArgCount());
    if (n > b.paramCount) {
        return Status(ErrorCode::Internal, "AngelScript call with more arguments than the binding has");
    }
    std::array<StaticValue, cysigyr::MethodMeta::kMaxParams> args;
    for (usize i = 0; i < n; ++i) {
        args[i] = readStatic(gen, static_cast<asUINT>(i), b.params[i]);
    }
    StaticValue result;
    CY_TRY(ce.binder->callFast(method, self, std::span<const StaticValue>(args.data(), n), result));
    returnStatic(gen, b.result, result);
    return Status::success();
}

Status memberCall(ContextEngine& ce, asIScriptGeneric* gen, const AsMemberRef& ref) {
    using Kind = AsMemberRef::Kind;
    Binder& binder = *ce.binder;
    if (ref.kind == Kind::Factory || ref.kind == Kind::Static) {
        CY_TRY_ASSIGN(const ExposedType* type, binder.type(ref.typeName));
        if (ref.kind == Kind::Factory) {
            CY_TRY_ASSIGN(const ObjectHandle made, binder.construct(*type));
            Proxy* p = acquireProxy(ce, made);
            gen->SetReturnObject(p);
            releaseProxy(p);
            return Status::success();
        }
        const ExposedMethod* method = binder.surface().findMethod(*type, ref.member);
        if (method == nullptr) {
            return Status(ErrorCode::PermissionDenied, "Method is not available to this script profile");
        }
        if (method->fast != nullptr) {
            return callFast(ce, gen, *method, ObjectHandle{});
        }
        CollectedArgs args;
        CY_TRY(collectArgs(ce, gen, args));
        CY_TRY_ASSIGN(const Variant result, binder.call(*type, *method, ObjectHandle{}, args.span()));
        return toAs(ce, gen->GetReturnTypeId(), result, ReturnSink{gen});
    }
    auto* self = static_cast<Proxy*>(gen->GetObject());
    const ObjectHandle handle = ObjectHandle::fromBits(self->bits);
    CY_TRY_ASSIGN(const ExposedType* type, binder.typeOf(handle));
    switch (ref.kind) {
    case Kind::Get: {
        const ExposedField* field = binder.surface().findField(*type, ref.member);
        if (field != nullptr && field->fastGet != nullptr) {
            StaticValue result;
            CY_TRY(binder.getFast(*field, handle, result));
            returnStatic(gen, field->fastGet->result, result);
            return Status::success();
        }
        CY_TRY_ASSIGN(const Variant value, binder.get(*type, ref.member, handle));
        return toAs(ce, gen->GetReturnTypeId(), value, ReturnSink{gen});
    }
    case Kind::Set: {
        const ExposedField* field = binder.surface().findField(*type, ref.member);
        if (field != nullptr && field->fastSet != nullptr) {
            return binder.setFast(*field, handle, readStatic(gen, 0, field->fastSet->params[0]));
        }
        CY_TRY_ASSIGN(const Variant value, fromAs(ce, gen->GetArgTypeId(0), gen->GetAddressOfArg(0)));
        return binder.set(*type, ref.member, handle, value);
    }
    case Kind::Method: {
        const ExposedMethod* method = binder.surface().findMethod(*type, ref.member);
        if (method == nullptr) {
            return Status(ErrorCode::PermissionDenied, "Method is not available to this script profile");
        }
        if (method->fast != nullptr) {
            return callFast(ce, gen, *method, handle);
        }
        CollectedArgs args;
        CY_TRY(collectArgs(ce, gen, args));
        CY_TRY_ASSIGN(const Variant result, binder.call(*type, *method, handle, args.span()));
        return toAs(ce, gen->GetReturnTypeId(), result, ReturnSink{gen});
    }
    case Kind::Signal: {
        if (binder.surface().findSignal(*type, ref.member) == nullptr) {
            return Status(ErrorCode::PermissionDenied, "Signal is not available to this script profile");
        }
        auto* s = new SignalProxy();
        s->objectBits = self->bits;
        s->name = ref.member;
        gen->SetReturnObject(s);
        if (s->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete s;
        }
        return Status::success();
    }
    case Kind::Upcast:
        gen->SetReturnObject(self);
        return Status::success();
    case Kind::Downcast:
        gen->SetReturnObject(isA(binder.surface(), *type, ref.typeName) ? self : nullptr);
        return Status::success();
    case Kind::Factory:
    case Kind::Static:
        break;
    }
    return Status(ErrorCode::Internal, "Unknown AngelScript member kind");
}

void memberThunk(asIScriptGeneric* gen) {
    ContextEngine& ce = ceOf(gen);
    const auto& ref = *static_cast<const AsMemberRef*>(gen->GetAuxiliary());
    try {
        if (Status st = memberCall(ce, gen, ref); st.failed()) {
            raise(ce, st);
        }
    } catch (const std::bad_alloc&) {
        raise(ce, Status(ErrorCode::OutOfMemory, "Out of memory in an AngelScript call"));
    }
}

void signalConnect(asIScriptGeneric* gen) {
    ContextEngine& ce = ceOf(gen);
    const auto* s = static_cast<const SignalProxy*>(gen->GetObject());
    const ObjectHandle self = ObjectHandle::fromBits(s->objectBits);
    const auto st = [&]() -> Result<cysigyr::SignalConnectionId> {
        if (ce.current == nullptr) {
            return Status(ErrorCode::InvalidState, "No script owns this connection");
        }
        CY_TRY_ASSIGN(const ExposedType* type, ce.binder->typeOf(self));
        CY_TRY_ASSIGN(Variant fn, fromAs(ce, gen->GetArgTypeId(0), gen->GetAddressOfArg(0)));
        CY_TRY_ASSIGN(ScriptCallable callable, fn.extract<ScriptCallable>());
        const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, ce.current->handle);
        return ce.current->connections.connect(*ce.binder, *type, s->name, self, std::move(callable), owner);
    }();
    if (st.failed()) {
        raise(ce, st.status());
        return;
    }
    gen->SetReturnQWord(static_cast<asQWORD>(st.value()));
}

void signalDisconnect(asIScriptGeneric* gen) {
    ContextEngine& ce = ceOf(gen);
    const auto* s = static_cast<const SignalProxy*>(gen->GetObject());
    const ObjectHandle self = ObjectHandle::fromBits(s->objectBits);
    const auto id = static_cast<cysigyr::SignalConnectionId>(gen->GetArgQWord(0));
    auto type = ce.binder->typeOf(self);
    if (type.failed()) {
        raise(ce, type.status());
        return;
    }
    if (ce.current == nullptr) {
        raise(ce, Status(ErrorCode::InvalidState, "No script owns this connection"));
        return;
    }
    if (Status st = ce.current->connections.disconnect(*ce.binder, *type.value(), s->name, self, id); st.failed()) {
        raise(ce, st);
    }
}

// --- AngelScriptRuntime members -----------------------------------------------------------------------------------

Status AngelScriptRuntime::registerApi(ContextEngine& ce) {
    asIScriptEngine* e = ce.engine;
    RegisterStdString(e);
    RegisterScriptArray(e, true);
    RegisterStdStringUtils(e);
    if (detail::registerMath(e) < 0) {
        return Status(ErrorCode::Internal, "Could not register the AngelScript math types");
    }
    ce.stringType = e->GetTypeIdByDecl("string");
    ce.vec2Type = e->GetTypeIdByDecl("Vec2");
    ce.vec3Type = e->GetTypeIdByDecl("Vec3");
    ce.vec4Type = e->GetTypeIdByDecl("Vec4");
    ce.quatType = e->GetTypeIdByDecl("Quat");
    ce.dvec3Type = e->GetTypeIdByDecl("DVec3");

    detail::AsPlan& plan = *ce.plan;
    const auto skipped = [&](const std::string& decl) { plan.skipped.push_back(decl + ": refused by AngelScript"); };

    for (const detail::AsEnum& en : plan.enums) {
        if (e->RegisterEnum(en.name.c_str(), en.underlying.c_str()) < 0) {
            skipped("enum " + en.name);
            continue;
        }
        for (const auto& [name, value] : en.values) {
            (void)e->RegisterEnumValue(en.name.c_str(), name.c_str(), value);
        }
    }
    for (const detail::AsClass& c : plan.classes) {
        if (e->RegisterObjectType(c.name.c_str(), 0, asOBJ_REF) < 0) {
            return Status(ErrorCode::Internal, "Could not register an exposed type in AngelScript");
        }
        e->GetTypeInfoByName(c.name.c_str())->SetUserData(const_cast<detail::AsClass*>(&c), kClassTag);
        (void)e->RegisterObjectBehaviour(c.name.c_str(), asBEHAVE_ADDREF, "void f()", asFUNCTION(proxyAddRef), asCALL_GENERIC);
        (void)e->RegisterObjectBehaviour(c.name.c_str(), asBEHAVE_RELEASE, "void f()", asFUNCTION(proxyRelease), asCALL_GENERIC);
    }
    for (const detail::AsSignalType& s : plan.signals) {
        if (e->RegisterObjectType(s.name.c_str(), 0, asOBJ_REF) < 0) {
            return Status(ErrorCode::Internal, "Could not register a signal type in AngelScript");
        }
        e->GetTypeInfoByName(s.name.c_str())->SetUserData(const_cast<detail::AsSignalType*>(&s), kSignalTag);
        (void)e->RegisterObjectBehaviour(s.name.c_str(), asBEHAVE_ADDREF, "void f()", asFUNCTION(signalAddRef), asCALL_GENERIC);
        (void)e->RegisterObjectBehaviour(s.name.c_str(), asBEHAVE_RELEASE, "void f()", asFUNCTION(signalRelease), asCALL_GENERIC);
    }
    for (const std::string& decl : plan.funcdefs) {
        if (e->RegisterFuncdef(decl.c_str()) < 0) {
            skipped("funcdef " + decl);
        }
    }
    for (const detail::AsSignalType& s : plan.signals) {
        const std::string connect = "uint64 connect(" + s.funcdef + "@ fn)";
        if (e->RegisterObjectMethod(s.name.c_str(), connect.c_str(), asFUNCTION(signalConnect), asCALL_GENERIC) < 0) {
            skipped(s.name + "::" + connect);
        }
        (void)e->RegisterObjectMethod(s.name.c_str(), "void disconnect(uint64 id)", asFUNCTION(signalDisconnect), asCALL_GENERIC);
    }
    for (detail::AsClass& c : plan.classes) {
        for (detail::AsFunction& b : c.behaviours) {
            void* aux = &b.ref;
            const int r = b.ref.kind == AsMemberRef::Kind::Factory
                              ? e->RegisterObjectBehaviour(c.name.c_str(), asBEHAVE_FACTORY, b.decl.c_str(),
                                                           asFUNCTION(memberThunk), asCALL_GENERIC, aux)
                              : e->RegisterObjectMethod(c.name.c_str(), b.decl.c_str(), asFUNCTION(memberThunk),
                                                        asCALL_GENERIC, aux);
            if (r < 0) {
                skipped(c.name + "::" + b.decl);
            }
        }
        for (detail::AsFunction& m : c.methods) {
            if (e->RegisterObjectMethod(c.name.c_str(), m.decl.c_str(), asFUNCTION(memberThunk), asCALL_GENERIC, &m.ref) < 0) {
                skipped(c.name + "::" + m.decl);
            }
        }
    }
    for (detail::AsNamespace& ns : plan.namespaces) {
        (void)e->SetDefaultNamespace(ns.name.c_str());
        for (detail::AsFunction& f : ns.functions) {
            if (e->RegisterGlobalFunction(f.decl.c_str(), asFUNCTION(memberThunk), asCALL_GENERIC, &f.ref) < 0) {
                skipped(ns.name + "::" + f.decl);
            }
        }
    }
    (void)e->SetDefaultNamespace("");
    for (const std::string& s : plan.skipped) {
        cysigyr::ScriptDiagnostic d{};
        d.severity = cysigyr::ScriptDiagnosticSeverity::Info;
        d.runtimeName = std::string(kRuntimeName);
        d.message = "not exposed to AngelScript: " + s;
        d.code = "angelscript:api";
        report(d);
    }
    return Status::success();
}

Result<ContextEngine*> AngelScriptRuntime::contextEngine(ScriptContextId context) {
    if (const auto it = engines_.find(context); it != engines_.end()) {
        return it->second.get();
    }
    CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, context));
    auto ce = std::make_unique<ContextEngine>();
    ce->runtime = this;
    ce->context = context;
    ce->limits = limitsFor(context);
    ce->plan = std::make_unique<detail::AsPlan>(detail::buildPlan(binder.surface()));
    ce->binder.emplace(std::move(binder));
    ce->engine = asCreateScriptEngine();
    if (ce->engine == nullptr) {
        return Status(ErrorCode::Internal, "Could not create an AngelScript engine");
    }
    gLiveEngines.fetch_add(1, std::memory_order_relaxed);
    ce->engine->SetUserData(ce.get());
    cybryd_as::gNativeWork.store(&countNativeWork, std::memory_order_relaxed);
    (void)ce->engine->SetMessageCallback(asFUNCTION(messageCallback), ce.get(), asCALL_CDECL);
    (void)ce->engine->SetContextCallbacks(&requestContext, &returnContext, ce.get());
    (void)ce->engine->SetEngineProperty(asEP_GENERIC_CALL_MODE, 0); // generic functions borrow handle arguments
    (void)ce->engine->SetEngineProperty(asEP_ALLOW_UNSAFE_REFERENCES, 0);
    if (Status st = registerApi(*ce); st.failed()) {
        ce->engine->ShutDownAndRelease();
        engineReleased();
        return st;
    }
    ContextEngine* raw = ce.get();
    engines_.emplace(context, std::move(ce));
    return raw;
}

Result<asIScriptModule*> AngelScriptRuntime::build(ContextEngine& ce, AsScript& script,
                                                   const cysigyr::ScriptLoadRequest& request) {
    const std::string name = "m" + std::to_string(++ce.nextModule);
    asIScriptModule* module = ce.engine->GetModule(name.c_str(), asGM_ALWAYS_CREATE);
    if (module == nullptr) {
        return Status(ErrorCode::Internal, "Could not create an AngelScript module");
    }
    Entry entry(*this, ce, script); // global initializers run scripts
    int r = 0;
    switch (request.kind) {
    case cysigyr::ScriptSourceKind::TextSource:
        r = module->AddScriptSection(script.path.c_str(), reinterpret_cast<const char*>(request.payload.data()),
                                     request.payload.size());
        if (r >= 0) {
            r = module->Build();
        }
        break;
    case cysigyr::ScriptSourceKind::PrecompiledBytecode: {
        if (!options_.allowBytecode) {
            discard(ce, module);
            return Status(ErrorCode::PermissionDenied, "This AngelScript runtime does not accept bytecode");
        }
        ByteReader in(request.payload);
        r = module->LoadByteCode(&in);
        break;
    }
    case cysigyr::ScriptSourceKind::GraphJson:
        discard(ce, module);
        return Status(ErrorCode::NotSupported, "The AngelScript runtime loads AngelScript source or bytecode");
    }
    if (r < 0) {
        discard(ce, module);
        if (r == asINIT_GLOBAL_VARS_FAILED) {
            if (ce.limitHit) {
                return ce.limitCode == ErrorCode::Overflow
                           ? Status(ErrorCode::Overflow, "AngelScript global variables exceeded the call depth limit")
                           : Status(ErrorCode::Timeout, "AngelScript global variables exceeded the execution limits");
            }
            return Status(ErrorCode::Internal, "AngelScript global variables failed to initialize");
        }
        if (request.kind == cysigyr::ScriptSourceKind::PrecompiledBytecode) {
            return Status(ErrorCode::InvalidData, "AngelScript bytecode does not match this engine's API");
        }
        return Status(ErrorCode::InvalidData, "AngelScript compile error (see the diagnostics)");
    }
    return module;
}

Status AngelScriptRuntime::failure(ContextEngine& ce, asIScriptContext* ctx, int code, const std::string& path) {
    if (ce.limitHit) { // whatever the call did next: a destructor stopped at its end lets it finish
        cysigyr::ScriptDiagnostic d{};
        d.runtimeName = std::string(kRuntimeName);
        d.virtualPath = path;
        d.message = ce.limitCode == ErrorCode::Overflow ? "script exceeded its call depth limit"
                                                         : "script exceeded its execution limits";
        d.code = "angelscript:limit";
        report(d);
        return ce.limitCode == ErrorCode::Overflow
                   ? Status(ErrorCode::Overflow, "AngelScript script exceeded its call depth limit")
                   : Status(ErrorCode::Timeout, "AngelScript script exceeded its execution limits");
    }
    if (code == asEXECUTION_EXCEPTION) {
        cysigyr::ScriptDiagnostic d{};
        d.runtimeName = std::string(kRuntimeName);
        int column = 0;
        const char* section = nullptr;
        const int line = ctx->GetExceptionLineNumber(&column, &section);
        d.virtualPath = section != nullptr ? section : path;
        d.line = line > 0 ? static_cast<u32>(line) : 0u;
        d.column = column > 0 ? static_cast<u32>(column) : 0u;
        const char* text = ctx->GetExceptionString();
        d.message = text != nullptr ? text : "script exception";
        d.code = "angelscript:runtime";
        report(d);
        if (comesFrom(d.message, ce.lastStatus)) { // not one that the script caught before
            return ce.lastStatus;
        }
        return Status(ErrorCode::Internal, "AngelScript script exception (see the diagnostics)");
    }
    if (code == asEXECUTION_ABORTED && ce.lastStatus.failed()) {
        return ce.lastStatus; // the debugger aborted the call
    }
    return Status(ErrorCode::Internal, "AngelScript call did not finish");
}

Result<Variant> AngelScriptRuntime::invokeFunction(ContextEngine& ce, AsScript& script, asIScriptFunction* function,
                                                   cysokl::Span<const Variant> args) {
    if (args.size() != function->GetParamCount()) {
        return Status(ErrorCode::InvalidArgument, "Wrong number of arguments for this AngelScript function");
    }
    ArgStorage storage; // outlives the context's use of the arguments (destroyed after it is returned)
    asIScriptContext* ctx = ce.engine->RequestContext();
    if (ctx == nullptr) {
        return Status(ErrorCode::OutOfMemory, "Could not get an AngelScript context");
    }
    struct Return {
        asIScriptEngine* engine;
        asIScriptContext* ctx;
        ~Return() { engine->ReturnContext(ctx); }
    } returner{ce.engine, ctx};
    if (ctx->Prepare(function) < 0) { // its callbacks are set: requestContext()
        return Status(ErrorCode::Internal, "Could not prepare an AngelScript call");
    }
    for (asUINT i = 0; i < args.size(); ++i) {
        int typeId = 0;
        (void)function->GetParam(i, &typeId);
        CY_TRY(toAs(ce, typeId, args[i], ArgSink{ctx, i, &storage}));
    }
    invocations_.fetch_add(1, std::memory_order_relaxed);
    const int r = ctx->Execute();
    if (r != asEXECUTION_FINISHED || ce.limitHit) {
        return failure(ce, ctx, r, script.path);
    }
    const int returnType = function->GetReturnTypeId();
    if (returnType == asTYPEID_VOID) {
        return Variant();
    }
    return fromAs(ce, returnType, ctx->GetAddressOfReturnValue());
}

Result<Variant> AngelScriptRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                                 cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    AsScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown AngelScript script");
    }
    if (script->module == nullptr) {
        return Status(ErrorCode::InvalidState, "The AngelScript script did not load");
    }
    const std::string name(exportName);
    asIScriptFunction* function = script->module->GetFunctionByName(name.c_str());
    if (function == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    ContextEngine& ce = *script->ce;
    const trace::CallScope traced(siteOf(*script, function));
    Entry entry(*this, ce, *script);
    return invokeFunction(ce, *script, function, args);
}

Result<Variant> AngelScriptRuntime::callFunction(AsScript& script, const FunctionTarget& target,
                                                 cysokl::Span<const Variant> args) {
    ContextEngine& ce = *script.ce;
    if (script.module == nullptr || ce.engine == nullptr) {
        return Status(ErrorCode::InvalidState, "The AngelScript script of this function is gone");
    }
    const trace::CallScope traced(siteOf(script, target.function));
    Entry entry(*this, ce, script);
    return invokeFunction(ce, script, target.function, args);
}

// --- Debugging ----------------------------------------------------------------------------------------------------

std::string formatNumber(double d) {
    char text[40];
    std::snprintf(text, sizeof text, "%.14g", d);
    return text;
}

cysigyr::ScriptDebugAction AngelScriptRuntime::stopContext(ContextEngine& ce, asIScriptContext* ctx,
                                                           const DebugLocation& where, const DebugStop& why) {
    const cysigyr::ScriptThreadId thread = DebugAdapter::currentThread();
    ce.stopped = ctx;
    ce.stopLevels.clear();
    {
        std::scoped_lock stop(stopMutex_);
        stoppedEngines_[thread] = &ce;
    }
    const auto parkedAt = Clock::now();
    const cysigyr::ScriptDebugAction action = debug_.stop(thread, where, why, [&] {
        std::vector<cysigyr::ScriptStackFrame> frames;
        const asUINT size = ctx->GetCallstackSize();
        for (asUINT level = 0; level < size; ++level) {
            asIScriptFunction* f = ctx->GetFunction(level);
            if (f == nullptr || f->GetFuncType() != asFUNC_SCRIPT) {
                continue;
            }
            int column = 0;
            const char* section = nullptr;
            const int line = ctx->GetLineNumber(level, &column, &section);
            cysigyr::ScriptStackFrame frame{};
            const char* owner = f->GetObjectName();
            frame.functionName = owner != nullptr ? std::string(owner) + "::" + f->GetName() : std::string(f->GetName());
            frame.virtualPath = section != nullptr ? std::string(section) : std::string(where.virtualPath);
            frame.line = line > 0 ? static_cast<u32>(line) : 0u;
            frame.column = column > 0 ? static_cast<u32>(column) : 0u;
            frames.push_back(std::move(frame));
            ce.stopLevels.push_back(level);
        }
        return frames;
    });
    ce.clock.pause(Clock::now() - parkedAt); // time stopped in the debugger is not the script's
    {
        std::scoped_lock stop(stopMutex_);
        stoppedEngines_.erase(thread);
    }
    ce.stopped = nullptr;
    return action;
}

void AngelScriptRuntime::debugAt(ContextEngine& ce, asIScriptContext* ctx) {
    if (ce.stopped != nullptr) {
        return;
    }
    const char* section = nullptr;
    const int line = ctx->GetLineNumber(0, nullptr, &section);
    const u32 depth = ctx->GetCallstackSize();
    if (line <= 0 || (ctx == ce.lastCtx && line == ce.lastLine && depth == ce.lastDepth)) {
        return; // one check per line, not per statement of it
    }
    ce.lastCtx = ctx;
    ce.lastLine = line;
    ce.lastDepth = depth;
    const std::string_view path = section != nullptr ? std::string_view(section)
                                  : ce.current != nullptr ? std::string_view(ce.current->path)
                                                          : std::string_view();
    const DebugLocation where{path, static_cast<u32>(line), {}, depth};
    const std::optional<DebugStop> why = debug_.check(DebugAdapter::currentThread(), where);
    if (why && stopContext(ce, ctx, where, *why) == cysigyr::ScriptDebugAction::Abort) {
        ce.lastStatus = Status(ErrorCode::Cancelled, "AngelScript script aborted by the debugger");
        ctx->Abort();
    }
}

void AngelScriptRuntime::debugError(ContextEngine& ce, asIScriptContext* ctx) {
    const char* text = ctx->GetExceptionString();
    const ErrorCode code = comesFrom(text != nullptr ? text : "", ce.lastStatus) ? ce.lastStatus.code() : ErrorCode::Internal;
    if (ce.stopped != nullptr || code == ErrorCode::Cancelled || code == ErrorCode::Timeout ||
        code == ErrorCode::OutOfMemory) {
        return;
    }
    if (debug_.exceptionBreakMode() == cysigyr::ScriptExceptionBreakMode::Uncaught && ctx->WillExceptionBeCaught()) {
        return;
    }
    const char* section = nullptr;
    const int line = ctx->GetExceptionLineNumber(nullptr, &section);
    const std::string_view path = section != nullptr ? std::string_view(section)
                                  : ce.current != nullptr ? std::string_view(ce.current->path)
                                                          : std::string_view();
    const DebugLocation where{path, line > 0 ? static_cast<u32>(line) : 0u, {}, ctx->GetCallstackSize()};
    const DebugStop why{cysigyr::ScriptStopReason::Exception, 0, text != nullptr ? text : "script exception"};
    if (stopContext(ce, ctx, where, why) == cysigyr::ScriptDebugAction::Abort) {
        ce.lastStatus = Status(ErrorCode::Cancelled, "AngelScript script aborted by the debugger");
    }
}

/// How a debugger shows the AngelScript value at `addr` (as GetAddressOfVar gives it: a handle is the address of the
/// pointer, an object by value the object itself). Script objects and arrays get a reference to expand them.
void AngelScriptRuntime::describe(ContextEngine& ce, cysigyr::ScriptThreadId thread, int typeId, void* addr,
                                  cysigyr::ScriptDebugVariable& v) {
    const char* decl = ce.engine->GetTypeDeclaration(typeId, true);
    v.typeName = decl != nullptr ? decl : "?";
    if (addr == nullptr) {
        v.value = "<uninitialized>";
        return;
    }
    const bool handle = (typeId & asTYPEID_OBJHANDLE) != 0;
    const TypeKind k = classify(ce, typeId);
    switch (k.kind) {
    case VK::Bool: v.value = load<bool>(addr) ? "true" : "false"; return;
    case VK::I8: v.value = std::to_string(load<i8>(addr)); return;
    case VK::I16: v.value = std::to_string(load<i16>(addr)); return;
    case VK::I32: v.value = std::to_string(load<i32>(addr)); return;
    case VK::I64: v.value = std::to_string(load<i64>(addr)); return;
    case VK::U8: v.value = std::to_string(load<u8>(addr)); return;
    case VK::U16: v.value = std::to_string(load<u16>(addr)); return;
    case VK::U32: v.value = std::to_string(load<u32>(addr)); return;
    case VK::U64: v.value = std::to_string(load<u64>(addr)); return;
    case VK::F32: v.value = formatNumber(load<f32>(addr)); return;
    case VK::F64: v.value = formatNumber(load<f64>(addr)); return;
    case VK::Enum: {
        auto variant = fromAs(ce, typeId, addr);
        const i64 value = variant.ok() ? variant.value().asI64().value_or(0) : 0;
        v.value = std::to_string(value);
        if (asITypeInfo* info = ce.engine->GetTypeInfoById(typeId)) {
            for (asUINT i = 0; i < info->GetEnumValueCount(); ++i) {
                asINT64 candidate = 0;
                const char* name = info->GetEnumValueByIndex(i, &candidate);
                if (name != nullptr && candidate == value) {
                    v.value = std::string(name) + " (" + v.value + ")";
                    break;
                }
            }
        }
        return;
    }
    case VK::Vec2: {
        const auto x = load<cysigyr::Vec2f>(addr);
        v.value = "vec2(" + formatNumber(x.x) + ", " + formatNumber(x.y) + ")";
        return;
    }
    case VK::Vec3: {
        const auto x = load<cysigyr::Vec3f>(addr);
        v.value = "vec3(" + formatNumber(x.x) + ", " + formatNumber(x.y) + ", " + formatNumber(x.z) + ")";
        return;
    }
    case VK::Vec4: {
        const auto x = load<cysigyr::Vec4f>(addr);
        v.value = "vec4(" + formatNumber(x.x) + ", " + formatNumber(x.y) + ", " + formatNumber(x.z) + ", " +
                  formatNumber(x.w) + ")";
        return;
    }
    case VK::Quat: {
        const auto x = load<cysigyr::Quatf>(addr);
        v.value = "quat(" + formatNumber(x.x) + ", " + formatNumber(x.y) + ", " + formatNumber(x.z) + ", " +
                  formatNumber(x.w) + ")";
        return;
    }
    case VK::DVec3: {
        const auto x = load<cysigyr::DVec3>(addr);
        v.value = "dvec3(" + formatNumber(x.x) + ", " + formatNumber(x.y) + ", " + formatNumber(x.z) + ")";
        return;
    }
    default:
        break;
    }
    if ((typeId & asTYPEID_MASK_OBJECT) == 0) {
        v.value = v.typeName;
        return;
    }
    void* object = handle ? load<void*>(addr) : addr;
    if (object == nullptr) {
        v.value = "null";
        return;
    }
    switch (k.kind) {
    case VK::String: {
        const auto& text = *static_cast<const std::string*>(object);
        v.value = "\"" + text.substr(0, 256) + (text.size() > 256 ? "...\"" : "\"");
        return;
    }
    case VK::Object: {
        const auto* p = static_cast<const Proxy*>(object);
        const auto type = ce.binder->typeOf(ObjectHandle::fromBits(p->bits));
        v.value = (type.ok() ? std::string(type.value()->scriptName) : std::string("object")) + " #" +
                  std::to_string(p->bits);
        return;
    }
    case VK::Function:
        v.value = std::string("function ") + static_cast<asIScriptFunction*>(object)->GetName();
        return;
    default:
        break;
    }
    asITypeInfo* info = ce.engine->GetTypeInfoById(typeId);
    if ((typeId & asTYPEID_SCRIPTOBJECT) != 0) {
        v.value = info != nullptr ? info->GetName() : "object";
        v.variablesReference = debug_.addReference(DebugReference{thread, 4, reinterpret_cast<u64>(object), {}});
    } else if (info != nullptr && std::strcmp(info->GetName(), "array") == 0) {
        v.value = "array[" + std::to_string(static_cast<CScriptArray*>(object)->GetSize()) + "]";
        v.variablesReference = debug_.addReference(DebugReference{thread, 5, reinterpret_cast<u64>(object), {}});
    } else {
        v.value = info != nullptr ? info->GetName() : "object";
    }
}

/// 1 = the locals of a frame (and `this`), 3 = the globals of its module, 4 = a script object, 5 = an array.
void AngelScriptRuntime::inspect(ContextEngine& ce, cysigyr::ScriptThreadId thread, const DebugReference& ref,
                                 std::vector<cysigyr::ScriptDebugVariable>& out) {
    asIScriptContext* ctx = ce.stopped;
    const auto add = [&](std::string name, int typeId, void* addr) {
        cysigyr::ScriptDebugVariable v{};
        v.name = std::move(name);
        describe(ce, thread, typeId, addr, v);
        out.push_back(std::move(v));
    };
    if (ref.a == 1 || ref.a == 3) {
        if (ref.b >= ce.stopLevels.size()) {
            return;
        }
        const asUINT level = ce.stopLevels[ref.b];
        if (ref.a == 1) {
            if (void* self = ctx->GetThisPointer(level)) {
                add("this", ctx->GetThisTypeId(level), self);
            }
            const int count = ctx->GetVarCount(level);
            for (int i = 0; i < count; ++i) {
                const char* name = nullptr;
                int typeId = 0;
                if (ctx->GetVar(static_cast<asUINT>(i), level, &name, &typeId) < 0 || name == nullptr || name[0] == '\0' || !ctx->IsVarInScope(static_cast<asUINT>(i), level)) {
                    continue;
                }
                add(name, typeId, ctx->GetAddressOfVar(static_cast<asUINT>(i), level));
            }
        } else if (asIScriptFunction* f = ctx->GetFunction(level); f != nullptr && f->GetModule() != nullptr) {
            asIScriptModule* module = f->GetModule();
            for (asUINT i = 0; i < module->GetGlobalVarCount(); ++i) {
                const char* name = nullptr;
                int typeId = 0;
                (void)module->GetGlobalVar(i, &name, nullptr, &typeId);
                add(name != nullptr ? name : "?", typeId, module->GetAddressOfGlobalVar(i));
            }
        }
    } else if (ref.a == 4) {
        auto* object = reinterpret_cast<asIScriptObject*>(ref.b);
        for (asUINT i = 0; i < object->GetPropertyCount(); ++i) {
            add(object->GetPropertyName(i), object->GetPropertyTypeId(i), object->GetAddressOfProperty(i));
        }
    } else if (ref.a == 5) {
        auto* array = reinterpret_cast<CScriptArray*>(ref.b);
        const int element = array->GetElementTypeId();
        for (asUINT i = 0; i < array->GetSize() && i < 1000; ++i) {
            add("[" + std::to_string(i) + "]", element, array->At(i));
        }
    }
}

Result<std::vector<cysigyr::ScriptDebugScope>> AngelScriptRuntime::scopes(u64 frameId) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    std::vector<cysigyr::ScriptDebugScope> out;
    static constexpr std::pair<u64, std::string_view> kinds[] = {{1, "Locals"}, {3, "Globals"}};
    for (const auto& [kind, name] : kinds) {
        cysigyr::ScriptDebugScope scope{};
        scope.name = std::string(name);
        scope.variablesReference = debug_.addReference(DebugReference{frame.first, kind, frame.second, {}});
        out.push_back(std::move(scope));
    }
    return out;
}

Result<std::vector<cysigyr::ScriptDebugVariable>> AngelScriptRuntime::variables(u64 variablesReference, u32 start,
                                                                                u32 count) {
    const std::optional<DebugReference> ref = debug_.reference(variablesReference);
    if (!ref) {
        return Status(ErrorCode::NotFound, "Unknown variables reference (the thread resumed)");
    }
    std::vector<cysigyr::ScriptDebugVariable> all;
    CY_TRY(debug_.runOnStopped(ref->thread, [&] {
        if (ContextEngine* ce = stoppedEngine(ref->thread); ce != nullptr && ce->stopped != nullptr) {
            inspect(*ce, ref->thread, *ref, all);
        }
    }));
    std::vector<cysigyr::ScriptDebugVariable> out;
    for (usize i = start; i < all.size() && (count == 0 || out.size() < count); ++i) {
        out.push_back(std::move(all[i]));
    }
    return out;
}

Result<cysigyr::ScriptDebugVariable> AngelScriptRuntime::evaluate(u64 frameId, std::string_view expression) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    // A name, then properties of script objects: "player.stats.hp". No code runs.
    std::vector<std::string> path;
    for (usize start = 0;;) {
        const usize dot = expression.find('.', start);
        path.emplace_back(expression.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start));
        if (path.back().empty()) {
            return Status(ErrorCode::InvalidArgument, "AngelScript evaluates names and properties only ('a.b.c')");
        }
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    std::optional<cysigyr::ScriptDebugVariable> found;
    CY_TRY(debug_.runOnStopped(frame.first, [&] {
        ContextEngine* ce = stoppedEngine(frame.first);
        if (ce == nullptr || ce->stopped == nullptr || frame.second >= ce->stopLevels.size()) {
            return;
        }
        asIScriptContext* ctx = ce->stopped;
        const asUINT level = ce->stopLevels[frame.second];
        int typeId = 0;
        void* addr = nullptr;
        bool have = false;
        const auto property = [&](const std::string& name) { // a property of the script object (typeId, addr)
            if ((typeId & asTYPEID_SCRIPTOBJECT) == 0 || addr == nullptr) {
                return false;
            }
            auto* object = static_cast<asIScriptObject*>((typeId & asTYPEID_OBJHANDLE) != 0 ? load<void*>(addr) : addr);
            if (object == nullptr) {
                return false;
            }
            for (asUINT i = 0; i < object->GetPropertyCount(); ++i) {
                if (name == object->GetPropertyName(i)) {
                    typeId = object->GetPropertyTypeId(i);
                    addr = object->GetAddressOfProperty(i);
                    return true;
                }
            }
            return false;
        };
        if (path[0] == "this" && ctx->GetThisPointer(level) != nullptr) {
            typeId = ctx->GetThisTypeId(level);
            addr = ctx->GetThisPointer(level);
            have = true;
        }
        const int count = ctx->GetVarCount(level);
        for (int i = 0; !have && i < count; ++i) { // the innermost variable of that name in scope
            const auto index = static_cast<asUINT>(count - 1 - i);
            const char* name = nullptr;
            int varType = 0;
            if (ctx->GetVar(index, level, &name, &varType) >= 0 && name != nullptr && path[0] == name &&
                ctx->IsVarInScope(index, level)) {
                typeId = varType;
                addr = ctx->GetAddressOfVar(index, level);
                have = true;
            }
        }
        if (!have && ctx->GetThisPointer(level) != nullptr) { // an implicit this.member
            typeId = ctx->GetThisTypeId(level);
            addr = ctx->GetThisPointer(level);
            have = property(path[0]);
        }
        if (!have) {
            if (asIScriptFunction* f = ctx->GetFunction(level); f != nullptr && f->GetModule() != nullptr) {
                asIScriptModule* module = f->GetModule();
                const int index = module->GetGlobalVarIndexByName(path[0].c_str());
                if (index >= 0) {
                    (void)module->GetGlobalVar(static_cast<asUINT>(index), nullptr, nullptr, &typeId);
                    addr = module->GetAddressOfGlobalVar(static_cast<asUINT>(index));
                    have = true;
                }
            }
        }
        for (usize i = 1; have && i < path.size(); ++i) {
            have = property(path[i]);
        }
        if (have) {
            cysigyr::ScriptDebugVariable v{};
            v.name = std::string(expression);
            describe(*ce, frame.first, typeId, addr, v);
            found = std::move(v);
        }
    }));
    if (!found) {
        return Status(ErrorCode::NotFound, "No variable, property or global of that name in this frame");
    }
    return *found;
}

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const FunctionTarget*>(target);
    try {
        return t->script.use("The AngelScript script of this function is gone", [&](AsScript& script) {
            return script.ce->runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "AngelScript function call failed");
    }
}

// --- Compiler -------------------------------------------------------------------------------------------------------

class AngelScriptCompiler final : public IScriptCompiler {
public:
    explicit AngelScriptCompiler(AngelScriptRuntime& runtime) : runtime_(runtime) {}

    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::OnDevice | CompilerCapabilities::TypeCheck |
               CompilerCapabilities::DebugInfo;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        std::scoped_lock lock(runtime_.mutex());
        if (!runtime_.attached()) {
            return Status(ErrorCode::InvalidState, "The AngelScript compiler needs its runtime registered in a BrydHost");
        }
        CY_TRY_ASSIGN(ContextEngine* ce, runtime_.contextEngine(input.context));
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        ce->collector = &out.diagnostics;
        struct Reset {
            ContextEngine* ce;
            ~Reset() { ce->collector = nullptr; }
        } reset{ce};
        AsScript scratch(runtime_.scriptMutex());
        scratch.path = std::string(input.virtualPath);
        scratch.ce = ce;
        cysigyr::ScriptLoadRequest request{};
        request.virtualPath = input.virtualPath;
        request.payload = input.source;
        request.kind = cysigyr::ScriptSourceKind::TextSource;
        request.context = input.context;
        auto module = runtime_.buildFromRequest(*ce, scratch, request);
        if (module.failed()) {
            if (module.status().code() == ErrorCode::InvalidData) {
                return out; // the diagnostics carry the errors
            }
            return module.status();
        }
        ByteWriter writer;
        const int r = module.value()->SaveByteCode(&writer, !input.options.debugInfo);
        AngelScriptRuntime::discard(*ce, module.value());
        if (r < 0) {
            return Status(ErrorCode::Internal, "Could not save AngelScript bytecode");
        }
        out.artifact = std::move(writer.out);
        return out;
    }

private:
    AngelScriptRuntime& runtime_;
};

AngelScriptRuntime::AngelScriptRuntime(const AngelScriptRuntimeOptions& options)
    : options_(options), compiler_(std::make_unique<AngelScriptCompiler>(*this)) {}

} // namespace

std::unique_ptr<IBrydRuntime> createAngelScriptRuntime(const AngelScriptRuntimeOptions& options) {
    return std::make_unique<AngelScriptRuntime>(options);
}

} // namespace cybryd::angelscript
