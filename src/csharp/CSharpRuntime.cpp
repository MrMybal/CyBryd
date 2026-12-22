// CyBryd - csharp/CSharpRuntime.cpp
// The C# runtime. See CSharpRuntime.h for the execution model and CSharpAbi.h for the boundary with the bridge.
//
// Each script is one managed script instance (an assembly in its own AssemblyLoadContext, by number) plus its
// InstanceState here: the member references it resolved, the object handles it holds, the strings the host
// returned to it, its signal connections and the frames of the calls from C++. While C++ runs a script (an export,
// a delegate, a module initializer) the state is the thread's current one: the host functions the bridge calls act
// on it. A host function that fails returns its error code and keeps its message for HostApi.last_error; the
// bridge throws CyException, which fails the call from C++ with that code unless the script catches it.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/csharp/CSharpRuntime.h"

#include "CSharpAbi.h"
#include "ManagedHost.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ConnectionList.h"
#include "cybryd/sdk/ScriptLink.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cybryd::csharp {
namespace {

using namespace detail;
using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using abi::Kind;
using abi::RefKind;

constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;

// --- State ----------------------------------------------------------------------------------------------------------

class CSharpRuntime;
struct CsScript;

struct ContextState {
    ScriptContextId context = kDefaultContext;
    std::optional<Binder> binder;
    cysigyr::ScriptLimits limits{};
    u32 scripts = 0; ///< versions of scripts it holds, those that ended their service but still run included
};

/// A reference the script resolved: re-resolved by name when the context's surface was rebuilt.
struct MemberRef {
    RefKind kind = RefKind::Type;
    std::string typeName;
    std::string member;
    const ApiSurface* surface = nullptr;
    const ExposedType* type = nullptr;
    const ExposedMethod* method = nullptr;
    const ExposedField* field = nullptr;
};

/// A call from C++ into the script: the value set by HostApi.set_result.
struct Frame {
    std::optional<Variant> result;
};

/// The id the bridge gave a script instance, known once it is loaded: shared with the functions the script hands to
/// C++, which its module initializers may already do.
using ManagedId = std::shared_ptr<std::atomic<i32>>;

/// One managed script instance and everything it obtained from C++.
struct InstanceState {
    CsScript* script = nullptr;
    ManagedId managedId = std::make_shared<std::atomic<i32>>(0);
    std::vector<MemberRef> refs;
    std::unordered_map<std::string, u32> refIndex;
    std::unordered_set<u64> handles; ///< One reference held on each.
    ConnectionList connections;
    std::deque<std::string> strings; ///< Host strings given since the last host call (stable addresses).
    std::vector<Frame*> frames;

