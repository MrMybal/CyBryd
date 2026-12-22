// CyBryd - wasm/WasmRuntime.cpp
// The Wasm runtime. See WasmRuntime.h for the execution model and guest/c/cybryd.h for the ABI.
//
// Each script is one engine instance plus its InstanceState: the member references it resolved, the object
// handles it holds, the strings the host returned to it, its signal connections and the frames of the calls from
// the host. Host functions (the "cybryd" imports) find that state through IWasmInstance::user(). A host function
// that fails records its Status in the state and traps the guest: the host call then returns that Status.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/wasm/WasmRuntime.h"

#include "WasmBinary.h"
#include "WasmEngine.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/Numbers.h"
#include "cybryd/sdk/ScriptLink.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cybryd::wasm {
namespace {

using namespace detail;
using Clock = std::chrono::steady_clock;
using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;

constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;

// --- ABI values (guest/c/cybryd.h) ------------------------------------------------------------------------------------

enum class Kind : u32 {
    Void = 0,
    Bool = 1,
    Int = 2,
    Float = 3,
    String = 4,
    Object = 5,
    Function = 6,
    Vec2 = 7,
    Vec3 = 8,
    Vec4 = 9,
    Quat = 10,
    DVec3 = 11,
    UInt = 12,
};
constexpr u32 kHostString = 1;

/// cy_value as it lies in linear memory: kind, flags, 24 bytes of payload at offset 8.
struct CyValue {
    u32 kind = 0;
    u32 flags = 0;
    std::array<std::byte, 24> payload{};

    template <typename T>
    [[nodiscard]] T get(usize offset = 0) const noexcept {
        T v;
        std::memcpy(&v, payload.data() + offset, sizeof(T));
        return v;
    }
    template <typename T>
    void put(const T& v, usize offset = 0) noexcept {
        std::memcpy(payload.data() + offset, &v, sizeof(T));
    }
    static CyValue of(Kind k) noexcept {
        CyValue v;
        v.kind = static_cast<u32>(k);
        return v;
    }
};
static_assert(sizeof(CyValue) == 32);

// --- State --------------------------------------------------------------------------------------------------------

class WasmRuntime;
struct WasmScript;

struct ContextState {
    ScriptContextId context = kDefaultContext;
    std::optional<Binder> binder;
    cysigyr::ScriptLimits limits{};
    u32 scripts = 0; ///< versions of scripts it holds, those that ended their service but still run included
};

enum class RefKind : u8 {
    Type,
    Method,
    Field,
    Signal,
};

/// A reference the guest resolved: re-resolved by name when the context's surface was rebuilt.
struct MemberRef {
    RefKind kind = RefKind::Type;
    std::string typeName;
    std::string member;
    u64 surface = 0; ///< the ApiSurface::serial() that `type`, `method` and `field` are of (0: none yet)
    const ExposedType* type = nullptr;
    const ExposedMethod* method = nullptr;
    const ExposedField* field = nullptr;
};

/// A call from the host into the guest: its arguments and the value set by return_value.
struct Frame {
    cysokl::Span<const Variant> args;
    std::optional<Variant> result;
};

/// One engine instance and everything the guest obtained through it.
struct InstanceState {
    WasmScript* script = nullptr;
    WasmModuleInfo info;
    std::shared_ptr<IWasmModule> module;
    std::unique_ptr<IWasmInstance> instance;
    std::vector<MemberRef> refs;
    std::unordered_map<std::string, u32> refIndex;
    std::unordered_set<u64> handles; ///< One reference held on each.
    ConnectionList connections;
    std::unordered_map<u32, std::string> strings; ///< Host strings by slot, until taken or the end of the call.
    u32 lastString = 0;                           ///< Slots are not used again within a call.
    usize stringBytes = 0;                        ///< What `strings` holds, see stringCost.
    std::vector<Frame*> frames;
    bool hasDispatch = false;

    // State of the current call from C++ (nested calls share it).
    u32 depth = 0;
    Status lastStatus{};
    Clock::time_point deadline = Clock::time_point::max();
    bool limitHit = false;
};

/// One version of a script: a hot reload makes a new one.
struct WasmScript {
    explicit WasmScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    WasmRuntime* runtime = nullptr;
    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextState* cx = nullptr;
    std::unique_ptr<InstanceState> state;
    bool reloading = false; ///< its next version is starting
    std::unique_ptr<WasmScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<WasmScript> link; ///< how the functions it gave C++ reach it
};

struct FunctionTarget {
    ScriptLink<WasmScript>::Ref script;
    u32 index = 0;
    u32 ctx = 0;
};

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept;
void destroyFunctionTarget(void* target) noexcept { delete static_cast<FunctionTarget*>(target); }
std::string_view describeFunctionTarget(const void*) noexcept { return "wasm function"; }
constexpr cysigyr::ScriptCallableOps kFunctionOps{&callFunctionTarget, &destroyFunctionTarget, &describeFunctionTarget};

// --- Host functions (declared here, defined after the runtime) ---------------------------------------------------------

Status hostType(IWasmInstance&, u64*) noexcept;
Status hostMethod(IWasmInstance&, u64*) noexcept;
Status hostField(IWasmInstance&, u64*) noexcept;
Status hostSignal(IWasmInstance&, u64*) noexcept;
Status hostEnumValue(IWasmInstance&, u64*) noexcept;
Status hostInvoke(IWasmInstance&, u64*) noexcept;
Status hostGet(IWasmInstance&, u64*) noexcept;
Status hostSet(IWasmInstance&, u64*) noexcept;
Status hostConstruct(IWasmInstance&, u64*) noexcept;
Status hostRelease(IWasmInstance&, u64*) noexcept;
Status hostConnect(IWasmInstance&, u64*) noexcept;
Status hostDisconnect(IWasmInstance&, u64*) noexcept;
Status hostArgCount(IWasmInstance&, u64*) noexcept;
Status hostArg(IWasmInstance&, u64*) noexcept;
Status hostReturn(IWasmInstance&, u64*) noexcept;
Status hostStringTake(IWasmInstance&, u64*) noexcept;
Status hostLog(IWasmInstance&, u64*) noexcept;
Status hostFail(IWasmInstance&, u64*) noexcept;

FuncType sig(std::initializer_list<ValType> params, std::initializer_list<ValType> results) {
    return FuncType{std::vector<ValType>(params), std::vector<ValType>(results)};
}

/// The "cybryd" import module, ABI version 1, and the type of `cy_dispatch`.
struct ImportTables {
    std::vector<HostFunction> functions;
    FuncType dispatch;
};

// Built with the first Wasm runtime and freed with the last one (engines keep pointers to them): nothing allocated
// before main, and nothing left when the application ends. As function-local statics, they lived until the process
// ended, and an application that counts what is left allocated when it stops found them.
std::mutex gTablesMutex;
ImportTables* gTables = nullptr;
usize gTableUsers = 0;

ImportTables* buildTables() {
    using V = ValType;
    std::vector<HostFunction> functions = {
        {"type", sig({V::I32, V::I32}, {V::I32}), &hostType},
        {"method", sig({V::I32, V::I32, V::I32}, {V::I32}), &hostMethod},
        {"field", sig({V::I32, V::I32, V::I32}, {V::I32}), &hostField},
        {"signal", sig({V::I32, V::I32, V::I32}, {V::I32}), &hostSignal},
        {"enum_value", sig({V::I32, V::I32, V::I32, V::I32}, {V::I64}), &hostEnumValue},
        {"invoke", sig({V::I32, V::I64, V::I32, V::I32, V::I32}, {}), &hostInvoke},
        {"get", sig({V::I32, V::I64, V::I32}, {}), &hostGet},
        {"set", sig({V::I32, V::I64, V::I32}, {}), &hostSet},
        {"construct", sig({V::I32}, {V::I64}), &hostConstruct},
        {"release", sig({V::I64}, {}), &hostRelease},
        {"connect", sig({V::I32, V::I64, V::I32, V::I32}, {V::I64}), &hostConnect},
        {"disconnect", sig({V::I32, V::I64, V::I64}, {}), &hostDisconnect},
        {"arg_count", sig({}, {V::I32}), &hostArgCount},
        {"arg", sig({V::I32, V::I32}, {}), &hostArg},
        {"return_value", sig({V::I32}, {}), &hostReturn},
        {"string_take", sig({V::I32, V::I32, V::I32}, {V::I32}), &hostStringTake},
        {"log", sig({V::I32, V::I32}, {}), &hostLog},
        {"fail", sig({V::I32, V::I32}, {}), &hostFail},
    };
    return new ImportTables{std::move(functions), sig({V::I32, V::I32}, {})};
}

/// A share of the import tables. Each WasmRuntime holds one, released after its engine.
class TablesLease {
public:
    TablesLease() {
        std::scoped_lock lock(gTablesMutex);
        if (gTableUsers++ == 0) {
            gTables = buildTables();
        }
        tables_ = gTables;
    }
    ~TablesLease() {
        if (tables_ == nullptr) {
            return;
        }
        std::scoped_lock lock(gTablesMutex);
        if (--gTableUsers == 0) {
            delete gTables;
            gTables = nullptr;
        }
    }
    TablesLease(TablesLease&& other) noexcept : tables_(std::exchange(other.tables_, nullptr)) {}
    TablesLease(const TablesLease&) = delete;
    TablesLease& operator=(const TablesLease&) = delete;
    TablesLease& operator=(TablesLease&&) = delete;

