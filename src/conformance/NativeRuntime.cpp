// CyBryd - conformance/NativeRuntime.cpp
// Reference runtime. A "script" is a table of C++ exports, chosen by the payload "native:<program id>". Everything
// a script holds of the host goes through the state of its NativeScript (object handles, callables, signal
// connections) so that unloading or reloading it releases exactly that, the way a real language runtime must.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/conformance/NativeRuntime.h"

#include "cybryd/sdk/Binder.h"
#include "cybryd/sdk/CallableTracker.h"
#include "cybryd/sdk/ScriptLink.h"

#include <array>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cybryd::conformance {
namespace {

using cysigyr::ScriptCallable;
using cysigyr::ScriptModuleHandle;
using Args = std::span<const Variant>;

constexpr std::string_view kSourcePrefix = "native:";

class NativeRuntime;
class NativeScript;

using ExportFn = Result<Variant> (*)(NativeScript&, Args);

struct ExportDef {
    std::string_view name;
    ExportFn fn = nullptr;
};

struct ProgramDef {
    std::string_view id;
    std::span<const ExportDef> exports;
};

// --- Script functions handed to C++ ------------------------------------------------------------------------

using FunctionBody = std::function<Result<Variant>(NativeScript&, Args)>;

struct NativeFunction {
    ScriptLink<NativeScript>::Ref script;
    FunctionBody fn;
};

Result<Variant> callNativeFunction(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const NativeFunction*>(target);
    return t->script.use("The native script of this function is gone",
                         [&](NativeScript& script) { return t->fn(script, Args(args.data(), args.size())); });
}

void destroyNativeFunction(void* target) noexcept { delete static_cast<NativeFunction*>(target); }

std::string_view describeNativeFunction(const void*) noexcept { return "native function"; }

constexpr cysigyr::ScriptCallableOps kNativeFunctionOps{&callNativeFunction, &destroyNativeFunction,
                                                         &describeNativeFunction};

// --- One loaded script ------------------------------------------------------------------------------------------

class NativeScript {
public:
    NativeScript(BrydHost& host, CallableTracker& tracker, ScriptMutex mutex, ScriptModuleHandle handle,
                 const ProgramDef& program, Binder binder)
        : host_(host), tracker_(tracker), mutex_(std::move(mutex)), handle_(handle), program_(&program),
          binder_(std::move(binder)) {
        link_.emplace(mutex_, *this);
    }

    NativeScript(const NativeScript&) = delete;
    NativeScript& operator=(const NativeScript&) = delete;
    ~NativeScript() { teardown(); }

    [[nodiscard]] const ProgramDef& program() const noexcept { return *program_; }
    [[nodiscard]] Binder& binder() noexcept { return binder_; }

    /// New code (hot reload): the old state is released first.
    void reset(const ProgramDef& program, Binder binder) {
        teardown();
        link_.emplace(mutex_, *this); // the old code's functions no longer reach the script
        program_ = &program;
        binder_ = std::move(binder);
    }

    // --- What programs use ---------------------------------------------------------------------------------

    /// Takes a reference on an object the host passed in.
    Result<ObjectHandle> hold(const Variant& object) {
        CY_TRY_ASSIGN(const ObjectHandle h, binder_.wrap(object, Ownership::Engine));
        handles_.push_back(h);
        return h;
    }

    /// Constructs a script-owned object.
    Result<ObjectHandle> make(std::string_view typeName) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.type(typeName));
        CY_TRY_ASSIGN(const ObjectHandle h, binder_.construct(*type));
        handles_.push_back(h);
        return h;
    }

    Result<Variant> call(ObjectHandle self, std::string_view method, std::initializer_list<Variant> args) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.typeOf(self));
        return unwrap(binder_.call(*type, method, self, std::span<const Variant>(args.begin(), args.size())));
    }

    Result<Variant> callStatic(std::string_view typeName, std::string_view method, std::initializer_list<Variant> args) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.type(typeName));
        return unwrap(binder_.call(*type, method, ObjectHandle{}, std::span<const Variant>(args.begin(), args.size())));
    }

    Result<Variant> get(ObjectHandle self, std::string_view field) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.typeOf(self));
        return unwrap(binder_.get(*type, field, self));
    }

    Status set(ObjectHandle self, std::string_view field, const Variant& value) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.typeOf(self));
        return binder_.set(*type, field, self, value);
    }

    Result<ScriptCallable> function(FunctionBody fn) {
        auto* target = new NativeFunction{link_->ref(), std::move(fn)};
        return tracker_.make(handle_, kNativeFunctionOps, target); // destroys target on failure
    }

    Status connect(ObjectHandle self, std::string_view signal, ScriptCallable callback) {
        CY_TRY_ASSIGN(const ExposedType* type, binder_.typeOf(self));
        const ModuleId owner = CallableTracker::ownerOf(kNativeRuntimeName, handle_);
        CY_TRY_ASSIGN(const cysigyr::SignalConnectionId id,
                      binder_.connect(*type, signal, self, std::move(callback), owner));
        CY_TRY(host_.objects().retain(self)); // the connection keeps its own reference, released on teardown
        connections_.push_back({self, std::string(signal), id});
        return Status::success();
    }

    std::unordered_map<std::string, Variant> values;
    std::unordered_map<std::string, ObjectHandle> objects;

