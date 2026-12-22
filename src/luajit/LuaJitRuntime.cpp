// CyBryd - luajit/LuaJitRuntime.cpp
// The LuaJIT runtime. See LuaJitRuntime.h for the execution model and LuaJitCommon.h for the error model.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/luajit/LuaJitRuntime.h"

#include "LuaJitCommon.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/BudgetClock.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/MemberCache.h"
#include "cybryd/sdk/ScriptError.h"
#include "cybryd/sdk/ScriptLink.h"
#include "cybryd/sdk/Trace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cybryd::luajit {
namespace {

using Clock = std::chrono::steady_clock;
using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using detail::Kind;
using detail::guarded;
using detail::throwError;

constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;
constexpr usize kMaxSignalName = 63;
constexpr double kMaxExactInteger = 9007199254740992.0; // 2^53

class LuaJitRuntime;
struct ContextVm;
struct LuaScript;

/// Shared between a VM and the Lua functions it handed to C++: tells them whether the VM still exists, and
/// collects the registry references to drop (a callable may die on any thread, the VM is touched under the lock).
struct Anchor {
    std::mutex mutex;
    bool alive = true;
    std::vector<int> pendingUnrefs;
};

struct LuaFunctionTarget {
    std::shared_ptr<Anchor> anchor;
    ScriptLink<LuaScript>::Ref script;
    int ref = LUA_NOREF;
};

/// One version of a script: a hot reload makes a new one.
struct LuaScript {
    explicit LuaScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextVm* vm = nullptr;
    int envRef = LUA_NOREF;     ///< the script's global table
    int exportsRef = LUA_NOREF; ///< the table the chunk returned, if any
    bool loaded = false;
    ConnectionList connections;
    bool reloading = false; ///< its next version is starting
    u32 running = 0;        ///< calls from C++ into it in progress
    std::unique_ptr<LuaScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<LuaScript> link; ///< how the functions it gave C++ reach it
};

/// One VM per execution context.
struct ContextVm {
    LuaJitRuntime* runtime = nullptr;
    ScriptContextId context = kDefaultContext;
    lua_State* L = nullptr;
    std::optional<Binder> binder;
    MemberCache members;
    cysigyr::ScriptLimits limits{};
    bool budgeted = false; ///< a count hook checks the budgets
    usize memoryUsed = 0;
    lua_Alloc innerAlloc = nullptr; ///< LuaJIT's own allocator, under the quota (see vmAlloc)
    void* innerUd = nullptr;
    bool unmetered = false; ///< a collection run by the runtime, outside any protected call: no quota
    int libsRef = LUA_NOREF;        ///< the libraries every script environment copies
    int objectCacheRef = LUA_NOREF; ///< handle bits -> userdata (weak values)
    int typeCacheRef = LUA_NOREF;   ///< script name -> type userdata or enum table
    int methodCacheRef = LUA_NOREF; ///< method name -> bound method function
    std::shared_ptr<Anchor> anchor = std::make_shared<Anchor>();
    u32 scripts = 0; ///< versions of scripts it holds, those that ended their service but still run included

    // State of the current call from C++ (nested calls share it).
    u32 depth = 0;
    bool settle = false; ///< something to collect or close once no call is in progress
    u64 steps = 0;
    BudgetClock clock;    ///< its pace is the interval of the count hook
    int hookInterval = 0; ///< instructions between two runs of the hook, as set last
    bool limitHit = false; ///< a limit was reached: a call too deep, unless `spent`
    bool spent = false; ///< its instructions or its time are spent: errors until the outermost call has returned
    Status lastStatus{};
    LuaScript* current = nullptr;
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

/// The VM of any state (main state or coroutine): the allocator's userdata.
ContextVm& vmOf(lua_State* L) {
    void* ud = nullptr;
    (void)lua_getallocf(L, &ud);
    return *static_cast<ContextVm*>(ud);
}

/// Fails the current C function with a script error that keeps `status` for the host.
[[noreturn]] void raise(lua_State* L, const Status& status) {
    vmOf(L).lastStatus = status;
    throwError(status.message());
}

void pushVariant(lua_State* L, const Variant& value);
Result<Variant> toVariant(lua_State* L, int idx);

// --- Memory and limits --------------------------------------------------------------------------------------------

constexpr usize kLargeBlock = 64 * 1024;
constexpr const char* kTooDeep = "script exceeded its call depth limit";

/// The VM's allocator: LuaJIT's own (mmap-based: GC64 needs 47-bit addresses, which malloc does not give
/// everywhere, Android's tagged heap pointers for one), with the context's memory quota on top.
void* vmAlloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    auto* vm = static_cast<ContextVm*>(ud);
    const usize old = ptr != nullptr ? osize : 0;
    if (nsize == 0) {
        (void)vm->innerAlloc(vm->innerUd, ptr, osize, 0);
        vm->memoryUsed -= old;
        return nullptr;
    }
    // The quota applies once the VM is set up (vm->L is set then).
    const usize limit = vm->limits.maxMemoryBytes;
    if (vm->L != nullptr && !vm->unmetered && limit != 0 && nsize > old && vm->memoryUsed - old + nsize > limit) {
        return nullptr; // LuaJIT raises a memory error
    }
    void* block = vm->innerAlloc(vm->innerUd, ptr, osize, nsize);
    if (block != nullptr) {
        vm->memoryUsed = vm->memoryUsed - old + nsize;
        if (nsize >= kLargeBlock && vm->L != nullptr) {
            // Filling it takes a time that no instruction counts (a script that reverses a string of 32 MiB again and
            // again): it counts as that many instructions, and the clock is read soon after.
            luaJIT_charge(vm->L, static_cast<unsigned>(std::min<usize>(nsize / 64, UINT_MAX)));
        }
    }
    return block;
}

/// A full collection from C++. It may allocate (string table resize) and runs outside a protected call: a memory
/// error there would end the process, so the quota is lifted while it runs.
void fullCollect(ContextVm& vm) noexcept {
    vm.unmetered = true;
    lua_gc(vm.L, LUA_GCCOLLECT, 0);
    vm.unmetered = false;
}

void countHook(lua_State* L, lua_Debug* ar);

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

std::string_view describeLuaFunction(const void*) noexcept { return "lua function"; }

constexpr cysigyr::ScriptCallableOps kLuaFunctionOps{&callLuaFunction, &destroyLuaFunction, &describeLuaFunction};

// --- The runtime --------------------------------------------------------------------------------------------------

class LuaJitRuntime final : public IBrydRuntime {
public:
    explicit LuaJitRuntime(const LuaJitRuntimeOptions& options) : options_(options), trace_(std::string(kRuntimeName)) {
        options_.hookInterval = std::max(options_.hookInterval, 1);
    }
    ~LuaJitRuntime() override { shutdown(); }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return nullptr; }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        return C::HotReload | C::Bytecode | C::MemoryQuotas | C::InstructionQuotas | C::ExecutionContexts;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The LuaJIT runtime must be registered through BrydHost");
        }
        return Status::success();
    }

    void shutdown() noexcept override {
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
        CY_TRY(checkKind(request));
        CY_TRY_ASSIGN(ContextVm* vm, contextVm(request.context));
        CY_TRY_ASSIGN(std::unique_ptr<LuaScript> script, startNew(*vm, request));
        const ScriptModuleHandle handle = script->handle;
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        LuaScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown LuaJIT script");
        }
        if (request.context != script->vm->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This LuaJIT script is already being reloaded");
        }
        const trace::CallScope traced(trace_.site("reload", request.virtualPath));
        CY_TRY(checkKind(request));
        // The new version starts beside the old one, which goes once the new one is there: a version that does not
        // compile, or that fails when its body runs, leaves the old one as it was.
        ContextVm& vm = *script->vm;
        script->reloading = true;
        Result<std::unique_ptr<LuaScript>> fresh = startNew(vm, request);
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
            return Status(ErrorCode::NotFound, "The LuaJIT script was unloaded while its new version started");
        }
        drop(std::exchange(it->second, std::move(fresh).value()));
        collect(vm);
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown LuaJIT script");
        }
        ContextVm& vm = *it->second->vm;
        const ScriptContextId context = vm.context;
        std::unique_ptr<LuaScript> script = std::move(it->second);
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
            trace::publishStats(kRuntimeName, stats());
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
    }

    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override { (void)bp; }
    void clearBreakpoints() noexcept override {}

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

    // --- Used by the Lua side -------------------------------------------------------------------------------

    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }
    [[nodiscard]] CallableTracker& tracker() noexcept { return tracker_; }
    [[nodiscard]] const LuaJitRuntimeOptions& options() const noexcept { return options_; }

    Result<Variant> callFunction(LuaScript& script, const LuaFunctionTarget& target, cysokl::Span<const Variant> args);

    void limitExceeded(ContextVm& vm, std::string_view reason) noexcept {
        vm.limitHit = true;
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
    }

