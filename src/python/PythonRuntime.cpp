// CyBryd - python/PythonRuntime.cpp
// The Python runtime. See PythonRuntime.h for the model, cyngine.py for what scripts see.
//
// Locks: a runtime's mutex, then the GIL (never the other way). Python code only reaches C++ through `_cyngine`
// during a call from CyBryd, on that call's thread (tCall), which already holds both: a Python thread a script
// started never waits on a runtime's mutex while holding the GIL. The identity cache of C++ objects and the
// registry of runtimes (for releases from __del__, on any thread) are used under the GIL.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "PythonCommon.h"

#include "CyngineSource.h"

#include "cybryd/core/BrydHost.h"
#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ScriptLink.h"
#include "cybryd/sdk/Trace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cybryd::python {
namespace {

using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using detail::Gil;
using detail::Ref;

constexpr usize kMaxArgs = cysigyr::MethodMeta::kMaxParams;

class PythonRuntime;
struct ContextState;
struct PyScript;

/// A signal connection a script made, holding one reference on the object's handle (see the Luau runtime).
struct Connection {
    ObjectHandle object;
    std::string signal;
    cysigyr::SignalConnectionId id = cysigyr::kInvalidSignalConnection;
};

/// One version of a script: a hot reload makes a new one.
struct PyScript {
    explicit PyScript(ScriptMutex mutex) : link(std::move(mutex), *this) {}

    ScriptModuleHandle handle; ///< of this version: its callables and connections are made under it
    std::string path;
    ContextState* ctx = nullptr;
    PyObject* module = nullptr; ///< the script's module (strong reference, GIL)
    bool loaded = false;
    std::vector<Connection> connections;
    bool reloading = false; ///< its next version is starting
    u32 running = 0;        ///< calls from C++ into it in progress
    std::unique_ptr<PyScript> dropped; ///< itself, once unloaded or replaced while it runs: its last call ends it
    ScriptLink<PyScript> link; ///< how the functions it gave C++ reach it
};

/// What a runtime keeps per execution context (profile): its binder, limits, and the enum classes built for it.
struct ContextState {
    ScriptContextId context = kDefaultContext;
    std::optional<Binder> binder;
    cysigyr::ScriptLimits limits{};
    bool warned = false; ///< the "limits are not enforced" warning was given
    u32 depth = 0;
    bool settle = false; ///< something to collect or drop once no call is in progress
    u32 scripts = 0;     ///< versions of scripts it holds, those that ended their service but still run included
    std::unordered_map<std::string, std::pair<u64, PyObject*>> enums; ///< script name -> (enum id, IntEnum class)
};

/// The call from CyBryd running on this thread: what `_cyngine` works against.
struct Call {
    PythonRuntime* runtime = nullptr;
    ContextState* ctx = nullptr;
    PyScript* script = nullptr;
    Call* previous = nullptr;
};

thread_local Call* tCall = nullptr;
/// The C++ failure behind the last exception `_cyngine` raised on this thread (reset by each outermost call).
thread_local Status tLastStatus;

/// The classes of cyngine.py the C++ side creates or recognizes (set once by `_cyngine._register`, never freed).
struct Classes {
    PyTypeObject* object = nullptr;
    PyTypeObject* type = nullptr;
    PyObject* method = nullptr;
    PyObject* signal = nullptr;
    PyTypeObject* native = nullptr;
    PyTypeObject* vec2 = nullptr;
    PyTypeObject* vec3 = nullptr;
    PyTypeObject* vec4 = nullptr;
    PyTypeObject* quat = nullptr;
    PyTypeObject* dvec3 = nullptr;
    PyObject* error = nullptr;
    PyObject* accessError = nullptr;
    PyObject* makeEnum = nullptr;
};
Classes gPy;

/// Interned attribute names.
struct Names {
    PyObject* runtime = nullptr; ///< "_cy_runtime"
    PyObject* bits = nullptr;    ///< "_cy_bits"
    PyObject* id = nullptr;      ///< "_cy_id"
    PyObject* name = nullptr;    ///< "_cy_name"
    PyObject* fn = nullptr;      ///< "_cy_fn"
};
Names gNames;

constexpr const char* kCapsuleName = "cybryd.ScriptCallable";

// --- Runtimes alive (C++ objects released from __del__ find their runtime here) --------------------------------

std::mutex gRuntimesMutex;
std::unordered_map<u64, PythonRuntime*> gRuntimes;
u64 gNextRuntimeId = 0;

// --- Script functions handed to C++ ------------------------------------------------------------------------------

struct PyFunctionTarget {
    PythonRuntime* runtime = nullptr; ///< there as long as the script is
    ScriptLink<PyScript>::Ref script;
    PyObject* fn = nullptr; ///< strong reference
};

Result<Variant> callPyFunction(void* target, cysokl::Span<const Variant> args) noexcept;

void destroyPyFunction(void* target) noexcept {
    auto* t = static_cast<PyFunctionTarget*>(target);
    if (Py_IsInitialized() != 0) {
        Gil gil;
        Py_XDECREF(t->fn);
    }
    delete t;
}

std::string_view describePyFunction(const void*) noexcept { return "python function"; }

constexpr cysigyr::ScriptCallableOps kPyFunctionOps{&callPyFunction, &destroyPyFunction, &describePyFunction};

// --- Small helpers ---------------------------------------------------------------------------------------------

PyObject* weakTarget(PyObject* ref) noexcept { // new reference, nullptr when dead
#if PY_VERSION_HEX >= 0x030D0000
    PyObject* out = nullptr;
    if (PyWeakref_GetRef(ref, &out) < 0) {
        PyErr_Clear();
        return nullptr;
    }
    return out;
#else
    PyObject* live = PyWeakref_GetObject(ref); // borrowed, Py_None when dead
    return live == nullptr || live == Py_None ? nullptr : Py_NewRef(live);
#endif
}

PyObject* text(std::string_view s) noexcept {
    return PyUnicode_DecodeUTF8(s.data(), static_cast<Py_ssize_t>(s.size()), "surrogateescape");
}

/// Raises the cyngine exception of a failed CyBryd status (AccessError for PermissionDenied, else Error) and keeps
/// the status for the host. Returns nullptr.
PyObject* raiseStatus(const Status& status) {
    tLastStatus = status;
    PyObject* cls = status.code() == ErrorCode::PermissionDenied ? gPy.accessError : gPy.error;
    if (cls == nullptr) {
        cls = PyExc_RuntimeError;
    }
    Ref args(Py_BuildValue("(ss)", status.message() != nullptr ? status.message() : "C++ call failed",
                           cysokl::toString(status.code())));
    if (args) {
        PyErr_SetObject(cls, args.get());
    }
    return nullptr;
}

PyObject* raiseError(const char* message) { return raiseStatus(Status(ErrorCode::InvalidState, message)); }

/// The call running on this thread; nullptr with an exception when there is none.
Call* currentCall() {
    if (tCall == nullptr) {
        raiseError("The cyngine API is only available during a call from CyBryd, on its thread");
    }
    return tCall;
}

/// The stem of a virtual path: "scripts/tools/build.py" -> "build".
std::string stemOf(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (const usize dot = name.rfind('.'); dot != std::string_view::npos && dot != 0) {
        name = name.substr(0, dot);
    }
    return name.empty() ? std::string("script") : std::string(name);
}

// --- The runtime -------------------------------------------------------------------------------------------------

class PythonRuntime final : public IBrydRuntime {
public:
    explicit PythonRuntime(const PythonRuntimeOptions& options) : options_(options), trace_(std::string(kRuntimeName)) {
        std::scoped_lock lock(gRuntimesMutex);
        id_ = ++gNextRuntimeId;
        gRuntimes.emplace(id_, this);
    }
    ~PythonRuntime() override {
        shutdown();
        // Under the GIL when CPython runs: no __del__ is releasing an object of this runtime meanwhile.
        if (Py_IsInitialized() != 0) {
            Gil gil;
            std::scoped_lock lock(gRuntimesMutex);
            gRuntimes.erase(id_);
        } else {
            std::scoped_lock lock(gRuntimesMutex);
            gRuntimes.erase(id_);
        }
    }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return compiler_.get(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return &pythonStubsTarget(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        using C = cysigyr::ScriptRuntimeCapabilities;
        return C::HotReload | C::Bytecode | C::ExecutionContexts;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The Python runtime must be registered through BrydHost");
        }
        return Status::success(); // CPython starts at the first load
    }