    [[nodiscard]] const ImportTables& get() const noexcept { return *tables_; }

private:
    const ImportTables* tables_ = nullptr;
};

const HostFunction* findHostFunction(const ImportTables& tables, std::string_view name) {
    for (const HostFunction& f : tables.functions) {
        if (f.name == name) {
            return &f;
        }
    }
    return nullptr;
}

/// `v` as the integer parameter of an export: WebAssembly gives its integers no sign, so both readings are accepted.
Result<u64> integerSlot(const Variant& v, bool is32) {
    if (v.kind() == cysigyr::VariantKind::Void) {
        return u64{0};
    }
    if (const auto x = numberFor<i64>(v); x.ok()) {
        if (!is32) {
            return static_cast<u64>(x.value());
        }
        if (x.value() < std::numeric_limits<i32>::min() || x.value() > i64{std::numeric_limits<u32>::max()}) {
            return Status(ErrorCode::OutOfRange, "This number does not fit an i32 parameter");
        }
        return static_cast<u64>(static_cast<u32>(x.value()));
    }
    CY_TRY_ASSIGN(const u64 x, numberFor<u64>(v));
    return is32 ? Result<u64>(Status(ErrorCode::OutOfRange, "This number does not fit an i32 parameter")) : Result<u64>(x);
}

// --- The runtime --------------------------------------------------------------------------------------------------

class WasmRuntime final : public IBrydRuntime {
public:
    WasmRuntime(TablesLease tables, std::unique_ptr<IWasmEngine> engine, const WasmRuntimeOptions& options);
    ~WasmRuntime() override { shutdown(); }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return &guestBindingsTarget(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        C caps = C::HotReload | C::Bytecode | C::ExecutionContexts;
        if (cysokl::hasAny(engine_->features(), EngineFeatures::InstructionBudget)) {
            caps |= C::InstructionQuotas;
        }
        if (cysokl::hasAny(engine_->features(), EngineFeatures::MemoryLimit)) {
            caps |= C::MemoryQuotas;
        }
        return caps;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The Wasm runtime must be registered through BrydHost");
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
        contexts_.clear();
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The Wasm runtime is not attached to a BrydHost");
        }
        CY_TRY_ASSIGN(ContextState* cx, context(request.context));
        CY_TRY_ASSIGN(std::unique_ptr<WasmScript> script, startNew(*cx, request));
        const ScriptModuleHandle handle = script->handle;
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        WasmScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown Wasm script");
        }
        if (request.context != script->cx->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This Wasm script is already being reloaded");
        }
        // The new version starts beside the old one, which goes once the new one is there: a version that does not
        // validate, or whose start function fails, leaves the old one as it was.
        script->reloading = true;
        Result<std::unique_ptr<WasmScript>> fresh = startNew(*script->cx, request);
        const auto it = scripts_.find(handle.value()); // the start function may have unloaded it
        if (it != scripts_.end()) {
            it->second->reloading = false;
        }
        if (fresh.failed()) {
            return fresh.status();
        }
        if (it == scripts_.end()) {
            drop(std::move(fresh).value());
            return Status(ErrorCode::NotFound, "The Wasm script was unloaded while its new version started");
        }
        drop(std::exchange(it->second, std::move(fresh).value()));
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown Wasm script");
        }
        std::unique_ptr<WasmScript> script = std::move(it->second);
        scripts_.erase(it);
        drop(std::move(script));
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        (void)deltaSeconds;
        std::scoped_lock lock(*mutex_);
        (void)tracker_.prune();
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

    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override { hook_.store(hook, std::memory_order_release); }

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        (void)moduleId; // references are re-resolved by name whenever the surface was rebuilt
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        std::scoped_lock lock(*mutex_);
        cysigyr::ScriptRuntimeStats s{};
        s.loadedModules = scripts_.size();
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        s.limitViolations = violations_.load(std::memory_order_relaxed);
        return s;
    }

    // --- Used by the host functions, callables and the compiler ---------------------------------------------------

    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }
    [[nodiscard]] CallableTracker& tracker() noexcept { return tracker_; }
    [[nodiscard]] std::recursive_mutex& mutex() const noexcept { return *mutex_; }
    [[nodiscard]] bool attached() const noexcept { return host_ != nullptr; }
    [[nodiscard]] IWasmEngine& engine() const noexcept { return *engine_; }

    void report(cysigyr::ScriptDiagnosticSeverity severity, std::string_view path, std::string message,
                std::string_view code) const noexcept {
        cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire);
        if (hook == nullptr) {
            return;
        }
        try {
            cysigyr::ScriptDiagnostic d{};
            d.severity = severity;
            d.runtimeName = std::string(kRuntimeName);
            d.virtualPath = std::string(path);
            d.message = std::move(message);
            d.code = std::string(code);
            hook->onDiagnostic(d);
        } catch (...) {
            // Out of memory: the diagnostic is lost, the Status still tells the failure.
        }
    }

    void limitExceeded(InstanceState& st, std::string_view reason) noexcept {
        st.limitHit = true;
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
    }

    /// Checks a module against the ABI and compiles it; diagnostics go to `out` (load) or the hook.
    Result<std::shared_ptr<IWasmModule>> prepare(cysokl::ByteSpan bytes, std::string_view path, WasmModuleInfo& info,
                                                 std::vector<cysigyr::ScriptDiagnostic>* out);

    Result<Variant> callFunction(WasmScript& script, const FunctionTarget& target, cysokl::Span<const Variant> args);

    /// One call from C++ into an instance. The outermost one refreshes the API and resets the limits.
    class Entry {
    public:
        Entry(WasmRuntime& runtime, WasmScript& script, InstanceState& st)
            : runtime_(runtime), script_(script), st_(st) {
            if (st.depth++ == 0) {
                (void)script.cx->binder->refresh();
                st.lastStatus = Status::success();
                st.limitHit = false;
                const cysigyr::ScriptLimits& l = script.cx->limits;
                st.deadline = l.maxExecutionTimeUs != 0 ? Clock::now() + std::chrono::microseconds(l.maxExecutionTimeUs)
                                                        : Clock::time_point::max();
                if (st.instance) {
                    st.instance->setLimits(l.maxInstructions, st.deadline);
                }
                runtime.invocations_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        ~Entry() {
            if (--st_.depth == 0) {
                st_.strings.clear();
                st_.lastString = 0;
                st_.stringBytes = 0;
                if (script_.dropped != nullptr) {
                    runtime_.drop(std::move(script_.dropped));
                }
            }
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

    private:
        WasmRuntime& runtime_;
        WasmScript& script_;
        InstanceState& st_;
    };

private:
    WasmScript* find(ScriptModuleHandle handle) const noexcept {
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
        for (auto& [id, cx] : contexts_) {
            cx->limits = limitsFor(id);
        }
    }

    /// Drops the state of a released context (clearContextLimits) once no script of it is left.
    void closeIfReleased(ScriptContextId context) noexcept {
        if (std::find(released_.begin(), released_.end(), context) == released_.end()) {
            return;
        }
        const auto it = contexts_.find(context);
        if (it != contexts_.end()) {
            if (it->second->scripts != 0) {
                return;
            }
            contexts_.erase(it);
        }
        std::erase(released_, context);
    }

    Result<ContextState*> context(ScriptContextId id) {
        if (const auto it = contexts_.find(id); it != contexts_.end()) {
            return it->second.get();
        }
        CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, id));
        auto cx = std::make_unique<ContextState>();
        cx->context = id;
        cx->limits = limitsFor(id);
        cx->binder.emplace(std::move(binder));
        ContextState* raw = cx.get();
        contexts_.emplace(id, std::move(cx));
        return raw;
    }

    Result<std::unique_ptr<InstanceState>> build(WasmScript& script, const cysigyr::ScriptLoadRequest& request);

    /// A new script (or a new version of one), started. Its handle names its callables and connections.
    Result<std::unique_ptr<WasmScript>> startNew(ContextState& cx, const cysigyr::ScriptLoadRequest& request) {
        auto script = std::make_unique<WasmScript>(mutex_);
        script->runtime = this;
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(request.virtualPath);
        script->cx = &cx;
        ++cx.scripts;
        auto state = build(*script, request);
        if (state.failed()) {
            drop(std::move(script));
            return state.status();
        }
        script->state = std::move(state).value();
        return script;
    }

    /// Takes a version of a script out of service. What it gave C++ (functions, connections) goes now, and so does the
    /// rest unless the script is running: unloaded or reloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<WasmScript> script) noexcept {
        if (script->state && script->state->depth != 0) {
            disown(*script->state);
            (void)tracker_.prune();
            WasmScript& s = *script;
            s.dropped = std::move(script);
            return;
        }
        ContextState& cx = *script->cx;
        if (script->state) {
            teardown(*script->state);
        }
        script.reset();
        --cx.scripts;
        (void)tracker_.prune();
        closeIfReleased(cx.context); // last: the state of the context may be gone
    }

    /// Undoes the connections of a script and invalidates the functions it gave C++.
    void disown(InstanceState& st) noexcept {
        st.connections.clear(*st.script->cx->binder);
        (void)tracker_.invalidateModule(st.script->handle);
    }

    /// Releases what a version of a script holds, its callables included, and destroys its instance.
    void teardown(InstanceState& st) noexcept {
        disown(st);
        st.instance.reset();
        st.module.reset();
        for (const u64 bits : st.handles) {
            (void)host_->objects().release(ObjectHandle::fromBits(bits));
        }
        st.handles.clear();
    }

    TablesLease tables_; // first: released after the engine, which keeps pointers to the tables
    BrydHost* host_ = nullptr;
    std::unique_ptr<IWasmEngine> engine_;
    WasmRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_;
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextState>> contexts_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_; ///< contexts whose limits were cleared, state still held
    std::unordered_map<u64, std::unique_ptr<WasmScript>> scripts_; ///< by the handle given when they were loaded
    u64 nextHandle_ = 0;