private:
    /// One call from C++ into a VM. The outermost one resets the execution budget and refreshes the API surface.
    class Entry {
    public:
        Entry(LuaJitRuntime& runtime, ContextVm& vm, LuaScript& script)
            : runtime_(runtime), vm_(vm), script_(script), previous_(vm.current) {
            if (vm.depth++ == 0) {
                runtime.dropPendingRefs(vm);
                (void)vm.binder->refresh();
                vm.steps = 0;
                vm.limitHit = false;
                vm.spent = false;
                vm.lastStatus = Status::success();
                vm.clock.start(vm.limits.maxExecutionTimeUs);
            }
            ++script.running;
            vm.current = &script;
        }
        ~Entry() {
            if (--vm_.depth == 0 && vm_.spent) {
                runtime_.applyLimits(vm_); // the count hook at its usual pace
            }
            vm_.current = previous_;
            runtime_.left(vm_, script_);
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

    private:
        LuaJitRuntime& runtime_;
        ContextVm& vm_;
        LuaScript& script_;
        LuaScript* previous_;
    };

    LuaScript* find(ScriptModuleHandle handle) const noexcept {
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

    /// The count hook and the JIT compiler of a VM, from its limits.
    void applyLimits(ContextVm& vm) noexcept {
        const cysigyr::ScriptLimits& l = vm.limits;
        vm.budgeted = l.maxInstructions != 0 || l.maxExecutionTimeUs != 0 || l.maxCallDepth != 0;
        if (vm.L == nullptr) {
            return;
        }
        vm.clock = BudgetClock(static_cast<u32>(options_.hookInterval));
        vm.hookInterval = l.maxExecutionTimeUs != 0 ? static_cast<int>(vm.clock.every()) : options_.hookInterval;
        lua_sethook(vm.L, vm.budgeted ? &countHook : nullptr, vm.budgeted ? LUA_MASKCOUNT : 0,
                    vm.budgeted ? vm.hookInterval : 0);
        const bool jit = options_.jit && (!vm.budgeted || options_.jitUnderBudgets);
        (void)luaJIT_setmode(vm.L, 0, LUAJIT_MODE_ENGINE | (jit ? LUAJIT_MODE_ON : LUAJIT_MODE_OFF));
    }

    void refreshLimits() noexcept {
        for (auto& [id, vm] : vms_) {
            vm->limits = limitsFor(id);
            applyLimits(*vm);
        }
    }

    void report(cysigyr::ScriptDiagnostic diagnostic) const noexcept {
        cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire);
        if (hook != nullptr || trace::kEnabled) {
            diagnostic.runtimeName = std::string(kRuntimeName);
            trace::logDiagnostic(diagnostic);
            if (hook != nullptr) {
                hook->onDiagnostic(diagnostic);
            }
        }
    }

    Status checkKind(const cysigyr::ScriptLoadRequest& request) const {
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The LuaJIT runtime is not attached to a BrydHost");
        }
        switch (request.kind) {
        case cysigyr::ScriptSourceKind::TextSource:
            return Status::success();
        case cysigyr::ScriptSourceKind::PrecompiledBytecode:
            return options_.allowBytecode ? Status::success()
                                          : Status(ErrorCode::PermissionDenied, "This LuaJIT runtime does not accept bytecode");
        case cysigyr::ScriptSourceKind::GraphJson:
            break;
        }
        return Status(ErrorCode::NotSupported, "The LuaJIT runtime loads Lua source or LuaJIT bytecode");
    }

    Result<ContextVm*> contextVm(ScriptContextId context);
    Status start(ContextVm& vm, LuaScript& script, const cysigyr::ScriptLoadRequest& request);

    /// A new script (or a new version of one), started. Its handle names its callables and connections.
    Result<std::unique_ptr<LuaScript>> startNew(ContextVm& vm, const cysigyr::ScriptLoadRequest& request) {
        auto script = std::make_unique<LuaScript>(mutex_);
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(request.virtualPath);
        script->vm = &vm;
        ++vm.scripts;
        if (Status st = start(vm, *script, request); st.failed()) {
            const ScriptContextId context = vm.context;
            drop(std::move(script));
            collect(vm);
            closeIfReleased(context);
            return st;
        }
        return script;
    }

    /// The error of a failed protected call, at the top of `L`: reported, popped and turned into a Status.
    Status failure(ContextVm& vm, lua_State* L, int code, std::string_view path, std::string_view kind = "luajit:runtime") {
        std::string message = "unknown LuaJIT error";
        if (lua_type(L, -1) == LUA_TSTRING) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            message.assign(s, len);
        } else if (!lua_isnil(L, -1)) {
            message = std::string("(error object is a ") + luaL_typename(L, -1) + " value)";
        }
        lua_pop(L, 1);
        if (code == LUA_ERRMEM) {
            fullCollect(vm); // LuaJIT has no emergency collection: free what the failed call left
            violations_.fetch_add(1, std::memory_order_relaxed);
            if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
                hook->onLimitExceeded(kRuntimeName, "memory quota");
            }
        }
        report(detail::diagnosticFromMessage(message, path, code == LUA_ERRMEM ? "luajit:memory" : kind));
        if (vm.spent) {
            return outOfBudget();
        }
        if (code == LUA_ERRMEM) {
            return Status(ErrorCode::OutOfMemory, "LuaJIT script ran out of memory");
        }
        if (code == LUA_ERRSYNTAX) {
            return Status(ErrorCode::InvalidData, "LuaJIT compile error (see the diagnostics)");
        }
        // The script may have caught either, and failed for a reason of its own since.
        if (vm.limitHit && message.find(kTooDeep) != std::string::npos) {
            return Status(ErrorCode::Overflow, "LuaJIT script exceeded its call depth limit");
        }
        if (comesFrom(message, vm.lastStatus)) {
            return vm.lastStatus;
        }
        return Status(ErrorCode::Internal, "LuaJIT script error (see the diagnostics)");
    }

    static Status outOfBudget() { return Status(ErrorCode::Timeout, "LuaJIT script exceeded its execution limits"); }

    /// Takes a version of a script out of service. What it gave C++ (functions, connections) goes now, and so does the
    /// rest unless the script is running: unloaded or reloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<LuaScript> script) noexcept {
        if (script->running == 0) {
            bury(std::move(script));
            return;
        }
        disown(*script);
        LuaScript& s = *script;
        s.dropped = std::move(script);
    }

    /// The end of a version of a script that does not run.
    void bury(std::unique_ptr<LuaScript> script) noexcept {
        ContextVm& vm = *script->vm;
        teardown(*script);
        script.reset();
        --vm.scripts;
    }

    /// The end of a call from C++ into a script (see Entry).
    void left(ContextVm& vm, LuaScript& script) noexcept {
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
    void disown(LuaScript& script) noexcept {
        script.connections.clear(*script.vm->binder);
        (void)tracker_.invalidateModule(script.handle);
    }

    void teardown(LuaScript& script) noexcept {
        ContextVm& vm = *script.vm;
        disown(script);
        if (vm.L != nullptr) {
            luaL_unref(vm.L, LUA_REGISTRYINDEX, script.exportsRef);
            luaL_unref(vm.L, LUA_REGISTRYINDEX, script.envRef);
        }
        script.exportsRef = LUA_NOREF;
        script.envRef = LUA_NOREF;
        script.loaded = false;
    }

    void dropPendingRefs(ContextVm& vm) noexcept {
        std::vector<int> refs;
        {
            std::scoped_lock lock(vm.anchor->mutex);
            refs.swap(vm.anchor->pendingUnrefs);
        }
        if (vm.L != nullptr) {
            for (const int ref : refs) {
                luaL_unref(vm.L, LUA_REGISTRYINDEX, ref);
            }
        }
    }

    /// Full collection: objects only a dropped script referenced are released now.
    void collect(ContextVm& vm) noexcept {
        (void)tracker_.prune();
        dropPendingRefs(vm);
        vm.settle = vm.depth != 0;
        if (vm.L != nullptr && vm.depth == 0) {
            fullCollect(vm);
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
            lua_close(L); // object finalizers release their handles
            vm.L = nullptr;
        }
    }

    BrydHost* host_ = nullptr;
    LuaJitRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_ = createLuaJitCompiler();
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextVm>> vms_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_; ///< contexts whose limits were cleared, VM still open
    std::unordered_map<u64, std::unique_ptr<LuaScript>> scripts_; ///< by the handle given when they were loaded
    u64 nextHandle_ = 0;
    trace::SiteCache trace_;
};