private:
    struct Connection {
        ObjectHandle object;
        std::string signal;
        cysigyr::SignalConnectionId id{};
    };

    /// Results that are objects become handles the script holds.
    Result<Variant> unwrap(Result<Variant> result) {
        if (result.failed()) {
            return result;
        }
        CY_TRY_ASSIGN(Binder::Wrapped wrapped, binder_.wrapResult(std::move(result).value()));
        if (wrapped.handle.isValid()) {
            handles_.push_back(wrapped.handle);
            return Variant(wrapped.handle.bits());
        }
        return std::move(wrapped.value);
    }

    /// Releases everything the script holds. Order: connections (they need live objects), callables, handles.
    void teardown() noexcept {
        for (const Connection& c : connections_) {
            if (auto type = binder_.typeOf(c.object); type.ok()) {
                (void)binder_.disconnect(*type.value(), c.signal, c.object, c.id);
            }
            (void)host_.objects().release(c.object); // InvalidState when the object died meanwhile
        }
        connections_.clear();
        (void)tracker_.invalidateModule(handle_);
        for (const ObjectHandle h : handles_) {
            (void)host_.objects().release(h);
        }
        handles_.clear();
        values.clear();
        objects.clear();
    }

    BrydHost& host_;
    CallableTracker& tracker_;
    ScriptMutex mutex_;
    ScriptModuleHandle handle_;
    const ProgramDef* program_ = nullptr;
    Binder binder_;
    std::vector<ObjectHandle> handles_;
    std::vector<Connection> connections_;
    std::optional<ScriptLink<NativeScript>> link_; ///< how the functions it gave C++ reach it
};

// --- Programs --------------------------------------------------------------------------------------------------

Result<ObjectHandle> argObject(NativeScript& s, Args args, usize index) {
    if (index >= args.size()) {
        return Status(ErrorCode::InvalidArgument, "Missing object argument");
    }
    return s.hold(args[index]);
}

Result<Variant> nothing() { return Variant(); }

constexpr std::array kLoadAndInvoke{
    ExportDef{"main", +[](NativeScript&, Args) -> Result<Variant> { return Variant(i32{42}); }},
};

constexpr std::array kStaticCall{
    ExportDef{"main", +[](NativeScript& s, Args) -> Result<Variant> {
                  return s.callStatic("Math", "add", {Variant(i32{40}), Variant(i32{2})});
              }},
    ExportDef{"lerp", +[](NativeScript& s, Args) -> Result<Variant> {
                  return s.callStatic("Math", "lerp", {Variant(0.0f), Variant(10.0f), Variant(0.5f)});
              }},
};

constexpr std::array kMethodCallDefaults{
    ExportDef{"main", +[](NativeScript& s, Args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, s.make("Counter"));
                  CY_TRY(s.call(c, "add", {Variant(i32{5})}));
                  return s.call(c, "add", {Variant(i32{2}), Variant(i32{3})});
              }},
};

constexpr std::array kEngineObject{
    ExportDef{"main", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  CY_TRY_ASSIGN(const Variant value, s.get(c, "value"));
                  CY_TRY_ASSIGN(const i32 v, value.extract<i32>());
                  CY_TRY(s.set(c, "value", Variant(v + 1)));
                  CY_TRY(s.call(c, "add", {Variant(i32{10})}));
                  return s.get(c, "id");
              }},
};

constexpr std::array kVisibility{
    ExportDef{"writeId", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  CY_TRY(s.set(c, "id", Variant(i32{1})));
                  return nothing();
              }},
    ExportDef{"readSecret", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  return s.get(c, "secret");
              }},
    ExportDef{"callHidden", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  return s.call(c, "hiddenMethod", {});
              }},
    ExportDef{"callAdmin", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  return s.call(c, "adminReset", {});
              }},
    ExportDef{"useExtra", +[](NativeScript& s, Args) -> Result<Variant> { return s.callStatic("Extra", "ping", {}); }},
    ExportDef{"useUntagged", +[](NativeScript& s, Args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle u, s.make("Untagged"));
                  return s.get(u, "x");
              }},
};

