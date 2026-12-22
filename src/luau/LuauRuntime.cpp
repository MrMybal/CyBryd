// CyBryd - luau/LuauRuntime.cpp
// The Luau runtime. See LuauRuntime.h for the execution model.
//
// Error model: Luau is built as C++ (LUA_USE_LONGJMP=0), so a Luau error is a C++ exception that unwinds through
// the lua_CFunctions below; they own no raw resources across a Luau call. Every entry from C++ into a VM goes through
// lua_cpcall, so no Luau error ever escapes into the host. A Binder failure raised as a script error keeps its
// Status (ContextVm::lastStatus) so the host still sees PermissionDenied, InvalidState, ...
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/luau/LuauRuntime.h"
#include "cybryd/luau/LuauDefinitions.h"

#include "LuauCompile.h"
#include "LuauInt64.h"
#include "LuauMath.h"

#include "../core/NumberText.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/BudgetClock.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/MemberCache.h"
#include "cybryd/sdk/ScriptError.h"
#include "cybryd/sdk/ScriptLink.h"
#include "cybryd/sdk/DebugAdapter.h"
#include "cybryd/sdk/Trace.h"

#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cybryd::luau {
namespace {

using Clock = std::chrono::steady_clock;
using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;

// Userdata tags (0 is plain userdata; the math values use 5 to 8, see LuauMath.h).
constexpr int kTagObject = 1;
constexpr int kTagType = 2;
constexpr int kTagSignal = 3;
constexpr int kTagCallable = 4;

constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;
constexpr usize kMaxSignalName = 63;
constexpr double kMaxExactInteger = 9007199254740992.0; // 2^53

class LuauRuntime;
struct ContextVm;
struct LuauScript;

/// Shared between a VM and the Lua functions it handed to C++: tells them whether the VM still exists, and
/// collects the registry references to drop (a callable may die on any thread, the VM is touched under the lock).
struct Anchor {
    std::mutex mutex;
    bool alive = true;
    std::vector<int> pendingUnrefs;
};

struct LuaFunctionTarget {
    std::shared_ptr<Anchor> anchor;
    ScriptLink<LuauScript>::Ref script;
    int ref = LUA_NOREF;
};

/// One version of a script: a hot reload makes a new one.
struct LuauScript {
    explicit LuauScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextVm* vm = nullptr;
    lua_State* thread = nullptr;
    int threadRef = LUA_NOREF;
    int exportsRef = LUA_NOREF;
    ConnectionList connections;
    bool reloading = false; ///< its next version is starting
    u32 running = 0;        ///< calls from C++ into it in progress
    std::unique_ptr<LuauScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<LuauScript> link; ///< how the functions it gave C++ reach it
};

/// One VM per execution context.
struct ContextVm {
    LuauRuntime* runtime = nullptr;
    ScriptContextId context = kDefaultContext;
    lua_State* L = nullptr;
    std::optional<Binder> binder;
    MemberCache members;
    cysigyr::ScriptLimits limits{};
    usize memoryUsed = 0;
    int objectCacheRef = LUA_NOREF;
    int typeCacheRef = LUA_NOREF;
    std::shared_ptr<Anchor> anchor = std::make_shared<Anchor>();
    u32 scripts = 0; ///< versions of scripts it holds, those that ended their service but still run included

    // State of the current call from C++ (nested calls share it).
    u32 depth = 0;
    bool settle = false; ///< something to collect or close once no call is in progress
    u64 steps = 0;
    size_t* work = nullptr; ///< what Luau's libraries went through since the last interrupt (lua_workcounter)
    BudgetClock clock;
    bool limitHit = false; ///< a limit was reached: a call too deep, unless `spent`
    bool spent = false; ///< its instructions or its time are spent: errors until the outermost call has returned
    Status lastStatus{};
    LuauScript* current = nullptr;

    // Debugging: the last line seen (a line is checked once, not per instruction), and the stopped thread.
    lua_State* lastThread = nullptr;
    int lastLine = 0;
    u32 lastDepth = 0;
    lua_State* stopped = nullptr;
    std::vector<int> stopLevels; ///< Luau level of each frame of the stop (C frames are left out)
    std::vector<int> stopRefs;   ///< registry references made for the debugger, dropped on resume
};

struct ObjectBox {
    u64 bits = 0;
};

struct TypeBox {
    u64 typeId = 0;
};

struct SignalBox {
    u64 objectBits = 0;
    char name[kMaxSignalName + 1] = {};
};

ContextVm& vmOf(lua_State* L) { return *static_cast<ContextVm*>(lua_callbacks(L)->userdata); }

std::string_view toView(lua_State* L, int idx) {
    size_t len = 0;
    const char* s = luaL_checklstring(L, idx, &len);
    return {s, len};
}

/// Raises a script error that keeps `status` for the host.
[[noreturn]] void raise(lua_State* L, const Status& status) {
    vmOf(L).lastStatus = status;
    luaL_errorL(L, "%s", status.message());
}

void pushVariant(lua_State* L, const Variant& value);
Result<Variant> toVariant(lua_State* L, int idx);

// --- Memory and limits --------------------------------------------------------------------------------------------

constexpr usize kLargeBlock = 64 * 1024;
constexpr const char* kTooDeep = "script exceeded its call depth limit";

void* vmAlloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    auto* vm = static_cast<ContextVm*>(ud);
    const usize old = ptr != nullptr ? osize : 0;
    if (nsize == 0) {
        std::free(ptr);
        vm->memoryUsed -= old;
        return nullptr;
    }
    // The quota applies once the VM is set up (vm->L is set then).
    const usize limit = vm->limits.maxMemoryBytes;
    if (vm->L != nullptr && limit != 0 && nsize > old && vm->memoryUsed - old + nsize > limit) {
        return nullptr; // Luau raises a memory error
    }
    void* block = std::realloc(ptr, nsize);
    if (block != nullptr) {
        vm->memoryUsed = vm->memoryUsed - old + nsize;
        if (nsize >= kLargeBlock && vm->L != nullptr) {
            // Filling it takes a time that no instruction counts (a script that reverses a string of 32 MiB again and
            // again): it counts as that many instructions, and the clock is read soon after.
            vm->steps += nsize / 64;
            vm->clock.hurry();
        }
    }
    return block;
}

void vmInterrupt(lua_State* L, int gc);
void vmDebugStep(lua_State* L, lua_Debug* ar);

// --- Script functions handed to C++ -------------------------------------------------------------------------------

Result<Variant> callLuaFunction(void* target, cysokl::Span<const Variant> args) noexcept;

void destroyLuaFunction(void* target) noexcept {
    auto* t = static_cast<LuaFunctionTarget*>(target);
    try {
        std::scoped_lock lock(t->anchor->mutex);
        if (t->anchor->alive) {
            t->anchor->pendingUnrefs.push_back(t->ref);
        }
    } catch (...) {
        // Out of memory: the reference stays in the registry until the VM closes.
    }
    delete t;
}

std::string_view describeLuaFunction(const void*) noexcept { return "luau function"; }

constexpr cysigyr::ScriptCallableOps kLuaFunctionOps{&callLuaFunction, &destroyLuaFunction, &describeLuaFunction};

// --- The runtime --------------------------------------------------------------------------------------------------

