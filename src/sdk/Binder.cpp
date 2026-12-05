// CyBryd - Binder.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/Binder.h"

#include "cybryd/sdk/CallingScript.h"

#include <array>
#include <memory>

namespace cybryd {
namespace {

thread_local CallingScript tCalling{};
thread_local bool tHasCalling = false;

bool isObjectVariant(const Variant& v) noexcept {
    return v.kind() == cysigyr::VariantKind::TypedPtr || v.kind() == cysigyr::VariantKind::ConstTypedPtr;
}

void signalTrampoline(void* userData, cysokl::Span<const Variant> args) noexcept {
    const auto* callable = static_cast<const cysigyr::ScriptCallable*>(userData);
    // A signal has no caller to report to: a failing or invalidated script callback is ignored here. Runtimes
    // report script errors through their debug hook from inside the callable.
    (void)callable->call(args);
}

void deleteCallable(void* userData) noexcept { delete static_cast<cysigyr::ScriptCallable*>(userData); }

} // namespace

std::optional<CallingScript> callingScript() noexcept {
    return tHasCalling ? std::optional<CallingScript>(tCalling) : std::nullopt;
}

CallingScriptScope::CallingScriptScope(BrydHost& host, ScriptContextId context) noexcept
    : previous_(tCalling), hadPrevious_(tHasCalling) {
    tCalling = CallingScript{&host, context};
    tHasCalling = true;
}

CallingScriptScope::~CallingScriptScope() {
    tCalling = previous_;
    tHasCalling = hadPrevious_;
}

Binder::Binder(BrydHost& host, std::shared_ptr<const ApiSurface> surface) noexcept
    : host_(&host), surface_(std::move(surface)) {}

Result<Binder> Binder::forContext(BrydHost& host, ScriptContextId context) {
    CY_TRY_ASSIGN(auto surface, host.surface(context));
    return Binder(host, std::move(surface));
}

Status Binder::refresh() {
    CY_TRY_ASSIGN(surface_, host_->surface(surface_->context()));
    return Status::success();
}

Result<const ExposedType*> Binder::type(std::string_view scriptName) const {
    const ExposedType* t = surface_->findType(scriptName);
    if (t == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Type is not available to this script profile");
    }
    return t;
}

Result<ObjectHandle> Binder::wrap(const Variant& object, Ownership ownership) {
    if (!isObjectVariant(object)) {
        return Status(ErrorCode::InvalidArgument, "Not an object reference");
    }
    const cysigyr::AnyView view = object.asAnyView();
    if (view.rawPtr() == nullptr) {
        return Status(ErrorCode::InvalidArgument, "Null object");
    }
    if (surface_->findTypeOrBase(view.typeId(), host_->registry()) == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Object type is not available to this script profile");
    }
    // A const reference becomes a handle too: scripts get read access through the exposed members, and writes
    // are still filtered by field flags. (CySigyr dispatch decides const-correctness of methods.)
    return host_->objects().acquire(const_cast<void*>(view.rawPtr()), view.typeId(), ownership);
}

Result<Binder::Wrapped> Binder::wrapResult(Variant result, Ownership ownership) {
    Wrapped out{};
    if (!isObjectVariant(result)) {
        out.value = std::move(result);
        return out;
    }
    if (result.asAnyView().rawPtr() == nullptr) {
        out.value = Variant();
        return out;
    }
    CY_TRY_ASSIGN(out.handle, wrap(result, ownership));
    return out;
}

Result<Variant> Binder::objectArg(ObjectHandle handle) const {
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, host_->objects().resolve(handle));
    return Variant::fromAnyMutView(view);
}

Result<const ExposedType*> Binder::typeOf(ObjectHandle handle) const {
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, host_->objects().resolve(handle));
    const ExposedType* t = surface_->findTypeOrBase(view.typeId(), host_->registry());
    if (t == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Object type is not available to this script profile");
    }
    return t;
}

Result<ObjectHandle> Binder::construct(const ExposedType& type) {
    if (!type.isConstructible) {
        return Status(ErrorCode::NotSupported, "Type cannot be constructed by scripts");
    }
    return host_->objects().create(type.typeId());
}

Result<cysigyr::AnyMutView> Binder::selfView(const ExposedType& type, ObjectHandle self) const {
    if (!self.isValid()) {
        return Status(ErrorCode::InvalidArgument, "Instance member used without an object");
    }
    CY_TRY_ASSIGN(cysigyr::AnyMutView view, host_->objects().resolve(self));
    if (view.typeId() == type.typeId()) {
        return view;
    }
    cysigyr::TypeRegistry& registry = host_->registry();
    if (!registry.isDerivedFrom(view.typeId(), type.typeId())) {
        return Status(ErrorCode::InvalidArgument, "Object is not of the member's type");
    }
    const cysigyr::AnyMutView cast = registry.castToBase(view, type.typeId());
    if (!cast.isValid()) {
        return Status(ErrorCode::InvalidArgument, "Object cannot be viewed as the member's type");
    }
    return cast;
}

Result<Variant> Binder::call(const ExposedType& type, std::string_view method, ObjectHandle self,
                             std::span<const Variant> args) const {
    const ExposedMethod* m = surface_->findMethod(type, method);
    if (m == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Method is not available to this script profile");
    }
    return call(type, *m, self, args);
}