    // State of the current call from C++ (nested calls share it).
    u32 depth = 0;
    std::optional<abi::LimitKind> exceeded; ///< the limit it went over, as the bridge told
};

/// One version of a script: a hot reload makes a new one.
struct CsScript {
    explicit CsScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    CSharpRuntime* runtime = nullptr;
    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextState* cx = nullptr;
    std::unique_ptr<InstanceState> state;
    bool reloading = false; ///< its next version is starting
    std::unique_ptr<CsScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<CsScript> link; ///< how the functions it gave C++ reach it
};

struct FunctionTarget {
    ScriptLink<CsScript>::Ref script;
    ManagedId managedId;
    i64 fn = 0;
};

/// Where the bridge sends compiler and loader diagnostics, and compiled images.
struct Sink {
    CSharpRuntime* runtime = nullptr;
    std::string_view path;
    std::vector<cysigyr::ScriptDiagnostic>* out = nullptr; ///< nullptr: to the debug hook
    std::vector<std::byte>* artifact = nullptr;
};

thread_local InstanceState* tCurrent = nullptr;
/// The text of the last refusal on this thread, in a buffer of the thread rather than a std::string: a string of a
/// thread holds heap memory until the thread ends, after an application that counts what is left allocated at its
/// end has counted (the main thread's ends with the process). Longer messages are cut.
struct LastError {
    char text[512];
    usize size = 0;
};
thread_local LastError tLastError;

/// The bridge, once .NET started (process-wide: callables may outlive their runtime).
std::atomic<const abi::ManagedApi*> gBridge{nullptr};

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept;
void destroyFunctionTarget(void* target) noexcept {
    auto* t = static_cast<FunctionTarget*>(target);
    if (const abi::ManagedApi* api = gBridge.load(std::memory_order_acquire)) {
        if (const i32 id = t->managedId->load(std::memory_order_acquire); id != 0) {
            api->releaseFunction(id, t->fn);
        }
    }
    delete t;
}
std::string_view describeFunctionTarget(const void*) noexcept { return "C# delegate"; }
constexpr cysigyr::ScriptCallableOps kFunctionOps{&callFunctionTarget, &destroyFunctionTarget, &describeFunctionTarget};

// --- Host functions (defined after the runtime) -----------------------------------------------------------------------

i32 hostRef(i32 kind, u32 typeRef, const u8* name, i32 length, u32* out) noexcept;
i32 hostEnumValue(const u8* enumName, i32 enumLength, const u8* name, i32 length, i64* out) noexcept;
i32 hostInvoke(u32 method, u64 self, const abi::Value* args, i32 argc, abi::Value* result) noexcept;
i32 hostGet(u32 field, u64 self, abi::Value* result) noexcept;
i32 hostSet(u32 field, u64 self, const abi::Value* value) noexcept;
i32 hostConstruct(u32 type, u64* out) noexcept;
i32 hostRelease(u64 handle) noexcept;
i32 hostConnect(u32 signal, u64 self, i64 fn, i64* outId) noexcept;
i32 hostDisconnect(u32 signal, u64 self, i64 id) noexcept;
i32 hostSetResult(const abi::Value* value) noexcept;
i32 hostLog(i32 severity, const u8* message, i32 length, const u8* code, i32 codeLength, i32 line, i32 column) noexcept;
i32 hostLastError(u8* buffer, i32 capacity) noexcept;
void hostDiagnostic(void* sink, i32 severity, const u8* message, i32 length, i32 line, i32 column, i32 endLine,
                    i32 endColumn, const u8* code, i32 codeLength) noexcept;
void hostEmit(void* sink, const u8* bytes, i64 length) noexcept;
void hostLimit(i32 kind) noexcept;

const abi::HostApi kHostApi{
    sizeof(abi::HostApi), abi::kHostApiVersion, &hostRef,     &hostEnumValue, &hostInvoke,    &hostGet,
    &hostSet,             &hostConstruct,       &hostRelease, &hostConnect,   &hostDisconnect, &hostSetResult,
    &hostLog,             &hostLastError,       &hostDiagnostic, &hostEmit,     &hostLimit,
};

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

std::string_view text(const u8* bytes, i32 length) {
    return length > 0 && bytes != nullptr ? std::string_view(reinterpret_cast<const char*>(bytes), static_cast<usize>(length))
                                          : std::string_view{};
}

/// The Status of a failed managed call: the bridge's error code, its message in the diagnostics.
Status managedFailure(const InstanceState& st, i32 code) {
    const Status limit = !st.exceeded                                ? Status()
                         : *st.exceeded == abi::LimitKind::Memory ? Status(ErrorCode::OutOfMemory, "C# script exceeded its memory limit")
                         : *st.exceeded == abi::LimitKind::Depth  ? Status(ErrorCode::Overflow, "C# script exceeded its call depth limit")
                                                                  : Status(ErrorCode::Timeout, "C# script exceeded its execution limits");
    if (limit.failed() && static_cast<i32>(limit.code()) == code) { // else it caught that (a recursion) and failed otherwise
        return limit;
    }
    if (code <= 0 || code > static_cast<i32>(ErrorCode::Internal)) {
        return Status(ErrorCode::Internal, "The C# script failed (see the diagnostics)");
    }
    return Status(static_cast<ErrorCode>(code), "The C# script failed (see the diagnostics)");
}

// --- The runtime ----------------------------------------------------------------------------------------------------

class CSharpRuntime final : public IBrydRuntime {
public:
    explicit CSharpRuntime(const CSharpRuntimeOptions& options);
    ~CSharpRuntime() override {
        shutdown();
        detail::releaseManagedText(); // nothing of the language stays in the heap once it is gone
    }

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
        return C::HotReload | C::Bytecode | C::ExecutionContexts | C::InstructionQuotas;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The C# runtime must be registered through BrydHost");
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
            return Status(ErrorCode::InvalidState, "The C# runtime is not attached to a BrydHost");
        }
        CY_TRY_ASSIGN(ContextState * cx, context(request.context));
        CY_TRY_ASSIGN(std::unique_ptr<CsScript> script, startNew(*cx, request));
        const ScriptModuleHandle handle = script->handle;
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        CsScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown C# script");
        }
        if (request.context != script->cx->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This C# script is already being reloaded");
        }
        // The new version starts beside the old one, which goes once the new one is there: a version that does not
        // compile, or whose module initializers fail, leaves the old one as it was.
        script->reloading = true;
        Result<std::unique_ptr<CsScript>> fresh = startNew(*script->cx, request);
        const auto it = scripts_.find(handle.value()); // an initializer may have unloaded it
        if (it != scripts_.end()) {
            it->second->reloading = false;
        }
        if (fresh.failed()) {
            return fresh.status();
        }
        if (it == scripts_.end()) {
            drop(std::move(fresh).value());
            return Status(ErrorCode::NotFound, "The C# script was unloaded while its new version started");
        }
        drop(std::exchange(it->second, std::move(fresh).value()));
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown C# script");
        }
        std::unique_ptr<CsScript> script = std::move(it->second);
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

    /// The bridge, starting .NET on first use; nullptr (and the reason in `why`) when it cannot start.
    const abi::ManagedApi* bridge(std::string* why = nullptr) {
        const ManagedStart& started = startManaged(kHostApi, options_);
        if (started.api != nullptr) {
            gBridge.store(started.api, std::memory_order_release);
        } else if (why != nullptr) {
            *why = started.error;
        }
        return started.api;
    }

    void report(cysigyr::ScriptDiagnostic d) const noexcept {
        cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire);
        if (hook == nullptr) {
            return;
        }
        try {
            d.runtimeName = std::string(kRuntimeName);
            hook->onDiagnostic(d);
        } catch (...) {
            // Out of memory: the diagnostic is lost, the Status still tells the failure.
        }
    }

    void report(cysigyr::ScriptDiagnosticSeverity severity, std::string_view path, std::string message,
                std::string_view code) const noexcept {
        try {
            cysigyr::ScriptDiagnostic d{};
            d.severity = severity;
            d.virtualPath = std::string(path);
            d.message = std::move(message);
            d.code = std::string(code);
            report(std::move(d));
        } catch (...) {
        }
    }

    void limitExceeded(std::string_view reason) noexcept {
        violations_.fetch_add(1, std::memory_order_relaxed);
        if (cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire)) {
            hook->onLimitExceeded(kRuntimeName, reason);
        }
    }

    Result<Variant> callFunction(CsScript& script, const FunctionTarget& target, cysokl::Span<const Variant> args);

    /// One call from C++ into a script: makes its state the thread's current one. The outermost refreshes the API.
    class Entry {
    public:
        Entry(CSharpRuntime& runtime, CsScript& script, InstanceState& st)
            : runtime_(runtime), script_(script), st_(st), previous_(tCurrent) {
            if (st.depth++ == 0) {
                (void)script.cx->binder->refresh();
                st.exceeded.reset();
                runtime.invocations_.fetch_add(1, std::memory_order_relaxed);
            }
            tCurrent = &st;
        }
        ~Entry() {
            tCurrent = previous_;
            if (--st_.depth == 0) {
                st_.strings.clear();
                if (script_.dropped != nullptr) {
                    runtime_.drop(std::move(script_.dropped));
                }
            }
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

    private:
        CSharpRuntime& runtime_;
        CsScript& script_;
        InstanceState& st_;
        InstanceState* previous_;
    };

    /// The limits of a call, for the bridge: the script stops itself (managed/CyBryd/Budget.cs).
    static abi::CallLimits limitsOf(const CsScript& script) noexcept {
        const cysigyr::ScriptLimits& l = script.cx->limits;
        return {l.maxExecutionTimeUs, l.maxInstructions, l.maxMemoryBytes};
    }

    /// Arguments for the bridge (host strings kept in the state until the next host call).
    Result<std::vector<abi::Value>> toManaged(InstanceState& st, cysokl::Span<const Variant> args);

private:
    CsScript* find(ScriptModuleHandle handle) const noexcept {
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

    Result<std::unique_ptr<InstanceState>> build(CsScript& script, const cysigyr::ScriptLoadRequest& request);

    /// A new script (or a new version of one), loaded. Its handle names its callables and connections.
    Result<std::unique_ptr<CsScript>> startNew(ContextState& cx, const cysigyr::ScriptLoadRequest& request) {
        auto script = std::make_unique<CsScript>(mutex_);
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
    void drop(std::unique_ptr<CsScript> script) noexcept {
        if (script->state && script->state->depth != 0) {
            disown(*script->state);
            (void)tracker_.prune();
            CsScript& s = *script;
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

    /// Releases what a version of a script holds, its callables included, and unloads its managed instance.
    void teardown(InstanceState& st) noexcept {
        disown(st);
        if (const i32 id = st.managedId->exchange(0, std::memory_order_acq_rel); id != 0) {
            if (const abi::ManagedApi* api = gBridge.load(std::memory_order_acquire)) {
                (void)api->unload(id);
            }
        }
        for (const u64 bits : st.handles) {
            (void)host_->objects().release(ObjectHandle::fromBits(bits));
        }
        st.handles.clear();
    }

    BrydHost* host_ = nullptr;
    CSharpRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_;
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    std::atomic<u64> violations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextState>> contexts_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_; ///< contexts whose limits were cleared, state still held
    std::unordered_map<u64, std::unique_ptr<CsScript>> scripts_; ///< by the handle given when they were loaded
    u64 nextHandle_ = 0;
};

// --- Helpers of the host functions --------------------------------------------------------------------------------

Binder& binderOf(InstanceState& st) { return *st.script->cx->binder; }
BrydHost& hostOf(InstanceState& st) { return st.script->runtime->host(); }

/// Takes one more reference of `handle` into the state (or drops it when the state already holds one).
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

Result<Variant> makeCallable(InstanceState& st, i64 fn) {
    auto* target = new FunctionTarget{st.script->link.ref(), st.managedId, fn};
    CY_TRY_ASSIGN(ScriptCallable callable, st.script->runtime->tracker().make(st.script->handle, kFunctionOps, target));
    return Variant(std::move(callable));
}

Result<Variant> toVariant(InstanceState& st, const abi::Value& v) {
    switch (static_cast<Kind>(v.kind)) {
    case Kind::Void: return Variant();
    case Kind::Bool: return Variant(v.i != 0);
    case Kind::Int: return Variant(v.i);
    case Kind::UInt: return Variant(v.u);
    case Kind::Float: return Variant(v.f);
    case Kind::String:
        if (v.str.length < 0 || (v.str.length > 0 && v.str.bytes == nullptr)) {
            return Status(ErrorCode::InvalidArgument, "Invalid string");
        }
        return Variant::fromOwnedString(
            std::string_view(reinterpret_cast<const char*>(v.str.bytes), static_cast<usize>(v.str.length)));
    case Kind::Object: {
        if (v.u == 0) {
            return Variant();
        }
        CY_TRY_ASSIGN(const ObjectHandle handle, held(st, v.u));
        return binderOf(st).objectArg(handle);
    }
    case Kind::Function: return makeCallable(st, v.i);
    case Kind::Vec2: return Variant(cysigyr::Vec2f{v.v[0], v.v[1]});
    case Kind::Vec3: return Variant(cysigyr::Vec3f{v.v[0], v.v[1], v.v[2]});
    case Kind::Vec4: return Variant(cysigyr::Vec4f{v.v[0], v.v[1], v.v[2], v.v[3]});
    case Kind::Quat: return Variant(cysigyr::Quatf{v.v[0], v.v[1], v.v[2], v.v[3]});
    case Kind::DVec3: return Variant(cysigyr::DVec3{v.d[0], v.d[1], v.d[2]});
    }
    return Status(ErrorCode::InvalidArgument, "Unknown value kind");
}

abi::Value of(Kind k) {
    abi::Value v{};
    v.kind = static_cast<u32>(k);
    return v;
}

abi::Value hostString(InstanceState& st, std::string_view s) {
    const std::string& kept = st.strings.emplace_back(s);
    abi::Value out = of(Kind::String);
    out.str.bytes = reinterpret_cast<const u8*>(kept.data());
    out.str.length = static_cast<i64>(kept.size());
    return out;
}

Result<abi::Value> fromVariant(InstanceState& st, const Variant& v) {
    using VK = cysigyr::VariantKind;
    abi::Value out{};
    switch (v.kind()) {
    case VK::Void: return of(Kind::Void);
    case VK::Bool:
        out = of(Kind::Bool);
        out.i = v.asBool().value_or(false) ? 1 : 0;
        return out;
    case VK::I8:
    case VK::I16:
    case VK::I32:
    case VK::I64:
    case VK::U8:
    case VK::U16:
    case VK::U32:
    case VK::Enum:
        out = of(Kind::Int);
        out.i = integerOf(v).value_or(0);
        return out;
    case VK::U64:
        out = of(Kind::UInt);
        out.u = v.tryGet<u64>().value_or(0);
        return out;
    case VK::F32:
    case VK::F64:
        out = of(Kind::Float);
        out.f = v.asF64().value_or(0.0);
        return out;
    case VK::Name: return hostString(st, v.tryGet<cysokl::Name>()->view());
    case VK::StringView:
    case VK::OwnedString: return hostString(st, v.asStringView().value_or(std::string_view{}));
    case VK::Vec2f: {
        const cysigyr::Vec2f x = *v.tryGet<cysigyr::Vec2f>();
        out = of(Kind::Vec2);
        out.v[0] = x.x;
        out.v[1] = x.y;
        return out;
    }
    case VK::Vec3f: {
        const cysigyr::Vec3f x = *v.tryGet<cysigyr::Vec3f>();
        out = of(Kind::Vec3);
        out.v[0] = x.x;
        out.v[1] = x.y;
        out.v[2] = x.z;
        return out;
    }
    case VK::Vec4f: {
        const cysigyr::Vec4f x = *v.tryGet<cysigyr::Vec4f>();
        out = of(Kind::Vec4);
        out.v[0] = x.x;
        out.v[1] = x.y;
        out.v[2] = x.z;
        out.v[3] = x.w;
        return out;
    }
    case VK::Quatf: {
        const cysigyr::Quatf x = *v.tryGet<cysigyr::Quatf>();
        out = of(Kind::Quat);
        out.v[0] = x.x;
        out.v[1] = x.y;
        out.v[2] = x.z;
        out.v[3] = x.w;
        return out;
    }
    case VK::DVec3: {
        const cysigyr::DVec3 x = *v.tryGet<cysigyr::DVec3>();
        out = of(Kind::DVec3);
        out.d[0] = x.x;
        out.d[1] = x.y;
        out.d[2] = x.z;
        return out;
    }
    case VK::TypedPtr:
    case VK::ConstTypedPtr: {
        CY_TRY_ASSIGN(Binder::Wrapped wrapped, binderOf(st).wrapResult(v, Ownership::Engine));
        out = of(Kind::Object);
        if (wrapped.handle.isValid()) {
            adopt(st, wrapped.handle);
            out.u = wrapped.handle.bits();
        }
        return out;
    }
    case VK::Callable: return Status(ErrorCode::NotSupported, "A C++ callable cannot cross to C#");
    case VK::Uuid:
    case VK::EntityHandle:
    case VK::InlinePod:
    case VK::HeapObject: break;
    }
    return Status(ErrorCode::NotSupported, "This C++ value cannot cross to C#");
}

i32 failWith(const Status& status) noexcept {
    const char* message = status.message() != nullptr ? status.message() : "C++ call failed";
    tLastError.size = std::min<usize>(std::strlen(message), sizeof(tLastError.text));
    std::memcpy(tLastError.text, message, tLastError.size);
    return static_cast<i32>(status.code());
}

/// Runs a host function body on the current script: exceptions, the failure kept for last_error. The limits were looked
/// at by the bridge (Cy.cs).
template <typename Fn>
i32 guarded(Fn&& body) noexcept {
    InstanceState* st = tCurrent;
    if (st == nullptr) {
        return failWith(Status(ErrorCode::InvalidState, "No C# script call from the host runs on this thread"));
    }
    Status result;
    try {
        st->strings.clear(); // the bridge copied every host string of the previous call
        result = body(*st);
    } catch (const std::bad_alloc&) {
        result = Status(ErrorCode::OutOfMemory, "Out of memory in a CyBryd host call");
    } catch (...) {
        result = Status(ErrorCode::Internal, "Unexpected failure in a CyBryd host call");
    }
    return result.ok() ? 0 : failWith(result);
}

/// The reference `ref` of the state, re-resolved against the current surface. `kind` is the expected kind.
Result<MemberRef*> resolve(InstanceState& st, u32 ref, RefKind kind) {
    if (ref == 0 || ref > st.refs.size() || st.refs[ref - 1].kind != kind) {
        return Status(ErrorCode::InvalidArgument, "Invalid CyBryd reference");
    }
    MemberRef& r = st.refs[ref - 1];
    Binder& binder = binderOf(st);
    if (r.surface != &binder.surface()) {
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
        case RefKind::Type: break;
        }
        r.surface = &binder.surface();
    }
    return &r;
}

i32 hostRef(i32 kindValue, u32 typeRef, const u8* name, i32 length, u32* out) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        if (kindValue < 0 || kindValue > static_cast<i32>(RefKind::Signal) || out == nullptr) {
            return Status(ErrorCode::InvalidArgument, "Invalid reference kind");
        }
        const auto kind = static_cast<RefKind>(kindValue);
        std::string member(text(name, length));
        std::string typeName;
        if (kind == RefKind::Type) {
            typeName = member;
        } else {
            CY_TRY_ASSIGN(MemberRef * type, resolve(st, typeRef, RefKind::Type));
            typeName = type->typeName;
        }
        std::string key = std::to_string(kindValue) + "\n" + typeName + "\n" + (kind == RefKind::Type ? std::string() : member);
        if (const auto it = st.refIndex.find(key); it != st.refIndex.end()) {
            CY_TRY(resolve(st, it->second, kind).status());
            *out = it->second;
            return Status::success();
        }
        MemberRef r;
        r.kind = kind;
        r.typeName = std::move(typeName);
        if (kind != RefKind::Type) {
            r.member = std::move(member);
        }
        st.refs.push_back(std::move(r));
        const auto id = static_cast<u32>(st.refs.size());
        if (Status s = resolve(st, id, kind).status(); s.failed()) {
            st.refs.pop_back();
            return s;
        }
        st.refIndex.emplace(std::move(key), id);
        *out = id;
        return Status::success();
    });
}