class LuauRuntime final : public IBrydRuntime {
public:
    explicit LuauRuntime(const LuauRuntimeOptions& options) : options_(options), debug_(options.runtimeName), trace_(options.runtimeName) {}
    ~LuauRuntime() override { shutdown(); }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }
    void closeDebugger() noexcept override { debug_.close(); }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return &definitionsTarget(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return options_.runtimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        return C::HotReload | C::Bytecode | C::MemoryQuotas | C::InstructionQuotas | C::ExecutionContexts |
               C::Breakpoints | C::AsyncDebugging | C::Pause | C::Variables | C::Evaluate;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The Luau runtime must be registered through BrydHost");
        }
        return Status::success();
    }

    void shutdown() noexcept override {
        debug_.close(); // a thread stopped at a breakpoint holds the lock: release it first
        std::scoped_lock lock(*mutex_);
        for (auto& [id, script] : scripts_) {
            drop(std::move(script));
        }
        scripts_.clear();
        (void)tracker_.invalidateAll();
        for (auto& [id, vm] : vms_) {
            closeVm(*vm);
        }
        vms_.clear();
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        const trace::CallScope traced(trace_.site("load", request.virtualPath));
        CY_TRY_ASSIGN(const std::string bytecode, bytecodeFor(request));
        CY_TRY_ASSIGN(ContextVm* vm, contextVm(request.context));
        CY_TRY_ASSIGN(std::unique_ptr<LuauScript> script, startNew(*vm, request.virtualPath, bytecode));
        const ScriptModuleHandle handle = script->handle;
        indexPath(script->path, +1);
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        LuauScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown Luau script");
        }
        if (request.context != script->vm->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This Luau script is already being reloaded");
        }
        const trace::CallScope traced(trace_.site("reload", request.virtualPath));
        CY_TRY_ASSIGN(const std::string bytecode, bytecodeFor(request));
        // The new version starts beside the old one, which goes once the new one is there: a version that does not
        // compile, or that fails when its body runs, leaves the old one as it was.
        ContextVm& vm = *script->vm;
        script->reloading = true;
        Result<std::unique_ptr<LuauScript>> fresh = startNew(vm, request.virtualPath, bytecode);
        const auto it = scripts_.find(handle.value()); // the body may have unloaded it
        if (it != scripts_.end()) {
            it->second->reloading = false;
        }
        if (fresh.failed()) {
            return fresh.status();
        }
        if (it == scripts_.end()) {
            const ScriptContextId context = vm.context;
            drop(std::move(fresh).value());
            collect(vm);
            closeIfReleased(context);
            return Status(ErrorCode::NotFound, "The Luau script was unloaded while its new version started");
        }
        indexPath(it->second->path, -1);
        drop(std::exchange(it->second, std::move(fresh).value()));
        indexPath(it->second->path, +1);
        collect(vm);
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown Luau script");
        }
        ContextVm& vm = *it->second->vm;
        const ScriptContextId context = vm.context;
        indexPath(it->second->path, -1);
        std::unique_ptr<LuauScript> script = std::move(it->second);
        scripts_.erase(it);
        drop(std::move(script));
        collect(vm); // releases the objects the script held, now rather than at some later GC step
        closeIfReleased(context);
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        (void)deltaSeconds;
        {
            std::scoped_lock lock(*mutex_);
            (void)tracker_.prune();
            for (auto& [id, vm] : vms_) {
                dropPendingRefs(*vm);
            }
        }
        if constexpr (trace::kEnabled) {
            trace::publishStats(options_.runtimeName, stats());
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

    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override {
        if (bp.line != 0) {
            debug_.addBreakpoint(bp);
        }
    }
    void clearBreakpoints() noexcept override { debug_.clearBreakpoints(); }

    // --- Asynchronous debugging (never under mutex_: a stopped script thread holds it) --------------------------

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
        const bool loaded = paths_.contains(std::string(virtualPath));
        // Luau binds a breakpoint to the line as given: it stops when that line runs.
        return debug_.setSourceBreakpoints(virtualPath, breakpoints, [loaded](u32 line) { return loaded ? line : 0u; },
                                           nullptr);
    }

    /// A line starts (single step) or a safepoint is reached (interrupt): breakpoints, steps and pauses.
    void debugAt(lua_State* L, int line);
    [[nodiscard]] DebugAdapter& debug() noexcept { return debug_; }

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        (void)moduleId; // types are resolved by name on use, through the binder refreshed at each call
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        std::scoped_lock lock(*mutex_);
        cysigyr::ScriptRuntimeStats s{};
        s.loadedModules = scripts_.size();
        for (const auto& [id, vm] : vms_) {
            s.allocatedMemoryBytes += vm->memoryUsed;
        }
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        s.limitViolations = violations_.load(std::memory_order_relaxed);
        return s;
    }

    // --- Used by the Luau side ------------------------------------------------------------------------------

    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }
    [[nodiscard]] CallableTracker& tracker() noexcept { return tracker_; }

    Result<Variant> callFunction(LuauScript& script, const LuaFunctionTarget& target, cysokl::Span<const Variant> args);

    void limitExceeded(ContextVm& vm, std::string_view reason) noexcept {
        vm.limitHit = true;
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(options_.runtimeName, reason);
        }
    }

private:
    /// One call from C++ into a VM. The outermost one resets the execution budget and refreshes the API surface.
    class Entry {
    public:
        Entry(LuauRuntime& runtime, ContextVm& vm, LuauScript& script)
            : runtime_(runtime), vm_(vm), script_(script), previous_(vm.current) {
            if (vm.depth++ == 0) {
                runtime.dropPendingRefs(vm);
                (void)vm.binder->refresh();
                vm.steps = 0;
                vm.limitHit = false;
                vm.spent = false;
                vm.lastStatus = Status::success();
                *vm.work = 0;
                vm.clock.start(vm.limits.maxExecutionTimeUs);
            }
            ++script.running;
            vm.current = &script;
        }
        ~Entry() {
            if (--vm_.depth == 0) {
                runtime_.debug_.finished(DebugAdapter::currentThread());
                vm_.lastThread = nullptr;
            }
            vm_.current = previous_;
            runtime_.left(vm_, script_);
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

        /// Single steps `thread` while a debugger has breakpoints, a step or a pause pending.
        void arm(lua_State* thread) const noexcept { lua_singlestep(thread, runtime_.debug_.armed() ? 1 : 0); }

    private:
        LuauRuntime& runtime_;
        ContextVm& vm_;
        LuauScript& script_;
        LuauScript* previous_;
    };

    LuauScript* find(ScriptModuleHandle handle) const noexcept {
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
        for (auto& [id, vm] : vms_) {
            vm->limits = limitsFor(id);
        }
    }

    void report(cysigyr::ScriptDiagnostic diagnostic) const noexcept {
        cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire);
        if (hook != nullptr || trace::kEnabled) {
            diagnostic.runtimeName = options_.runtimeName;
            trace::logDiagnostic(diagnostic);
            if (hook != nullptr) {
                hook->onDiagnostic(diagnostic);
            }
        }
    }

    Result<std::string> bytecodeFor(const cysigyr::ScriptLoadRequest& request) {
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The Luau runtime is not attached to a BrydHost");
        }
        const std::string_view payload(reinterpret_cast<const char*>(request.payload.data()), request.payload.size());
        switch (request.kind) {
        case cysigyr::ScriptSourceKind::TextSource: {
            // Source loaded while a debugger is attached is compiled for it: every local named and kept (no
            // constant folding, which leaves a `local x = 5` without a register), lines as written.
            const bool debugged = debug_.hook() != nullptr && debug_.hook()->supportsAsyncStops();
            const int debugLevel = debugged ? std::max(options_.debugLevel, 2) : options_.debugLevel;
            const int optimizationLevel = debugged ? 0 : options_.optimizationLevel;
            detail::CompiledChunk chunk =
                detail::compileSource(payload, request.virtualPath, optimizationLevel, debugLevel);
            if (chunk.error) {
                report(*chunk.error);
                return Status(ErrorCode::InvalidData, "Luau compile error (see the diagnostics)");
            }
            return std::move(chunk.bytecode);
        }
        case cysigyr::ScriptSourceKind::PrecompiledBytecode:
            if (!options_.allowBytecode) {
                return Status(ErrorCode::PermissionDenied, "This Luau runtime does not accept bytecode");
            }
            return std::string(payload);
        case cysigyr::ScriptSourceKind::GraphJson:
            break;
        }
        return Status(ErrorCode::NotSupported, "The Luau runtime loads Luau source or bytecode");
    }

    Result<ContextVm*> contextVm(ScriptContextId context);
    Status start(ContextVm& vm, LuauScript& script, const std::string& bytecode);

    /// A new script (or a new version of one), started. Its handle names its callables and connections.
    Result<std::unique_ptr<LuauScript>> startNew(ContextVm& vm, std::string_view path, const std::string& bytecode) {
        auto script = std::make_unique<LuauScript>(mutex_);
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(path);
        script->vm = &vm;
        ++vm.scripts;
        if (Status st = start(vm, *script, bytecode); st.failed()) {
            const ScriptContextId context = vm.context;
            drop(std::move(script));
            collect(vm);
            closeIfReleased(context);
            return st;
        }
        return script;
    }

    /// The error of a failed protected call, at the top of `L`: reported, popped and turned into a Status.
    Status failure(ContextVm& vm, lua_State* L, int code, std::string_view path) {
        std::string message = "unknown Luau error";
        if (lua_isstring(L, -1)) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            message.assign(s, len);
        }
        lua_pop(L, 1);
        if (code == LUA_ERRMEM) {
            lua_gc(vm.L, LUA_GCCOLLECT, 0); // Luau has no emergency collection: free what the failed call left
            violations_.fetch_add(1, std::memory_order_relaxed);
            if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
                hook->onLimitExceeded(options_.runtimeName, "memory quota");
            }
        }
        report(detail::diagnosticFromMessage(message, path, code == LUA_ERRMEM ? "luau:memory" : "luau:runtime"));
        if (vm.spent) {
            return outOfBudget();
        }
        if (code == LUA_ERRMEM) {
            return Status(ErrorCode::OutOfMemory, "Luau script ran out of memory");
        }
        // The script may have caught either, and failed for a reason of its own since.
        if (vm.limitHit && message.find(kTooDeep) != std::string::npos) {
            return Status(ErrorCode::Overflow, "Luau script exceeded its call depth limit");
        }
        if (comesFrom(message, vm.lastStatus)) {
            return vm.lastStatus;
        }
        return Status(ErrorCode::Internal, "Luau script error (see the diagnostics)");
    }

    static Status outOfBudget() { return Status(ErrorCode::Timeout, "Luau script exceeded its execution limits"); }

    /// Takes a version of a script out of service. What it gave C++ (functions, connections) goes now, and so does the
    /// rest unless the script is running: unloaded or reloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<LuauScript> script) noexcept {
        if (script->running == 0) {
            bury(std::move(script));
            return;
        }
        disown(*script);
        LuauScript& s = *script;
        s.dropped = std::move(script);
    }

    /// The end of a version of a script that does not run.
    void bury(std::unique_ptr<LuauScript> script) noexcept {
        ContextVm& vm = *script->vm;
        teardown(*script);
        script.reset();
        --vm.scripts;
    }

    /// The end of a call from C++ into a script (see Entry).
    void left(ContextVm& vm, LuauScript& script) noexcept {
        if (--script.running == 0 && script.dropped != nullptr) {
            bury(std::move(script.dropped));
            vm.settle = true;
        }
        if (vm.depth == 0 && vm.settle) {
            collect(vm);
            closeIfReleased(vm.context); // last: the VM may be gone
        }
    }

    /// Undoes the connections of a script and invalidates the functions it gave C++.
    void disown(LuauScript& script) noexcept {
        script.connections.clear(*script.vm->binder);
        (void)tracker_.invalidateModule(script.handle);
    }

    void teardown(LuauScript& script) noexcept {
        ContextVm& vm = *script.vm;
        disown(script);
        if (vm.L != nullptr) {
            if (script.exportsRef != LUA_NOREF) {
                lua_unref(vm.L, script.exportsRef);
            }
            if (script.threadRef != LUA_NOREF) {
                lua_unref(vm.L, script.threadRef);
            }
        }
        script.exportsRef = LUA_NOREF;
        script.threadRef = LUA_NOREF;
        script.thread = nullptr;
    }

    void dropPendingRefs(ContextVm& vm) noexcept {
        std::vector<int> refs;
        {
            std::scoped_lock lock(vm.anchor->mutex);
            refs.swap(vm.anchor->pendingUnrefs);
        }
        if (vm.L != nullptr) {
            for (const int ref : refs) {
                lua_unref(vm.L, ref);
            }
        }
    }

    /// Full collection: objects only a dropped script referenced are released now.
    void collect(ContextVm& vm) noexcept {
        (void)tracker_.prune();
        dropPendingRefs(vm);
        vm.settle = vm.depth != 0;
        if (vm.L != nullptr && vm.depth == 0) {
            lua_gc(vm.L, LUA_GCCOLLECT, 0);
        }
    }

    /// Closes the VM of a released context (clearContextLimits) once no script of it is left.
    void closeIfReleased(ScriptContextId context) noexcept {
        if (std::find(released_.begin(), released_.end(), context) == released_.end()) {
            return;
        }
        const auto it = vms_.find(context);
        if (it == vms_.end()) {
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
        closeVm(*it->second);
        vms_.erase(it);
        std::erase(released_, context);
    }

    void closeVm(ContextVm& vm) noexcept {
        {
            std::scoped_lock lock(vm.anchor->mutex);
            vm.anchor->alive = false;
            vm.anchor->pendingUnrefs.clear();
        }
        if (vm.L != nullptr) {
            lua_State* L = vm.L;
            lua_close(L); // object destructors release their handles
            vm.L = nullptr;
        }
    }

    BrydHost* host_ = nullptr;
    LuauRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_ = createLuauCompiler();
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextVm>> vms_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_; ///< contexts whose limits were cleared, VM still open
    std::unordered_map<u64, std::unique_ptr<LuauScript>> scripts_; ///< by the handle given when they were loaded
    u64 nextHandle_ = 0;

    DebugAdapter debug_;
    trace::SiteCache trace_;
    std::mutex indexMutex_;
    std::unordered_map<std::string, int> paths_; ///< loaded scripts per path, read without mutex_ by the debugger
    std::mutex stopMutex_;
    std::unordered_map<cysigyr::ScriptThreadId, ContextVm*> stoppedVms_;

    void indexPath(const std::string& path, int delta) {
        std::scoped_lock index(indexMutex_);
        if ((paths_[path] += delta) <= 0) {
            paths_.erase(path);
        }
    }

    ContextVm* stoppedVm(cysigyr::ScriptThreadId thread) {
        std::scoped_lock stop(stopMutex_);
        const auto it = stoppedVms_.find(thread);
        return it != stoppedVms_.end() ? it->second : nullptr;
    }

    void inspect(ContextVm& vm, cysigyr::ScriptThreadId thread, u64 kind, u64 arg,
                 std::vector<cysigyr::ScriptDebugVariable>& out);
    void describeTop(ContextVm& vm, cysigyr::ScriptThreadId thread, cysigyr::ScriptDebugVariable& v);
};