// --- Count hook ---------------------------------------------------------------------------------------------------

void countHook(lua_State* L, lua_Debug* ar) {
    (void)ar;
    ContextVm& vm = vmOf(L);
    if (vm.depth == 0) {
        return;
    }
    if (vm.spent) {
        luaL_error(L, "script exceeded its execution limits");
    }
    const char* reason = nullptr;
    vm.steps += static_cast<u64>(vm.hookInterval) + luaJIT_charged(L);
    if (vm.limits.maxInstructions != 0 && vm.steps > vm.limits.maxInstructions) {
        reason = "instruction budget";
    } else if (vm.limits.maxExecutionTimeUs != 0 && vm.clock.read()) {
        reason = "time budget";
    } else if (vm.limits.maxCallDepth != 0) {
        lua_Debug probe{};
        if (lua_getstack(L, static_cast<int>(vm.limits.maxCallDepth), &probe) != 0) {
            reason = "call depth";
        }
    }
    if (reason != nullptr) {
        vm.runtime->limitExceeded(vm, reason);
        if (std::string_view(reason) == "call depth") {
            luaL_error(L, "%s", kTooDeep); // fails that call: a script may catch it and go on
        }
        // From here the hook runs at each instruction, until the outermost call from C++ has returned: whatever catches
        // the error (pcall, xpcall, a coroutine), it comes again at once.
        vm.spent = true;
        lua_sethook(L, &countHook, LUA_MASKCOUNT, 1);
        luaL_error(L, "script exceeded its execution limits");
    }
    if (const int every = static_cast<int>(vm.clock.every()); vm.limits.maxExecutionTimeUs != 0 && every != vm.hookInterval) {
        vm.hookInterval = every; // instructions that take long (a sort, a search) bring the next look at the clock closer
        lua_sethook(L, &countHook, LUA_MASKCOUNT, every);
    }
}