    void shutdown() noexcept override {
        std::scoped_lock lock(*mutex_);
        if (!started_) {
            scripts_.clear();
            contexts_.clear();
            return;
        }
        Gil gil;
        for (auto& [id, script] : scripts_) {
            drop(std::move(script));
        }
        scripts_.clear();
        (void)tracker_.invalidateAll();
        for (auto& [id, ctx] : contexts_) {
            dropEnums(*ctx);
        }
        contexts_.clear();
        (void)PyGC_Collect(); // objects only the scripts held release their handles now
        for (auto& [bits, ref] : objects_) {
            Py_DECREF(ref);
        }
        objects_.clear();
        started_ = false;
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        const trace::CallScope traced(trace_.site("load", request.virtualPath));
        CY_TRY(checkKind(request));
        CY_TRY(start());
        Gil gil;
        CY_TRY_ASSIGN(ContextState* ctx, contextState(request.context));
        warnLimits(*ctx, std::string(request.virtualPath));
        CY_TRY_ASSIGN(std::unique_ptr<PyScript> script, runNew(*ctx, request));
        const ScriptModuleHandle handle = script->handle;
        scripts_.emplace(handle.value(), std::move(script));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        std::scoped_lock lock(*mutex_);
        PyScript* script = find(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown Python script");
        }
        if (request.context != script->ctx->context) {
            return Status(ErrorCode::InvalidArgument, "A reload keeps the script's context: unload and load instead");
        }
        if (script->reloading) {
            return Status(ErrorCode::InvalidState, "This Python script is already being reloaded");
        }
        const trace::CallScope traced(trace_.site("reload", request.virtualPath));
        CY_TRY(checkKind(request));
        Gil gil;
        // The new version runs beside the old one, which goes once the new one is there: a version that does not
        // compile, or that fails when its body runs, leaves the old one as it was.
        const ScriptContextId context = script->ctx->context;
        script->reloading = true;
        Result<std::unique_ptr<PyScript>> fresh = runNew(*script->ctx, request);
        const auto it = scripts_.find(handle.value()); // the body may have unloaded it
        if (it != scripts_.end()) {
            it->second->reloading = false;
        }
        if (fresh.failed()) {
            return fresh.status();
        }
        if (it == scripts_.end()) {
            drop(std::move(fresh).value());
            collect();
            closeIfReleased(context);
            return Status(ErrorCode::NotFound, "The Python script was unloaded while its new version started");
        }
        drop(std::exchange(it->second, std::move(fresh).value()));
        collect();
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown Python script");
        }
        Gil gil;
        const ScriptContextId context = it->second->ctx->context;
        std::unique_ptr<PyScript> script = std::move(it->second);
        scripts_.erase(it);
        drop(std::move(script));
        collect(); // releases the objects the script held, cycles included
        closeIfReleased(context);
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        (void)deltaSeconds;
        {
            std::scoped_lock lock(*mutex_);
            (void)tracker_.prune();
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
                released_.push_back(context); // BrydHost::releaseContext: dropped once it has no script left
            } catch (...) {
                return;
            }
        }
        refreshLimits();
        if (started_) {
            Gil gil;
            closeIfReleased(context);
        }
    }

    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override { hook_.store(hook, std::memory_order_release); }
    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override { (void)bp; }
    void clearBreakpoints() noexcept override {}

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        (void)moduleId; // types are resolved by name or id on use, through the binder refreshed at each call
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        std::scoped_lock lock(*mutex_);
        cysigyr::ScriptRuntimeStats s{};
        s.loadedModules = scripts_.size();
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        return s;
    }

    // --- Used by `_cyngine` (GIL held) -------------------------------------------------------------------------

    [[nodiscard]] u64 id() const noexcept { return id_; }
    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }

    /// The cyngine.Object of `handle`, which carries one reference that the object takes over (or drops when the
    /// C++ object already has its Python object: one C++ object, one Python object).
    PyObject* wrapObject(ObjectHandle handle) {
        ObjectTable& objects = host_->objects();
        if (const auto it = objects_.find(handle.bits()); it != objects_.end()) {
            if (PyObject* live = weakTarget(it->second)) {
                (void)objects.release(handle);
                return live;
            }
        }
        PyObject* o = gPy.object->tp_alloc(gPy.object, 0);
        if (o == nullptr) {
            (void)objects.release(handle);
            return nullptr;
        }
        Ref rid(PyLong_FromUnsignedLongLong(id_));
        Ref bits(PyLong_FromUnsignedLongLong(handle.bits()));
        // The runtime first: __del__ releases the handle once _cy_bits is set.
        if (!rid || !bits || PyObject_GenericSetAttr(o, gNames.runtime, rid.get()) != 0 ||
            PyObject_GenericSetAttr(o, gNames.bits, bits.get()) != 0) {
            Py_DECREF(o);
            (void)objects.release(handle);
            return nullptr;
        }
        PyObject* ref = PyWeakref_NewRef(o, nullptr);
        if (ref == nullptr) {
            Py_DECREF(o); // releases the handle
            return nullptr;
        }
        try {
            auto [it, inserted] = objects_.try_emplace(handle.bits(), ref);
            if (!inserted) {
                Py_DECREF(it->second); // a dead entry of this handle
                it->second = ref;
            }
        } catch (const std::bad_alloc&) {
            Py_DECREF(ref);
            Py_DECREF(o);
            return PyErr_NoMemory();
        }
        return o;
    }

    /// cyngine.Object.__del__: drops the object's reference on its handle.
    void releaseObject(PyObject* self, u64 bits) noexcept {
        if (const auto it = objects_.find(bits); it != objects_.end()) {
            PyObject* live = weakTarget(it->second);
            if (live == nullptr || live == self) {
                Py_DECREF(it->second);
                objects_.erase(it);
            }
            Py_XDECREF(live);
        }
        (void)host_->objects().release(ObjectHandle::fromBits(bits));
    }

    [[nodiscard]] CallableTracker& tracker() noexcept { return tracker_; }

    Result<Variant> callFunction(PyScript& script, const PyFunctionTarget& target, cysokl::Span<const Variant> args);

    /// The IntEnum class of an exposed enum in `ctx`, cached (new reference).
    PyObject* enumClass(ContextState& ctx, const ExposedEnum& exposed);