// --- Interrupt ----------------------------------------------------------------------------------------------------

void vmInterrupt(lua_State* L, int gc) {
    if (gc >= 0) {
        return; // GC step
    }
    ContextVm& vm = vmOf(L);
    if (vm.depth == 0) {
        return;
    }
    if (vm.runtime->debug().armed()) {
        // Pause requests stop here even when the thread is not single stepped (a loop that never returns).
        lua_Debug ar{};
        if (lua_getinfo(L, 0, "l", &ar) != 0) {
            vm.runtime->debugAt(L, ar.currentline);
        }
    }
    if (vm.spent) {
        // Whatever caught the error of the limits (pcall, a coroutine), it comes again at each call and at each turn of
        // a loop until the outermost call from C++ has returned: catching it gains nothing.
        luaL_errorL(L, "script exceeded its execution limits");
    }
    ++vm.steps;
    if (const size_t work = *vm.work; work >= 32) {
        // Elements of tables, blocks of strings that a library function went through: no instruction counts them.
        vm.steps += work / 32;
        *vm.work = 0;
        if (work >= 4096) {
            vm.clock.hurry();
        }
    }
    bool exceeded = vm.limits.maxInstructions != 0 && vm.steps > vm.limits.maxInstructions;
    if (!exceeded && vm.limits.maxExecutionTimeUs != 0) {
        exceeded = vm.clock.step();
    }
    if (exceeded) {
        vm.spent = true;
        vm.runtime->limitExceeded(vm, "instruction or time budget");
        luaL_errorL(L, "script exceeded its execution limits");
    }
    // Frames of this thread, the host's entry frames included. The interrupt runs on each Luau function entry.
    if (vm.limits.maxCallDepth != 0 && static_cast<u32>(lua_stackdepth(L)) > vm.limits.maxCallDepth) {
        vm.runtime->limitExceeded(vm, "call depth");
        luaL_errorL(L, "%s", kTooDeep);
    }
}

// --- Objects ------------------------------------------------------------------------------------------------------

void objectDtor(lua_State* L, void* userdata) {
    const auto* box = static_cast<const ObjectBox*>(userdata);
    (void)vmOf(L).runtime->host().objects().release(ObjectHandle::fromBits(box->bits));
}

void callableDtor(lua_State* L, void* userdata) {
    (void)L;
    static_cast<ScriptCallable*>(userdata)->~ScriptCallable();
}

/// Pushes the userdata of `handle`, which carries one reference that the userdata takes over (or drops when the
/// object already has its userdata: one object, one userdata).
void pushObject(lua_State* L, ContextVm& vm, ObjectHandle handle) {
    struct Reference {
        ObjectTable& objects;
        ObjectHandle handle;
        ~Reference() { // Luau raises its errors as C++ exceptions: an allocation that fails ends here too
            if (handle.isValid()) {
                (void)objects.release(handle);
            }
        }
    } reference{vm.runtime->host().objects(), handle};
    lua_getref(L, vm.objectCacheRef);
    void* key = reinterpret_cast<void*>(static_cast<uintptr_t>(handle.bits()));
    lua_pushlightuserdata(L, key);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);
    auto* box = static_cast<ObjectBox*>(lua_newuserdatataggedwithmetatable(L, sizeof(ObjectBox), kTagObject));
    box->bits = handle.bits(); // from here the destructor of the userdata releases the reference
    reference.handle = ObjectHandle{};
    lua_pushlightuserdata(L, key);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_remove(L, -2);
}

ObjectHandle checkObject(lua_State* L, int idx) {
    const auto* box = static_cast<const ObjectBox*>(lua_touserdatatagged(L, idx, kTagObject));
    if (box == nullptr) {
        luaL_errorL(L, "argument #%d: expected a C++ object", idx);
    }
    return ObjectHandle::fromBits(box->bits);
}

const ExposedType& typeOfObject(lua_State* L, ContextVm& vm, ObjectHandle self) {
    auto type = vm.binder->typeOf(self);
    if (type.failed()) {
        raise(L, type.status());
    }
    return *type.value();
}

cysigyr::AnyMutView liveObject(lua_State* L, ContextVm& vm, ObjectHandle self) {
    const auto object = vm.binder->object(self);
    if (object.failed()) {
        raise(L, object.status());
    }
    return object.value();
}

/// `self` has no member of this name for the profile (or the profile does not have its type at all).
[[noreturn]] void refuseMember(lua_State* L, ContextVm& vm, ObjectHandle self, const char* why) {
    (void)typeOfObject(L, vm, self);
    raise(L, Status(ErrorCode::PermissionDenied, why));
}