i32 hostEnumValue(const u8* enumName, i32 enumLength, const u8* name, i32 length, i64* out) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        const ExposedEnum* e = binderOf(st).surface().findEnum(text(enumName, enumLength));
        if (e == nullptr) {
            return Status(ErrorCode::PermissionDenied, "Enum is not available to this script profile");
        }
        const cysigyr::EnumEntry* entry = e->meta->findByName(text(name, length));
        if (entry == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown enum value");
        }
        *out = static_cast<i64>(entry->value);
        return Status::success();
    });
}

Status writeResult(InstanceState& st, const Variant& value, abi::Value* result) {
    if (result == nullptr) {
        return Status::success();
    }
    CY_TRY_ASSIGN(*result, fromVariant(st, value));
    return Status::success();
}

i32 hostInvoke(u32 method, u64 self, const abi::Value* args, i32 argc, abi::Value* result) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, method, RefKind::Method));
        if (argc < 0 || static_cast<usize>(argc) > kMaxArgs || (argc > 0 && args == nullptr)) {
            return Status(ErrorCode::InvalidArgument, "Too many arguments");
        }
        CY_TRY_ASSIGN(const ObjectHandle object, held(st, ref->method->isStatic ? 0 : self));
        std::array<Variant, kMaxArgs> values{};
        for (i32 i = 0; i < argc; ++i) {
            CY_TRY_ASSIGN(values[static_cast<usize>(i)], toVariant(st, args[i]));
        }
        CY_TRY_ASSIGN(const Variant out,
                      binderOf(st).call(*ref->type, *ref->method, object,
                                        std::span<const Variant>(values.data(), static_cast<usize>(argc))));
        return writeResult(st, out, result);
    });
}