constexpr std::array kDeadObject{
    ExportDef{"keep", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(s.objects["kept"], argObject(s, args, 0));
                  return nothing();
              }},
    ExportDef{"poke", +[](NativeScript& s, Args) -> Result<Variant> { return s.get(s.objects["kept"], "value"); }},
};

constexpr std::array kScriptOwnedObject{
    ExportDef{"make", +[](NativeScript& s, Args) -> Result<Variant> {
                  CY_TRY_ASSIGN(s.objects["owned"], s.make("Counter"));
                  return Variant(i32{1});
              }},
};

constexpr std::array kInheritance{
    ExportDef{"main", +[](NativeScript& s, Args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle d, s.make("DerivedCounter"));
                  CY_TRY(s.call(d, "add", {Variant(i32{4})}));
                  return s.call(d, "doubleValue", {});
              }},
};

Result<Variant> plusOne(NativeScript&, Args args) {
    if (args.empty()) {
        return Status(ErrorCode::InvalidArgument, "Missing argument");
    }
    CY_TRY_ASSIGN(const i32 x, args[0].extract<i32>());
    return Variant(x + 1);
}

Result<Variant> timesTwo(NativeScript&, Args args) {
    if (args.empty()) {
        return Status(ErrorCode::InvalidArgument, "Missing argument");
    }
    CY_TRY_ASSIGN(const i32 x, args[0].extract<i32>());
    return Variant(x * 2);
}

constexpr std::array kCallableRoundtrip{
    ExportDef{"main", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  CY_TRY_ASSIGN(ScriptCallable fn, s.function(&plusOne));
                  return s.call(c, "apply", {Variant(std::move(fn))});
              }},
};

constexpr std::array kCallableInvalidated{
    ExportDef{"arm", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  CY_TRY_ASSIGN(ScriptCallable fn, s.function(&timesTwo));
                  CY_TRY(s.call(c, "store", {Variant(std::move(fn))}));
                  return nothing();
              }},
};

constexpr std::array kHotReloadV1{
    ExportDef{"version", +[](NativeScript&, Args) -> Result<Variant> { return Variant(i32{1}); }},
};

constexpr std::array kHotReloadV2{
    ExportDef{"version", +[](NativeScript&, Args) -> Result<Variant> { return Variant(i32{2}); }},
};

constexpr std::array kSignalBind{
    ExportDef{"bind", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  CY_TRY_ASSIGN(ScriptCallable fn, s.function([](NativeScript& self, Args a) -> Result<Variant> {
                      if (!a.empty()) {
                          self.values["last"] = a[0];
                      }
                      return Variant();
                  }));
                  CY_TRY(s.connect(c, "changed", std::move(fn)));
                  return nothing();
              }},
    ExportDef{"last", +[](NativeScript& s, Args) -> Result<Variant> {
                  const auto it = s.values.find("last");
                  return it != s.values.end() ? it->second : Variant(i32{-1});
              }},
};

Result<Variant> getComponent(NativeScript& s, Args args, std::string_view field) {
    CY_TRY_ASSIGN(const ObjectHandle b, argObject(s, args, 0));
    return s.get(b, field);
}

constexpr std::array kMathValues{
    ExportDef{"write", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle b, argObject(s, args, 0));
                  CY_TRY(s.set(b, "position", Variant(cysigyr::Vec3f{1.0f, 2.0f, 3.0f})));
                  CY_TRY(s.set(b, "size", Variant(cysigyr::Vec2f{5.0f, 6.0f})));
                  CY_TRY(s.set(b, "color", Variant(cysigyr::Vec4f{0.25f, 0.5f, 0.75f, 1.0f})));
                  CY_TRY(s.set(b, "rotation", Variant(cysigyr::Quatf{0.0f, 0.0f, 0.6f, 0.8f})));
                  CY_TRY(s.set(b, "world", Variant(cysigyr::DVec3{4e12 + 0.5, -2.0, 3.0})));
                  CY_TRY(s.set(b, "mode", Variant(i64{2})));
                  CY_TRY(s.set(b, "tag", Variant::fromOwnedString("hero")));
                  return nothing();
              }},
    ExportDef{"world", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const Variant v, getComponent(s, args, "world"));
                  CY_TRY_ASSIGN(const cysigyr::DVec3 w, v.extract<cysigyr::DVec3>());
                  return Variant(w.x);
              }},
    ExportDef{"size", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const Variant v, getComponent(s, args, "size"));
                  CY_TRY_ASSIGN(const cysigyr::Vec2f size, v.extract<cysigyr::Vec2f>());
                  return Variant(static_cast<f64>(size.x + size.y));
              }},
    ExportDef{"rotation", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const Variant v, getComponent(s, args, "rotation"));
                  CY_TRY_ASSIGN(const cysigyr::Quatf q, v.extract<cysigyr::Quatf>());
                  return Variant(q.w);
              }},
    ExportDef{"mode", +[](NativeScript& s, Args args) -> Result<Variant> { return getComponent(s, args, "mode"); }},
    ExportDef{"cycle", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle b, argObject(s, args, 0));
                  return s.call(b, "cycle", {});
              }},
    ExportDef{"offset", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle b, argObject(s, args, 0));
                  return s.call(b, "offset", {Variant(cysigyr::Vec3f{1.0f, 1.0f, 1.0f})});
              }},
    ExportDef{"tag", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const Variant v, getComponent(s, args, "tag"));
                  CY_TRY_ASSIGN(const cysokl::Name name, v.extract<cysokl::Name>());
                  return Variant::fromOwnedString(name.view());
              }},
};