public:
    Result<Variant> invokeFunction(WasmScript& script, InstanceState& st, std::string_view exportName,
                                   const FuncType& type, cysokl::Span<const Variant> args);
    /// The Status of a failed guest call, with its diagnostic.
    Status failure(WasmScript& script, InstanceState& st, const Status& call, const std::string& trap);
};

// --- Helpers of the host functions --------------------------------------------------------------------------------------

InstanceState& stateOf(IWasmInstance& instance) { return *static_cast<InstanceState*>(instance.user()); }
Binder& binderOf(InstanceState& st) { return *st.script->cx->binder; }
BrydHost& hostOf(InstanceState& st) { return st.script->runtime->host(); }

Result<std::span<std::byte>> memoryRange(IWasmInstance& instance, u32 ptr, u64 len) {
    const std::span<std::byte> memory = instance.memory();
    if (memory.empty()) {
        return Status(ErrorCode::InvalidState, "The Wasm module exports no memory");
    }
    if (static_cast<u64>(ptr) + len > memory.size()) {
        return Status(ErrorCode::OutOfRange, "Out-of-bounds pointer passed to the CyBryd ABI");
    }
    return memory.subspan(ptr, static_cast<usize>(len));
}

Result<std::string> readString(IWasmInstance& instance, u32 ptr, u32 len) {
    CY_TRY_ASSIGN(const std::span<std::byte> bytes, memoryRange(instance, ptr, len));
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

Result<CyValue> readValue(IWasmInstance& instance, u32 ptr) {
    CY_TRY_ASSIGN(const std::span<std::byte> bytes, memoryRange(instance, ptr, sizeof(CyValue)));
    CyValue v;
    std::memcpy(&v, bytes.data(), sizeof(CyValue));
    return v;
}

Status writeValue(IWasmInstance& instance, u32 ptr, const CyValue& v) {
    if (ptr == 0) {
        return Status::success(); // the guest does not want the result
    }
    CY_TRY_ASSIGN(const std::span<std::byte> bytes, memoryRange(instance, ptr, sizeof(CyValue)));
    std::memcpy(bytes.data(), &v, sizeof(CyValue));
    return Status::success();
}

u32 i32Of(u64 slot) noexcept { return static_cast<u32>(slot); }

/// Takes one more reference of `handle` into the instance (or drops it when the instance already holds one).
void adopt(InstanceState& st, ObjectHandle handle) {
    if (!st.handles.insert(handle.bits()).second) {
        (void)hostOf(st).objects().release(handle);
    }
}

/// The handle a script gives as bits: null, or one it holds. Handles are guessable (a slot and a generation), so any
/// other one is refused, whether it names an object or not.
Result<ObjectHandle> held(const InstanceState& st, u64 bits) {
    if (bits != 0 && !st.handles.contains(bits)) {
        return Status(ErrorCode::PermissionDenied, "This object was not given to this script, or it released it");
    }
    return ObjectHandle::fromBits(bits);
}

Result<Variant> makeCallable(InstanceState& st, u32 index, u32 ctx) {
    if (!st.hasDispatch) {
        return Status(ErrorCode::NotSupported, "The Wasm module exports no cy_dispatch(fn, ctx): it cannot hand functions to C++");
    }
    auto* target = new FunctionTarget{st.script->link.ref(), index, ctx};
    CY_TRY_ASSIGN(ScriptCallable callable, st.script->runtime->tracker().make(st.script->handle, kFunctionOps, target));
    return Variant(std::move(callable));
}

Result<Variant> toVariant(InstanceState& st, IWasmInstance& instance, const CyValue& v) {
    switch (static_cast<Kind>(v.kind)) {
    case Kind::Void: return Variant();
    case Kind::Bool: return Variant(v.get<i64>() != 0);
    case Kind::Int: return Variant(v.get<i64>());
    case Kind::UInt: return Variant(v.get<u64>());
    case Kind::Float: return Variant(v.get<f64>());
    case Kind::String: {
        const u32 ptr = v.get<u32>(0);
        const u32 len = v.get<u32>(4);
        if ((v.flags & kHostString) != 0) {
            const auto kept = st.strings.find(ptr);
            if (kept == st.strings.end()) {
                return Status(ErrorCode::InvalidArgument, "Unknown host string slot");
            }
            return Variant::fromOwnedString(kept->second);
        }
        CY_TRY_ASSIGN(const std::string text, readString(instance, ptr, len));
        return Variant::fromOwnedString(text);
    }
    case Kind::Object: {
        const u64 bits = v.get<u64>();
        if (bits == 0) {
            return Variant();
        }
        CY_TRY_ASSIGN(const ObjectHandle handle, held(st, bits));
        return binderOf(st).objectArg(handle);
    }
    case Kind::Function: return makeCallable(st, v.get<u32>(0), v.get<u32>(4));
    case Kind::Vec2: return Variant(v.get<cysigyr::Vec2f>());
    case Kind::Vec3: return Variant(v.get<cysigyr::Vec3f>());
    case Kind::Vec4: return Variant(v.get<cysigyr::Vec4f>());
    case Kind::Quat: return Variant(v.get<cysigyr::Quatf>());
    case Kind::DVec3: return Variant(v.get<cysigyr::DVec3>());
    }
    return Status(ErrorCode::InvalidArgument, "Unknown cy_value kind");
}

/// What a waiting string takes, itself and its place in the map.
constexpr usize stringCost(usize length) noexcept { return length + 96; }

/// A string for the guest, which takes it when it wants to (string_take): until then the host keeps it. All those that
/// wait hold at most what the memory quota of the script allows its own memory.
Result<CyValue> hostString(InstanceState& st, std::string_view text) {
    const usize limit = st.script->cx->limits.maxMemoryBytes;
    const usize cost = stringCost(text.size());
    if (limit != 0 && (cost > limit || st.stringBytes > limit - cost)) {
        st.script->runtime->limitExceeded(st, "memory quota");
        return Status(ErrorCode::OutOfMemory, "The strings that a Wasm script did not take exceed its memory quota");
    }
    st.strings.emplace(st.lastString + 1, text);
    ++st.lastString;
    st.stringBytes += cost;
    CyValue out = CyValue::of(Kind::String);
    out.flags = kHostString;
    out.put(st.lastString, 0);
    out.put(static_cast<u32>(text.size()), 4);
    return out;
}

Result<CyValue> fromVariant(InstanceState& st, const Variant& v) {
    using VK = cysigyr::VariantKind;
    CyValue out;
    switch (v.kind()) {
    case VK::Void: return CyValue::of(Kind::Void);
    case VK::Bool:
        out = CyValue::of(Kind::Bool);
        out.put<i64>(v.asBool().value_or(false) ? 1 : 0);
        return out;
    case VK::I8:
    case VK::I16:
    case VK::I32:
    case VK::I64:
    case VK::U8:
    case VK::U16:
    case VK::U32:
    case VK::Enum:
        out = CyValue::of(Kind::Int);
        out.put<i64>(numberFor<i64>(v).valueOr(0));
        return out;
    case VK::U64:
        out = CyValue::of(Kind::UInt);
        out.put<u64>(v.tryGet<u64>().value_or(0));
        return out;
    case VK::F32:
    case VK::F64:
        out = CyValue::of(Kind::Float);
        out.put<f64>(v.asF64().value_or(0.0));
        return out;
    case VK::Name: return hostString(st, v.tryGet<cysokl::Name>()->view());
    case VK::StringView:
    case VK::OwnedString: return hostString(st, v.asStringView().value_or(std::string_view{}));
    case VK::Vec2f:
        out = CyValue::of(Kind::Vec2);
        out.put(*v.tryGet<cysigyr::Vec2f>());
        return out;
    case VK::Vec3f:
        out = CyValue::of(Kind::Vec3);
        out.put(*v.tryGet<cysigyr::Vec3f>());
        return out;
    case VK::Vec4f:
        out = CyValue::of(Kind::Vec4);
        out.put(*v.tryGet<cysigyr::Vec4f>());
        return out;
    case VK::Quatf:
        out = CyValue::of(Kind::Quat);
        out.put(*v.tryGet<cysigyr::Quatf>());
        return out;
    case VK::DVec3:
        out = CyValue::of(Kind::DVec3);
        out.put(*v.tryGet<cysigyr::DVec3>());
        return out;
    case VK::TypedPtr:
    case VK::ConstTypedPtr: {
        CY_TRY_ASSIGN(Binder::Wrapped wrapped, binderOf(st).wrapResult(v, Ownership::Engine));
        out = CyValue::of(Kind::Object);
        if (wrapped.handle.isValid()) {
            adopt(st, wrapped.handle);
            out.put<u64>(wrapped.handle.bits());
        }
        return out;
    }
    case VK::Callable:
        return Status(ErrorCode::NotSupported, "A C++ callable cannot cross to Wasm");
    case VK::Uuid:
    case VK::EntityHandle:
    case VK::InlinePod:
    case VK::HeapObject:
        break;
    }
    return Status(ErrorCode::NotSupported, "This C++ value cannot cross to Wasm");
}

/// Runs a host function body: limits, exceptions, and the failure recorded for the host.
template <typename Fn>
Status guarded(IWasmInstance& instance, Fn&& body) noexcept {
    InstanceState& st = stateOf(instance);
    Status result;
    try {
        if (st.depth != 0 && st.deadline != Clock::time_point::max() && Clock::now() > st.deadline) {
            st.script->runtime->limitExceeded(st, "execution time");
            result = Status(ErrorCode::Timeout, "Wasm script exceeded its execution limits");
        } else {
            result = body(st);
        }
    } catch (const std::bad_alloc&) {
        result = Status(ErrorCode::OutOfMemory, "Out of memory in a CyBryd host call");
    } catch (...) {
        result = Status(ErrorCode::Internal, "Unexpected failure in a CyBryd host call");
    }
    if (result.failed() && st.lastStatus.ok()) {
        st.lastStatus = result;
    }
    return result;
}

/// The reference `ref` of the state, re-resolved against the current surface. `kind` is the expected kind.
Result<MemberRef*> resolve(InstanceState& st, u32 ref, RefKind kind) {
    if (ref == 0 || ref > st.refs.size() || st.refs[ref - 1].kind != kind) {
        return Status(ErrorCode::InvalidArgument, "Invalid CyBryd reference");
    }
    MemberRef& r = st.refs[ref - 1];
    Binder& binder = binderOf(st);
    if (r.surface != binder.surface().serial()) {
        r.surface = 0; // until all is found: a member that is gone leaves nothing to use
        CY_TRY_ASSIGN(r.type, binder.type(r.typeName));
        r.method = nullptr;
        r.field = nullptr;
        switch (kind) {
        case RefKind::Method:
            r.method = binder.surface().findMethod(*r.type, r.member);
            if (r.method == nullptr) {
                return Status(ErrorCode::PermissionDenied, "Method is not available to this script profile");
            }
            break;
        case RefKind::Field:
            r.field = binder.surface().findField(*r.type, r.member);
            if (r.field == nullptr) {
                return Status(ErrorCode::PermissionDenied, "Field is not available to this script profile");
            }
            break;
        case RefKind::Signal:
            if (binder.surface().findSignal(*r.type, r.member) == nullptr) {
                return Status(ErrorCode::PermissionDenied, "Signal is not available to this script profile");
            }
            break;
        case RefKind::Type:
            break;
        }
        r.surface = binder.surface().serial();
    }
    return &r;
}

/// Resolves a new reference (or finds the one already made) and writes its number to slots[0].
Status makeRef(IWasmInstance& instance, u64* slots, RefKind kind, u32 typeRef, u32 ptr, u32 len) {
    InstanceState& st = stateOf(instance);
    CY_TRY_ASSIGN(std::string name, readString(instance, ptr, len));
    std::string typeName;
    if (kind == RefKind::Type) {
        typeName = name;
    } else {
        CY_TRY_ASSIGN(MemberRef * type, resolve(st, typeRef, RefKind::Type));
        typeName = type->typeName;
    }
    std::string key = std::to_string(static_cast<int>(kind)) + "\n" + typeName + "\n" + (kind == RefKind::Type ? std::string() : name);
    if (const auto it = st.refIndex.find(key); it != st.refIndex.end()) {
        CY_TRY(resolve(st, it->second, kind).status());
        slots[0] = it->second;
        return Status::success();
    }
    MemberRef r;
    r.kind = kind;
    r.typeName = std::move(typeName);
    if (kind != RefKind::Type) {
        r.member = std::move(name);
    }
    st.refs.push_back(std::move(r));
    const auto id = static_cast<u32>(st.refs.size());
    if (Status s = resolve(st, id, kind).status(); s.failed()) {
        st.refs.pop_back();
        return s;
    }
    st.refIndex.emplace(std::move(key), id);
    slots[0] = id;
    return Status::success();
}

Status hostType(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState&) { return makeRef(in, s, RefKind::Type, 0, i32Of(s[0]), i32Of(s[1])); });
}
Status hostMethod(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState&) { return makeRef(in, s, RefKind::Method, i32Of(s[0]), i32Of(s[1]), i32Of(s[2])); });
}
Status hostField(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState&) { return makeRef(in, s, RefKind::Field, i32Of(s[0]), i32Of(s[1]), i32Of(s[2])); });
}
Status hostSignal(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState&) { return makeRef(in, s, RefKind::Signal, i32Of(s[0]), i32Of(s[1]), i32Of(s[2])); });
}

