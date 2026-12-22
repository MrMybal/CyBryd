// CyBryd - Binder.h
// The policy and dispatch layer every runtime shares. A language runtime converts its own values to and from
// cysigyr::Variant; the Binder does the rest, identically for every language:
//   - checks that the member is visible in the script's profile (ApiSurface),
//   - resolves ObjectHandles, checks the object's type and casts to the declaring type,
//   - calls through the TypeRegistry (inheritance, default arguments, callables),
//   - enforces read-only fields, constructs script-owned objects, binds signals to callables.
//
// Object references cross the boundary as ObjectHandles. Arguments that are handles are passed to the Binder in
// a Variant made by Binder::objectArg(); results that are objects come back as TypedPtr Variants, turned into
// handles with Binder::wrapResult().
//
// Static bindings: when a member of the surface has one (ExposedMethod::fast, ExposedField::fastGet / fastSet), a
// runtime may call callFast / getFast / setFast with StaticValues read straight from its stack. The object checks
// are the same as on the dynamic path; only the value conversion and the CySigyr thunk are skipped.
//
// A Binder is cheap: it holds the host and a shared surface. Rebuild it (or call refresh()) when the surface is
// stale. Not thread-safe by itself; the host services it uses are.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Config.h"
#include "cybryd/core/ObjectTable.h"

#include <memory>
#include <span>
#include <string_view>

namespace cybryd {

class Binder {
public:
    CYBRYD_SDK_API Binder(BrydHost& host, std::shared_ptr<const ApiSurface> surface) noexcept;
    /// Binder for a context; fails when the context is unknown.
    [[nodiscard]] CYBRYD_SDK_API static Result<Binder> forContext(BrydHost& host, ScriptContextId context);

    [[nodiscard]] const ApiSurface& surface() const noexcept { return *surface_; }
    [[nodiscard]] const std::shared_ptr<const ApiSurface>& sharedSurface() const noexcept { return surface_; }
    [[nodiscard]] BrydHost& host() const noexcept { return *host_; }
    /// Fetches the current surface of the same context (after a hot reload of a C++ module, for example).
    [[nodiscard]] CYBRYD_SDK_API Status refresh();

    // --- Types ------------------------------------------------------------------------------------------------
    /// PermissionDenied when the type is not exposed to this profile (same error whether it exists or not).
    [[nodiscard]] CYBRYD_SDK_API Result<const ExposedType*> type(std::string_view scriptName) const;

    // --- Objects ------------------------------------------------------------------------------------------------
    /// Handle for an object result or argument coming from C++ (TypedPtr / ConstTypedPtr Variant). The object's
    /// type (or a base) must be exposed. Engine ownership unless told otherwise. Adds one reference.
    [[nodiscard]] CYBRYD_SDK_API Result<ObjectHandle> wrap(const Variant& object, Ownership ownership = Ownership::Engine);
    /// Same, for results: a non-object Variant is returned unchanged in `value` and `handle` stays invalid.
    struct Wrapped {
        Variant value;
        ObjectHandle handle;
    };
    [[nodiscard]] CYBRYD_SDK_API Result<Wrapped> wrapResult(Variant result, Ownership ownership = Ownership::Engine);
    /// Variant (TypedPtr) for a live handle, to pass an object to C++.
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> objectArg(ObjectHandle handle) const;
    /// Exposed type of a live object (its own type or its nearest exposed base).
    [[nodiscard]] CYBRYD_SDK_API Result<const ExposedType*> typeOf(ObjectHandle handle) const;

    /// The object of a live handle, for the members below that take a view. It holds nothing: use it before any code runs
    /// that may destroy the object (a script, C++).
    [[nodiscard]] CYBRYD_SDK_API Result<cysigyr::AnyMutView> object(ObjectHandle handle) const;
    /// The object of a live handle seen as the type that declares `member` (of this surface), when it is one.
    template <typename Member>
    [[nodiscard]] Result<cysigyr::AnyMutView> objectFor(const Member& member, ObjectHandle self) const {
        const ExposedType* declaring = surface_->declaring(member);
        if (declaring == nullptr) {
            return Status(ErrorCode::Internal, "Exposed member without its exposed declaring type");
        }
        return selfView(*declaring, self);
    }