private:
    /// One call from C++ into Python, on this thread: what `_cyngine` works against. The outermost call of a context
    /// refreshes its API surface; the outermost call of the thread resets the kept failure.
    class Entry {
    public:
        Entry(PythonRuntime& runtime, ContextState& ctx, PyScript& script) : ctx_(ctx) {
            call_.runtime = &runtime;
            call_.ctx = &ctx;
            call_.script = &script;
            call_.previous = tCall;
            if (ctx.depth++ == 0) {
                (void)ctx.binder->refresh();
            }
            if (tCall == nullptr) {
                tLastStatus = Status::success();
            }
            ++script.running;
            tCall = &call_;
        }
        ~Entry() {
            tCall = call_.previous;
            --ctx_.depth;
            call_.runtime->left(ctx_, *call_.script);
        }
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

    private:
        Call call_;
        ContextState& ctx_;
    };

    PyScript* find(ScriptModuleHandle handle) const noexcept {
        const auto it = scripts_.find(handle.value());
        return it != scripts_.end() ? it->second.get() : nullptr;
    }

    /// Starts CPython (once per process) and puts this runtime's paths on sys.path.
    Status start() {
        if (started_) {
            return Status::success();
        }
        if (const Status interpreter = detail::ensureInterpreter(options_); interpreter.failed()) {
            // Why CPython did not start goes to the diagnostics (the host's log), not to stderr.
            if (const char* why = detail::startDetail(); *why != '\0') {
                cysigyr::ScriptDiagnostic d{};
                d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
                d.code = "python:start";
                d.message = why;
                report(std::move(d));
            }
            return interpreter;
        }
        Gil gil;
        PyObject* path = PySys_GetObject("path"); // borrowed
        if (path != nullptr && PyList_Check(path)) {
            for (auto it = options_.paths.rbegin(); it != options_.paths.rend(); ++it) {
                Ref entry(text(*it));
                if (entry && PySequence_Contains(path, entry.get()) == 0) {
                    (void)PyList_Insert(path, 0, entry.get());
                }
            }
        }
        PyErr_Clear();
        started_ = true;
        return Status::success();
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
        for (auto& [id, ctx] : contexts_) {
            ctx->limits = limitsFor(id);
        }
    }

    Result<ContextState*> contextState(ScriptContextId context) {
        if (const auto it = contexts_.find(context); it != contexts_.end()) {
            return it->second.get();
        }
        CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, context));
        auto ctx = std::make_unique<ContextState>();
        ctx->context = context;
        ctx->limits = limitsFor(context);
        ctx->binder.emplace(std::move(binder));
        ContextState* raw = ctx.get();
        contexts_.emplace(context, std::move(ctx));
        return raw;
    }

    /// Python enforces no limit: a script loaded under a profile with limits is told so, once per context.
    void warnLimits(ContextState& ctx, const std::string& path) {
        if (ctx.warned || ctx.limits == cysigyr::ScriptLimits::unlimited()) {
            return;
        }
        ctx.warned = true;
        cysigyr::ScriptDiagnostic d{};
        d.severity = cysigyr::ScriptDiagnosticSeverity::Warning;
        d.virtualPath = path;
        d.code = "python:limits";
        d.message = "Python scripts are not sandboxed: the limits of this profile are not enforced (editor only)";
        report(std::move(d));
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
            return Status(ErrorCode::InvalidState, "The Python runtime is not attached to a BrydHost");
        }
        switch (request.kind) {
        case cysigyr::ScriptSourceKind::TextSource:
            return Status::success();
        case cysigyr::ScriptSourceKind::PrecompiledBytecode:
            return options_.allowBytecode ? Status::success()
                                          : Status(ErrorCode::PermissionDenied, "This Python runtime does not accept .pyc");
        case cysigyr::ScriptSourceKind::GraphJson:
            break;
        }
        return Status(ErrorCode::NotSupported, "The Python runtime loads Python source or .pyc");
    }

    /// The code object of a request; nullptr with a Python error set.
    static PyObject* codeOf(const cysigyr::ScriptLoadRequest& request, const std::string& path) {
        if (request.kind == cysigyr::ScriptSourceKind::PrecompiledBytecode) {
            return detail::loadPyc(request.payload, path);
        }
        return detail::compileSource(
            std::string_view(reinterpret_cast<const char*>(request.payload.data()), request.payload.size()), path);
    }

    /// The pending error of a request that did not compile: reported, as a status.
    Status compileFailure(const cysigyr::ScriptLoadRequest& request) {
        const bool bytecode = request.kind == cysigyr::ScriptSourceKind::PrecompiledBytecode;
        report(detail::takeDiagnostic(request.virtualPath, bytecode ? "python:bytecode" : "python:syntax"));
        return bytecode ? Status(ErrorCode::InvalidData, "The .pyc does not load in this CPython (see the diagnostics)")
                        : Status(ErrorCode::InvalidData, "Python compile error (see the diagnostics)");
    }

    /// The pending error of a script call: reported, as a status (the C++ failure behind it when there is one).
    Status failure(std::string_view path) {
        if (PyErr_ExceptionMatches(PyExc_MemoryError) != 0) {
            report(detail::takeDiagnostic(path, "python:memory"));
            return Status(ErrorCode::OutOfMemory, "Python script ran out of memory");
        }
        const bool syntax = detail::pendingSyntaxError(); // compile() or import of a broken module at run time
        report(detail::takeDiagnostic(path, syntax ? "python:syntax" : "python:runtime"));
        if (tLastStatus.failed()) {
            return tLastStatus;
        }
        return Status(ErrorCode::Internal, "Python script error (see the diagnostics)");
    }

    /// Compiles and runs a script in a new module.
    Status run(PyScript& script, const cysigyr::ScriptLoadRequest& request) {
        Entry entry(*this, *script.ctx, script);
        Ref code(codeOf(request, script.path));
        if (!code) {
            return compileFailure(request);
        }
        const std::string name = stemOf(script.path);
        script.module = PyModule_New(name.c_str());
        if (script.module == nullptr) {
            return failure(script.path);
        }
        PyObject* dict = PyModule_GetDict(script.module); // borrowed
        Ref file(text(script.path));
        if (!file || PyDict_SetItemString(dict, "__builtins__", PyEval_GetBuiltins()) != 0 ||
            PyDict_SetItemString(dict, "__file__", file.get()) != 0) {
            return failure(script.path);
        }
        Ref result(PyEval_EvalCode(code.get(), dict, dict));
        if (!result) {
            return failure(script.path);
        }
        script.loaded = true;
        return Status::success();
    }

    /// A new script (or a new version of one), its body run. Its handle names its callables and connections.
    Result<std::unique_ptr<PyScript>> runNew(ContextState& ctx, const cysigyr::ScriptLoadRequest& request) {
        auto script = std::make_unique<PyScript>(mutex_);
        script->handle = ScriptModuleHandle(++nextHandle_);
        script->path = std::string(request.virtualPath);
        script->ctx = &ctx;
        ++ctx.scripts;
        if (Status st = run(*script, request); st.failed()) {
            const ScriptContextId context = ctx.context;
            drop(std::move(script));
            collect();
            closeIfReleased(context);
            return st;
        }
        return script;
    }

    /// Takes a version of a script out of service. What it gave C++ (functions, connections) goes now, and so does the
    /// rest unless the script is running: unloaded or reloaded by a call it makes, it ends with its last call.
    void drop(std::unique_ptr<PyScript> script) noexcept {
        if (script->running == 0) {
            bury(std::move(script));
            return;
        }
        disown(*script);
        PyScript& s = *script;
        s.dropped = std::move(script);
    }

    /// The end of a version of a script that does not run.
    void bury(std::unique_ptr<PyScript> script) noexcept {
        ContextState& ctx = *script->ctx;
        teardown(*script);
        script.reset();
        --ctx.scripts;
    }

    /// The end of a call from C++ into a script (see Entry).
    void left(ContextState& ctx, PyScript& script) noexcept {
        if (--script.running == 0 && script.dropped != nullptr) {
            bury(std::move(script.dropped));
            ctx.settle = true;
        }
        if (ctx.depth == 0 && ctx.settle) {
            ctx.settle = false;
            collect();
            closeIfReleased(ctx.context); // last: the state may be gone
        }
    }

    /// Undoes the connections of a script and invalidates the functions it gave C++.
    void disown(PyScript& script) noexcept {
        ContextState& ctx = *script.ctx;
        for (const Connection& c : script.connections) {
            if (auto type = ctx.binder->typeOf(c.object); type.ok()) {
                (void)ctx.binder->disconnect(*type.value(), c.signal, c.object, c.id);
            }
            (void)host_->objects().release(c.object);
        }
        script.connections.clear();
        (void)tracker_.invalidateModule(script.handle); // drops the script's functions held by C++
    }

    void teardown(PyScript& script) noexcept {
        disown(script);
        if (script.module != nullptr) {
            // Clearing the globals breaks the cycles functions <-> globals: what the script held goes now.
            PyDict_Clear(PyModule_GetDict(script.module));
            Py_CLEAR(script.module);
        }
        script.loaded = false;
        PyErr_Clear();
    }

    /// Releases what dropped scripts left in cycles.
    void collect() noexcept {
        (void)tracker_.prune();
        (void)PyGC_Collect();
        PyErr_Clear();
    }

    static void dropEnums(ContextState& ctx) noexcept {
        for (auto& [name, entry] : ctx.enums) {
            Py_XDECREF(entry.second);
        }
        ctx.enums.clear();
    }

    /// Drops the state of a released context (clearContextLimits) once no script of it is left. GIL held.
    void closeIfReleased(ScriptContextId context) noexcept {
        if (std::find(released_.begin(), released_.end(), context) == released_.end()) {
            return;
        }
        const auto it = contexts_.find(context);
        if (it == contexts_.end()) {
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
        dropEnums(*it->second);
        contexts_.erase(it);
        std::erase(released_, context);
    }

    u64 id_ = 0;
    BrydHost* host_ = nullptr;
    PythonRuntimeOptions options_;
    std::unique_ptr<IScriptCompiler> compiler_ = createPythonCompiler(options_);
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    bool started_ = false;
    std::unordered_map<ScriptContextId, std::unique_ptr<ContextState>> contexts_;
    std::unordered_map<ScriptContextId, cysigyr::ScriptLimits> limits_;
    std::vector<ScriptContextId> released_;
    std::unordered_map<u64, std::unique_ptr<PyScript>> scripts_; ///< by the handle given when they were loaded
    std::unordered_map<u64, PyObject*> objects_; ///< handle bits -> weak reference to its cyngine.Object (GIL)
    u64 nextHandle_ = 0;
    trace::SiteCache trace_;
};

// --- Values --------------------------------------------------------------------------------------------------

PyObject* toPython(Call& call, const Variant& value);
bool fromPython(Call& call, PyObject* o, Variant& out);

