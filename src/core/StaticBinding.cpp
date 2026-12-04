// CyBryd - StaticBinding.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/StaticBinding.h"

#include "cysokl/hash/Hash.h"

#include <cmath>
#include <cstdio>
#include <limits>

namespace cybryd {
namespace {

std::optional<StaticKind> builtinKind(TypeId id) noexcept {
    struct Entry {
        TypeId id;
        StaticKind kind;
    };
    static const Entry kEntries[] = {
        {TypeId::of<void>(), StaticKind::Void},           {TypeId::of<bool>(), StaticKind::Bool},
        {TypeId::of<i8>(), StaticKind::I8},               {TypeId::of<i16>(), StaticKind::I16},
        {TypeId::of<i32>(), StaticKind::I32},             {TypeId::of<i64>(), StaticKind::I64},
        {TypeId::of<u8>(), StaticKind::U8},               {TypeId::of<u16>(), StaticKind::U16},
        {TypeId::of<u32>(), StaticKind::U32},             {TypeId::of<u64>(), StaticKind::U64},
        {TypeId::of<f32>(), StaticKind::F32},             {TypeId::of<f64>(), StaticKind::F64},
        {TypeId::of<cysigyr::Vec2f>(), StaticKind::Vec2}, {TypeId::of<cysigyr::Vec3f>(), StaticKind::Vec3},
        {TypeId::of<cysigyr::Vec4f>(), StaticKind::Vec4}, {TypeId::of<cysigyr::Quatf>(), StaticKind::Quat},
        {TypeId::of<cysigyr::DVec3>(), StaticKind::DVec3},
    };
    for (const Entry& e : kEntries) {
        if (e.id == id) {
            return e.kind;
        }
    }
    return std::nullopt;
}

/// Name of a type in a signature: the kind for builtins, the canonical name for enums.
std::optional<std::string> signatureTypeName(const cysigyr::TypeRegistry& registry, TypeId id) {
    if (const auto k = builtinKind(id)) {
        return std::string(staticKindName(*k));
    }
    if (const cysigyr::EnumMeta* e = registry.findEnum(id)) {
        if (!staticKindOf(registry, id)) {
            return std::nullopt;
        }
        return "enum " + e->canonicalName + ":" + std::string(staticKindName(*staticKindOf(registry, id)));
    }
    return std::nullopt;
}

} // namespace

std::string_view staticKindName(StaticKind kind) noexcept {
    switch (kind) {
    case StaticKind::Void: return "void";
    case StaticKind::Bool: return "bool";
    case StaticKind::I8: return "i8";
    case StaticKind::I16: return "i16";
    case StaticKind::I32: return "i32";
    case StaticKind::I64: return "i64";
    case StaticKind::U8: return "u8";
    case StaticKind::U16: return "u16";
    case StaticKind::U32: return "u32";
    case StaticKind::U64: return "u64";
    case StaticKind::F32: return "f32";
    case StaticKind::F64: return "f64";
    case StaticKind::Vec2: return "Vec2f";
    case StaticKind::Vec3: return "Vec3f";
    case StaticKind::Vec4: return "Vec4f";
    case StaticKind::Quat: return "Quatf";
    case StaticKind::DVec3: return "DVec3";
    }
    return "?";
}

std::optional<StaticKind> staticKindOf(const cysigyr::TypeRegistry& registry, TypeId type) {
    if (const auto k = builtinKind(type)) {
        return k;
    }
    if (const cysigyr::EnumMeta* e = registry.findEnum(type)) {
        const auto k = builtinKind(e->underlyingTypeId);
        if (k && (isSignedKind(*k) || isUnsignedKind(*k))) {
            return k;
        }
    }
    return std::nullopt;
}

std::optional<std::string> staticDefaultLiteral(const Variant& value, StaticKind kind) {
    char text[64];
    if (kind == StaticKind::Bool) {
        const auto b = value.asBool();
        if (!b) {
            return std::nullopt;
        }
        return std::string(*b ? "cybryd::StaticValue::ofBool(true)" : "cybryd::StaticValue::ofBool(false)");
    }
    if (isSignedKind(kind)) {
        std::optional<i64> v;
        if (const auto e = value.tryGet<cysigyr::EnumValue>()) {
            v = e->value;
        } else {
            v = value.asI64();
        }
        if (!v) {
            return std::nullopt;
        }
        if (*v == std::numeric_limits<i64>::min()) {
            return std::string("cybryd::StaticValue::ofI64(-9223372036854775807LL - 1)");
        }
        std::snprintf(text, sizeof(text), "%lldLL", static_cast<long long>(*v));
        return "cybryd::StaticValue::ofI64(" + std::string(text) + ")";
    }
    if (isUnsignedKind(kind)) {
        std::optional<u64> v;
        if (const auto e = value.tryGet<cysigyr::EnumValue>()) {
            v = static_cast<u64>(e->value);
        } else {
            v = value.asU64();
        }
        if (!v) {
            return std::nullopt;
        }
        std::snprintf(text, sizeof(text), "%lluULL", static_cast<unsigned long long>(*v));
        return "cybryd::StaticValue::ofU64(" + std::string(text) + ")";
    }
    if (isFloatKind(kind)) {
        const auto v = value.asF64();
        if (!v || !std::isfinite(*v)) {
            return std::nullopt;
        }
        std::snprintf(text, sizeof(text), "%a", *v); // exact
        return "cybryd::StaticValue::ofF64(" + std::string(text) + ")";
    }
    return std::nullopt; // math values, void
}

std::optional<std::string> staticSignatureText(const cysigyr::TypeRegistry& registry, const cysigyr::MethodMeta& method) {
    if (method.returnCallable != nullptr || method.params.size() > 255) {
        return std::nullopt;
    }
    const cysigyr::TypeMeta* owner = registry.findType(method.ownerTypeId);
    const auto ret = signatureTypeName(registry, method.returnTypeId);
    if (owner == nullptr || !ret) {
        return std::nullopt;
    }
    std::string text = "method " + owner->canonicalName + "." + method.name + (method.isStatic() ? " static" : "") +
                       " -> " + *ret + " (";
    bool first = true;
    for (const cysigyr::ParamMeta& p : method.params) {
        const auto name = signatureTypeName(registry, p.typeId);
        const auto kind = staticKindOf(registry, p.typeId);
        if (p.callable != nullptr || !name || !kind || *kind == StaticKind::Void) {
            return std::nullopt;
        }
        text += first ? "" : ", ";
        first = false;
        text += *name;
        if (p.hasDefault) {
            const auto literal = staticDefaultLiteral(p.defaultValue, *kind);
            if (!literal) {
                return std::nullopt;
            }
            text += " = " + *literal;
        }
    }
    text += ")";
    return text;
}

std::optional<std::string> staticSignatureText(const cysigyr::TypeRegistry& registry, const cysigyr::FieldMeta& field,
                                               StaticMember accessor) {
    if (accessor == StaticMember::Method || !field.hasDirectOffset() || field.sequence != nullptr ||
        field.map != nullptr || (accessor == StaticMember::Set && field.isConstMember)) {
        return std::nullopt;
    }
    const cysigyr::TypeMeta* owner = registry.findType(field.ownerTypeId);
    const auto name = signatureTypeName(registry, field.typeId);
    const auto kind = staticKindOf(registry, field.typeId);
    if (owner == nullptr || !name || !kind || *kind == StaticKind::Void) {
        return std::nullopt;
    }
    return std::string(accessor == StaticMember::Get ? "get " : "set ") + owner->canonicalName + "." + field.name +
           " : " + *name;
}

u64 staticSignature(std::string_view signatureText) noexcept { return cysokl::xxh64(signatureText); }

std::string StaticBindingRegistry::key(std::string_view type, std::string_view member, StaticMember kind) {
    std::string k;
    k.reserve(type.size() + member.size() + 3);
    k += static_cast<char>('0' + static_cast<int>(kind));
    k += type;
    k += '\n';
    k += member;
    return k;
}

Status StaticBindingRegistry::add(std::span<const StaticBinding> bindings) {
    for (const StaticBinding& b : bindings) {
        const bool paramsOk = b.paramCount == 0 || (b.params != nullptr && b.defaults != nullptr);
        const bool shapeOk = b.kind == StaticMember::Method ||
                             (b.kind == StaticMember::Get && b.paramCount == 0 && b.result != StaticKind::Void) ||
                             (b.kind == StaticMember::Set && b.paramCount == 1 && b.requiredCount == 1);
        if (b.fn == nullptr || b.type.empty() || b.member.empty() || !paramsOk || !shapeOk ||
            b.requiredCount > b.paramCount || b.paramCount > cysigyr::MethodMeta::kMaxParams) {
            return Status(ErrorCode::InvalidArgument, "Malformed static binding");
        }
    }
    std::lock_guard lock(mutex_);
    for (const StaticBinding& b : bindings) {
        const auto it = bindings_.find(key(b.type, b.member, b.kind));
        if (it != bindings_.end() && it->second != &b) {
            return Status(ErrorCode::AlreadyExists, "A member already has another static binding");
        }
    }
    bool changed = false;
    for (const StaticBinding& b : bindings) {
        changed |= bindings_.emplace(key(b.type, b.member, b.kind), &b).second;
    }
    if (changed) {
        revision_.fetch_add(1, std::memory_order_acq_rel);
    }
    return Status::success();
}

void StaticBindingRegistry::remove(std::span<const StaticBinding> bindings) {
    std::lock_guard lock(mutex_);
    bool changed = false;
    for (const StaticBinding& b : bindings) {
        const auto it = bindings_.find(key(b.type, b.member, b.kind));
        if (it != bindings_.end() && it->second == &b) {
            bindings_.erase(it);
            changed = true;
        }
    }
    if (changed) {
        revision_.fetch_add(1, std::memory_order_acq_rel);
    }
}

const StaticBinding* StaticBindingRegistry::find(std::string_view type, std::string_view member, StaticMember kind) const {
    std::lock_guard lock(mutex_);
    const auto it = bindings_.find(key(type, member, kind));
    return it != bindings_.end() ? it->second : nullptr;
}

usize StaticBindingRegistry::size() const {
    std::lock_guard lock(mutex_);
    return bindings_.size();
}

} // namespace cybryd