Status hostEnumValue(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(const std::string enumName, readString(in, i32Of(s[0]), i32Of(s[1])));
        CY_TRY_ASSIGN(const std::string name, readString(in, i32Of(s[2]), i32Of(s[3])));
        const ExposedEnum* e = binderOf(st).surface().findEnum(enumName);
        if (e == nullptr) {
            return Status(ErrorCode::PermissionDenied, "Enum is not available to this script profile");
        }
        const cysigyr::EnumEntry* entry = e->meta->findByName(name);
        if (entry == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown enum value");
        }
        s[0] = static_cast<u64>(entry->value);
        return Status::success();
    });
}

Status hostInvoke(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Method));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, ref->method->isStatic ? 0 : s[1]));
        const u32 argsPtr = i32Of(s[2]);
        const u32 argc = i32Of(s[3]);
        const u32 resultPtr = i32Of(s[4]);
        if (argc > kMaxArgs) {
            return Status(ErrorCode::InvalidArgument, "Too many arguments");
        }
        std::array<Variant, kMaxArgs> args{};
        for (u32 i = 0; i < argc; ++i) {
            CY_TRY_ASSIGN(const CyValue v, readValue(in, argsPtr + i * static_cast<u32>(sizeof(CyValue))));
            CY_TRY_ASSIGN(args[i], toVariant(st, in, v));
        }
        Binder& binder = binderOf(st);
        CY_TRY_ASSIGN(const Variant result,
                      binder.call(*ref->type, *ref->method, self, std::span<const Variant>(args.data(), argc)));
        if (resultPtr == 0) {
            return Status::success(); // the guest does not want the result
        }
        CY_TRY_ASSIGN(const CyValue out, fromVariant(st, result));
        return writeValue(in, resultPtr, out);
    });
}