i32 hostGet(u32 field, u64 self, abi::Value* result) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, field, RefKind::Field));
        CY_TRY_ASSIGN(const ObjectHandle object, held(st, self));
        CY_TRY_ASSIGN(const Variant value, binderOf(st).get(*ref->type, ref->member, object));
        return writeResult(st, value, result);
    });
}

i32 hostSet(u32 field, u64 self, const abi::Value* value) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, field, RefKind::Field));
        if (value == nullptr) {
            return Status(ErrorCode::InvalidArgument, "No value");
        }
        CY_TRY_ASSIGN(const ObjectHandle object, held(st, self));
        CY_TRY_ASSIGN(const Variant v, toVariant(st, *value));
        return binderOf(st).set(*ref->type, ref->member, object, v);
    });
}

i32 hostConstruct(u32 type, u64* out) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, type, RefKind::Type));
        CY_TRY_ASSIGN(const ObjectHandle made, binderOf(st).construct(*ref->type));
        adopt(st, made);
        *out = made.bits();
        return Status::success();
    });
}

i32 hostRelease(u64 handle) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        if (st.handles.erase(handle) != 0) {
            (void)hostOf(st).objects().release(ObjectHandle::fromBits(handle));
        }
        return Status::success();
    });
}

i32 hostConnect(u32 signal, u64 selfBits, i64 fn, i64* outId) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, signal, RefKind::Signal));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, selfBits));
        CY_TRY_ASSIGN(Variant made, makeCallable(st, fn));
        CY_TRY_ASSIGN(ScriptCallable callable, made.extract<ScriptCallable>());
        Binder& binder = binderOf(st);
        CY_TRY_ASSIGN(const ExposedType* type, binder.typeOf(self));
        const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, st.script->handle);
        CY_TRY_ASSIGN(const cysigyr::SignalConnectionId id,
                      st.connections.connect(binder, *type, ref->member, self, std::move(callable), owner));
        *outId = static_cast<i64>(id);
        return Status::success();
    });
}