/// The handle of a cyngine.Object of this runtime; false with an exception otherwise.
bool handleOf(Call& call, PyObject* o, ObjectHandle& out) {
    if (gPy.object == nullptr || PyObject_TypeCheck(o, gPy.object) == 0) {
        PyErr_Format(PyExc_TypeError, "expected a C++ object, got %s", Py_TYPE(o)->tp_name);
        return false;
    }
    Ref rid(PyObject_GenericGetAttr(o, gNames.runtime));
    Ref bits(PyObject_GenericGetAttr(o, gNames.bits));
    if (!rid || !bits) {
        return false;
    }
    if (PyLong_AsUnsignedLongLong(rid.get()) != call.runtime->id()) {
        raiseError("This C++ object belongs to another CyBryd host");
        return false;
    }
    out = ObjectHandle::fromBits(PyLong_AsUnsignedLongLong(bits.get()));
    return PyErr_Occurred() == nullptr;
}

const ExposedType* typeOfObject(Call& call, ObjectHandle self) {
    auto type = call.ctx->binder->typeOf(self);
    if (type.failed()) {
        raiseStatus(type.status());
        return nullptr;
    }
    return type.value();
}

/// The exposed type of a cyngine.Type; nullptr with an exception.
const ExposedType* typeOfProxy(Call& call, PyObject* proxy) {
    if (gPy.type == nullptr || PyObject_TypeCheck(proxy, gPy.type) == 0) {
        PyErr_Format(PyExc_TypeError, "expected a cyngine type, got %s", Py_TYPE(proxy)->tp_name);
        return nullptr;
    }
    Ref id(PyObject_GenericGetAttr(proxy, gNames.id));
    if (!id) {
        return nullptr;
    }
    const u64 value = PyLong_AsUnsignedLongLong(id.get());
    if (PyErr_Occurred() != nullptr) {
        return nullptr;
    }
    const ExposedType* type = call.ctx->binder->surface().findType(TypeId::fromValue(value));
    if (type == nullptr) {
        raiseStatus(Status(ErrorCode::PermissionDenied, "Type is not available to this script profile"));
    }
    return type;
}

PyObject* makeTypeProxy(const ExposedType& type) {
    PyObject* o = gPy.type->tp_alloc(gPy.type, 0);
    if (o == nullptr) {
        return nullptr;
    }
    Ref id(PyLong_FromUnsignedLongLong(type.typeId().value()));
    Ref name(text(type.scriptName));
    if (!id || !name || PyObject_GenericSetAttr(o, gNames.id, id.get()) != 0 ||
        PyObject_GenericSetAttr(o, gNames.name, name.get()) != 0) {
        Py_DECREF(o);
        return nullptr;
    }
    return o;
}

void destroyCapsule(PyObject* capsule) {
    delete static_cast<ScriptCallable*>(PyCapsule_GetPointer(capsule, kCapsuleName));
}

PyObject* makeNativeFunction(const ScriptCallable& callable) {
    auto* copy = new (std::nothrow) ScriptCallable(callable);
    if (copy == nullptr) {
        return PyErr_NoMemory();
    }
    Ref capsule(PyCapsule_New(copy, kCapsuleName, &destroyCapsule));
    if (!capsule) {
        delete copy;
        return nullptr;
    }
    PyObject* o = gPy.native->tp_alloc(gPy.native, 0);
    if (o == nullptr) {
        return nullptr;
    }
    if (PyObject_GenericSetAttr(o, gNames.fn, capsule.get()) != 0) {
        Py_DECREF(o);
        return nullptr;
    }
    return o;
}

const ScriptCallable* nativeOf(PyObject* o) {
    Ref capsule(PyObject_GenericGetAttr(o, gNames.fn));
    if (!capsule) {
        return nullptr;
    }
    return static_cast<const ScriptCallable*>(PyCapsule_GetPointer(capsule.get(), kCapsuleName));
}

template <typename V>
PyObject* makeMath(PyTypeObject* cls, const V& v) {
    if constexpr (std::is_same_v<V, cysigyr::Vec2f>) {
        return PyObject_CallFunction(reinterpret_cast<PyObject*>(cls), "dd", f64{v.x}, f64{v.y});
    } else if constexpr (std::is_same_v<V, cysigyr::Vec3f>) {
        return PyObject_CallFunction(reinterpret_cast<PyObject*>(cls), "ddd", f64{v.x}, f64{v.y}, f64{v.z});
    } else if constexpr (std::is_same_v<V, cysigyr::DVec3>) {
        return PyObject_CallFunction(reinterpret_cast<PyObject*>(cls), "ddd", v.x, v.y, v.z);
    } else {
        return PyObject_CallFunction(reinterpret_cast<PyObject*>(cls), "dddd", f64{v.x}, f64{v.y}, f64{v.z}, f64{v.w});
    }
}

/// The components of a math value (a tuple of floats of the expected size); false with an exception otherwise.
template <usize N>
bool components(PyObject* o, std::array<f64, N>& out) {
    if (!PyTuple_Check(o) || PyTuple_GET_SIZE(o) != static_cast<Py_ssize_t>(N)) {
        PyErr_SetString(PyExc_TypeError, "malformed math value");
        return false;
    }
    for (usize i = 0; i < N; ++i) {
        out[i] = PyFloat_AsDouble(PyTuple_GET_ITEM(o, static_cast<Py_ssize_t>(i)));
        if (out[i] == -1.0 && PyErr_Occurred() != nullptr) {
            return false;
        }
    }
    return true;
}

PyObject* PythonRuntime::enumClass(ContextState& ctx, const ExposedEnum& exposed) {
    const cysigyr::EnumMeta& meta = *exposed.meta;
    const std::string name(exposed.scriptName);
    if (const auto it = ctx.enums.find(name); it != ctx.enums.end() && it->second.first == meta.id.value()) {
        return Py_NewRef(it->second.second);
    }
    Ref entries(PyList_New(0));
    if (!entries) {
        return nullptr;
    }
    for (const cysigyr::EnumEntry& entry : meta.entries) {
        Ref pair(Py_BuildValue("(NL)", text(std::string_view(entry.name)), static_cast<long long>(entry.value)));
        if (!pair || PyList_Append(entries.get(), pair.get()) != 0) {
            return nullptr;
        }
    }
    Ref nameText(text(name));
    if (!nameText) {
        return nullptr;
    }
    PyObject* cls = PyObject_CallFunctionObjArgs(gPy.makeEnum, nameText.get(), entries.get(), nullptr);
    if (cls == nullptr) {
        return nullptr;
    }
    auto& slot = ctx.enums[name];
    Py_XDECREF(slot.second);
    slot = {meta.id.value(), Py_NewRef(cls)};
    return cls;
}

PyObject* toPython(Call& call, const Variant& value) {
    using K = cysigyr::VariantKind;
    switch (value.kind()) {
    case K::Void:
        Py_RETURN_NONE;
    case K::Bool:
        return PyBool_FromLong(value.asBool().value_or(false) ? 1 : 0);
    case K::I8:
    case K::I16:
    case K::I32:
    case K::I64:
    case K::U8:
    case K::U16:
    case K::U32:
        return PyLong_FromLongLong(value.asI64().value_or(0));
    case K::U64:
        return PyLong_FromUnsignedLongLong(value.asU64().value_or(0));
    case K::F32:
    case K::F64:
        return PyFloat_FromDouble(value.asF64().value_or(0.0));
    case K::StringView:
    case K::OwnedString:
        return text(value.asStringView().value_or(std::string_view{}));
    case K::Name:
        return text(value.tryGet<cysokl::Name>().value_or(cysokl::Name{}).view());
    case K::Vec2f:
        return makeMath(gPy.vec2, value.tryGet<cysigyr::Vec2f>().value_or(cysigyr::Vec2f{}));
    case K::Vec3f:
        return makeMath(gPy.vec3, value.tryGet<cysigyr::Vec3f>().value_or(cysigyr::Vec3f{}));
    case K::Vec4f:
        return makeMath(gPy.vec4, value.tryGet<cysigyr::Vec4f>().value_or(cysigyr::Vec4f{}));
    case K::Quatf:
        return makeMath(gPy.quat, value.tryGet<cysigyr::Quatf>().value_or(cysigyr::Quatf{}));
    case K::DVec3:
        return makeMath(gPy.dvec3, value.tryGet<cysigyr::DVec3>().value_or(cysigyr::DVec3{}));
    case K::Enum: {
        const cysigyr::EnumValue e = value.tryGet<cysigyr::EnumValue>().value_or(cysigyr::EnumValue{});
        for (const ExposedEnum& exposed : call.ctx->binder->surface().enums()) {
            if (exposed.meta->id == e.typeId) {
                Ref cls(call.runtime->enumClass(*call.ctx, exposed));
                PyObject* member = cls ? PyObject_CallFunction(cls.get(), "L", static_cast<long long>(e.value)) : nullptr;
                if (member != nullptr) {
                    return member;
                }
                PyErr_Clear(); // a value outside the enum's entries: a plain int
                break;
            }
        }
        return PyLong_FromLongLong(e.value);
    }
    case K::TypedPtr:
    case K::ConstTypedPtr: {
        Result<Binder::Wrapped> wrapped = call.ctx->binder->wrapResult(value, Ownership::Engine);
        if (wrapped.failed()) {
            return raiseStatus(wrapped.status());
        }
        if (!wrapped.value().handle.isValid()) {
            Py_RETURN_NONE;
        }
        return call.runtime->wrapObject(wrapped.value().handle);
    }
    case K::Callable: {
        const std::optional<ScriptCallable> callable = value.tryGet<ScriptCallable>();
        if (!callable || callable->isNull()) {
            Py_RETURN_NONE;
        }
        return makeNativeFunction(*callable);
    }
    default:
        break;
    }
    return raiseStatus(Status(ErrorCode::NotSupported, "This C++ value cannot cross to Python yet"));
}