Status hostGet(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Field));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, s[1]));
        CY_TRY_ASSIGN(const Variant value, binderOf(st).get(*ref->type, ref->member, self));
        CY_TRY_ASSIGN(const CyValue out, fromVariant(st, value));
        return writeValue(in, i32Of(s[2]), out);
    });
}

Status hostSet(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Field));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, s[1]));
        CY_TRY_ASSIGN(const CyValue v, readValue(in, i32Of(s[2])));
        CY_TRY_ASSIGN(const Variant value, toVariant(st, in, v));
        return binderOf(st).set(*ref->type, ref->member, self, value);
    });
}

Status hostConstruct(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Type));
        CY_TRY_ASSIGN(const ObjectHandle made, binderOf(st).construct(*ref->type));
        adopt(st, made);
        s[0] = made.bits();
        return Status::success();
    });
}

Status hostRelease(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        if (st.handles.erase(s[0]) != 0) {
            (void)hostOf(st).objects().release(ObjectHandle::fromBits(s[0]));
        }
        return Status::success();
    });
}

Status hostConnect(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Signal));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, s[1]));
        CY_TRY_ASSIGN(Variant fn, makeCallable(st, i32Of(s[2]), i32Of(s[3])));
        CY_TRY_ASSIGN(ScriptCallable callable, fn.extract<ScriptCallable>());
        Binder& binder = binderOf(st);
        CY_TRY_ASSIGN(const ExposedType* type, binder.typeOf(self));
        const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, st.script->handle);
        CY_TRY_ASSIGN(const cysigyr::SignalConnectionId id,
                      st.connections.connect(binder, *type, ref->member, self, std::move(callable), owner));
        s[0] = static_cast<u64>(id);
        return Status::success();
    });
}