i32 hostDisconnect(u32 signal, u64 selfBits, i64 idValue) noexcept {
    return guarded([&](InstanceState& st) -> Status {
        CY_TRY_ASSIGN(MemberRef * ref, resolve(st, signal, RefKind::Signal));
        CY_TRY_ASSIGN(const ObjectHandle self, held(st, selfBits));
        const auto id = static_cast<cysigyr::SignalConnectionId>(idValue);
        Binder& binder = binderOf(st);
        CY_TRY_ASSIGN(const ExposedType* type, binder.typeOf(self));
        return st.connections.disconnect(binder, *type, ref->member, self, id);
    });
}

i32 hostSetResult(const abi::Value* value) noexcept {
    InstanceState* st = tCurrent;
    if (st == nullptr || st->frames.empty() || value == nullptr) {
        return failWith(Status(ErrorCode::InvalidState, "set_result outside a call from the host"));
    }
    try {
        Result<Variant> v = toVariant(*st, *value);
        if (v.failed()) {
            return failWith(v.status());
        }
        st->frames.back()->result = std::move(v).value();
        return 0;
    } catch (...) {
        return failWith(Status(ErrorCode::OutOfMemory, "Out of memory in a CyBryd host call"));
    }
}

i32 hostLog(i32 severity, const u8* message, i32 length, const u8* code, i32 codeLength, i32 line, i32 column) noexcept {
    InstanceState* st = tCurrent;
    if (st == nullptr) {
        return failWith(Status(ErrorCode::InvalidState, "No C# script call from the host runs on this thread"));
    }
    try {
        cysigyr::ScriptDiagnostic d{};
        d.severity = static_cast<cysigyr::ScriptDiagnosticSeverity>(std::clamp(severity, 0, 2));
        d.virtualPath = st->script->path;
        d.message = std::string(text(message, length));
        d.code = std::string(text(code, codeLength));
        d.line = static_cast<u32>(std::max(line, 0));
        d.column = static_cast<u32>(std::max(column, 0));
        st->script->runtime->report(std::move(d));
    } catch (...) {
    }
    return 0;
}