bool functionToCallable(Call& call, PyObject* fn, Variant& out) {
    if (call.script == nullptr) {
        raiseError("No script owns this function");
        return false;
    }
    auto* target = new (std::nothrow) PyFunctionTarget{call.runtime, call.script->link.ref(), Py_NewRef(fn)};
    if (target == nullptr) {
        Py_DECREF(fn);
        PyErr_NoMemory();
        return false;
    }
    Result<ScriptCallable> callable = call.runtime->tracker().make(call.script->handle, kPyFunctionOps, target);
    if (callable.failed()) { // the target is destroyed already
        raiseStatus(callable.status());
        return false;
    }
    out = Variant(std::move(callable).value());
    return true;
}

bool fromPython(Call& call, PyObject* o, Variant& out) {
    if (o == Py_None) {
        out = Variant();
        return true;
    }
    if (PyBool_Check(o)) {
        out = Variant(o == Py_True);
        return true;
    }
    if (PyLong_Check(o)) { // IntEnum members too
        int overflow = 0;
        const long long v = PyLong_AsLongLongAndOverflow(o, &overflow);
        if (overflow == 0) {
            if (v == -1 && PyErr_Occurred() != nullptr) {
                return false;
            }
            out = Variant(static_cast<i64>(v));
            return true;
        }
        if (overflow > 0) {
            const unsigned long long u = PyLong_AsUnsignedLongLong(o);
            if (PyErr_Occurred() != nullptr) {
                return false;
            }
            out = Variant(static_cast<u64>(u));
            return true;
        }
        PyErr_SetString(PyExc_OverflowError, "integer too small for C++ (i64)");
        return false;
    }
    if (PyFloat_Check(o)) {
        out = Variant(PyFloat_AS_DOUBLE(o));
        return true;
    }
    if (PyUnicode_Check(o)) {
        Py_ssize_t size = 0;
        const char* s = PyUnicode_AsUTF8AndSize(o, &size);
        if (s == nullptr) {
            return false;
        }
        out = Variant::fromOwnedString(std::string_view(s, static_cast<usize>(size)));
        return true;
    }
    if (gPy.object != nullptr && PyObject_TypeCheck(o, gPy.object) != 0) {
        ObjectHandle handle;
        if (!handleOf(call, o, handle)) {
            return false;
        }
        Result<Variant> arg = call.ctx->binder->objectArg(handle);
        if (arg.failed()) {
            raiseStatus(arg.status());
            return false;
        }
        out = std::move(arg).value();
        return true;
    }
    if (PyTuple_Check(o)) {
        PyTypeObject* t = Py_TYPE(o);
        if (t == gPy.vec3 || t == gPy.dvec3) {
            std::array<f64, 3> c{};
            if (!components(o, c)) {
                return false;
            }
            out = t == gPy.vec3 ? Variant(cysigyr::Vec3f{static_cast<f32>(c[0]), static_cast<f32>(c[1]), static_cast<f32>(c[2])})
                                : Variant(cysigyr::DVec3{c[0], c[1], c[2]});
            return true;
        }
        if (t == gPy.vec2) {
            std::array<f64, 2> c{};
            if (!components(o, c)) {
                return false;
            }
            out = Variant(cysigyr::Vec2f{static_cast<f32>(c[0]), static_cast<f32>(c[1])});
            return true;
        }
        if (t == gPy.vec4 || t == gPy.quat) {
            std::array<f64, 4> c{};
            if (!components(o, c)) {
                return false;
            }
            const auto x = static_cast<f32>(c[0]);
            const auto y = static_cast<f32>(c[1]);
            const auto z = static_cast<f32>(c[2]);
            const auto w = static_cast<f32>(c[3]);
            out = t == gPy.vec4 ? Variant(cysigyr::Vec4f{x, y, z, w}) : Variant(cysigyr::Quatf{x, y, z, w});
            return true;
        }
    }
    if (gPy.native != nullptr && PyObject_TypeCheck(o, gPy.native) != 0) {
        const ScriptCallable* callable = nativeOf(o); // a C++ function that went through Python comes back as itself
        if (callable == nullptr) {
            return false;
        }
        out = Variant(*callable);
        return true;
    }
    if (PyCallable_Check(o) != 0 && (gPy.type == nullptr || PyObject_TypeCheck(o, gPy.type) == 0)) {
        return functionToCallable(call, o, out);
    }
    PyErr_Format(PyExc_TypeError, "a Python %s cannot be passed to C++", Py_TYPE(o)->tp_name);
    return false;
}

/// Converts a tuple of arguments (from `first`).
struct Args {
    std::array<Variant, kMaxArgs> values{};
    usize count = 0;
    [[nodiscard]] std::span<const Variant> span() const noexcept { return {values.data(), count}; }
};

bool collectArgs(Call& call, PyObject* tuple, Py_ssize_t first, Args& out) {
    const Py_ssize_t n = PyTuple_GET_SIZE(tuple);
    if (n - first > static_cast<Py_ssize_t>(kMaxArgs)) {
        PyErr_SetString(PyExc_TypeError, "too many arguments");
        return false;
    }
    for (Py_ssize_t i = first; i < n; ++i) {
        if (!fromPython(call, PyTuple_GET_ITEM(tuple, i), out.values[out.count])) {
            return false;
        }
        ++out.count;
    }
    return true;
}

/// Places keyword arguments by parameter name; parameters skipped before the last one given take their defaults.
bool placeKeywords(Call& call, const cysigyr::MethodMeta& meta, PyObject* kwargs, Args& args) {
    if (kwargs == nullptr || !PyDict_Check(kwargs) || PyDict_GET_SIZE(kwargs) == 0) {
        return true;
    }
    const usize count = meta.params.size();
    std::array<bool, kMaxArgs> given{};
    for (usize i = 0; i < args.count; ++i) {
        given[i] = true;
    }
    usize end = args.count;
    PyObject* key = nullptr;
    PyObject* value = nullptr;
    Py_ssize_t pos = 0;
    while (PyDict_Next(kwargs, &pos, &key, &value) != 0) {
        const std::optional<std::string_view> name = detail::utf8(key);
        usize index = count;
        for (usize i = 0; name && i < count; ++i) {
            if (meta.params[i].name == *name) {
                index = i;
                break;
            }
        }
        if (index == count) {
            PyErr_Format(PyExc_TypeError, "%s() got an unexpected keyword argument '%U'", meta.name.c_str(), key);
            return false;
        }
        if (given[index]) {
            PyErr_Format(PyExc_TypeError, "%s() got multiple values for argument '%U'", meta.name.c_str(), key);
            return false;
        }
        if (!fromPython(call, value, args.values[index])) {
            return false;
        }
        given[index] = true;
        end = std::max(end, index + 1);
    }
    for (usize i = 0; i < end; ++i) {
        if (!given[i]) {
            if (!meta.params[i].hasDefault) {
                PyErr_Format(PyExc_TypeError, "%s() missing argument '%s'", meta.name.c_str(), meta.params[i].name.c_str());
                return false;
            }
            args.values[i] = meta.params[i].defaultValue;
        }
    }
    args.count = end;
    return true;
}

PyObject* resultOf(Call& call, Result<Variant> result) {
    if (result.failed()) {
        return raiseStatus(result.status());
    }
    return toPython(call, result.value());
}

// --- `_cyngine` --------------------------------------------------------------------------------------------------
// Every function goes through guarded<>: no C++ exception crosses CPython's frames.