constexpr std::array kMethodRefusal{
    ExportDef{"take", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  if (args.size() < 2) {
                      return Status(ErrorCode::InvalidArgument, "take(c, n)");
                  }
                  return s.call(c, "take", {args[1]});
              }},
    ExportDef{"check", +[](NativeScript& s, Args args) -> Result<Variant> {
                  CY_TRY_ASSIGN(const ObjectHandle c, argObject(s, args, 0));
                  if (args.size() < 2) {
                      return Status(ErrorCode::InvalidArgument, "check(c, n)");
                  }
                  CY_TRY(s.call(c, "check", {args[1]}));
                  return Variant(i32{1});
              }},
};

constexpr std::array kPrograms{
    ProgramDef{"load_and_invoke", kLoadAndInvoke},
    ProgramDef{"static_call", kStaticCall},
    ProgramDef{"method_call_defaults", kMethodCallDefaults},
    ProgramDef{"engine_object", kEngineObject},
    ProgramDef{"visibility", kVisibility},
    ProgramDef{"dead_object", kDeadObject},
    ProgramDef{"script_owned_object", kScriptOwnedObject},
    ProgramDef{"inheritance", kInheritance},
    ProgramDef{"callable_roundtrip", kCallableRoundtrip},
    ProgramDef{"callable_invalidated", kCallableInvalidated},
    ProgramDef{"hot_reload", kHotReloadV1},
    ProgramDef{"hot_reload.v2", kHotReloadV2},
    ProgramDef{"signal_bind", kSignalBind},
    ProgramDef{"math_values", kMathValues},
    ProgramDef{"method_refusal", kMethodRefusal},
};