struct CollectedArgs {
    std::array<Variant, kMaxArgs> values{};
    usize count = 0;
    [[nodiscard]] std::span<const Variant> span() const noexcept { return {values.data(), count}; }
};

void collectArgs(lua_State* L, int first, CollectedArgs& out) {
    const int top = lua_gettop(L);
    if (top - first + 1 > static_cast<int>(kMaxArgs)) {
        luaL_errorL(L, "too many arguments");
    }
    for (int i = first; i <= top; ++i) {
        Result<Variant> v = toVariant(L, i);
        if (v.failed()) {
            raise(L, v.status());
        }
        out.values[out.count++] = std::move(v).value();
    }
}

// --- Static bindings --------------------------------------------------------------------------------------------
// The fast path takes only arguments of the exact simple form (a boolean for bool, an integral number in range for
// integers, ...). Anything else goes to the dynamic path, which converts and reports errors its own way: a script
// sees the same results and errors on both paths.

template <typename T>
bool readMath(lua_State* L, int idx, StaticValue& out) {
    T v;
    if (!detail::readMathValue(L, idx, v)) {
        return false;
    }
    out.set(v);
    return true;
}

bool readInteger(lua_State* L, int idx, StaticKind k, StaticValue& out) {
    if (lua_type(L, idx) != LUA_TNUMBER) {
        return false;
    }
    const double d = lua_tonumber(L, idx);
    if (std::floor(d) != d || std::abs(d) > kMaxExactInteger) {
        return false;
    }
    const auto v = static_cast<i64>(d);
    switch (k) {
    case StaticKind::I8: return v >= INT8_MIN && v <= INT8_MAX ? (out.set(v), true) : false;
    case StaticKind::I16: return v >= INT16_MIN && v <= INT16_MAX ? (out.set(v), true) : false;
    case StaticKind::I32: return v >= INT32_MIN && v <= INT32_MAX ? (out.set(v), true) : false;
    case StaticKind::I64: return out.set(v), true;
    case StaticKind::U8: return v >= 0 && v <= UINT8_MAX ? (out.set(static_cast<u64>(v)), true) : false;
    case StaticKind::U16: return v >= 0 && v <= UINT16_MAX ? (out.set(static_cast<u64>(v)), true) : false;
    case StaticKind::U32: return v >= 0 && v <= static_cast<i64>(UINT32_MAX) ? (out.set(static_cast<u64>(v)), true) : false;
    case StaticKind::U64: return v >= 0 ? (out.set(static_cast<u64>(v)), true) : false;
    default: return false;
    }
}

/// Reads the argument at `idx` for a parameter of kind `k`; false when it is not in the form the fast path takes.
bool readStatic(lua_State* L, int idx, StaticKind k, StaticValue& out) {
    switch (k) {
    case StaticKind::Bool:
        if (lua_type(L, idx) != LUA_TBOOLEAN) {
            return false;
        }
        out.set(lua_toboolean(L, idx) != 0);
        return true;
    case StaticKind::F32:
    case StaticKind::F64:
        if (lua_type(L, idx) != LUA_TNUMBER) {
            return false;
        }
        out.set(static_cast<f64>(lua_tonumber(L, idx)));
        return true;
    case StaticKind::Vec3: {
        if (lua_type(L, idx) != LUA_TVECTOR) {
            return false;
        }
        const float* v = lua_tovector(L, idx);
        out.set(cysigyr::Vec3f{v[0], v[1], v[2]});
        return true;
    }
    case StaticKind::Vec2: return readMath<cysigyr::Vec2f>(L, idx, out);
    case StaticKind::Vec4: return readMath<cysigyr::Vec4f>(L, idx, out);
    case StaticKind::Quat: return readMath<cysigyr::Quatf>(L, idx, out);
    case StaticKind::DVec3: return readMath<cysigyr::DVec3>(L, idx, out);
    case StaticKind::Void: return false;
    default: return readInteger(L, idx, k, out);
    }
}

void pushStatic(lua_State* L, StaticKind k, const StaticValue& v) {
    switch (k) {
    case StaticKind::Void: lua_pushnil(L); return;
    case StaticKind::Bool: lua_pushboolean(L, v.as<bool>() ? 1 : 0); return;
    case StaticKind::F32:
    case StaticKind::F64: lua_pushnumber(L, v.as<f64>()); return;
    case StaticKind::Vec3: {
        const auto x = v.as<cysigyr::Vec3f>();
        lua_pushvector(L, x.x, x.y, x.z);
        return;
    }
    case StaticKind::Vec2: detail::pushMathValue(L, v.as<cysigyr::Vec2f>()); return;
    case StaticKind::Vec4: detail::pushMathValue(L, v.as<cysigyr::Vec4f>()); return;
    case StaticKind::Quat: detail::pushMathValue(L, v.as<cysigyr::Quatf>()); return;
    case StaticKind::DVec3: detail::pushMathValue(L, v.as<cysigyr::DVec3>()); return;
    default:
        detail::pushInteger(L, isSignedKind(k) ? Integer64(v.as<i64>()) : Integer64(v.as<u64>()));
        return;
    }
}

/// Calls `method` through its static binding when every argument has the simple form; false otherwise (nothing
/// was called).
bool callFast(lua_State* L, ContextVm& vm, const ExposedMethod& method, const cysigyr::AnyMutView& self, int firstArg) {
    const StaticBinding& b = *method.fast;
    const int n = lua_gettop(L) - firstArg + 1;
    if (n < b.requiredCount || n > b.paramCount) {
        return false;
    }
    std::array<StaticValue, cysigyr::MethodMeta::kMaxParams> args;
    for (int i = 0; i < n; ++i) {
        if (!readStatic(L, firstArg + i, b.params[i], args[static_cast<usize>(i)])) {
            return false;
        }
    }
    StaticValue result;
    if (Status st = vm.binder->callFast(method, self, std::span<const StaticValue>(args.data(), static_cast<usize>(n)), result);
        st.failed()) {
        raise(L, st);
    }
    pushStatic(L, b.result, result);
    return true;
}

/// `self`: the object, seen as the type that declares the method. What the arguments convert to destroys nothing.
int invokeMethod(lua_State* L, ContextVm& vm, const ExposedMethod& method, const cysigyr::AnyMutView& self, int firstArg) {
    if (method.fast != nullptr && callFast(L, vm, method, self, firstArg)) {
        return 1;
    }
    CollectedArgs args;
    collectArgs(L, firstArg, args);
    Result<Variant> result = vm.binder->call(method, self, args.span());
    if (result.failed()) {
        raise(L, result.status());
    }
    pushVariant(L, result.value());
    return 1;
}

int callMethod(lua_State* L, ObjectHandle self, std::string_view name, int firstArg) {
    ContextVm& vm = vmOf(L);
    const cysigyr::AnyMutView object = liveObject(L, vm, self);
    const MemberCache::Member* member = vm.members.find(*vm.binder, object, name);
    if (member == nullptr || member->method == nullptr) {
        refuseMember(L, vm, self, "Method is not available to this script profile");
    }
    return invokeMethod(L, vm, *member->method, member->methodSelf(object), firstArg);
}

int boundMethod(lua_State* L) {
    size_t len = 0;
    const char* name = lua_tolstring(L, lua_upvalueindex(1), &len);
    return callMethod(L, checkObject(L, 1), std::string_view(name, len), 2);
}

void pushSignal(lua_State* L, ObjectHandle self, std::string_view name) {
    if (name.size() > kMaxSignalName) {
        luaL_errorL(L, "signal name too long");
    }
    auto* box = static_cast<SignalBox*>(lua_newuserdatataggedwithmetatable(L, sizeof(SignalBox), kTagSignal));
    box->objectBits = self.bits();
    std::memcpy(box->name, name.data(), name.size());
    box->name[name.size()] = '\0';
}

int objectIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ObjectHandle self = checkObject(L, 1);
    const std::string_view name = toView(L, 2);
    const cysigyr::AnyMutView object = liveObject(L, vm, self);
    const MemberCache::Member* member = vm.members.find(*vm.binder, object, name);
    if (member == nullptr) {
        refuseMember(L, vm, self, "Member is not available to this script profile");
    }
    if (const ExposedField* field = member->field) {
        const cysigyr::AnyMutView part = member->fieldSelf(object);
        if (field->fastGet != nullptr) {
            StaticValue result;
            if (Status st = vm.binder->getFast(*field, part, result); st.failed()) {
                raise(L, st);
            }
            pushStatic(L, field->fastGet->result, result);
            return 1;
        }
        Result<Variant> value = vm.binder->get(*field, part);
        if (value.failed()) {
            raise(L, value.status());
        }
        pushVariant(L, value.value());
        return 1;
    }
    if (member->method != nullptr) {
        lua_pushvalue(L, 2);
        lua_pushcclosure(L, &boundMethod, "method", 1);
        return 1;
    }
    pushSignal(L, self, name);
    return 1;
}

int objectNewIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ObjectHandle self = checkObject(L, 1);
    const std::string_view name = toView(L, 2);
    const cysigyr::AnyMutView object = liveObject(L, vm, self);
    const MemberCache::Member* member = vm.members.find(*vm.binder, object, name);
    if (member == nullptr || member->field == nullptr) {
        refuseMember(L, vm, self, "Field is not available to this script profile");
    }
    const ExposedField* field = member->field;
    const cysigyr::AnyMutView part = member->fieldSelf(object);
    StaticValue fast;
    if (field->fastSet != nullptr && readStatic(L, 3, field->fastSet->params[0], fast)) {
        if (Status st = vm.binder->setFast(*field, part, fast); st.failed()) {
            raise(L, st);
        }
        return 0;
    }
    Result<Variant> value = toVariant(L, 3);
    if (value.failed()) {
        raise(L, value.status());
    }
    if (Status st = vm.binder->set(*field, part, value.value()); st.failed()) {
        raise(L, st);
    }
    return 0;
}

int objectNamecall(lua_State* L) {
    const char* name = lua_namecallatom(L, nullptr);
    if (name == nullptr) {
        luaL_errorL(L, "method call without a name");
    }
    return callMethod(L, checkObject(L, 1), name, 2);
}

int objectToString(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ObjectHandle self = checkObject(L, 1);
    auto type = vm.binder->typeOf(self);
    std::string text = type.ok() ? std::string(type.value()->scriptName) : std::string("object");
    text += type.ok() ? "#" : " (destroyed) #";
    text += std::to_string(self.index);
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

// --- Signals ------------------------------------------------------------------------------------------------------

int signalNamecall(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const auto* box = static_cast<const SignalBox*>(lua_touserdatatagged(L, 1, kTagSignal));
    const char* method = lua_namecallatom(L, nullptr);
    if (box == nullptr || method == nullptr) {
        luaL_errorL(L, "expected signal:connect(fn) or signal:disconnect(id)");
    }
    const ObjectHandle self = ObjectHandle::fromBits(box->objectBits);
    const std::string_view signal(box->name);
    const ExposedType& type = typeOfObject(L, vm, self);
    if (std::strcmp(method, "connect") == 0) {
        luaL_checktype(L, 2, LUA_TFUNCTION);
        if (vm.current == nullptr) {
            raise(L, Status(ErrorCode::InvalidState, "No script owns this connection"));
        }
        Result<Variant> fn = toVariant(L, 2);
        if (fn.failed()) {
            raise(L, fn.status());
        }
        auto callable = fn.value().extract<ScriptCallable>();
        if (callable.failed()) {
            raise(L, callable.status());
        }
        const ModuleId owner = CallableTracker::ownerOf(vm.runtime->runtimeName(), vm.current->handle);
        auto id = vm.current->connections.connect(*vm.binder, type, signal, self, std::move(callable).value(), owner);
        if (id.failed()) {
            raise(L, id.status());
        }
        lua_pushnumber(L, static_cast<double>(id.value()));
        return 1;
    }
    if (std::strcmp(method, "disconnect") == 0) {
        const auto id = static_cast<cysigyr::SignalConnectionId>(identifierOf(luaL_checknumber(L, 2)));
        if (vm.current == nullptr) {
            raise(L, Status(ErrorCode::InvalidState, "No script owns this connection"));
        }
        if (Status st = vm.current->connections.disconnect(*vm.binder, type, signal, self, id); st.failed()) {
            raise(L, st);
        }
        return 0;
    }
    luaL_errorL(L, "unknown signal method '%s'", method);
}

// --- Types --------------------------------------------------------------------------------------------------------

const ExposedType& typeOfProxy(lua_State* L, ContextVm& vm, int idx) {
    const auto* box = static_cast<const TypeBox*>(lua_touserdatatagged(L, idx, kTagType));
    if (box == nullptr) {
        luaL_errorL(L, "expected a type");
    }
    const ExposedType* type = vm.binder->surface().findType(TypeId::fromValue(box->typeId));
    if (type == nullptr) {
        raise(L, Status(ErrorCode::PermissionDenied, "Type is not available to this script profile"));
    }
    return *type;
}

int constructTrampoline(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ExposedType& type = typeOfProxy(L, vm, lua_upvalueindex(1));
    Result<ObjectHandle> made = vm.binder->construct(type);
    if (made.failed()) {
        raise(L, made.status());
    }
    pushObject(L, vm, made.value());
    return 1;
}

int staticTrampoline(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ExposedType& type = typeOfProxy(L, vm, lua_upvalueindex(1));
    size_t len = 0;
    const char* name = lua_tolstring(L, lua_upvalueindex(2), &len);
    const ExposedMethod* method = vm.binder->surface().findMethod(type, std::string_view(name, len));
    if (method == nullptr) {
        raise(L, Status(ErrorCode::PermissionDenied, "Method is not available to this script profile"));
    }
    // Type.method(obj, ...) also calls an instance method.
    if (method->isStatic) {
        return invokeMethod(L, vm, *method, cysigyr::AnyMutView{}, 1);
    }
    const auto self = vm.binder->objectFor(*method, checkObject(L, 1));
    if (self.failed()) {
        raise(L, self.status());
    }
    return invokeMethod(L, vm, *method, self.value(), 2);
}

int typeIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ExposedType& type = typeOfProxy(L, vm, 1);
    const std::string_view name = toView(L, 2);
    if (vm.binder->surface().findMethod(type, name) != nullptr) {
        lua_pushvalue(L, 1);
        lua_pushvalue(L, 2);
        lua_pushcclosure(L, &staticTrampoline, "static", 2);
        return 1;
    }
    if (name == "new") {
        if (!type.isConstructible) {
            raise(L, Status(ErrorCode::NotSupported, "Type cannot be constructed by scripts"));
        }
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, &constructTrampoline, "new", 1);
        return 1;
    }
    raise(L, Status(ErrorCode::PermissionDenied, "Member is not available to this script profile"));
}

int typeToString(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ExposedType& type = typeOfProxy(L, vm, 1);
    lua_pushlstring(L, type.scriptName.data(), type.scriptName.size());
    return 1;
}

int enumIndex(lua_State* L) {
    const char* key = lua_tostring(L, 2);
    luaL_errorL(L, "unknown enum value '%s'", key != nullptr ? key : "?");
}

/// Pushes the table of an exposed enum ({Name = value}, read-only), cached by script name. The cached table is
/// reused while it was built from the same enum (its metatable keeps the enum's TypeId).
void pushEnum(lua_State* L, ContextVm& vm, const ExposedEnum& exposed) {
    const cysigyr::EnumMeta& meta = *exposed.meta;
    const u64 id = meta.id.value();
    lua_getref(L, vm.typeCacheRef);
    lua_pushlstring(L, exposed.scriptName.data(), exposed.scriptName.size());
    lua_rawget(L, -2);
    if (lua_istable(L, -1) && lua_getmetatable(L, -1) != 0) {
        lua_getfield(L, -1, "__enumid");
        size_t len = 0;
        const char* cached = lua_tolstring(L, -1, &len);
        const bool same = cached != nullptr && len == sizeof(id) && std::memcmp(cached, &id, sizeof(id)) == 0;
        lua_pop(L, 2);
        if (same) {
            lua_remove(L, -2);
            return;
        }
    }
    lua_pop(L, 1);
    lua_createtable(L, 0, static_cast<int>(meta.entries.size()));
    for (const cysigyr::EnumEntry& entry : meta.entries) {
        const std::string_view entryName = entry.name;
        lua_pushlstring(L, entryName.data(), entryName.size());
        detail::pushInteger(L, Integer64(entry.value));
        lua_rawset(L, -3);
    }
    lua_newtable(L);
    lua_pushcfunction(L, &enumIndex, "enum");
    lua_setfield(L, -2, "__index");
    lua_pushlstring(L, reinterpret_cast<const char*>(&id), sizeof(id));
    lua_setfield(L, -2, "__enumid");
    lua_pushstring(L, "Enum");
    lua_setfield(L, -2, "__type");
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setreadonly(L, -1, 1);
    lua_setmetatable(L, -2);
    lua_setreadonly(L, -1, 1);
    lua_pushlstring(L, exposed.scriptName.data(), exposed.scriptName.size());
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_remove(L, -2);
}

/// __index of the VM's globals: the types and enums of the profile, by script name, created on first use.
int globalIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    if (lua_type(L, 2) != LUA_TSTRING) {
        lua_pushnil(L);
        return 1;
    }
    const std::string_view name = toView(L, 2);
    const ExposedType* type = vm.binder->surface().findType(name);
    if (type == nullptr) {
        if (const ExposedEnum* exposed = vm.binder->surface().findEnum(name)) {
            pushEnum(L, vm, *exposed);
            return 1;
        }
        lua_pushnil(L);
        return 1;
    }
    lua_getref(L, vm.typeCacheRef);
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    if (const auto* cached = static_cast<const TypeBox*>(lua_touserdatatagged(L, -1, kTagType));
        cached != nullptr && cached->typeId == type->typeId().value()) {
        return 1;
    }
    lua_pop(L, 1);
    auto* box = static_cast<TypeBox*>(lua_newuserdatataggedwithmetatable(L, sizeof(TypeBox), kTagType));
    box->typeId = type->typeId().value();
    lua_pushvalue(L, 2);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    return 1;
}