i32 hostLastError(u8* buffer, i32 capacity) noexcept {
    const auto n = static_cast<i32>(std::min<usize>(tLastError.size, static_cast<usize>(std::max(capacity, 0))));
    if (n > 0 && buffer != nullptr) {
        std::memcpy(buffer, tLastError.text, static_cast<usize>(n));
    }
    return static_cast<i32>(tLastError.size);
}

void hostDiagnostic(void* sinkPtr, i32 severity, const u8* message, i32 length, i32 line, i32 column, i32 endLine,
                    i32 endColumn, const u8* code, i32 codeLength) noexcept {
    auto* sink = static_cast<Sink*>(sinkPtr);
    if (sink == nullptr) {
        return;
    }
    try {
        cysigyr::ScriptDiagnostic d{};
        d.severity = static_cast<cysigyr::ScriptDiagnosticSeverity>(std::clamp(severity, 0, 2));
        d.runtimeName = std::string(kRuntimeName);
        d.virtualPath = std::string(sink->path);
        d.message = std::string(text(message, length));
        d.code = std::string(text(code, codeLength));
        d.line = static_cast<u32>(std::max(line, 0));
        d.column = static_cast<u32>(std::max(column, 0));
        d.endLine = static_cast<u32>(std::max(endLine, 0));
        d.endColumn = static_cast<u32>(std::max(endColumn, 0));
        if (sink->out != nullptr) {
            sink->out->push_back(std::move(d));
        } else {
            sink->runtime->report(std::move(d));
        }
    } catch (...) {
    }
}

