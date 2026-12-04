// CyBryd - tests/wasm/CyMath.h
// The `cy.math` library of the P4 acceptance test: vector math a Wasm module calls through generated bindings
// (`cybrydc codegen wasm.guest`), from C and from Rust. Every result is computed by these C++ functions, so the
// guest modules must give exactly what the same calls give natively.
//
//   VecMath   (namespace)  dot, cross, length, normalize, lerp, clampi, rotate(Quatf, Vec3f), axis(Axis),
//                          distance(DVec3, DVec3) -> f64
//   Transform (type)       position Vec3f, rotation Quatf, scale f32 (fields); translate(by), apply(point),
//                          isIdentity()
//   Axis      (enum)       X, Y, Z
//
//   Library  cy.math 1.0.0;  profile "math" = cy.math ^1.0
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/CyBryd.h"

#include <cmath>

namespace cymath {

using cybryd::f32;
using cybryd::f64;
using cybryd::i32;
using cysigyr::DVec3;
using cysigyr::Quatf;
using cysigyr::Vec3f;

enum class Axis : i32 {
    X = 0,
    Y = 1,
    Z = 2,
};

struct VecMath {
    static f32 dot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Vec3f cross(Vec3f a, Vec3f b) {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    static f32 length(Vec3f v) { return std::sqrt(dot(v, v)); }
    static Vec3f normalize(Vec3f v) {
        const f32 l = length(v);
        return l > 0.0f ? Vec3f{v.x / l, v.y / l, v.z / l} : Vec3f{};
    }
    static f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
    static i32 clampi(i32 v, i32 lo, i32 hi) { return v < lo ? lo : (v > hi ? hi : v); }
    /// v' = v + 2w (q x v) + 2 q x (q x v)
    static Vec3f rotate(Quatf q, Vec3f v) {
        const Vec3f u{q.x, q.y, q.z};
        const Vec3f t = cross(u, v);
        const Vec3f t2{2.0f * t.x, 2.0f * t.y, 2.0f * t.z};
        const Vec3f c = cross(u, t2);
        return {v.x + q.w * t2.x + c.x, v.y + q.w * t2.y + c.y, v.z + q.w * t2.z + c.z};
    }
    static Vec3f axis(Axis a) {
        switch (a) {
        case Axis::X: return {1.0f, 0.0f, 0.0f};
        case Axis::Y: return {0.0f, 1.0f, 0.0f};
        case Axis::Z: return {0.0f, 0.0f, 1.0f};
        }
        return {};
    }
    static f64 distance(DVec3 a, DVec3 b) {
        const f64 dx = b.x - a.x;
        const f64 dy = b.y - a.y;
        const f64 dz = b.z - a.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
};

struct Transform {
    Vec3f position{};
    Quatf rotation{};
    f32 scale = 1.0f;

    void translate(Vec3f by) { position = {position.x + by.x, position.y + by.y, position.z + by.z}; }
    [[nodiscard]] Vec3f apply(Vec3f point) const {
        const Vec3f r = VecMath::rotate(rotation, {point.x * scale, point.y * scale, point.z * scale});
        return {r.x + position.x, r.y + position.y, r.z + position.z};
    }
    [[nodiscard]] bool isIdentity() const {
        return position == Vec3f{} && rotation == Quatf{} && scale == 1.0f;
    }
};

} // namespace cymath

CYSIGYR_DECLARE_TYPE_NAME(cymath::VecMath, "cymath.VecMath");
CYSIGYR_DECLARE_TYPE_NAME(cymath::Transform, "cymath.Transform");
CYSIGYR_DECLARE_TYPE_NAME(cymath::Axis, "cymath.Axis");

namespace cymath {

inline constexpr std::string_view kLibrary = "cy.math";
inline constexpr std::string_view kProfile = "math";

/// Registers the types, the library and the profile on `host` (idempotent).
inline cybryd::Status install(cybryd::BrydHost& host) {
    using cysigyr::FieldFlags;
    using cysigyr::MethodFlags;
    using cysigyr::TypeFlags;
    namespace attr = cysigyr::script_attr;
    cysigyr::TypeRegistry& registry = host.registry();
    if (registry.findType(cysigyr::TypeId::of<Transform>()) == nullptr) {
        cysigyr::ModuleRegistrationScope scope(registry, cybryd::ModuleId::fromName("cymath.test"),
                                               /*autoUnregisterOnDestroy=*/false);
        CY_TRY(scope.reflect<VecMath>("cymath.VecMath", [](auto& type) {
            type.flags(TypeFlags::Namespace).scriptAttribute(attr::kName, "VecMath").scriptAttribute(attr::kLibrary, "cy.math");
            type.template method<&VecMath::dot>("dot", {"a", "b"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::cross>("cross", {"a", "b"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::length>("length", {"v"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::normalize>("normalize", {"v"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::lerp>("lerp", {"a", "b", "t"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::clampi>("clampi", {"v", "lo", "hi"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::rotate>("rotate", {"q", "v"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::axis>("axis", {"a"}).flags(MethodFlags::ScriptCallable);
            type.template method<&VecMath::distance>("distance", {"a", "b"}).flags(MethodFlags::ScriptCallable);
        }));
        CY_TRY(scope.reflect<Transform>("cymath.Transform", [](auto& type) {
            type.flags(TypeFlags::Scriptable).scriptAttribute(attr::kName, "Transform").scriptAttribute(attr::kLibrary, "cy.math");
            type.template field<&Transform::position>("position", 1).flags(FieldFlags::ScriptReadWrite);
            type.template field<&Transform::rotation>("rotation", 2).flags(FieldFlags::ScriptReadWrite);
            type.template field<&Transform::scale>("scale", 3).flags(FieldFlags::ScriptReadWrite);
            type.template method<&Transform::translate>("translate", {"by"}).flags(MethodFlags::ScriptCallable);
            type.template method<&Transform::apply>("apply", {"point"}).flags(MethodFlags::ScriptCallable);
            type.template method<&Transform::isIdentity>("isIdentity").flags(MethodFlags::ScriptCallable);
        }));
        CY_TRY(scope.reflectEnum<Axis>("cymath.Axis", [](auto& e) {
            e.scriptAttribute(attr::kName, "Axis").scriptAttribute(attr::kLibrary, "cy.math");
            e.value("X", Axis::X).value("Y", Axis::Y).value("Z", Axis::Z);
        }));
    }
    if (!host.libraries().contains(kLibrary)) {
        CY_TRY(host.declareLibrary({std::string(kLibrary), {1, 0, 0}, "Vector math (P4 acceptance)"}));
    }
    if (!host.profiles().find(kProfile)) {
        cybryd::ApiProfileDesc profile{};
        profile.name = std::string(kProfile);
        profile.libraries = {{std::string(kLibrary), *cybryd::ApiVersionRange::parse("^1.0")}};
        profile.limits = cysigyr::ScriptLimits::trustedGameplay();
        CY_TRY(host.defineProfile(std::move(profile)));
    }
    return cybryd::Status::success();
}

} // namespace cymath