Status hostDisconnect(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, i32Of(s[0]), RefKind::Signal));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, s[1]));
        const auto id = static_cast<cysigyr::SignalConnectionId>(s[2]);
        Binder& binder = binderOf(st);
        CY_TRY_ASSIGN(const ExposedType* type, binder.typeOf(self));
        return st.connections.disconnect(binder, *type, ref->member, self, id);
    });
}

Status hostArgCount(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        s[0] = st.frames.empty() ? 0u : static_cast<u64>(st.frames.back()->args.size());
        return Status::success();
    });
}

Status hostArg(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        const u32 index = i32Of(s[0]);
        if (st.frames.empty() || index >= st.frames.back()->args.size()) {
            return Status(ErrorCode::OutOfRange, "No such argument in the current call");
        }
        CY_TRY_ASSIGN(const CyValue out, fromVariant(st, st.frames.back()->args[index]));
        return writeValue(in, i32Of(s[1]), out);
    });
}

Status hostReturn(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        if (st.frames.empty()) {
            return Status(ErrorCode::InvalidState, "return_value outside a call from the host");
        }
        CY_TRY_ASSIGN(const CyValue v, readValue(in, i32Of(s[0])));
        CY_TRY_ASSIGN(Variant value, toVariant(st, in, v));
        st.frames.back()->result = std::move(value);
        return Status::success();
    });
}

Status hostStringTake(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        const u32 slot = i32Of(s[0]);
        const auto kept = st.strings.find(slot);
        if (kept == st.strings.end()) {
            return Status(ErrorCode::InvalidArgument, "Unknown host string slot");
        }
        const std::string& text = kept->second;
        const u32 capacity = i32Of(s[2]);
        const u32 n = static_cast<u32>(std::min<usize>(text.size(), capacity));
        CY_TRY_ASSIGN(const std::span<std::byte> dst, memoryRange(in, i32Of(s[1]), n));
        std::memcpy(dst.data(), text.data(), n);
        s[0] = static_cast<u32>(text.size());
        st.stringBytes -= stringCost(text.size());
        st.strings.erase(kept);
        return Status::success();
    });
}

Status hostLog(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(std::string text, readString(in, i32Of(s[0]), i32Of(s[1])));
        st.script->runtime->report(cysigyr::ScriptDiagnosticSeverity::Info, st.script->path, std::move(text), "wasm:log");
        return Status::success();
    });
}

Status hostFail(IWasmInstance& in, u64* s) noexcept {
    return guarded(in, [&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(std::string text, readString(in, i32Of(s[0]), i32Of(s[1])));
        st.script->runtime->report(cysigyr::ScriptDiagnosticSeverity::Error, st.script->path, std::move(text), "wasm:fail");
        return Status(ErrorCode::Cancelled, "The Wasm script failed (see the diagnostics)");
    });
}

/// Every call into the guest. When it fails, the functions it ended never gave their frames back: the stack of the
/// module goes back to where it was.
Status callGuest(InstanceState& st, std::string_view exportName, const FuncType& type, std::span<const u64> args,
                 std::span<u64> results, std::string& trap) {
    const std::optional<u32> stack = st.instance->stackPointer();
    const Status called = st.instance->call(exportName, type, args, results, trap);
    if (called.failed() && stack) {
        st.instance->setStackPointer(*stack);
    }
    return called;
}

// --- WasmRuntime members ------------------------------------------------------------------------------------------------

Result<std::shared_ptr<IWasmModule>> WasmRuntime::prepare(cysokl::ByteSpan bytes, std::string_view path,
                                                          WasmModuleInfo& info,
                                                          std::vector<cysigyr::ScriptDiagnostic>* out) {
    const auto diagnose = [&](std::string message, std::string_view code) {
        if (out != nullptr) {
            cysigyr::ScriptDiagnostic d{};
            d.runtimeName = std::string(kRuntimeName);
            d.virtualPath = std::string(path);
            d.message = std::move(message);
            d.code = std::string(code);
            out->push_back(std::move(d));
        } else {
            report(cysigyr::ScriptDiagnosticSeverity::Error, path, std::move(message), code);
        }
    };
    std::string error;
    auto parsed = parseModule(bytes, error);
    if (parsed.failed()) {
        diagnose(error, "wasm:parse");
        return Status(ErrorCode::InvalidData, "Invalid WebAssembly module (see the diagnostics)");
    }
    info = std::move(parsed).value();
    bool linkError = false;
    for (const WasmImport& imp : info.imports) {
        std::string problem;
        if (imp.kind != ExternKind::Function || imp.module != kImportModule) {
            problem = "imports '" + imp.module + "." + imp.name +
                      "': a module may only import functions of the module \"cybryd\"";
        } else if (const HostFunction* f = findHostFunction(tables_.get(), imp.name); f == nullptr) {
            problem = "imports 'cybryd." + imp.name + "', which is not in the CyBryd ABI (version " +
                      std::to_string(kAbiVersion) + ")";
        } else if (!(info.types[imp.typeIndex] == f->type)) {
            problem = "imports 'cybryd." + imp.name + "' as " + info.types[imp.typeIndex].toString() + ", expected " +
                      f->type.toString();
        }
        if (!problem.empty()) {
            diagnose("module " + problem, "wasm:link");
            linkError = true;
        }
    }
    if (const FuncType* d = info.exportedFunction("cy_dispatch"); d != nullptr && !(*d == tables_.get().dispatch)) {
        diagnose("export 'cy_dispatch' has the type " + d->toString() + ", expected (i32, i32) -> ()", "wasm:link");
        linkError = true;
    }
    if (linkError) {
        return Status(ErrorCode::InvalidData, "WebAssembly module does not match the CyBryd ABI (see the diagnostics)");
    }
    const std::vector<u8> adapted = adaptModule(bytes, info);
    auto compiled = engine_->compile(
        cysokl::ByteSpan(reinterpret_cast<const std::byte*>(adapted.data()), adapted.size()), error);
    if (compiled.failed()) {
        diagnose(error.empty() ? std::string("the engine refused the module") : error, "wasm:validate");
        return compiled.status().code() == ErrorCode::InvalidData
                   ? Status(ErrorCode::InvalidData, "Invalid WebAssembly module (see the diagnostics)")
                   : compiled.status();
    }
    return compiled;
}