void hostEmit(void* sinkPtr, const u8* bytes, i64 length) noexcept {
    auto* sink = static_cast<Sink*>(sinkPtr);
    if (sink == nullptr || sink->artifact == nullptr || bytes == nullptr || length <= 0) {
        return;
    }
    try {
        const auto* b = reinterpret_cast<const std::byte*>(bytes);
        sink->artifact->assign(b, b + length);
    } catch (...) {
        sink->artifact->clear();
    }
}

/// The bridge, on the thread of a script that went over a limit (once per call from the host).
void hostLimit(i32 kind) noexcept {
    InstanceState* st = tCurrent;
    if (st == nullptr) {
        return;
    }
    st->exceeded = static_cast<abi::LimitKind>(kind);
    switch (*st->exceeded) {
    case abi::LimitKind::Budget: st->script->runtime->limitExceeded("instruction or time budget"); break;
    case abi::LimitKind::Memory: st->script->runtime->limitExceeded("memory"); break;
    case abi::LimitKind::Depth: st->script->runtime->limitExceeded("call depth"); break;
    }
}

// --- CSharpRuntime members ----------------------------------------------------------------------------------------

Result<std::unique_ptr<InstanceState>> CSharpRuntime::build(CsScript& script, const cysigyr::ScriptLoadRequest& request) {
    if (request.kind == cysigyr::ScriptSourceKind::GraphJson) {
        return Status(ErrorCode::NotSupported, "The C# runtime loads C# sources and .NET assemblies");
    }
    std::string why;
    const abi::ManagedApi* api = bridge(&why);
    if (api == nullptr) {
        report(cysigyr::ScriptDiagnosticSeverity::Error, script.path, ".NET is not available: " + why,
               "csharp:runtime");
        return Status(ErrorCode::Unavailable, ".NET is not available (see the diagnostics)");
    }
    if (request.payload.size() > static_cast<usize>(std::numeric_limits<i32>::max())) {
        return Status(ErrorCode::OutOfRange, "Script too large");
    }
    // An assembly is loaded as such whatever the request says (a device given the compiled form of a source).
    const cysokl::ByteSpan payload = request.payload;
    const bool image = payload.size() >= 2 && payload[0] == std::byte{'M'} && payload[1] == std::byte{'Z'};
    const bool source = request.kind == cysigyr::ScriptSourceKind::TextSource && !image;
    auto st = std::make_unique<InstanceState>();
    st->script = &script;
    Sink sink{this, script.path, nullptr, nullptr};
    i32 id = 0;
    i32 code = 0;
    {
        Entry entry(*this, script, *st); // module initializers may call the host
        const abi::CallLimits limits = limitsOf(script); // of those: compiling the source is not the script's time
        code = api->load(&sink, reinterpret_cast<const u8*>(script.path.data()), static_cast<i32>(script.path.size()),
                         reinterpret_cast<const u8*>(request.payload.data()), static_cast<i32>(request.payload.size()),
                         source ? 1 : 0, &limits, &id);
    }
    if (code != 0) {
        teardown(*st);
        if (code == static_cast<i32>(ErrorCode::InvalidData)) {
            return Status(ErrorCode::InvalidData, "The C# script does not compile or load (see the diagnostics)");
        }
        if (code == static_cast<i32>(ErrorCode::Unavailable)) {
            return Status(ErrorCode::Unavailable, "No C# compiler: load a compiled assembly (see the diagnostics)");
        }
        return managedFailure(*st, code);
    }
    st->managedId->store(id, std::memory_order_release);
    return st;
}

Result<std::vector<abi::Value>> CSharpRuntime::toManaged(InstanceState& st, cysokl::Span<const Variant> args) {
    if (args.size() > kMaxArgs) {
        return Status(ErrorCode::InvalidArgument, "Too many arguments");
    }
    std::vector<abi::Value> values;
    values.reserve(args.size());
    for (const Variant& a : args) {
        CY_TRY_ASSIGN(abi::Value v, fromVariant(st, a));
        values.push_back(v);
    }
    return values;
}