    /// New script-owned object (one reference). NotSupported when the type cannot be constructed by scripts.
    [[nodiscard]] CYBRYD_SDK_API Result<ObjectHandle> construct(const ExposedType& type);

    // --- Members ------------------------------------------------------------------------------------------------
    /// Instance or static call. `self` is ignored for static methods and required otherwise. Arguments that are
    /// objects must be Variants made by objectArg().
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> call(const ExposedType& type, std::string_view method, ObjectHandle self,
                                                      std::span<const Variant> args) const;
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> call(const ExposedType& type, const ExposedMethod& method, ObjectHandle self,
                                                      std::span<const Variant> args) const;
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> get(const ExposedType& type, std::string_view field, ObjectHandle self) const;
    /// PermissionDenied for a read-only field.
    [[nodiscard]] CYBRYD_SDK_API Status set(const ExposedType& type, std::string_view field, ObjectHandle self,
                                            const Variant& value) const;

    /// Connects `callback` to a signal of `self`; the connection belongs to `owner` (see CallableTracker::ownerOf).
    [[nodiscard]] CYBRYD_SDK_API Result<cysigyr::SignalConnectionId> connect(const ExposedType& type, std::string_view signal,
                                                                            ObjectHandle self, cysigyr::ScriptCallable callback,
                                                                            ModuleId owner) const;
    /// Undoes any connection of the signal, whoever made it: never with an id from a script (see ConnectionList).
    [[nodiscard]] CYBRYD_SDK_API Status disconnect(const ExposedType& type, std::string_view signal, ObjectHandle self,
                                                   cysigyr::SignalConnectionId connection) const;

    /// The same on an object already found: `self` is seen as the type that declares the member (objectFor, or
    /// MemberCache), and ignored by a static method.
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> call(const ExposedMethod& method, const cysigyr::AnyMutView& self,
                                                      std::span<const Variant> args) const;
    [[nodiscard]] CYBRYD_SDK_API Result<Variant> get(const ExposedField& field, const cysigyr::AnyMutView& self) const;
    [[nodiscard]] CYBRYD_SDK_API Status set(const ExposedField& field, const cysigyr::AnyMutView& self,
                                            const Variant& value) const;

    // --- Static bindings ----------------------------------------------------------------------------------------
    /// Calls `method.fast` (which must be set). `args` holds between requiredCount and paramCount values, of the
    /// binding's parameter kinds; the missing trailing ones take their default values.
    [[nodiscard]] CYBRYD_SDK_API Status callFast(const ExposedMethod& method, ObjectHandle self,
                                                 std::span<const StaticValue> args, StaticValue& result) const;
    /// Reads a field through `field.fastGet` (which must be set).
    [[nodiscard]] CYBRYD_SDK_API Status getFast(const ExposedField& field, ObjectHandle self, StaticValue& result) const;
    /// Writes a field through `field.fastSet` (which must be set: the field is writable).
    [[nodiscard]] CYBRYD_SDK_API Status setFast(const ExposedField& field, ObjectHandle self, const StaticValue& value) const;
    /// The same on an object already found (see call).
    [[nodiscard]] CYBRYD_SDK_API Status callFast(const ExposedMethod& method, const cysigyr::AnyMutView& self,
                                                 std::span<const StaticValue> args, StaticValue& result) const;
    [[nodiscard]] CYBRYD_SDK_API Status getFast(const ExposedField& field, const cysigyr::AnyMutView& self,
                                                StaticValue& result) const;
    [[nodiscard]] CYBRYD_SDK_API Status setFast(const ExposedField& field, const cysigyr::AnyMutView& self,
                                                const StaticValue& value) const;

private:
    /// Live object of `self`, checked against `type` and cast to it.
    [[nodiscard]] CYBRYD_SDK_API Result<cysigyr::AnyMutView> selfView(const ExposedType& type, ObjectHandle self) const;

    BrydHost* host_ = nullptr;
    std::shared_ptr<const ApiSurface> surface_;
};

} // namespace cybryd