Result<std::unique_ptr<InstanceState>> WasmRuntime::build(WasmScript& script, const cysigyr::ScriptLoadRequest& request) {
    if (request.kind == cysigyr::ScriptSourceKind::GraphJson) {
        return Status(ErrorCode::NotSupported, "The Wasm runtime loads WebAssembly binary modules");
    }
    auto st = std::make_unique<InstanceState>();
    st->script = &script;
    CY_TRY_ASSIGN(st->module, prepare(request.payload, script.path, st->info, nullptr));
    st->hasDispatch = st->info.exportedFunction("cy_dispatch") != nullptr;

    InstanceConfig config;
    config.user = st.get();
    config.maxMemoryBytes = script.cx->limits.maxMemoryBytes;
    config.stackBytes = options_.stackBytes;
    std::string error;
    {
        Entry entry(*this, script, *st);
        auto instance = engine_->instantiate(st->module, config, error);
        if (instance.failed()) {
            const Status recorded = st->lastStatus;
            report(cysigyr::ScriptDiagnosticSeverity::Error, script.path,
                   error.empty() ? std::string("the module could not be instantiated") : error, "wasm:instantiate");
            teardown(*st);
            return recorded.failed() ? recorded
                                     : Status(ErrorCode::InvalidData, "WebAssembly module failed to instantiate (see the diagnostics)");
        }
        st->instance = std::move(instance).value();
        st->instance->setLimits(script.cx->limits.maxInstructions, st->deadline);
        for (const std::string& name : st->info.start) {
            const Status called = callGuest(*st, name, FuncType{}, {}, {}, error);
            if (called.ok()) {
                continue;
            }
            const Status recorded = st->lastStatus;
            Status result;
            if (called.code() == ErrorCode::Timeout || recorded.failed()) {
                result = failure(script, *st, called, error);
            } else {
                report(cysigyr::ScriptDiagnosticSeverity::Error, script.path,
                       "the module failed while it started: " + error, "wasm:instantiate");
                result = Status(ErrorCode::InvalidData, "WebAssembly module failed to start (see the diagnostics)");
            }
            teardown(*st);
            return result;
        }
    }
    if (const FuncType* version = st->info.exportedFunction("cy_abi_version"); version != nullptr) {
        const FuncType expected = sig({}, {ValType::I32});
        std::array<u64, 1> result{};
        Entry entry(*this, script, *st);
        const bool ok = *version == expected &&
                        callGuest(*st, "cy_abi_version", *version, {}, result, error).ok() &&
                        static_cast<u32>(result[0]) == kAbiVersion;
        if (!ok) {
            report(cysigyr::ScriptDiagnosticSeverity::Error, script.path,
                   "module built for CyBryd ABI version " + std::to_string(static_cast<u32>(result[0])) +
                       ", this runtime implements version " + std::to_string(kAbiVersion),
                   "wasm:abi");
            teardown(*st);
            return Status(ErrorCode::VersionMismatch, "WebAssembly module built for another CyBryd ABI version");
        }
    }
    return st;
}

Status WasmRuntime::failure(WasmScript& script, InstanceState& st, const Status& call, const std::string& trap) {
    if (st.lastStatus.failed()) {
        const Status host = st.lastStatus;
        if (host.code() == ErrorCode::Timeout) {
            report(cysigyr::ScriptDiagnosticSeverity::Error, script.path, "script exceeded its execution limits", "wasm:limit");
        } else if (host.code() != ErrorCode::Cancelled) { // cybryd.fail already reported its message
            report(cysigyr::ScriptDiagnosticSeverity::Error, script.path,
                   std::string(host.message() != nullptr ? host.message() : "host call failed"), "wasm:runtime");
        }
        return host;
    }
    if (call.code() == ErrorCode::Timeout) {
        limitExceeded(st, "instruction or time budget");
        report(cysigyr::ScriptDiagnosticSeverity::Error, script.path, "script exceeded its execution limits", "wasm:limit");
        return Status(ErrorCode::Timeout, "Wasm script exceeded its execution limits");
    }
    report(cysigyr::ScriptDiagnosticSeverity::Error, script.path, trap.empty() ? std::string("trap") : trap, "wasm:trap");
    return Status(call.code() == ErrorCode::Ok ? ErrorCode::Internal : call.code(), "Wasm trap (see the diagnostics)");
}