// --- Values -------------------------------------------------------------------------------------------------------

int callCallable(lua_State* L) {
    const auto* callable = static_cast<const ScriptCallable*>(lua_touserdatatagged(L, lua_upvalueindex(1), kTagCallable));
    CollectedArgs args;
    collectArgs(L, 1, args);
    Result<Variant> result = callable->call(args.span());
    if (result.failed()) {
        raise(L, result.status());
    }
    pushVariant(L, result.value());
    return 1;
}

void pushVariant(lua_State* L, const Variant& value) {
    using K = cysigyr::VariantKind;
    switch (value.kind()) {
    case K::Void:
        lua_pushnil(L);
        return;
    case K::Bool:
        lua_pushboolean(L, value.asBool().value_or(false) ? 1 : 0);
        return;
    case K::I64:
    case K::U64:
    case K::Enum:
        detail::pushInteger(L, Integer64::of(value).value_or(Integer64(i64{0})));
        return;
    case K::I8:
    case K::I16:
    case K::I32:
    case K::U8:
    case K::U16:
    case K::U32:
    case K::F32:
    case K::F64:
        lua_pushnumber(L, value.asF64().value_or(0.0));
        return;
    case K::StringView:
    case K::OwnedString: {
        const std::string_view text = value.asStringView().value_or(std::string_view{});
        lua_pushlstring(L, text.data(), text.size());
        return;
    }
    case K::Vec3f: {
        const cysigyr::Vec3f v = value.tryGet<cysigyr::Vec3f>().value_or(cysigyr::Vec3f{});
        lua_pushvector(L, v.x, v.y, v.z);
        return;
    }
    case K::Vec2f:
    case K::Vec4f:
    case K::Quatf:
    case K::DVec3:
        (void)detail::pushMath(L, value);
        return;
    case K::Name: {
        const std::string_view text = value.tryGet<cysokl::Name>().value_or(cysokl::Name{}).view();
        lua_pushlstring(L, text.data(), text.size());
        return;
    }
    case K::TypedPtr:
    case K::ConstTypedPtr: {
        ContextVm& vm = vmOf(L);
        Result<Binder::Wrapped> wrapped = vm.binder->wrapResult(value, Ownership::Engine);
        if (wrapped.failed()) {
            raise(L, wrapped.status());
        }
        if (!wrapped.value().handle.isValid()) {
            lua_pushnil(L);
            return;
        }
        pushObject(L, vm, wrapped.value().handle);
        return;
    }
    case K::Callable: {
        const std::optional<ScriptCallable> callable = value.tryGet<ScriptCallable>();
        if (!callable || callable->isNull()) {
            lua_pushnil(L);
            return;
        }
        void* memory = lua_newuserdatataggedwithmetatable(L, sizeof(ScriptCallable), kTagCallable);
        ::new (memory) ScriptCallable(*callable);
        lua_pushcclosure(L, &callCallable, "callable", 1);
        return;
    }
    default:
        break;
    }
    raise(L, Status(ErrorCode::NotSupported, "This C++ value cannot cross to Luau yet"));
}

Result<Variant> functionToCallable(lua_State* L, int idx) {
    ContextVm& vm = vmOf(L);
    if (vm.current == nullptr) {
        return Status(ErrorCode::InvalidState, "No script owns this function");
    }
    lua_pushvalue(L, idx);
    const int ref = lua_ref(L, -1);
    lua_pop(L, 1);
    auto* target = new LuaFunctionTarget{vm.anchor, vm.current->link.ref(), ref};
    CY_TRY_ASSIGN(ScriptCallable callable, vm.runtime->tracker().make(vm.current->handle, kLuaFunctionOps, target));
    return Variant(std::move(callable));
}

Result<Variant> toVariant(lua_State* L, int idx) {
    ContextVm& vm = vmOf(L);
    switch (lua_type(L, idx)) {
    case LUA_TNONE:
    case LUA_TNIL:
        return Variant();
    case LUA_TBOOLEAN:
        return Variant(lua_toboolean(L, idx) != 0);
    case LUA_TNUMBER: {
        const double d = lua_tonumber(L, idx);
        if (std::floor(d) == d && std::abs(d) <= kMaxExactInteger) {
            return Variant(static_cast<i64>(d));
        }
        return Variant(d);
    }
    case LUA_TSTRING: {
        size_t len = 0;
        const char* s = lua_tolstring(L, idx, &len);
        return Variant::fromOwnedString(std::string_view(s, len));
    }
    case LUA_TVECTOR: {
        const float* v = lua_tovector(L, idx);
        return Variant(cysigyr::Vec3f{v[0], v[1], v[2]});
    }
    case LUA_TLIGHTUSERDATA:
        if (const std::optional<Integer64> large = detail::toInt64(L, idx)) {
            return large->variant();
        }
        break;
    case LUA_TUSERDATA:
        if (const auto* box = static_cast<const ObjectBox*>(lua_touserdatatagged(L, idx, kTagObject))) {
            return vm.binder->objectArg(ObjectHandle::fromBits(box->bits));
        }
        if (std::optional<Variant> math = detail::toMath(L, idx)) {
            return std::move(*math);
        }
        break;
    case LUA_TFUNCTION:
        if (lua_tocfunction(L, idx) == &callCallable) {
            // A C++ callable that went through Luau comes back as itself.
            lua_getupvalue(L, idx, 1);
            const auto* callable = static_cast<const ScriptCallable*>(lua_touserdatatagged(L, -1, kTagCallable));
            Variant out = callable != nullptr ? Variant(*callable) : Variant();
            lua_pop(L, 1);
            return out;
        }
        return functionToCallable(L, idx);
    default:
        break;
    }
    return Status(ErrorCode::InvalidArgument, "This Luau value cannot be passed to C++");
}

void pushArgs(lua_State* L, cysokl::Span<const Variant> args) {
    luaL_checkstack(L, static_cast<int>(args.size()) + 2, "too many arguments");
    for (const Variant& v : args) {
        pushVariant(L, v);
    }
}

// --- Protected entry points (run through lua_cpcall) ---------------------------------------------------------------

struct VmSetup {
    ContextVm* vm = nullptr;
};

void setField(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setfield(L, -2, name);
}

void lockMetatable(lua_State* L) {
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setreadonly(L, -1, 1);
}

int setupTrampoline(lua_State* L) {
    ContextVm& vm = *static_cast<VmSetup*>(lua_tolightuserdata(L, 1))->vm;
    luaL_openlibs(L);
    // The library draws its seed from the clock and an address: two runs of a game would give two worlds. Every context
    // starts from the same one, like LuaJIT; a script that wants another calls math.randomseed.
    lua_getglobal(L, "math");
    lua_getfield(L, -1, "randomseed");
    lua_pushinteger(L, 0);
    lua_call(L, 1, 0);
    lua_pop(L, 1);
    detail::openMath(L);
    detail::openInt64(L);

    lua_newtable(L);
    setField(L, "__index", &objectIndex);
    setField(L, "__newindex", &objectNewIndex);
    setField(L, "__namecall", &objectNamecall);
    setField(L, "__tostring", &objectToString);
    lua_pushstring(L, "Object");
    lua_setfield(L, -2, "__type");
    lockMetatable(L);
    lua_setuserdatametatable(L, kTagObject);
    lua_setuserdatadtor(L, kTagObject, &objectDtor);

    lua_newtable(L);
    setField(L, "__index", &typeIndex);
    setField(L, "__tostring", &typeToString);
    lua_pushstring(L, "Type");
    lua_setfield(L, -2, "__type");
    lockMetatable(L);
    lua_setuserdatametatable(L, kTagType);

    lua_newtable(L);
    setField(L, "__namecall", &signalNamecall);
    lua_pushstring(L, "Signal");
    lua_setfield(L, -2, "__type");
    lockMetatable(L);
    lua_setuserdatametatable(L, kTagSignal);

    lua_newtable(L);
    lockMetatable(L);
    lua_setuserdatametatable(L, kTagCallable);
    lua_setuserdatadtor(L, kTagCallable, &callableDtor);

    // One userdata per object: weak cache handle -> userdata.
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    vm.objectCacheRef = lua_ref(L, -1);
    lua_pop(L, 1);

    lua_newtable(L);
    vm.typeCacheRef = lua_ref(L, -1);
    lua_pop(L, 1);

    // The profile's types, resolved by name behind the builtins.
    lua_newtable(L);
    setField(L, "__index", &globalIndex);
    lockMetatable(L);
    lua_setmetatable(L, LUA_GLOBALSINDEX);

    luaL_sandbox(L);
    return 0;
}

struct ThreadMake {
    lua_State* thread = nullptr;
    int ref = LUA_NOREF;
};

int makeThreadTrampoline(lua_State* L) {
    auto* make = static_cast<ThreadMake*>(lua_tolightuserdata(L, 1));
    lua_State* thread = lua_newthread(L);
    luaL_sandboxthread(thread);
    make->ref = lua_ref(L, -1);
    make->thread = thread;
    return 0;
}