// --- Objects ------------------------------------------------------------------------------------------------------

int objectGc(lua_State* L) {
    if (const auto* box = static_cast<const ObjectBox*>(detail::toKind(L, 1, Kind::Object))) {
        (void)vmOf(L).runtime->host().objects().release(ObjectHandle::fromBits(box->bits));
    }
    return 0;
}

int callableGc(lua_State* L) {
    if (auto* callable = static_cast<ScriptCallable*>(detail::toKind(L, 1, Kind::Callable))) {
        callable->~ScriptCallable();
    }
    return 0;
}

/// Pushes the userdata of `handle`, which carries one reference that the userdata takes over (or drops when the
/// object already has its userdata: one object, one userdata). The cache is keyed by slot index (a number: GC64
/// light userdata only hold 47 bits); an entry left by an older object of the same slot is replaced.
void pushObject(lua_State* L, ContextVm& vm, ObjectHandle handle) {
    ObjectTable& objects = vm.runtime->host().objects();
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm.objectCacheRef);
    lua_rawgeti(L, -1, static_cast<int>(handle.index));
    if (const auto* cached = static_cast<const ObjectBox*>(detail::toKind(L, -1, Kind::Object));
        cached != nullptr && cached->bits == handle.bits()) {
        lua_remove(L, -2);
        (void)objects.release(handle);
        return;
    }
    lua_pop(L, 1);
    auto* box = static_cast<ObjectBox*>(detail::newKind(L, Kind::Object, sizeof(ObjectBox)));
    box->bits = handle.bits(); // from here the finalizer releases the reference
    lua_pushvalue(L, -1);
    lua_rawseti(L, -3, static_cast<int>(handle.index));
    lua_remove(L, -2);
}

ObjectHandle checkObject(lua_State* L, int idx) {
    const auto* box = static_cast<const ObjectBox*>(detail::toKind(L, idx, Kind::Object));
    if (box == nullptr) {
        throwError("argument #" + std::to_string(idx) + ": expected a C++ object");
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
        throwError("too many arguments");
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
// The fast path takes only arguments of the exact simple form; anything else goes to the dynamic path, which
// converts and reports errors its own way: a script sees the same results and errors on both paths.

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
    case StaticKind::Vec2: return readMath<cysigyr::Vec2f>(L, idx, out);
    case StaticKind::Vec3: return readMath<cysigyr::Vec3f>(L, idx, out);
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
    case StaticKind::Vec2: detail::pushMathValue(L, v.as<cysigyr::Vec2f>()); return;
    case StaticKind::Vec3: detail::pushMathValue(L, v.as<cysigyr::Vec3f>()); return;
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

/// obj:method(...) (Lua 5.1: obj.method(obj, ...)): upvalue 1 is the method name.
int boundMethod(lua_State* L) {
    ContextVm& vm = vmOf(L);
    size_t len = 0;
    const char* name = lua_tolstring(L, lua_upvalueindex(1), &len);
    const ObjectHandle self = checkObject(L, 1);
    const cysigyr::AnyMutView object = liveObject(L, vm, self);
    const MemberCache::Member* member = vm.members.find(*vm.binder, object, std::string_view(name, len));
    if (member == nullptr || member->method == nullptr) {
        refuseMember(L, vm, self, "Method is not available to this script profile");
    }
    return invokeMethod(L, vm, *member->method, member->methodSelf(object), 2);
}

/// Pushes the function calling the method `name` (index 2) of its first argument, cached per name.
void pushBoundMethod(lua_State* L, ContextVm& vm) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm.methodCacheRef);
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushvalue(L, 2);
        lua_pushcclosure(L, &guarded<boundMethod>, 1);
        lua_pushvalue(L, 2);
        lua_pushvalue(L, -2);
        lua_rawset(L, -4);
    }
    lua_remove(L, -2);
}

void pushSignal(lua_State* L, ObjectHandle self, std::string_view name) {
    if (name.size() > kMaxSignalName) {
        throwError("signal name too long");
    }
    auto* box = static_cast<SignalBox*>(detail::newKind(L, Kind::Signal, sizeof(SignalBox)));
    box->objectBits = self.bits();
    std::memcpy(box->name, name.data(), name.size());
    box->name[name.size()] = '\0';
}

int objectIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ObjectHandle self = checkObject(L, 1);
    const std::string_view name = detail::checkString(L, 2);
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
        pushBoundMethod(L, vm);
        return 1;
    }
    pushSignal(L, self, name);
    return 1;
}

int objectNewIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const ObjectHandle self = checkObject(L, 1);
    const std::string_view name = detail::checkString(L, 2);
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

int objectEq(lua_State* L) {
    const auto* a = static_cast<const ObjectBox*>(detail::toKind(L, 1, Kind::Object));
    const auto* b = static_cast<const ObjectBox*>(detail::toKind(L, 2, Kind::Object));
    lua_pushboolean(L, a != nullptr && b != nullptr && a->bits == b->bits);
    return 1;
}

// --- Signals ------------------------------------------------------------------------------------------------------

const SignalBox& checkSignal(lua_State* L) {
    const auto* box = static_cast<const SignalBox*>(detail::toKind(L, 1, Kind::Signal));
    if (box == nullptr) {
        throwError("expected signal:connect(fn) or signal:disconnect(id)");
    }
    return *box;
}