Result<Variant> WasmRuntime::invokeFunction(WasmScript& script, InstanceState& st, std::string_view exportName,
                                            const FuncType& type, cysokl::Span<const Variant> args) {
    if (!type.isCallable()) {
        return Status(ErrorCode::NotSupported, "This export has parameter or result types the host cannot pass");
    }
    // The export's own parameters take the leading arguments; any further ones (strings, math values, ...) are
    // only read through cybryd.arg.
    if (args.size() < type.params.size() || args.size() > kMaxArgs) {
        return Status(ErrorCode::InvalidArgument, "Wrong number of arguments for this Wasm export");
    }
    std::array<u64, kMaxArgs> slots{};
    for (usize i = 0; i < type.params.size(); ++i) {
        const Variant& a = args[i];
        switch (type.params[i]) {
        case ValType::I32:
        case ValType::I64: {
            if (a.kind() == cysigyr::VariantKind::TypedPtr || a.kind() == cysigyr::VariantKind::ConstTypedPtr) {
                if (type.params[i] != ValType::I64) {
                    return Status(ErrorCode::InvalidArgument, "An object argument needs an i64 parameter");
                }
                CY_TRY_ASSIGN(Binder::Wrapped wrapped, script.cx->binder->wrapResult(a, Ownership::Engine));
                if (wrapped.handle.isValid()) {
                    adopt(st, wrapped.handle);
                }
                slots[i] = wrapped.handle.bits();
                break;
            }
            CY_TRY_ASSIGN(slots[i], integerSlot(a, type.params[i] == ValType::I32));
            break;
        }
        case ValType::F32: {
            CY_TRY_ASSIGN(const f32 f, numberFor<f32>(a));
            u32 bits = 0;
            std::memcpy(&bits, &f, sizeof(bits));
            slots[i] = bits;
            break;
        }
        case ValType::F64: {
            CY_TRY_ASSIGN(const f64 d, numberFor<f64>(a));
            std::memcpy(&slots[i], &d, sizeof(d));
            break;
        }
        default:
            return Status(ErrorCode::NotSupported, "Unsupported parameter type");
        }
    }
    Frame frame{args, std::nullopt};
    st.frames.push_back(&frame);
    std::array<u64, 1> results{};
    std::string trap;
    const Status called = [&] {
        struct Pop {
            InstanceState& s;
            ~Pop() { s.frames.pop_back(); }
        } pop{st};
        return callGuest(st, exportName, type, std::span<const u64>(slots.data(), type.params.size()),
                         std::span<u64>(results.data(), type.results.size()), trap);
    }();
    if (called.failed() || st.lastStatus.failed()) {
        return failure(script, st, called, trap);
    }
    if (frame.result) {
        return std::move(*frame.result);
    }
    if (type.results.empty()) {
        return Variant();
    }
    switch (type.results[0]) {
    case ValType::I32: return Variant(static_cast<i64>(static_cast<i32>(static_cast<u32>(results[0]))));
    case ValType::I64: return Variant(static_cast<i64>(results[0]));
    case ValType::F32: {
        f32 f = 0;
        const u32 bits = static_cast<u32>(results[0]);
        std::memcpy(&f, &bits, sizeof(f));
        return Variant(f);
    }
    case ValType::F64: {
        f64 d = 0;
        std::memcpy(&d, &results[0], sizeof(d));
        return Variant(d);
    }
    default: break;
    }
    return Variant();
}

Result<Variant> WasmRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                          cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    WasmScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown Wasm script");
    }
    if (!script->state || !script->state->instance) {
        return Status(ErrorCode::InvalidState, "The Wasm script did not load");
    }
    InstanceState& st = *script->state;
    const FuncType* type = st.info.exportedFunction(exportName);
    if (type == nullptr || exportName == "cy_dispatch") {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    Entry entry(*this, *script, st);
    if (!st.info.start.empty()) { // its initializers are exported under another name (adaptModule)
        if (const std::string name = initializerName(exportName);
            std::find(st.info.start.begin(), st.info.start.end(), name) != st.info.start.end()) {
            return invokeFunction(*script, st, name, *type, args);
        }
    }
    return invokeFunction(*script, st, exportName, *type, args);
}

Result<Variant> WasmRuntime::callFunction(WasmScript& script, const FunctionTarget& target, cysokl::Span<const Variant> args) {
    if (!script.state || !script.state->instance) {
        return Status(ErrorCode::InvalidState, "The Wasm script of this function is gone");
    }
    InstanceState& st = *script.state;
    Entry entry(*this, script, st);
    Frame frame{args, std::nullopt};
    st.frames.push_back(&frame);
    const std::array<u64, 2> slots{target.index, target.ctx};
    std::string trap;
    const Status called = [&] {
        struct Pop {
            InstanceState& s;
            ~Pop() { s.frames.pop_back(); }
        } pop{st};
        return callGuest(st, "cy_dispatch", tables_.get().dispatch, slots, {}, trap);
    }();
    if (called.failed() || st.lastStatus.failed()) {
        return failure(script, st, called, trap);
    }
    return frame.result ? std::move(*frame.result) : Variant();
}

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const FunctionTarget*>(target);
    try {
        return t->script.use("The Wasm script of this function is gone", [&](WasmScript& script) {
            return script.runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "Wasm function call failed");
    }
}

// --- Compiler: validation of external builds --------------------------------------------------------------------------

/// WebAssembly has no source language here: modules come from external toolchains. The "compiler" checks a
/// module against the engine and the CyBryd ABI (cybrydc check / compile) and passes it through unchanged.
class WasmValidator final : public IScriptCompiler {
public:
    explicit WasmValidator(WasmRuntime& runtime) : runtime_(runtime) {}

    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::OnDevice;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        std::scoped_lock lock(runtime_.mutex());
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        WasmModuleInfo info;
        auto module = runtime_.prepare(input.source, input.virtualPath, info, &out.diagnostics);
        if (module.failed()) {
            if (module.status().code() == ErrorCode::InvalidData) {
                return out; // the diagnostics carry the errors
            }
            return module.status();
        }
        out.artifact.assign(input.source.begin(), input.source.end());
        return out;
    }

private:
    WasmRuntime& runtime_;
};

WasmRuntime::WasmRuntime(TablesLease tables, std::unique_ptr<IWasmEngine> engine, const WasmRuntimeOptions& options)
    : tables_(std::move(tables)),
      engine_(std::move(engine)),
      options_(options),
      compiler_(std::make_unique<WasmValidator>(*this)) {}

using EngineFactory = Result<std::unique_ptr<IWasmEngine>> (*)(HostFunctions);
struct EngineEntry {
    std::string_view name;
    EngineFactory create;
};

std::vector<EngineEntry> engines() {
    std::vector<EngineEntry> list;
#if defined(CYBRYD_WASM_WAMR) && CYBRYD_WASM_WAMR
    list.push_back({kEngineWamr, &createWamrEngine});
#endif
#if defined(CYBRYD_WASM_WASM3) && CYBRYD_WASM_WASM3
    list.push_back({kEngineWasm3, &createWasm3Engine});
#endif
#if defined(CYBRYD_WASM_WASMTIME) && CYBRYD_WASM_WASMTIME
    list.push_back({kEngineWasmtime, &createWasmtimeEngine});
#endif
    return list;
}

} // namespace

std::vector<std::string_view> availableEngines() {
    std::vector<std::string_view> names;
    for (const EngineEntry& e : engines()) {
        names.push_back(e.name);
    }
    return names;
}

Result<std::unique_ptr<IBrydRuntime>> createWasmRuntime(const WasmRuntimeOptions& options) {
    for (const EngineEntry& e : engines()) {
        if (options.engine.empty() || options.engine == e.name) {
            TablesLease tables;
            CY_TRY_ASSIGN(std::unique_ptr<IWasmEngine> engine, e.create(tables.get().functions));
            return std::unique_ptr<IBrydRuntime>(
                std::make_unique<WasmRuntime>(std::move(tables), std::move(engine), options));
        }
    }
    return Status(ErrorCode::NotFound, "This Wasm engine is not in this build of CyBryd");
}

} // namespace cybryd::wasm