struct ChunkRun {
    LuauScript* script = nullptr;
    const std::string* bytecode = nullptr;
    std::string chunkname;
};

int chunkTrampoline(lua_State* L) {
    auto* run = static_cast<ChunkRun*>(lua_tolightuserdata(L, 1));
    if (luau_load(L, run->chunkname.c_str(), run->bytecode->data(), run->bytecode->size(), 0) != 0) {
        lua_error(L);
    }
    lua_call(L, 0, 1);
    if (lua_istable(L, -1)) {
        run->script->exportsRef = lua_ref(L, -1);
    }
    return 0;
}

struct ExportCall {
    LuauScript* script = nullptr;
    std::string_view name;
    cysokl::Span<const Variant> args;
    Result<Variant> out = Variant();
    bool missing = false;
};

int exportTrampoline(lua_State* L) {
    auto* call = static_cast<ExportCall*>(lua_tolightuserdata(L, 1));
    lua_pushlstring(L, call->name.data(), call->name.size());
    if (call->script->exportsRef != LUA_NOREF) {
        lua_getref(L, call->script->exportsRef);
        lua_insert(L, -2);
        lua_rawget(L, -2);
    } else {
        lua_gettable(L, LUA_GLOBALSINDEX);
    }
    if (!lua_isfunction(L, -1)) {
        call->missing = true;
        return 0;
    }
    pushArgs(L, call->args);
    lua_call(L, static_cast<int>(call->args.size()), 1);
    call->out = toVariant(L, -1);
    return 0;
}

struct FunctionCall {
    int ref = LUA_NOREF;
    cysokl::Span<const Variant> args;
    Result<Variant> out = Variant();
};

int functionTrampoline(lua_State* L) {
    auto* call = static_cast<FunctionCall*>(lua_tolightuserdata(L, 1));
    lua_getref(L, call->ref);
    pushArgs(L, call->args);
    lua_call(L, static_cast<int>(call->args.size()), 1);
    call->out = toVariant(L, -1);
    return 0;
}

// --- LuauRuntime members that need the Luau side ------------------------------------------------------------------

Result<ContextVm*> LuauRuntime::contextVm(ScriptContextId context) {
    if (const auto it = vms_.find(context); it != vms_.end()) {
        return it->second.get();
    }
    CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, context));
    auto vm = std::make_unique<ContextVm>();
    vm->runtime = this;
    vm->context = context;
    vm->limits = limitsFor(context);
    vm->binder.emplace(std::move(binder));
    lua_State* L = lua_newstate(&vmAlloc, vm.get());
    if (L == nullptr) {
        return Status(ErrorCode::OutOfMemory, "Could not create a Luau VM");
    }
    lua_callbacks(L)->userdata = vm.get();
    vm->work = lua_workcounter(L);
    lua_callbacks(L)->interrupt = &vmInterrupt;
    lua_callbacks(L)->debugstep = &vmDebugStep;
    VmSetup setup{vm.get()};
    if (lua_cpcall(L, &setupTrampoline, &setup) != 0) {
        lua_close(L);
        return Status(ErrorCode::Internal, "Could not set up a Luau VM");
    }
    vm->L = L; // the memory quota applies from here
    ContextVm* raw = vm.get();
    vms_.emplace(context, std::move(vm));
    return raw;
}

Status LuauRuntime::start(ContextVm& vm, LuauScript& script, const std::string& bytecode) {
    Entry entry(*this, vm, script);
    ThreadMake make{};
    if (const int st = lua_cpcall(vm.L, &makeThreadTrampoline, &make); st != 0) {
        return failure(vm, vm.L, st, script.path);
    }
    script.thread = make.thread;
    script.threadRef = make.ref;
    entry.arm(script.thread);
    ChunkRun run{&script, &bytecode, "@" + script.path};
    if (const int st = lua_cpcall(script.thread, &chunkTrampoline, &run); st != 0) {
        return failure(vm, script.thread, st, script.path);
    }
    if (vm.spent) {
        return outOfBudget();
    }
    return Status::success();
}

Result<Variant> LuauRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                          cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    LuauScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown Luau script");
    }
    if (script->thread == nullptr) {
        return Status(ErrorCode::InvalidState, "The Luau script did not load");
    }
    ContextVm& vm = *script->vm;
    const trace::CallScope traced(trace_.site(exportName, script->path));
    Entry entry(*this, vm, *script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    ExportCall call{};
    call.script = script;
    call.name = exportName;
    call.args = args;
    entry.arm(script->thread);
    if (const int st = lua_cpcall(script->thread, &exportTrampoline, &call); st != 0) {
        return failure(vm, script->thread, st, script->path);
    }
    if (call.missing) {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    if (vm.spent) {
        return outOfBudget(); // it caught the error and ended before the next one: what it returns means nothing
    }
    return std::move(call.out);
}

Result<Variant> LuauRuntime::callFunction(LuauScript& script, const LuaFunctionTarget& target,
                                          cysokl::Span<const Variant> args) {
    ContextVm& vm = *script.vm;
    if (script.thread == nullptr || vm.L == nullptr) {
        return Status(ErrorCode::InvalidState, "The Luau script of this function is gone");
    }
    const trace::CallScope traced(trace_.site("function", script.path));
    Entry entry(*this, vm, script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    FunctionCall call{};
    call.ref = target.ref;
    call.args = args;
    entry.arm(script.thread);
    if (const int st = lua_cpcall(script.thread, &functionTrampoline, &call); st != 0) {
        return failure(vm, script.thread, st, script.path);
    }
    if (vm.spent) {
        return outOfBudget();
    }
    return std::move(call.out);
}

// --- Debugging ----------------------------------------------------------------------------------------------------

void vmDebugStep(lua_State* L, lua_Debug* ar) {
    ContextVm& vm = vmOf(L);
    if (vm.depth != 0 && vm.runtime->debug().armed()) {
        vm.runtime->debugAt(L, ar->currentline);
    }
}

std::string_view pathOf(const lua_Debug& ar) {
    std::string_view source = ar.source != nullptr ? std::string_view(ar.source) : std::string_view();
    if (source.starts_with('@') || source.starts_with('=')) {
        source.remove_prefix(1);
    }
    return source;
}

std::string formatNumber(double d) { return numberText(d, 14); }

void LuauRuntime::debugAt(lua_State* L, int line) {
    ContextVm& vm = vmOf(L);
    if (line <= 0 || vm.stopped != nullptr) {
        return;
    }
    const u32 depth = static_cast<u32>(lua_stackdepth(L));
    if (L == vm.lastThread && line == vm.lastLine && depth == vm.lastDepth) {
        return; // the same line: one check per line, not per instruction
    }
    vm.lastThread = L;
    vm.lastLine = line;
    vm.lastDepth = depth;
    lua_Debug info{};
    if (lua_getinfo(L, 0, "s", &info) == 0) {
        return;
    }
    const cysigyr::ScriptThreadId thread = DebugAdapter::currentThread();
    const DebugLocation where{pathOf(info), static_cast<u32>(line), {}, depth};
    const std::optional<DebugStop> why = debug_.check(thread, where);
    if (!why) {
        return;
    }
    vm.stopped = L;
    vm.stopLevels.clear();
    {
        std::scoped_lock stop(stopMutex_);
        stoppedVms_[thread] = &vm;
    }
    const auto parkedAt = Clock::now();
    const cysigyr::ScriptDebugAction action = debug_.stop(thread, where, *why, [&] {
        std::vector<cysigyr::ScriptStackFrame> frames;
        for (int level = 0;; ++level) {
            lua_Debug ar{};
            if (lua_getinfo(L, level, "sln", &ar) == 0) {
                break;
            }
            if (ar.what != nullptr && std::strcmp(ar.what, "C") == 0) {
                continue; // the host's trampolines and C functions
            }
            cysigyr::ScriptStackFrame f{};
            f.functionName = ar.name != nullptr ? ar.name
                             : (ar.what != nullptr && std::strcmp(ar.what, "main") == 0) ? "main chunk"
                                                                                          : "anonymous function";
            f.virtualPath = std::string(pathOf(ar));
            f.line = ar.currentline > 0 ? static_cast<u32>(ar.currentline) : 0u;
            frames.push_back(std::move(f));
            vm.stopLevels.push_back(level);
        }
        return frames;
    });
    vm.clock.pause(Clock::now() - parkedAt); // time stopped in the debugger is not the script's
    {
        std::scoped_lock stop(stopMutex_);
        stoppedVms_.erase(thread);
    }
    for (const int ref : vm.stopRefs) {
        lua_unref(L, ref);
    }
    vm.stopRefs.clear();
    vm.stopped = nullptr;
    if (action == cysigyr::ScriptDebugAction::Abort) {
        raise(L, Status(ErrorCode::Cancelled, "Luau script aborted by the debugger"));
    }
}

/// The value on top of `vm.stopped`'s stack as a debugger shows it (popped); a table gets a reference to expand it.
void LuauRuntime::describeTop(ContextVm& vm, cysigyr::ScriptThreadId thread, cysigyr::ScriptDebugVariable& v) {
    lua_State* L = vm.stopped;
    const int type = lua_type(L, -1);
    v.typeName = lua_typename(L, type);
    switch (type) {
    case LUA_TNIL:
        v.value = "nil";
        break;
    case LUA_TBOOLEAN:
        v.value = lua_toboolean(L, -1) != 0 ? "true" : "false";
        break;
    case LUA_TNUMBER:
        v.value = formatNumber(lua_tonumber(L, -1));
        break;
    case LUA_TSTRING: {
        size_t len = 0;
        const char* text = lua_tolstring(L, -1, &len);
        v.value = "\"" + std::string(text, std::min<size_t>(len, 256)) + (len > 256 ? "...\"" : "\"");
        break;
    }
    case LUA_TVECTOR: {
        const float* x = lua_tovector(L, -1);
        v.value = "vector(" + formatNumber(x[0]) + ", " + formatNumber(x[1]) + ", " + formatNumber(x[2]) + ")";
        break;
    }
    case LUA_TLIGHTUSERDATA:
        if (const std::optional<Integer64> large = detail::toInt64(L, -1)) {
            v.typeName = "Int64";
            v.value = large->text();
        }
        break;
    case LUA_TTABLE: {
        v.value = "table";
        const int ref = lua_ref(L, -1);
        vm.stopRefs.push_back(ref);
        v.variablesReference = debug_.addReference(DebugReference{thread, 4, static_cast<u64>(ref), {}});
        break;
    }
    case LUA_TUSERDATA:
        if (const auto* box = static_cast<const ObjectBox*>(lua_touserdatatagged(L, -1, kTagObject))) {
            const auto t = vm.binder->typeOf(ObjectHandle::fromBits(box->bits));
            v.typeName = t.ok() ? std::string(t.value()->scriptName) : std::string("object");
            v.value = v.typeName + " #" + std::to_string(box->bits);
        } else {
            v.value = "userdata";
        }
        break;
    default:
        v.value = v.typeName;
        break;
    }
    lua_pop(L, 1);
}

/// 1 = locals of a frame, 2 = its upvalues, 3 = the script's globals, 4 = a table. On the stopped thread.
void LuauRuntime::inspect(ContextVm& vm, cysigyr::ScriptThreadId thread, u64 kind, u64 arg,
                          std::vector<cysigyr::ScriptDebugVariable>& out) {
    lua_State* L = vm.stopped;
    const auto add = [&](std::string name) {
        cysigyr::ScriptDebugVariable v{};
        v.name = std::move(name);
        describeTop(vm, thread, v);
        out.push_back(std::move(v));
    };
    const auto table = [&] { // the table on top: its entries, then popped
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            std::string key;
            if (lua_type(L, -2) == LUA_TSTRING) {
                key = lua_tostring(L, -2);
            } else if (lua_type(L, -2) == LUA_TNUMBER) {
                key = "[" + formatNumber(lua_tonumber(L, -2)) + "]";
            } else {
                key = std::string("[") + lua_typename(L, lua_type(L, -2)) + "]";
            }
            add(std::move(key)); // pops the value, keeps the key for lua_next
        }
        lua_pop(L, 1);
    };
    if (kind == 1 || kind == 2) {
        if (arg >= vm.stopLevels.size()) {
            return;
        }
        const int level = vm.stopLevels[arg];
        if (kind == 1) {
            for (int n = 1;; ++n) {
                const char* name = lua_getlocal(L, level, n);
                if (name == nullptr) {
                    break;
                }
                if (name[0] == '(') {
                    lua_pop(L, 1); // a temporary
                    continue;
                }
                add(name);
            }
        } else {
            lua_Debug ar{};
            if (lua_getinfo(L, level, "f", &ar) == 0) {
                return;
            }
            for (int n = 1;; ++n) {
                const char* name = lua_getupvalue(L, -1, n);
                if (name == nullptr) {
                    break;
                }
                add(name[0] != '\0' ? name : "?");
            }
            lua_pop(L, 1);
        }
    } else if (kind == 3) {
        lua_pushvalue(L, LUA_GLOBALSINDEX);
        table();
    } else if (kind == 4) {
        lua_getref(L, static_cast<int>(arg));
        if (lua_istable(L, -1)) {
            table();
        } else {
            lua_pop(L, 1);
        }
    }
}

Result<std::vector<cysigyr::ScriptDebugScope>> LuauRuntime::scopes(u64 frameId) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    std::vector<cysigyr::ScriptDebugScope> out;
    static constexpr std::pair<u64, std::string_view> kinds[] = {{1, "Locals"}, {2, "Upvalues"}, {3, "Globals"}};
    for (const auto& [kind, name] : kinds) {
        cysigyr::ScriptDebugScope scope{};
        scope.name = std::string(name);
        scope.variablesReference = debug_.addReference(DebugReference{frame.first, kind, frame.second, {}});
        out.push_back(std::move(scope));
    }
    return out;
}