template <PyObject* (*F)(PyObject*, PyObject*)>
PyObject* guarded(PyObject* self, PyObject* args) noexcept {
    try {
        return F(self, args);
    } catch (const std::bad_alloc&) {
        return PyErr_NoMemory();
    } catch (...) {
        PyErr_SetString(PyExc_RuntimeError, "C++ exception in the cyngine module");
        return nullptr;
    }
}

PyObject* pyRegister(PyObject*, PyObject* ns) {
    if (!PyDict_Check(ns)) {
        PyErr_SetString(PyExc_TypeError, "_register expects the cyngine namespace");
        return nullptr;
    }
    const auto take = [ns](const char* name) -> PyObject* {
        PyObject* o = PyDict_GetItemString(ns, name); // borrowed
        if (o == nullptr) {
            PyErr_Format(PyExc_RuntimeError, "cyngine: %s is missing", name);
            return nullptr;
        }
        return Py_NewRef(o); // kept for the life of the process
    };
    const auto takeType = [&take](const char* name) -> PyTypeObject* {
        PyObject* o = take(name);
        if (o != nullptr && !PyType_Check(o)) {
            PyErr_Format(PyExc_RuntimeError, "cyngine: %s is not a class", name);
            return nullptr;
        }
        return reinterpret_cast<PyTypeObject*>(o);
    };
    Classes c{};
    c.object = takeType("Object");
    c.type = takeType("Type");
    c.method = take("Method");
    c.signal = take("Signal");
    c.native = takeType("NativeFunction");
    c.vec2 = takeType("Vec2");
    c.vec3 = takeType("Vec3");
    c.vec4 = takeType("Vec4");
    c.quat = takeType("Quat");
    c.dvec3 = takeType("DVec3");
    c.error = take("Error");
    c.accessError = take("AccessError");
    c.makeEnum = take("_make_enum");
    if (PyErr_Occurred() != nullptr) {
        return nullptr;
    }
    gPy = c;
    Py_RETURN_NONE;
}