int signalConnect(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const SignalBox& box = checkSignal(L);
    const ObjectHandle self = ObjectHandle::fromBits(box.objectBits);
    const std::string_view signal(box.name);
    const ExposedType& type = typeOfObject(L, vm, self);
    if (lua_type(L, 2) != LUA_TFUNCTION) {
        throwError("signal:connect expects a function");
    }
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
    const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, vm.current->handle);
    auto id = vm.current->connections.connect(*vm.binder, type, signal, self, std::move(callable).value(), owner);
    if (id.failed()) {
        raise(L, id.status());
    }
    lua_pushnumber(L, static_cast<double>(id.value()));
    return 1;
}

int signalDisconnect(lua_State* L) {
    ContextVm& vm = vmOf(L);
    const SignalBox& box = checkSignal(L);
    const ObjectHandle self = ObjectHandle::fromBits(box.objectBits);
    const std::string_view signal(box.name);
    const ExposedType& type = typeOfObject(L, vm, self);
    const auto id = static_cast<cysigyr::SignalConnectionId>(identifierOf(detail::checkNumber(L, 2, "number")));
    if (vm.current == nullptr) {
        raise(L, Status(ErrorCode::InvalidState, "No script owns this connection"));
    }
    if (Status st = vm.current->connections.disconnect(*vm.binder, type, signal, self, id); st.failed()) {
        raise(L, st);
    }
    return 0;
}

int signalIndex(lua_State* L) {
    (void)checkSignal(L);
    const std::string_view name = detail::checkString(L, 2);
    if (name == "connect") {
        lua_pushcfunction(L, &guarded<signalConnect>);
        return 1;
    }
    if (name == "disconnect") {
        lua_pushcfunction(L, &guarded<signalDisconnect>);
        return 1;
    }
    throwError("unknown signal method '" + std::string(name) + "'");
}

// --- Types --------------------------------------------------------------------------------------------------------

const ExposedType& typeOfProxy(lua_State* L, ContextVm& vm, int idx) {
    const auto* box = static_cast<const TypeBox*>(detail::toKind(L, idx, Kind::Type));
    if (box == nullptr) {
        throwError("expected a type");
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
    const std::string_view name = detail::checkString(L, 2);
    if (vm.binder->surface().findMethod(type, name) != nullptr) {
        lua_pushvalue(L, 1);
        lua_pushvalue(L, 2);
        lua_pushcclosure(L, &guarded<staticTrampoline>, 2);
        return 1;
    }
    if (name == "new") {
        if (!type.isConstructible) {
            raise(L, Status(ErrorCode::NotSupported, "Type cannot be constructed by scripts"));
        }
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, &guarded<constructTrampoline>, 1);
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

int readOnlyNewIndex(lua_State*) { throwError("this table is read-only"); }

/// __index of an enum: the value from the entries (upvalue 1), else an error.
int enumIndex(lua_State* L) {
    lua_pushvalue(L, 2);
    lua_rawget(L, lua_upvalueindex(1));
    if (lua_isnil(L, -1)) {
        const char* key = lua_tostring(L, 2);
        throwError(std::string("unknown enum value '") + (key != nullptr ? key : "?") + "'");
    }
    return 1;
}

/// Pushes the read-only table of an exposed enum ({Name = value}), cached by script name. The cached table is
/// reused while it was built from the same enum (its metatable keeps the enum's TypeId).
void pushEnum(lua_State* L, ContextVm& vm, const ExposedEnum& exposed) {
    const cysigyr::EnumMeta& meta = *exposed.meta;
    const auto id = static_cast<double>(meta.id.value());
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm.typeCacheRef);
    lua_pushlstring(L, exposed.scriptName.data(), exposed.scriptName.size());
    lua_rawget(L, -2);
    if (lua_istable(L, -1) && lua_getmetatable(L, -1) != 0) {
        lua_getfield(L, -1, "__enumid");
        const bool same = lua_type(L, -1) == LUA_TNUMBER && lua_tonumber(L, -1) == id;
        lua_pop(L, 2);
        if (same) {
            lua_remove(L, -2);
            return;
        }
    }
    lua_pop(L, 1);
    lua_newtable(L); // the proxy scripts see
    lua_newtable(L); // its metatable
    lua_createtable(L, 0, static_cast<int>(meta.entries.size()));
    for (const cysigyr::EnumEntry& entry : meta.entries) {
        const std::string_view entryName = entry.name;
        lua_pushlstring(L, entryName.data(), entryName.size());
        detail::pushInteger(L, Integer64(entry.value));
        lua_rawset(L, -3);
    }
    lua_pushcclosure(L, &guarded<enumIndex>, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &guarded<readOnlyNewIndex>);
    lua_setfield(L, -2, "__newindex");
    lua_pushnumber(L, id);
    lua_setfield(L, -2, "__enumid");
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_pushlstring(L, exposed.scriptName.data(), exposed.scriptName.size());
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_remove(L, -2);
}

/// __index of a script's environment: the profile's types and enums, by script name, created on first use.
int globalIndex(lua_State* L) {
    ContextVm& vm = vmOf(L);
    if (lua_type(L, 2) != LUA_TSTRING) {
        lua_pushnil(L);
        return 1;
    }
    const std::string_view name = detail::checkString(L, 2);
    const ExposedType* type = vm.binder->surface().findType(name);
    if (type == nullptr) {
        if (const ExposedEnum* exposed = vm.binder->surface().findEnum(name)) {
            pushEnum(L, vm, *exposed);
            return 1;
        }
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm.typeCacheRef);
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    if (const auto* cached = static_cast<const TypeBox*>(detail::toKind(L, -1, Kind::Type));
        cached != nullptr && cached->typeId == type->typeId().value()) {
        return 1;
    }
    lua_pop(L, 1);
    auto* box = static_cast<TypeBox*>(detail::newKind(L, Kind::Type, sizeof(TypeBox)));
    box->typeId = type->typeId().value();
    lua_pushvalue(L, 2);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    return 1;
}

// --- Values -------------------------------------------------------------------------------------------------------

int callCallable(lua_State* L) {
    const auto* callable =
        static_cast<const ScriptCallable*>(detail::toKind(L, lua_upvalueindex(1), Kind::Callable));
    if (callable == nullptr) {
        throwError("invalid C++ function");
    }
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
    case K::Vec2f:
    case K::Vec3f:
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
        void* memory = detail::newKind(L, Kind::Callable, sizeof(ScriptCallable));
        ::new (memory) ScriptCallable(*callable);
        lua_pushcclosure(L, &guarded<callCallable>, 1);
        return;
    }
    default:
        break;
    }
    raise(L, Status(ErrorCode::NotSupported, "This C++ value cannot cross to LuaJIT yet"));
}