const ProgramDef* findProgram(std::string_view id) noexcept {
    for (const ProgramDef& p : kPrograms) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

// --- The runtime ------------------------------------------------------------------------------------------------

class NativeRuntime final : public IBrydRuntime {
public:
    ~NativeRuntime() override { shutdown(); }

    void attach(BrydHost& host) noexcept override {
        host_ = &host;
        mutex_ = host.scriptMutex();
    }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kNativeRuntimeName; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return kNativeExtension; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        return cysigyr::ScriptRuntimeCapabilities::HotReload | cysigyr::ScriptRuntimeCapabilities::ExecutionContexts;
    }

    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override {
        (void)registry;
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The native runtime must be registered through BrydHost");
        }
        return Status::success();
    }

    void shutdown() noexcept override {
        std::scoped_lock lock(*mutex_);
        std::unordered_map<u64, std::unique_ptr<NativeScript>> scripts;
        scripts.swap(scripts_);
        scripts.clear();
        (void)tracker_.invalidateAll();
    }

    [[nodiscard]] Result<ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        CY_TRY_ASSIGN(const ProgramDef* program, parse(request));
        CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, request.context));
        std::scoped_lock lock(*mutex_);
        const ScriptModuleHandle handle(++nextHandle_);
        scripts_.emplace(handle.value(), std::make_unique<NativeScript>(*host_, tracker_, mutex_, handle, *program,
                                                                        std::move(binder)));
        return handle;
    }

    [[nodiscard]] Status hotReloadScript(ScriptModuleHandle handle, const cysigyr::ScriptLoadRequest& request) override {
        CY_TRY_ASSIGN(const ProgramDef* program, parse(request)); // a broken new version keeps the old one
        CY_TRY_ASSIGN(Binder binder, Binder::forContext(*host_, request.context));
        std::scoped_lock lock(*mutex_);
        NativeScript* script = findLocked(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown native script");
        }
        script->reset(*program, std::move(binder));
        return Status::success();
    }

    [[nodiscard]] Status unloadScript(ScriptModuleHandle handle) override {
        std::scoped_lock lock(*mutex_);
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown native script");
        }
        const std::unique_ptr<NativeScript> script = std::move(it->second); // released last, once out of the table
        scripts_.erase(it);
        return Status::success();
    }

    void tick(f32 deltaSeconds) override {
        (void)deltaSeconds;
        (void)tracker_.prune();
    }

    [[nodiscard]] Result<Variant> invokeExport(ScriptModuleHandle handle, std::string_view exportName,
                                               cysokl::Span<const Variant> args) override {
        std::scoped_lock lock(*mutex_);
        NativeScript* script = findLocked(handle);
        if (script == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown native script");
        }
        const ExportDef* def = nullptr;
        for (const ExportDef& e : script->program().exports) {
            if (e.name == exportName) {
                def = &e;
                break;
            }
        }
        if (def == nullptr) {
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        CY_TRY(script->binder().refresh()); // follows registry, library and profile changes
        invocations_.fetch_add(1, std::memory_order_relaxed);
        return def->fn(*script, Args(args.data(), args.size()));
    }

    void setLimits(const cysigyr::ScriptLimits& limits) noexcept override { (void)limits; }
    void setContextLimits(ScriptContextId context, const cysigyr::ScriptLimits& limits) override {
        (void)context;
        (void)limits; // native code is trusted: no quotas (no InstructionQuotas capability)
    }
    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override { hook_.store(hook, std::memory_order_release); }

    void onModuleUnregistered(ModuleId moduleId) noexcept override {
        (void)moduleId; // binders refresh their surface on the next call
    }

    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        cysigyr::ScriptRuntimeStats s{};
        {
            std::scoped_lock lock(*mutex_);
            s.loadedModules = scripts_.size();
        }
        s.totalInvocations = invocations_.load(std::memory_order_relaxed);
        return s;
    }

private:
    Result<const ProgramDef*> parse(const cysigyr::ScriptLoadRequest& request) {
        if (host_ == nullptr) {
            return Status(ErrorCode::InvalidState, "The native runtime is not attached to a BrydHost");
        }
        const std::string_view text(reinterpret_cast<const char*>(request.payload.data()), request.payload.size());
        if (!text.starts_with(kSourcePrefix)) {
            report(request, "native scripts start with 'native:'", "native:syntax");
            return Status(ErrorCode::InvalidData, "Not a native script");
        }
        const ProgramDef* program = findProgram(text.substr(kSourcePrefix.size()));
        if (program == nullptr) {
            report(request, "unknown native program", "native:unknown-program");
            return Status(ErrorCode::InvalidData, "Unknown native program");
        }
        return program;
    }

    void report(const cysigyr::ScriptLoadRequest& request, std::string_view message, std::string_view code) const {
        cysigyr::IScriptDebugHook* hook = hook_.load(std::memory_order_acquire);
        if (hook == nullptr) {
            return;
        }
        cysigyr::ScriptDiagnostic d{};
        d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
        d.runtimeName = std::string(kNativeRuntimeName);
        d.virtualPath = std::string(request.virtualPath);
        d.line = 1;
        d.column = 1;
        d.message = std::string(message);
        d.code = std::string(code);
        hook->onDiagnostic(d);
    }

    NativeScript* findLocked(ScriptModuleHandle handle) const noexcept {
        const auto it = scripts_.find(handle.value());
        return it != scripts_.end() ? it->second.get() : nullptr;
    }

    BrydHost* host_ = nullptr;
    CallableTracker tracker_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<u64> invocations_{0};
    ScriptMutex mutex_ = std::make_shared<std::recursive_mutex>(); ///< the host's, once attached
    std::unordered_map<u64, std::unique_ptr<NativeScript>> scripts_;
    u64 nextHandle_ = 0;
};

} // namespace

std::unique_ptr<IBrydRuntime> createNativeRuntime() { return std::make_unique<NativeRuntime>(); }

std::optional<std::string> NativeConformanceLanguage::source(std::string_view caseId) const {
    if (caseId == "load_error") {
        return std::string(kSourcePrefix) + "!no-such-program";
    }
    if (findProgram(caseId) == nullptr) {
        return std::nullopt; // context_limits: native code runs without quotas
    }
    return std::string(kSourcePrefix) + std::string(caseId);
}

} // namespace cybryd::conformance