PyObject* pyGet(PyObject*, PyObject* args) {
    PyObject* obj = nullptr;
    PyObject* nameObj = nullptr;
    if (PyArg_ParseTuple(args, "OU", &obj, &nameObj) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    ObjectHandle self;
    if (call == nullptr || !handleOf(*call, obj, self)) {
        return nullptr;
    }
    const std::optional<std::string_view> name = detail::utf8(nameObj);
    const ExposedType* type = typeOfObject(*call, self);
    if (type == nullptr || !name) {
        return nullptr;
    }
    const ApiSurface& surface = call->ctx->binder->surface();
    if (surface.findField(*type, *name) != nullptr) {
        return resultOf(*call, call->ctx->binder->get(*type, *name, self));
    }
    if (surface.findMethod(*type, *name) != nullptr) {
        return PyObject_CallFunctionObjArgs(gPy.method, obj, nameObj, nullptr);
    }
    if (surface.findSignal(*type, *name) != nullptr) {
        return PyObject_CallFunctionObjArgs(gPy.signal, obj, nameObj, nullptr);
    }
    return raiseStatus(Status(ErrorCode::PermissionDenied, "Member is not available to this script profile"));
}

PyObject* pySet(PyObject*, PyObject* args) {
    PyObject* obj = nullptr;
    PyObject* nameObj = nullptr;
    PyObject* value = nullptr;
    if (PyArg_ParseTuple(args, "OUO", &obj, &nameObj, &value) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    ObjectHandle self;
    if (call == nullptr || !handleOf(*call, obj, self)) {
        return nullptr;
    }
    const std::optional<std::string_view> name = detail::utf8(nameObj);
    const ExposedType* type = typeOfObject(*call, self);
    if (type == nullptr || !name) {
        return nullptr;
    }
    if (call->ctx->binder->surface().findField(*type, *name) == nullptr) {
        return raiseStatus(Status(ErrorCode::PermissionDenied, "Member is not available to this script profile"));
    }
    Variant v;
    if (!fromPython(*call, value, v)) {
        return nullptr;
    }
    if (Status st = call->ctx->binder->set(*type, *name, self, v); st.failed()) {
        return raiseStatus(st);
    }
    Py_RETURN_NONE;
}

/// invoke(owner, name, args, kwargs): a method of an object, or of a type (static, or an instance method with the
/// object first).
PyObject* pyInvoke(PyObject*, PyObject* args) {
    PyObject* owner = nullptr;
    PyObject* nameObj = nullptr;
    PyObject* positional = nullptr;
    PyObject* kwargs = nullptr;
    if (PyArg_ParseTuple(args, "OUO!O", &owner, &nameObj, &PyTuple_Type, &positional, &kwargs) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const std::optional<std::string_view> name = detail::utf8(nameObj);
    if (!name) {
        return nullptr;
    }
    const ApiSurface& surface = call->ctx->binder->surface();
    const ExposedType* type = nullptr;
    ObjectHandle self;
    Py_ssize_t first = 0;
    const bool onType = gPy.type != nullptr && PyObject_TypeCheck(owner, gPy.type) != 0;
    if (onType) {
        type = typeOfProxy(*call, owner);
    } else if (handleOf(*call, owner, self)) {
        type = typeOfObject(*call, self);
    }
    if (type == nullptr) {
        return nullptr;
    }
    const ExposedMethod* method = surface.findMethod(*type, *name);
    if (method == nullptr) {
        return raiseStatus(Status(ErrorCode::PermissionDenied, "Method is not available to this script profile"));
    }
    if (onType && !method->isStatic) {
        if (PyTuple_GET_SIZE(positional) == 0) {
            PyErr_Format(PyExc_TypeError, "%R.%U() is an instance method: pass the object first", owner, nameObj);
            return nullptr;
        }
        if (!handleOf(*call, PyTuple_GET_ITEM(positional, 0), self)) {
            return nullptr;
        }
        first = 1;
    }
    Args collected;
    if (!collectArgs(*call, positional, first, collected) || !placeKeywords(*call, *method->meta, kwargs, collected)) {
        return nullptr;
    }
    return resultOf(*call, call->ctx->binder->call(*type, *method, method->isStatic ? ObjectHandle{} : self,
                                                   collected.span()));
}

PyObject* pyTypeMember(PyObject*, PyObject* args) {
    PyObject* proxy = nullptr;
    PyObject* nameObj = nullptr;
    if (PyArg_ParseTuple(args, "OU", &proxy, &nameObj) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const ExposedType* type = typeOfProxy(*call, proxy);
    const std::optional<std::string_view> name = detail::utf8(nameObj);
    if (type == nullptr || !name) {
        return nullptr;
    }
    if (call->ctx->binder->surface().findMethod(*type, *name) != nullptr) {
        return PyObject_CallFunctionObjArgs(gPy.method, proxy, nameObj, nullptr);
    }
    return raiseStatus(Status(ErrorCode::PermissionDenied, "Member is not available to this script profile"));
}

PyObject* pyConstruct(PyObject*, PyObject* proxy) {
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const ExposedType* type = typeOfProxy(*call, proxy);
    if (type == nullptr) {
        return nullptr;
    }
    Result<ObjectHandle> made = call->ctx->binder->construct(*type);
    if (made.failed()) {
        return raiseStatus(made.status());
    }
    return call->runtime->wrapObject(made.value());
}

PyObject* pyConnect(PyObject*, PyObject* args) {
    PyObject* obj = nullptr;
    PyObject* nameObj = nullptr;
    PyObject* fn = nullptr;
    if (PyArg_ParseTuple(args, "OUO", &obj, &nameObj, &fn) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    ObjectHandle self;
    if (call == nullptr || !handleOf(*call, obj, self)) {
        return nullptr;
    }
    const std::optional<std::string_view> signal = detail::utf8(nameObj);
    const ExposedType* type = typeOfObject(*call, self);
    if (type == nullptr || !signal) {
        return nullptr;
    }
    if (PyCallable_Check(fn) == 0) {
        PyErr_SetString(PyExc_TypeError, "signal.connect expects a callable");
        return nullptr;
    }
    if (call->script == nullptr) {
        return raiseError("No script owns this connection");
    }
    Variant callback;
    if (!fromPython(*call, fn, callback)) {
        return nullptr;
    }
    auto callable = callback.extract<ScriptCallable>();
    if (callable.failed()) {
        return raiseStatus(callable.status());
    }
    const ModuleId owner = CallableTracker::ownerOf(kRuntimeName, call->script->handle);
    auto id = call->ctx->binder->connect(*type, *signal, self, std::move(callable).value(), owner);
    if (id.failed()) {
        return raiseStatus(id.status());
    }
    if (call->runtime->host().objects().retain(self).ok()) {
        try {
            call->script->connections.push_back({self, std::string(*signal), id.value()});
        } catch (const std::bad_alloc&) {
            (void)call->runtime->host().objects().release(self);
            throw;
        }
    }
    return PyLong_FromUnsignedLongLong(static_cast<unsigned long long>(id.value()));
}

PyObject* pyDisconnect(PyObject*, PyObject* args) {
    PyObject* obj = nullptr;
    PyObject* nameObj = nullptr;
    unsigned long long id = 0;
    if (PyArg_ParseTuple(args, "OUK", &obj, &nameObj, &id) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    ObjectHandle self;
    if (call == nullptr || !handleOf(*call, obj, self)) {
        return nullptr;
    }
    const std::optional<std::string_view> signal = detail::utf8(nameObj);
    const ExposedType* type = typeOfObject(*call, self);
    if (type == nullptr || !signal) {
        return nullptr;
    }
    const auto connection = static_cast<cysigyr::SignalConnectionId>(id);
    if (Status st = call->ctx->binder->disconnect(*type, *signal, self, connection); st.failed()) {
        return raiseStatus(st);
    }
    if (call->script != nullptr) {
        auto& list = call->script->connections;
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->id == connection && it->object == self) {
                (void)call->runtime->host().objects().release(it->object);
                list.erase(it);
                break;
            }
        }
    }
    Py_RETURN_NONE;
}

/// release(obj): Object.__del__. Works on any thread, with or without a call from CyBryd.
PyObject* pyRelease(PyObject*, PyObject* obj) {
    Ref rid(PyObject_GenericGetAttr(obj, gNames.runtime));
    Ref bits(rid ? PyObject_GenericGetAttr(obj, gNames.bits) : nullptr);
    if (!rid || !bits) {
        PyErr_Clear(); // never fully built: holds no handle
        Py_RETURN_NONE;
    }
    const u64 runtimeId = PyLong_AsUnsignedLongLong(rid.get());
    const u64 handleBits = PyLong_AsUnsignedLongLong(bits.get());
    PyErr_Clear();
    std::scoped_lock lock(gRuntimesMutex);
    if (const auto it = gRuntimes.find(runtimeId); it != gRuntimes.end()) {
        it->second->releaseObject(obj, handleBits);
    }
    Py_RETURN_NONE;
}

PyObject* pyDescribe(PyObject*, PyObject* obj) {
    Ref bits(PyObject_GenericGetAttr(obj, gNames.bits));
    if (!bits) {
        PyErr_Clear();
        return PyUnicode_FromString("<cyngine object>");
    }
    const ObjectHandle handle = ObjectHandle::fromBits(PyLong_AsUnsignedLongLong(bits.get()));
    PyErr_Clear();
    std::string name = "object";
    bool alive = true;
    if (Call* call = tCall) {
        ObjectHandle self;
        if (handleOf(*call, obj, self)) {
            auto type = call->ctx->binder->typeOf(self);
            alive = type.ok();
            if (alive) {
                name = std::string(type.value()->scriptName);
            }
        }
        PyErr_Clear();
    }
    const std::string out = "<" + name + (alive ? " #" : " (destroyed) #") + std::to_string(handle.index) + ">";
    return text(out);
}

void addMembers(const ApiSurface& surface, const ExposedType& type, std::unordered_set<std::string>& out,
                bool instance) {
    for (const ExposedMethod& m : type.methods) {
        out.emplace(m.scriptName);
    }
    if (instance) {
        for (const ExposedField& f : type.fields) {
            out.emplace(f.scriptName);
        }
        for (const ExposedSignal& s : type.signals) {
            out.emplace(s.scriptName);
        }
    }
    for (const u32 base : type.bases) {
        if (base < surface.types().size()) {
            addMembers(surface, surface.types()[base], out, instance);
        }
    }
}

PyObject* sortedList(const std::unordered_set<std::string>& names) {
    std::vector<std::string> sorted(names.begin(), names.end());
    std::sort(sorted.begin(), sorted.end());
    Ref list(PyList_New(0));
    if (!list) {
        return nullptr;
    }
    for (const std::string& n : sorted) {
        Ref item(text(n));
        if (!item || PyList_Append(list.get(), item.get()) != 0) {
            return nullptr;
        }
    }
    return list.release();
}

PyObject* pyMembers(PyObject*, PyObject* obj) {
    Call* call = currentCall();
    ObjectHandle self;
    if (call == nullptr || !handleOf(*call, obj, self)) {
        return nullptr;
    }
    const ExposedType* type = typeOfObject(*call, self);
    if (type == nullptr) {
        return nullptr;
    }
    std::unordered_set<std::string> names;
    addMembers(call->ctx->binder->surface(), *type, names, true);
    return sortedList(names);
}

PyObject* pyTypeMembers(PyObject*, PyObject* proxy) {
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const ExposedType* type = typeOfProxy(*call, proxy);
    if (type == nullptr) {
        return nullptr;
    }
    std::unordered_set<std::string> names;
    addMembers(call->ctx->binder->surface(), *type, names, false);
    if (type->isConstructible) {
        names.emplace("new");
    }
    return sortedList(names);
}

PyObject* pyResolve(PyObject*, PyObject* nameObj) {
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const std::optional<std::string_view> name = detail::utf8(nameObj);
    if (!name) {
        PyErr_SetString(PyExc_TypeError, "expected a name");
        return nullptr;
    }
    const ApiSurface& surface = call->ctx->binder->surface();
    if (const ExposedType* type = surface.findType(*name)) {
        return makeTypeProxy(*type);
    }
    if (const ExposedEnum* exposed = surface.findEnum(*name)) {
        return call->runtime->enumClass(*call->ctx, *exposed);
    }
    // The same error whether the name exists outside the profile or not at all.
    PyErr_Format(PyExc_AttributeError, "module 'cyngine' has no attribute '%U' in this script's profile", nameObj);
    return nullptr;
}

PyObject* pyNames(PyObject*, PyObject*) {
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    std::unordered_set<std::string> names;
    const ApiSurface& surface = call->ctx->binder->surface();
    for (const ExposedType& t : surface.types()) {
        names.emplace(t.scriptName);
    }
    for (const ExposedEnum& e : surface.enums()) {
        names.emplace(e.scriptName);
    }
    return sortedList(names);
}

PyObject* pyProfile(PyObject*, PyObject*) {
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    return text(call->ctx->binder->surface().profile().desc.name);
}

PyObject* pyCallNative(PyObject*, PyObject* args) {
    PyObject* fn = nullptr;
    PyObject* positional = nullptr;
    if (PyArg_ParseTuple(args, "OO!", &fn, &PyTuple_Type, &positional) == 0) {
        return nullptr;
    }
    Call* call = currentCall();
    if (call == nullptr) {
        return nullptr;
    }
    const ScriptCallable* callable = nativeOf(fn);
    if (callable == nullptr) {
        return nullptr;
    }
    Args collected;
    if (!collectArgs(*call, positional, 0, collected)) {
        return nullptr;
    }
    const ScriptCallable keep = *callable; // the function may drop the Python object holding it
    return resultOf(*call, keep.call(collected.span()));
}

PyMethodDef kMethods[] = {
    {"_register", &guarded<pyRegister>, METH_O, "Takes the classes of cyngine.py (once)."},
    {"get", &guarded<pyGet>, METH_VARARGS, "get(obj, name): a field's value, a bound method or a signal."},
    {"set", &guarded<pySet>, METH_VARARGS, "set(obj, name, value): writes a field."},
    {"invoke", &guarded<pyInvoke>, METH_VARARGS, "invoke(owner, name, args, kwargs): calls a method."},
    {"type_member", &guarded<pyTypeMember>, METH_VARARGS, "type_member(type, name): a method of a type."},
    {"construct", &guarded<pyConstruct>, METH_O, "construct(type): a new script-owned object."},
    {"connect", &guarded<pyConnect>, METH_VARARGS, "connect(obj, signal, fn) -> id."},
    {"disconnect", &guarded<pyDisconnect>, METH_VARARGS, "disconnect(obj, signal, id)."},
    {"release", &guarded<pyRelease>, METH_O, "release(obj): Object.__del__."},
    {"describe", &guarded<pyDescribe>, METH_O, "describe(obj): repr of a C++ object."},
    {"members", &guarded<pyMembers>, METH_O, "members(obj): names of the fields, methods and signals."},
    {"type_members", &guarded<pyTypeMembers>, METH_O, "type_members(type): names of a type's methods."},
    {"resolve", &guarded<pyResolve>, METH_O, "resolve(name): a type or an enum of the profile."},
    {"names", &guarded<pyNames>, METH_NOARGS, "names(): the types and enums of the profile."},
    {"profile", &guarded<pyProfile>, METH_NOARGS, "profile(): the name of the script's profile."},
    {"call_native", &guarded<pyCallNative>, METH_VARARGS, "call_native(fn, args): calls a C++ function."},
    {nullptr, nullptr, 0, nullptr},
};

PyModuleDef kModule = {
    PyModuleDef_HEAD_INIT, "_cyngine", "CyBryd: the C++ side of the cyngine module.", -1, kMethods,
    nullptr,               nullptr,    nullptr,                                       nullptr,
};

// --- Calls into Python ---------------------------------------------------------------------------------------

/// The arguments of a call from C++ as a tuple; nullptr with an exception.
PyObject* argsTuple(Call& call, cysokl::Span<const Variant> args) {
    Ref tuple(PyTuple_New(static_cast<Py_ssize_t>(args.size())));
    if (!tuple) {
        return nullptr;
    }
    for (usize i = 0; i < args.size(); ++i) {
        PyObject* item = toPython(call, args[i]);
        if (item == nullptr) {
            return nullptr;
        }
        PyTuple_SET_ITEM(tuple.get(), static_cast<Py_ssize_t>(i), item);
    }
    return tuple.release();
}

Result<Variant> PythonRuntime::invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                            cysokl::Span<const Variant> args) {
    std::scoped_lock lock(*mutex_);
    PyScript* script = find(handle);
    if (script == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown Python script");
    }
    if (!script->loaded) {
        return Status(ErrorCode::InvalidState, "The Python script did not load");
    }
    const trace::CallScope traced(trace_.site(exportName, script->path));
    Gil gil;
    Entry entry(*this, *script->ctx, *script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    const std::string name(exportName);
    PyObject* found = PyDict_GetItemString(PyModule_GetDict(script->module), name.c_str()); // borrowed
    if (found == nullptr || PyCallable_Check(found) == 0) {
        return Status(ErrorCode::NotFound, "Unknown export");
    }
    Ref fn(Py_NewRef(found)); // the call may rebind the global
    Ref pyArgs(argsTuple(*tCall, args));
    if (!pyArgs) {
        return failure(script->path);
    }
    Ref result(PyObject_Call(fn.get(), pyArgs.get(), nullptr));
    Variant out;
    if (!result || !fromPython(*tCall, result.get(), out)) {
        return failure(script->path);
    }
    return out;
}

Result<Variant> PythonRuntime::callFunction(PyScript& script, const PyFunctionTarget& target,
                                            cysokl::Span<const Variant> args) {
    if (!script.loaded) {
        return Status(ErrorCode::InvalidState, "The Python script of this function is gone");
    }
    const trace::CallScope traced(trace_.site("function", script.path));
    Gil gil;
    Entry entry(*this, *script.ctx, script);
    invocations_.fetch_add(1, std::memory_order_relaxed);
    Ref pyArgs(argsTuple(*tCall, args));
    if (!pyArgs) {
        return failure(script.path);
    }
    Ref result(PyObject_Call(target.fn, pyArgs.get(), nullptr));
    Variant out;
    if (!result || !fromPython(*tCall, result.get(), out)) {
        return failure(script.path);
    }
    return out;
}

Result<Variant> callPyFunction(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const PyFunctionTarget*>(target);
    try {
        return t->script.use("The Python script of this function is gone", [&](PyScript& script) {
            return t->runtime->callFunction(script, *t, args);
        });
    } catch (...) {
        return Status(ErrorCode::Internal, "Python function call failed");
    }
}

// --- The interpreter -------------------------------------------------------------------------------------------

std::mutex gInterpreterMutex;
bool gInterpreterTried = false;
Status gInterpreterStatus;

/// Why CPython did not start, as CPython said it: in a buffer of the process rather than a string of the heap.
char gStartDetail[512] = "";

std::string environmentValue(const char* name) {
#if defined(_WIN32)
    size_t size = 0; // getenv is deprecated by the MSVC CRT
    if (getenv_s(&size, nullptr, 0, name) != 0 || size <= 1) {
        return {};
    }
    std::string value(size, '\0');
    if (getenv_s(&size, value.data(), value.size(), name) != 0) {
        return {};
    }
    value.resize(size - 1); // without the terminator
    return value;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

/// Default PYTHONHOME: the option, else the environment variable, else the prefix CyBryd was built with. CPython is
/// started isolated and does not read the environment itself: CyBryd reads PYTHONHOME, and nothing else.
std::string homeFor(const PythonRuntimeOptions& options) {
    if (!options.home.empty()) {
        return options.home;
    }
    if (std::string home = environmentValue("PYTHONHOME"); !home.empty()) {
        return home;
    }
#if defined(CYBRYD_PYTHON_HOME)
    return CYBRYD_PYTHON_HOME;
#else
    return {};
#endif
}

Status startCPython(const PythonRuntimeOptions& options) {
    PyConfig config;
    // Isolated: nothing of the machine configures the embedded interpreter (no PYTHON* environment variable, no
    // site-packages of the user, no command line); the home and the runtime's paths do.
    PyConfig_InitIsolatedConfig(&config);
    config.install_signal_handlers = 0; // the host owns signals (Ctrl+C, crash handlers)
    config.parse_argv = 0;
    config.buffered_stdio = 0; // print() reaches the editor's console at once
    PyStatus status = PyStatus_Ok();
    const std::string home = homeFor(options);
    if (!home.empty()) {
        status = PyConfig_SetBytesString(&config, &config.home, home.c_str());
    }
    if (!PyStatus_Exception(status)) {
        status = Py_InitializeFromConfig(&config);
    }
    PyConfig_Clear(&config);
    if (PyStatus_Exception(status)) {
        // Kept for the diagnostics of the runtime ("python:start") rather than printed on stderr.
        std::snprintf(gStartDetail, sizeof(gStartDetail), "CPython did not start with the home '%s': %s%s%s",
                      home.empty() ? "(CPython's own search)" : home.c_str(), status.func != nullptr ? status.func : "",
                      status.func != nullptr ? ": " : "", status.err_msg != nullptr ? status.err_msg : "unknown error");
        return Status(ErrorCode::Unavailable, "CPython did not start (check PYTHONHOME or PythonRuntimeOptions::home)");
    }
    (void)PyEval_SaveThread(); // the GIL is taken by each call from CyBryd
    return Status::success();
}

/// Creates `_cyngine` and runs cyngine.py (GIL held).
Status installCyngine() {
    gNames.runtime = PyUnicode_InternFromString("_cy_runtime");
    gNames.bits = PyUnicode_InternFromString("_cy_bits");
    gNames.id = PyUnicode_InternFromString("_cy_id");
    gNames.name = PyUnicode_InternFromString("_cy_name");
    gNames.fn = PyUnicode_InternFromString("_cy_fn");
    if (gNames.runtime == nullptr || gNames.bits == nullptr || gNames.id == nullptr || gNames.name == nullptr ||
        gNames.fn == nullptr) {
        PyErr_Clear();
        return Status(ErrorCode::OutOfMemory, "Could not set up the cyngine module");
    }
    PyObject* modules = PyImport_GetModuleDict(); // borrowed
    Ref native(PyModule_Create(&kModule));
    if (!native || PyDict_SetItemString(modules, "_cyngine", native.get()) != 0) {
        PyErr_Print();
        return Status(ErrorCode::Internal, "Could not create the _cyngine module");
    }
    Ref code(Py_CompileString(kCyngineSource, "cyngine.py", Py_file_input));
    Ref module(code ? PyImport_ExecCodeModuleEx("cyngine", code.get(), "cyngine.py") : nullptr);
    if (!module || gPy.object == nullptr) {
        if (PyErr_Occurred() != nullptr) {
            PyErr_Print();
        }
        return Status(ErrorCode::Internal, "The cyngine module did not load");
    }
    return Status::success();
}

} // namespace

namespace detail {

const char* startDetail() noexcept { return gStartDetail; }

Status ensureInterpreter(const PythonRuntimeOptions& options) {
    std::scoped_lock lock(gInterpreterMutex);
    if (gInterpreterTried) {
        return gInterpreterStatus;
    }
    gInterpreterTried = true;
    if (Py_IsInitialized() == 0) {
        gInterpreterStatus = startCPython(options);
        if (gInterpreterStatus.failed()) {
            return gInterpreterStatus;
        }
    }
    Gil gil;
    gInterpreterStatus = installCyngine();
    return gInterpreterStatus;
}

} // namespace detail

std::unique_ptr<IBrydRuntime> createPythonRuntime(const PythonRuntimeOptions& options) {
    return std::make_unique<PythonRuntime>(options);
}

} // namespace cybryd::python