Result<Variant> functionToCallable(lua_State* L, int idx) {
    ContextVm& vm = vmOf(L);
    if (vm.current == nullptr) {
        return Status(ErrorCode::InvalidState, "No script owns this function");
    }
    lua_pushvalue(L, idx);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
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
    case LUA_TUSERDATA:
        if (const auto* box = static_cast<const ObjectBox*>(detail::toKind(L, idx, Kind::Object))) {
            return vm.binder->objectArg(ObjectHandle::fromBits(box->bits));
        }
        if (std::optional<Variant> math = detail::toMath(L, idx)) {
            return std::move(*math);
        }
        if (const std::optional<Integer64> large = detail::toInt64(L, idx)) {
            return large->variant();
        }
        break;
    case LUA_TFUNCTION:
        if (lua_tocfunction(L, idx) == &guarded<callCallable>) {
            // A C++ callable that went through Lua comes back as itself.
            lua_getupvalue(L, idx, 1);
            const auto* callable = static_cast<const ScriptCallable*>(detail::toKind(L, -1, Kind::Callable));
            Variant out = callable != nullptr ? Variant(*callable) : Variant();
            lua_pop(L, 1);
            return out;
        }
        return functionToCallable(L, idx);
    default:
        break;
    }
    return Status(ErrorCode::InvalidArgument, "This Lua value cannot be passed to C++");
}

void pushArgs(lua_State* L, cysokl::Span<const Variant> args) {
    if (lua_checkstack(L, static_cast<int>(args.size()) + 8) == 0) {
        throwError("too many arguments");
    }
    for (const Variant& v : args) {
        pushVariant(L, v);
    }
}

// --- The sandbox --------------------------------------------------------------------------------------------------

/// collectgarbage: only "count" (Luau's sandbox does the same).
int sandboxCollectGarbage(lua_State* L) {
    const char* option = lua_isnoneornil(L, 1) ? "collect" : lua_tostring(L, 1);
    if (option == nullptr || std::strcmp(option, "count") != 0) {
        throwError("collectgarbage: only \"count\" is available to scripts");
    }
    lua_pushnumber(L, static_cast<double>(lua_gc(L, LUA_GCCOUNT, 0)) + lua_gc(L, LUA_GCCOUNTB, 0) / 1024.0);
    return 1;
}

// The C runtime checks the arguments of strftime, fopen, popen and setvbuf itself, and on Windows a wrong one ends the
// process ("invalid parameter"). LuaJIT hands them what the script gave: these functions check it first, then call the
// library's own function (their upvalue).

/// Calls the wrapped library function with the arguments the script gave.
int callWrapped(lua_State* L) {
    const int argc = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, argc, LUA_MULTRET);
    return lua_gettop(L);
}

[[noreturn]] void badArgument(int index, const char* function, std::string_view why) {
    throwError("bad argument #" + std::to_string(index) + " to '" + function + "' (" + std::string(why) + ")");
}

/// Argument `idx` as the C functions read it (up to its first zero byte), nullptr when it is absent.
const char* optCString(lua_State* L, int idx, const char* function) {
    if (lua_isnoneornil(L, idx)) {
        return nullptr;
    }
    if (lua_isstring(L, idx) == 0) {
        badArgument(idx, function, std::string("string expected, got ") + luaL_typename(L, idx));
    }
    return lua_tostring(L, idx);
}

/// os.date: only the conversions of C99, which every platform knows.
int checkedDate(lua_State* L) {
    const char* format = optCString(L, 1, "date");
    if (!lua_isnoneornil(L, 2) && lua_isnumber(L, 2) == 0) {
        badArgument(2, "date", std::string("number expected, got ") + luaL_typename(L, 2));
    }
    for (const char* p = format; p != nullptr && *p != '\0'; ++p) {
        if (*p != '%') {
            continue;
        }
        ++p;
        if (*p == '\0') {
            badArgument(1, "date", "conversion expected after '%'");
        }
        if (std::strchr("aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%", *p) == nullptr) {
            const char shown = *p > ' ' && *p < 0x7f ? *p : '?';
            badArgument(1, "date", std::string("invalid conversion '%") + shown + "'");
        }
    }
    return callWrapped(L);
}

/// io.open: r, w or a, then + and b (or t) at most once each, in any order.
int checkedOpen(lua_State* L) {
    if (const char* mode = optCString(L, 2, "open")) {
        bool valid = *mode == 'r' || *mode == 'w' || *mode == 'a';
        bool update = false;
        bool translation = false;
        for (const char* p = valid ? mode + 1 : ""; *p != '\0'; ++p) {
            bool& seen = *p == '+' ? update : translation;
            valid = valid && !seen && (*p == '+' || *p == 'b' || *p == 't');
            seen = true;
        }
        if (!valid) {
            badArgument(2, "open", "invalid mode");
        }
    }
    return callWrapped(L);
}

/// io.popen: r or w, then b or t.
int checkedPopen(lua_State* L) {
    if (const char* mode = optCString(L, 2, "popen")) {
        const std::string_view m(mode);
        if (m.empty() || m.size() > 2 || (m[0] != 'r' && m[0] != 'w') || (m.size() == 2 && m[1] != 'b' && m[1] != 't')) {
            badArgument(2, "popen", "invalid mode");
        }
    }
    return callWrapped(L);
}

/// file:setvbuf(mode, size): a buffer holds 2 bytes to INT_MAX.
int checkedSetvbuf(lua_State* L) {
    if (!lua_isnoneornil(L, 3)) {
        const double size = lua_tonumber(L, 3);
        if (lua_isnumber(L, 3) == 0 || !(size >= 2.0 && size <= 2147483647.0)) {
            badArgument(2, "setvbuf", "buffer size out of range");
        }
    }
    return callWrapped(L);
}

/// Replaces function `name` of the table at the top by `check`, which gets it as its upvalue.
void wrapField(lua_State* L, const char* name, lua_CFunction check) {
    lua_getfield(L, -1, name);
    lua_pushcclosure(L, check, 1);
    lua_setfield(L, -2, name);
}