Result<std::vector<cysigyr::ScriptDebugVariable>> LuauRuntime::variables(u64 variablesReference, u32 start, u32 count) {
    const std::optional<DebugReference> ref = debug_.reference(variablesReference);
    if (!ref) {
        return Status(ErrorCode::NotFound, "Unknown variables reference (the thread resumed)");
    }
    std::vector<cysigyr::ScriptDebugVariable> all;
    CY_TRY(debug_.runOnStopped(ref->thread, [&] {
        if (ContextVm* vm = stoppedVm(ref->thread); vm != nullptr && vm->stopped != nullptr) {
            inspect(*vm, ref->thread, ref->a, ref->b, all);
        }
    }));
    std::vector<cysigyr::ScriptDebugVariable> out;
    for (usize i = start; i < all.size() && (count == 0 || out.size() < count); ++i) {
        out.push_back(std::move(all[i]));
    }
    return out;
}

Result<cysigyr::ScriptDebugVariable> LuauRuntime::evaluate(u64 frameId, std::string_view expression) {
    CY_TRY_ASSIGN(const auto frame, debug_.frame(frameId));
    // A name, then fields of tables: "player.stats.hp". No code runs: an expression cannot change the script.
    std::vector<std::string> path;
    for (usize start = 0;;) {
        const usize dot = expression.find('.', start);
        path.emplace_back(expression.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start));
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    for (const std::string& part : path) {
        if (part.empty()) {
            return Status(ErrorCode::InvalidArgument, "Luau evaluates names and fields only ('a.b.c')");
        }
    }
    std::optional<cysigyr::ScriptDebugVariable> found;
    CY_TRY(debug_.runOnStopped(frame.first, [&] {
        ContextVm* vm = stoppedVm(frame.first);
        if (vm == nullptr || vm->stopped == nullptr || frame.second >= vm->stopLevels.size()) {
            return;
        }
        lua_State* L = vm->stopped;
        const int level = vm->stopLevels[frame.second];
        const int top = lua_gettop(L);
        bool have = false;
        for (int n = 1;; ++n) { // the innermost local of that name
            const char* name = lua_getlocal(L, level, n);
            if (name == nullptr) {
                break;
            }
            if (path[0] == name) {
                if (have) {
                    lua_remove(L, -2);
                }
                have = true;
            } else {
                lua_pop(L, 1);
            }
        }
        if (!have) {
            lua_Debug ar{};
            if (lua_getinfo(L, level, "f", &ar) != 0) {
                for (int n = 1;; ++n) {
                    const char* name = lua_getupvalue(L, -1, n);
                    if (name == nullptr) {
                        break;
                    }
                    if (path[0] == name) {
                        lua_remove(L, -2);
                        have = true;
                        break;
                    }
                    lua_pop(L, 1);
                }
                if (!have) {
                    lua_pop(L, 1);
                }
            }
        }
        if (!have) {
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            lua_pushlstring(L, path[0].data(), path[0].size());
            lua_rawget(L, -2);
            lua_remove(L, -2);
            have = !lua_isnil(L, -1);
        }
        for (usize i = 1; have && i < path.size(); ++i) {
            if (!lua_istable(L, -1)) {
                have = false;
                break;
            }
            lua_pushlstring(L, path[i].data(), path[i].size());
            lua_rawget(L, -2);
            lua_remove(L, -2);
        }
        if (have) {
            cysigyr::ScriptDebugVariable v{};
            v.name = std::string(expression);
            describeTop(*vm, frame.first, v);
            found = std::move(v);
        }
        lua_settop(L, top);
    }));
    if (!found) {
        return Status(ErrorCode::NotFound, "No local, upvalue or global of that name in this frame");
    }
    return *found;
}

Result<Variant> callLuaFunction(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const LuaFunctionTarget*>(target);
    try {
        return t->script.use("The Luau script of this function is gone", [&](LuauScript& script) {
            return script.vm->runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "Luau function call failed");
    }
}

} // namespace

std::unique_ptr<IBrydRuntime> createLuauRuntime(const LuauRuntimeOptions& options) {
    return std::make_unique<LuauRuntime>(options);
}

} // namespace cybryd::luau