Result<Variant> CSharpRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                            cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    CsScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown C# script");
    }
    const abi::ManagedApi* api = gBridge.load(std::memory_order_acquire);
    const i32 id = script->state ? script->state->managedId->load(std::memory_order_acquire) : 0;
    if (id == 0 || api == nullptr) {
        return Status(ErrorCode::InvalidState, "The C# script did not load");
    }
    InstanceState& st = *script->state;
    const auto* name = reinterpret_cast<const u8*>(exportName.data());
    const auto nameLength = static_cast<i32>(exportName.size());
    if (api->hasExport(id, name, nameLength) == 0) {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    Entry entry(*this, *script, st);
    CY_TRY_ASSIGN(const std::vector<abi::Value> values, toManaged(st, args));
    Frame frame;
    st.frames.push_back(&frame);
    const abi::CallLimits limits = limitsOf(*script);
    const i32 code = [&] {
        struct Pop {
            InstanceState& s;
            ~Pop() { s.frames.pop_back(); }
        } pop{st};
        return api->invoke(id, name, nameLength, values.data(), static_cast<i32>(values.size()), &limits);
    }();
    if (code != 0) {
        return managedFailure(st, code);
    }
    return frame.result ? std::move(*frame.result) : Variant();
}

Result<Variant> CSharpRuntime::callFunction(CsScript& script, const FunctionTarget& target, cysokl::Span<const Variant> args) {
    const abi::ManagedApi* api = gBridge.load(std::memory_order_acquire);
    const i32 id = target.managedId->load(std::memory_order_acquire);
    if (id == 0 || !script.state || api == nullptr) {
        return Status(ErrorCode::InvalidState, "The C# script of this function is gone, or has not started yet");
    }
    InstanceState& st = *script.state;
    Entry entry(*this, script, st);
    CY_TRY_ASSIGN(const std::vector<abi::Value> values, toManaged(st, args));
    Frame frame;
    st.frames.push_back(&frame);
    const abi::CallLimits limits = limitsOf(script);
    const i32 code = [&] {
        struct Pop {
            InstanceState& s;
            ~Pop() { s.frames.pop_back(); }
        } pop{st};
        return api->dispatch(id, target.fn, values.data(), static_cast<i32>(values.size()), &limits);
    }();
    if (code != 0) {
        return managedFailure(st, code);
    }
    return frame.result ? std::move(*frame.result) : Variant();
}

Result<Variant> callFunctionTarget(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const FunctionTarget*>(target);
    try {
        return t->script.use("The C# script of this function is gone", [&](CsScript& script) {
            return script.runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "C# function call failed");
    }
}

// --- Compiler -------------------------------------------------------------------------------------------------------

/// Roslyn in process: editor, cybrydc and desktop builds (needs the .NET SDK). Not on the device.
class CSharpCompiler final : public IScriptCompiler {
public:
    explicit CSharpCompiler(CSharpRuntime& runtime) : runtime_(runtime) {}

    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::TypeCheck | CompilerCapabilities::DebugInfo;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        // Not under the script lock: Roslyn may take seconds, it is thread-safe and touches no script.
        const abi::ManagedApi* api = runtime_.bridge();
        if (api == nullptr) {
            return Status(ErrorCode::Unavailable, ".NET is not available: the C# compiler cannot run");
        }
        if (input.source.size() > static_cast<usize>(std::numeric_limits<i32>::max())) {
            return Status(ErrorCode::OutOfRange, "Source too large");
        }
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        Sink sink{&runtime_, input.virtualPath, &out.diagnostics, &out.artifact};
        const i32 code = api->compile(&sink, reinterpret_cast<const u8*>(input.virtualPath.data()),
                                      static_cast<i32>(input.virtualPath.size()),
                                      reinterpret_cast<const u8*>(input.source.data()),
                                      static_cast<i32>(input.source.size()), input.options.debugInfo ? 1 : 0);
        if (code == static_cast<i32>(ErrorCode::Unavailable)) {
            return Status(ErrorCode::Unavailable, "No C# compiler: the .NET SDK (Roslyn) was not found");
        }
        if (code != 0) {
            return Status(ErrorCode::Internal, "The C# compiler failed (see the diagnostics)");
        }
        if (out.hasErrors()) {
            out.artifact.clear();
        }
        return out;
    }

private:
    CSharpRuntime& runtime_;
};

CSharpRuntime::CSharpRuntime(const CSharpRuntimeOptions& options)
    : options_(options), compiler_(std::make_unique<CSharpCompiler>(*this)) {}

} // namespace

std::unique_ptr<IBrydRuntime> createCSharpRuntime(const CSharpRuntimeOptions& options) {
    return std::make_unique<CSharpRuntime>(options);
}

bool managedRuntimeAvailable(const CSharpRuntimeOptions& options, std::string* why) {
    const ManagedStart& started = startManaged(kHostApi, options);
    if (started.api != nullptr) {
        gBridge.store(started.api, std::memory_order_release);
        return true;
    }
    if (why != nullptr) {
        *why = started.error;
    }
    return false;
}

} // namespace cybryd::csharp