/// Runs luaopen_<lib>: leaves the library table on the stack.
void openLibrary(lua_State* L, lua_CFunction open, const char* name) {
    lua_pushcfunction(L, open);
    lua_pushstring(L, name);
    lua_call(L, 1, 1);
}

/// Copies fields `names` of the table at `from` into the table at the top.
void copyFields(lua_State* L, int from, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        lua_getfield(L, from, name);
        lua_setfield(L, -2, name);
    }
}

struct VmSetup {
    ContextVm* vm = nullptr;
};

/// Builds the libraries scripts get (the `libs` table) and the metatables of CyBryd values. The real globals of the
/// VM are never visible to scripts.
int setupTrampoline(lua_State* L) {
    ContextVm& vm = *static_cast<VmSetup*>(lua_touserdata(L, 1))->vm;
    const cysigyr::ScriptLimits& limits = vm.limits;
    lua_settop(L, 0);

    openLibrary(L, &luaopen_base, "");          // 1: _G
    openLibrary(L, &luaopen_string, "string");  // 2
    openLibrary(L, &luaopen_table, "table");    // 3
    openLibrary(L, &luaopen_math, "math");      // 4
    openLibrary(L, &luaopen_bit, "bit");        // 5
    openLibrary(L, &luaopen_os, "os");          // 6
    wrapField(L, "date", &guarded<checkedDate>);
    openLibrary(L, &luaopen_jit, "jit");        // starts the JIT compiler (its library stays hidden)
    lua_pop(L, 1);
    lua_getfield(L, 1, "coroutine");            // 7
    if (limits.allowFileIo) {
        openLibrary(L, &luaopen_io, "io");      // 8
        wrapField(L, "open", &guarded<checkedOpen>);
        wrapField(L, "popen", &guarded<checkedPopen>);
        lua_getfield(L, LUA_REGISTRYINDEX, LUA_FILEHANDLE); // the methods of files
        wrapField(L, "setvbuf", &guarded<checkedSetvbuf>);
        lua_pop(L, 1);
    } else {
        lua_pushnil(L);
    }
    if (limits.allowNativeFfi) {
        openLibrary(L, &luaopen_ffi, "ffi");    // 9
    } else {
        lua_pushnil(L);
    }
    // Strings keep the real string library as their methods; scripts cannot reach it (locked metatable).
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1) != 0) {
        lua_pushstring(L, "locked");
        lua_setfield(L, -2, "__metatable");
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_newtable(L); // 10: libs
    copyFields(L, 1, {"assert", "error", "ipairs", "next", "pairs", "pcall", "xpcall", "print", "select", "tonumber",
                      "tostring", "type", "unpack", "rawequal", "rawget", "rawset", "setmetatable", "getmetatable",
                      "_VERSION"});
    lua_pushcfunction(L, &guarded<sandboxCollectGarbage>);
    lua_setfield(L, -2, "collectgarbage");

    lua_newtable(L);
    lua_pushnil(L);
    while (lua_next(L, 2) != 0) { // string, without dump
        if (lua_type(L, -2) == LUA_TSTRING && std::strcmp(lua_tostring(L, -2), "dump") == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, -4);
    }
    lua_setfield(L, -2, "string");
    lua_pushvalue(L, 3);
    lua_setfield(L, -2, "table");
    lua_pushvalue(L, 4);
    lua_setfield(L, -2, "math");
    lua_pushvalue(L, 5);
    lua_setfield(L, -2, "bit");
    lua_pushvalue(L, 7);
    lua_setfield(L, -2, "coroutine");
    if (limits.allowFileIo) {
        lua_pushvalue(L, 6);
        lua_setfield(L, -2, "os");
        lua_pushvalue(L, 8);
        lua_setfield(L, -2, "io");
    } else {
        lua_newtable(L);
        copyFields(L, 6, {"clock", "time", "date", "difftime"});
        lua_setfield(L, -2, "os");
    }
    if (limits.allowNativeFfi) {
        lua_pushvalue(L, 9);
        lua_setfield(L, -2, "ffi");
    }
    detail::openMath(L);
    detail::openInt64(L);
    vm.libsRef = luaL_ref(L, LUA_REGISTRYINDEX);

    // Metatables of the CyBryd values.
    lua_newtable(L);
    lua_pushcfunction(L, &guarded<objectIndex>);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &guarded<objectNewIndex>);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, &guarded<objectToString>);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, &guarded<objectEq>);
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, &objectGc);
    lua_setfield(L, -2, "__gc");
    detail::registerMetatable(L, Kind::Object);

    lua_newtable(L);
    lua_pushcfunction(L, &guarded<typeIndex>);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &guarded<readOnlyNewIndex>);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, &guarded<typeToString>);
    lua_setfield(L, -2, "__tostring");
    detail::registerMetatable(L, Kind::Type);

    lua_newtable(L);
    lua_pushcfunction(L, &guarded<signalIndex>);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &guarded<readOnlyNewIndex>);
    lua_setfield(L, -2, "__newindex");
    detail::registerMetatable(L, Kind::Signal);

    lua_newtable(L);
    lua_pushcfunction(L, &callableGc);
    lua_setfield(L, -2, "__gc");
    detail::registerMetatable(L, Kind::Callable);

    // One userdata per object: weak cache handle -> userdata.
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    vm.objectCacheRef = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    vm.typeCacheRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_newtable(L);
    vm.methodCacheRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_settop(L, 0);
    return 0;
}

/// A new environment for a script, with its own copies of the library tables, over the profile's types. Left on
/// the stack.
void pushEnvironment(lua_State* L, ContextVm& vm) {
    lua_newtable(L);
    const int env = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm.libsRef);
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_istable(L, -1)) {
            lua_newtable(L); // a copy: a script that edits math or string only changes its own
            lua_pushnil(L);
            while (lua_next(L, -3) != 0) {
                lua_pushvalue(L, -2);
                lua_insert(L, -2);
                lua_rawset(L, -4);
            }
            lua_remove(L, -2);
        }
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, env);
    }
    lua_pop(L, 1);
    lua_pushvalue(L, env);
    lua_setfield(L, env, "_G");
    lua_newtable(L);
    lua_pushcfunction(L, &guarded<globalIndex>);
    lua_setfield(L, -2, "__index");
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, env);
}