Result<Variant> Binder::call(const ExposedType& type, const ExposedMethod& method, ObjectHandle self,
                             std::span<const Variant> args) const {
    (void)type;
    const cysigyr::MethodMeta& meta = *method.meta;
    const cysokl::Span<const Variant> argSpan(args.data(), args.size());
    const CallingScriptScope calling(*host_, surface_->context());
    if (method.isStatic) {
        return meta.invoke(cysigyr::AnyMutView{}, argSpan);
    }
    // Dispatch on the declaring type: the method may come from an exposed base of `type`.
    const ExposedType* declaring = surface_->findType(meta.ownerTypeId);
    if (declaring == nullptr) {
        return Status(ErrorCode::Internal, "Exposed method without its exposed declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    return meta.invoke(view, argSpan);
}

Result<Variant> Binder::get(const ExposedType& type, std::string_view field, ObjectHandle self) const {
    const ExposedField* f = surface_->findField(type, field);
    if (f == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Field is not available to this script profile");
    }
    const ExposedType* declaring = surface_->findType(f->meta->ownerTypeId);
    if (declaring == nullptr || f->meta->getter == nullptr) {
        return Status(ErrorCode::Internal, "Exposed field without getter or declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    return f->meta->getter(cysigyr::AnyView::fromRaw(view.rawPtr(), view.typeId()));
}

Status Binder::set(const ExposedType& type, std::string_view field, ObjectHandle self, const Variant& value) const {
    const ExposedField* f = surface_->findField(type, field);
    if (f == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Field is not available to this script profile");
    }
    if (!f->writable) {
        return Status(ErrorCode::PermissionDenied, "Field is read-only for scripts");
    }
    const ExposedType* declaring = surface_->findType(f->meta->ownerTypeId);
    if (declaring == nullptr) {
        return Status(ErrorCode::Internal, "Exposed field without declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    return f->meta->setter(view, value);
}

Result<cysigyr::SignalConnectionId> Binder::connect(const ExposedType& type, std::string_view signal, ObjectHandle self,
                                                   cysigyr::ScriptCallable callback, ModuleId owner) const {
    const ExposedSignal* s = surface_->findSignal(type, signal);
    if (s == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Signal is not available to this script profile");
    }
    if (callback.isNull()) {
        return Status(ErrorCode::InvalidArgument, "Null callback");
    }
    const ExposedType* declaring = surface_->findType(s->meta->ownerTypeId);
    if (declaring == nullptr || s->meta->connectFn == nullptr) {
        return Status(ErrorCode::Internal, "Exposed signal without connect function or declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    auto holder = std::make_unique<cysigyr::ScriptCallable>(std::move(callback));
    auto connection = s->meta->connectFn(view, &signalTrampoline, holder.get(), owner, &deleteCallable);
    if (connection.ok()) {
        (void)holder.release(); // owned by the signal slot (deleteCallable)
    }
    return connection;
}

Status Binder::disconnect(const ExposedType& type, std::string_view signal, ObjectHandle self,
                          cysigyr::SignalConnectionId connection) const {
    const ExposedSignal* s = surface_->findSignal(type, signal);
    if (s == nullptr) {
        return Status(ErrorCode::PermissionDenied, "Signal is not available to this script profile");
    }
    const ExposedType* declaring = surface_->findType(s->meta->ownerTypeId);
    if (declaring == nullptr || s->meta->disconnectFn == nullptr) {
        return Status(ErrorCode::Internal, "Exposed signal without disconnect function or declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    return s->meta->disconnectFn(view, connection);
}

Status Binder::callFast(const ExposedMethod& method, ObjectHandle self, std::span<const StaticValue> args,
                        StaticValue& result) const {
    const StaticBinding& b = *method.fast;
    if (args.size() < b.requiredCount || args.size() > b.paramCount) {
        return Status(ErrorCode::InvalidArgument, "Wrong number of arguments");
    }
    const CallingScriptScope calling(*host_, surface_->context());
    void* object = nullptr;
    if (!method.isStatic) {
        const ExposedType* declaring = surface_->findType(method.meta->ownerTypeId);
        if (declaring == nullptr) {
            return Status(ErrorCode::Internal, "Exposed method without its exposed declaring type");
        }
        CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
        object = view.rawPtr();
    }
    if (args.size() == b.paramCount) {
        b.fn(object, args.data(), &result);
        return Status::success();
    }
    std::array<StaticValue, cysigyr::MethodMeta::kMaxParams> full;
    for (usize i = 0; i < b.paramCount; ++i) {
        full[i] = i < args.size() ? args[i] : b.defaults[i];
    }
    b.fn(object, full.data(), &result);
    return Status::success();
}

Status Binder::getFast(const ExposedField& field, ObjectHandle self, StaticValue& result) const {
    const ExposedType* declaring = surface_->findType(field.meta->ownerTypeId);
    if (declaring == nullptr) {
        return Status(ErrorCode::Internal, "Exposed field without declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    field.fastGet->fn(view.rawPtr(), nullptr, &result);
    return Status::success();
}

Status Binder::setFast(const ExposedField& field, ObjectHandle self, const StaticValue& value) const {
    const ExposedType* declaring = surface_->findType(field.meta->ownerTypeId);
    if (declaring == nullptr) {
        return Status(ErrorCode::Internal, "Exposed field without declaring type");
    }
    CY_TRY_ASSIGN(const cysigyr::AnyMutView view, selfView(*declaring, self));
    field.fastSet->fn(view.rawPtr(), &value, nullptr);
    return Status::success();
}

} // namespace cybryd