struct ChunkRun {
    ContextVm* vm = nullptr;
    LuaScript* script = nullptr;
    const cysigyr::ScriptLoadRequest* request = nullptr;
    std::string chunkname;
    int loadStatus = 0; ///< luaL_loadbufferx's result
};

int chunkTrampoline(lua_State* L) {
    auto* run = static_cast<ChunkRun*>(lua_touserdata(L, 1));
    const cysigyr::ScriptLoadRequest& request = *run->request;
    const bool binary = request.kind == cysigyr::ScriptSourceKind::PrecompiledBytecode;
    run->loadStatus = luaL_loadbufferx(L, reinterpret_cast<const char*>(request.payload.data()), request.payload.size(),
                                       run->chunkname.c_str(), binary ? "b" : "t");
    if (run->loadStatus != 0) {
        return lua_error(L);
    }
    pushEnvironment(L, *run->vm);
    lua_pushvalue(L, -1);
    run->script->envRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_setfenv(L, -2);
    lua_call(L, 0, 1);
    if (lua_istable(L, -1)) {
        lua_pushvalue(L, -1);
        run->script->exportsRef = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    return 0;
}

struct ExportCall {
    LuaScript* script = nullptr;
    std::string_view name;
    cysokl::Span<const Variant> args;
    Result<Variant> out = Variant();
    bool missing = false;
};

int exportTrampoline(lua_State* L) {
    auto* call = static_cast<ExportCall*>(lua_touserdata(L, 1));
    const int ref = call->script->exportsRef != LUA_NOREF ? call->script->exportsRef : call->script->envRef;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushlstring(L, call->name.data(), call->name.size());
    lua_rawget(L, -2);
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
    auto* call = static_cast<FunctionCall*>(lua_touserdata(L, 1));
    lua_rawgeti(L, LUA_REGISTRYINDEX, call->ref);
    pushArgs(L, call->args);
    lua_call(L, static_cast<int>(call->args.size()), 1);
    call->out = toVariant(L, -1);
    return 0;
}

// --- LuaJitRuntime members that need the Lua side -----------------------------------------------------------------

Result<ContextVm*> LuaJitRuntime::contextVm(ScriptContextId context) {
    if (const auto it = vms_.find(context); it != vms_.end()) {
        return it->second.get();
    }
    CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, context));
    auto vm = std::make_unique<ContextVm>();
    vm->runtime = this;
    vm->context = context;
    vm->limits = limitsFor(context);
    vm->binder.emplace(std::move(binder));
    lua_State* L = luaL_newstate();
    if (L == nullptr) {
        return Status(ErrorCode::OutOfMemory, "Could not create a LuaJIT VM");
    }
    vm->innerAlloc = lua_getallocf(L, &vm->innerUd);
    vm->memoryUsed = static_cast<usize>(lua_gc(L, LUA_GCCOUNT, 0)) * 1024u + static_cast<usize>(lua_gc(L, LUA_GCCOUNTB, 0));
    lua_setallocf(L, &vmAlloc, vm.get());
    VmSetup setup{vm.get()};
    if (lua_cpcall(L, &guarded<setupTrampoline>, &setup) != 0) {
        lua_close(L);
        return Status(ErrorCode::Internal, "Could not set up a LuaJIT VM");
    }
    vm->L = L; // the memory quota applies from here
    applyLimits(*vm);
    ContextVm* raw = vm.get();
    vms_.emplace(context, std::move(vm));
    return raw;
}

Status LuaJitRuntime::start(ContextVm& vm, LuaScript& script, const cysigyr::ScriptLoadRequest& request) {
    Entry entry(*this, vm, script);
    ChunkRun run{&vm, &script, &request, "@" + script.path};
    const int st = lua_cpcall(vm.L, &guarded<chunkTrampoline>, &run);
    if (st != 0) {
        return failure(vm, vm.L, run.loadStatus != 0 ? run.loadStatus : st, script.path,
                       run.loadStatus != 0 ? "luajit:syntax" : "luajit:runtime");
    }
    if (vm.spent) {
        return outOfBudget();
    }
    script.loaded = true;
    return Status::success();
}

Result<Variant> LuaJitRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                            cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    LuaScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown LuaJIT script");
    }
    if (!script->loaded) {
        return Status(ErrorCode::InvalidState, "The LuaJIT script did not load");
    }
    ContextVm& vm = *script->vm;
    const trace::CallScope traced(trace_.site(exportName, script->path));
    Entry entry(*this, vm, *script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    ExportCall call{};
    call.script = script;
    call.name = exportName;
    call.args = args;
    if (const int st = lua_cpcall(vm.L, &guarded<exportTrampoline>, &call); st != 0) {
        return failure(vm, vm.L, st, script->path);
    }
    if (call.missing) {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    if (vm.spent) {
        return outOfBudget(); // it caught the error and ended before the next one: what it returns means nothing
    }
    return std::move(call.out);
}

Result<Variant> LuaJitRuntime::callFunction(LuaScript& script, const LuaFunctionTarget& target,
                                          cysokl::Span<const Variant> args) {
    ContextVm& vm = *script.vm;
    if (!script.loaded || vm.L == nullptr) {
        return Status(ErrorCode::InvalidState, "The LuaJIT script of this function is gone");
    }
    const trace::CallScope traced(trace_.site("function", script.path));
    Entry entry(*this, vm, script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    FunctionCall call{};
    call.ref = target.ref;
    call.args = args;
    if (const int st = lua_cpcall(vm.L, &guarded<functionTrampoline>, &call); st != 0) {
        return failure(vm, vm.L, st, script.path);
    }
    if (vm.spent) {
        return outOfBudget();
    }
    return std::move(call.out);
}

Result<Variant> callLuaFunction(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const LuaFunctionTarget*>(target);
    try {
        return t->script.use("The LuaJIT script of this function is gone", [&](LuaScript& script) {
            return script.vm->runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "LuaJIT function call failed");
    }
}

} // namespace

std::unique_ptr<IBrydRuntime> createLuaJitRuntime(const LuaJitRuntimeOptions& options) {
    return std::make_unique<LuaJitRuntime>(options);
}

} // namespace cybryd::luajit
