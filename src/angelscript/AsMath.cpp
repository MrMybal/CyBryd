// CyBryd - angelscript/AsMath.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "AsMath.h"

#include "cybryd/core/Config.h"

#include <angelscript.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>
#include <type_traits>

namespace cybryd::angelscript::detail {
namespace {

using cysigyr::DVec3;
using cysigyr::Quatf;
using cysigyr::Vec2f;
using cysigyr::Vec3f;
using cysigyr::Vec4f;
using Comps = std::array<double, 4>;

template <class T>
struct Info;
template <>
struct Info<Vec2f> {
    static constexpr int kDim = 2;
    static constexpr const char* kName = "Vec2";
    using Scalar = f32;
};
template <>
struct Info<Vec3f> {
    static constexpr int kDim = 3;
    static constexpr const char* kName = "Vec3";
    using Scalar = f32;
};
template <>
struct Info<Vec4f> {
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Vec4";
    using Scalar = f32;
};
template <>
struct Info<Quatf> {
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Quat";
    using Scalar = f32;
};
template <>
struct Info<DVec3> {
    static constexpr int kDim = 3;
    static constexpr const char* kName = "DVec3";
    using Scalar = f64;
};

Comps comps(const Vec2f& v) { return {v.x, v.y, 0.0, 0.0}; }
Comps comps(const Vec3f& v) { return {v.x, v.y, v.z, 0.0}; }
Comps comps(const Vec4f& v) { return {v.x, v.y, v.z, v.w}; }
Comps comps(const Quatf& q) { return {q.x, q.y, q.z, q.w}; }
Comps comps(const DVec3& v) { return {v.x, v.y, v.z, 0.0}; }

template <class T>
T make(const Comps& c) {
    using S = typename Info<T>::Scalar;
    if constexpr (Info<T>::kDim == 2) {
        return T{static_cast<S>(c[0]), static_cast<S>(c[1])};
    } else if constexpr (Info<T>::kDim == 3) {
        return T{static_cast<S>(c[0]), static_cast<S>(c[1]), static_cast<S>(c[2])};
    } else {
        return T{static_cast<S>(c[0]), static_cast<S>(c[1]), static_cast<S>(c[2]), static_cast<S>(c[3])};
    }
}

// Value objects live on AngelScript's stack of 32-bit words, so an f64 type (DVec3) there is only 4-byte aligned:
// objects are copied in and out with memcpy, never accessed through a typed pointer.
template <class T>
T self(asIScriptGeneric* gen) {
    T v;
    std::memcpy(&v, gen->GetObject(), sizeof(T));
    return v;
}

template <class T>
T refArg(asIScriptGeneric* gen, asUINT i) {
    T v;
    std::memcpy(&v, gen->GetArgAddress(i), sizeof(T));
    return v;
}

template <class T>
void store(void* addr, const T& v) {
    std::memcpy(addr, &v, sizeof(T));
}

template <class T>
double scalarArg(asIScriptGeneric* gen, asUINT i) {
    if constexpr (std::is_same_v<typename Info<T>::Scalar, f64>) {
        return gen->GetArgDouble(i);
    } else {
        return static_cast<double>(gen->GetArgFloat(i));
    }
}

template <class T>
void returnScalar(asIScriptGeneric* gen, double v) {
    if constexpr (std::is_same_v<typename Info<T>::Scalar, f64>) {
        gen->SetReturnDouble(v);
    } else {
        gen->SetReturnFloat(static_cast<float>(v));
    }
}

template <class T>
void returnValue(asIScriptGeneric* gen, const Comps& c) {
    T v = make<T>(c);
    gen->SetReturnObject(&v);
}

template <class T>
double dot(const Comps& a, const Comps& b) {
    double s = 0.0;
    for (int i = 0; i < Info<T>::kDim; ++i) {
        s += a[static_cast<usize>(i)] * b[static_cast<usize>(i)];
    }
    return s;
}

Comps scaled(Comps c, double s) {
    for (double& x : c) {
        x *= s;
    }
    return c;
}

Comps zip(const Comps& a, const Comps& b, double (*op)(double, double)) {
    return {op(a[0], b[0]), op(a[1], b[1]), op(a[2], b[2]), op(a[3], b[3])};
}

// --- Generic functions ----------------------------------------------------------------------------------------------

template <class T>
void ctorDefault(asIScriptGeneric* gen) {
    store(gen->GetObject(), T{});
}

template <class T>
void ctorFull(asIScriptGeneric* gen) {
    Comps c{};
    for (int i = 0; i < Info<T>::kDim; ++i) {
        c[static_cast<usize>(i)] = scalarArg<T>(gen, static_cast<asUINT>(i));
    }
    store(gen->GetObject(), make<T>(c));
}

template <class T>
void opAdd(asIScriptGeneric* gen) {
    returnValue<T>(gen, zip(comps(self<T>(gen)), comps(refArg<T>(gen, 0)), [](double a, double b) { return a + b; }));
}

template <class T>
void opSub(asIScriptGeneric* gen) {
    returnValue<T>(gen, zip(comps(self<T>(gen)), comps(refArg<T>(gen, 0)), [](double a, double b) { return a - b; }));
}

template <class T>
void opNeg(asIScriptGeneric* gen) {
    returnValue<T>(gen, scaled(comps(self<T>(gen)), -1.0));
}

template <class T>
void opMulScalar(asIScriptGeneric* gen) {
    returnValue<T>(gen, scaled(comps(self<T>(gen)), scalarArg<T>(gen, 0)));
}

template <class T>
void opMulValue(asIScriptGeneric* gen) {
    returnValue<T>(gen, zip(comps(self<T>(gen)), comps(refArg<T>(gen, 0)), [](double a, double b) { return a * b; }));
}

template <class T>
void opDivScalar(asIScriptGeneric* gen) {
    returnValue<T>(gen, scaled(comps(self<T>(gen)), 1.0 / scalarArg<T>(gen, 0)));
}

template <class T>
void opDivValue(asIScriptGeneric* gen) {
    const Comps a = comps(self<T>(gen));
    const Comps b = comps(refArg<T>(gen, 0));
    Comps out{};
    for (int i = 0; i < Info<T>::kDim; ++i) {
        out[static_cast<usize>(i)] = a[static_cast<usize>(i)] / b[static_cast<usize>(i)];
    }
    returnValue<T>(gen, out);
}

template <class T>
void opEquals(asIScriptGeneric* gen) {
    gen->SetReturnByte(comps(self<T>(gen)) == comps(refArg<T>(gen, 0)) ? 1 : 0);
}

template <class T>
void length(asIScriptGeneric* gen) {
    const Comps a = comps(self<T>(gen));
    returnScalar<T>(gen, std::sqrt(dot<T>(a, a)));
}

template <class T>
void dotFn(asIScriptGeneric* gen) {
    returnScalar<T>(gen, dot<T>(comps(self<T>(gen)), comps(refArg<T>(gen, 0))));
}

template <class T>
void normalized(asIScriptGeneric* gen) {
    const Comps a = comps(self<T>(gen));
    const double len = std::sqrt(dot<T>(a, a));
    if constexpr (std::is_same_v<T, Quatf>) {
        returnValue<T>(gen, len > 0.0 ? scaled(a, 1.0 / len) : Comps{0.0, 0.0, 0.0, 1.0});
    } else {
        returnValue<T>(gen, len > 0.0 ? scaled(a, 1.0 / len) : a);
    }
}

void vec3Cross(asIScriptGeneric* gen) {
    const Comps a = comps(self<Vec3f>(gen));
    const Comps b = comps(refArg<Vec3f>(gen, 0));
    returnValue<Vec3f>(gen, {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0], 0.0});
}

void dvec3ToVec3(asIScriptGeneric* gen) { returnValue<Vec3f>(gen, comps(self<DVec3>(gen))); }

void dvec3FromVec3(asIScriptGeneric* gen) { returnValue<DVec3>(gen, comps(refArg<Vec3f>(gen, 0))); }

Comps quatMul(const Comps& a, const Comps& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

Comps rotate(const Comps& q, const Comps& v) {
    const Comps t{2.0 * (q[1] * v[2] - q[2] * v[1]), 2.0 * (q[2] * v[0] - q[0] * v[2]),
                  2.0 * (q[0] * v[1] - q[1] * v[0]), 0.0};
    return {v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]), v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]),
            v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]), 0.0};
}

void quatMulQuat(asIScriptGeneric* gen) { returnValue<Quatf>(gen, quatMul(comps(self<Quatf>(gen)), comps(refArg<Quatf>(gen, 0)))); }

void quatRotate(asIScriptGeneric* gen) { returnValue<Vec3f>(gen, rotate(comps(self<Quatf>(gen)), comps(refArg<Vec3f>(gen, 0)))); }

void quatConjugate(asIScriptGeneric* gen) {
    const Comps q = comps(self<Quatf>(gen));
    returnValue<Quatf>(gen, {-q[0], -q[1], -q[2], q[3]});
}

void quatIdentity(asIScriptGeneric* gen) { returnValue<Quatf>(gen, {0.0, 0.0, 0.0, 1.0}); }

void quatFromAxisAngle(asIScriptGeneric* gen) {
    const Comps axis = comps(refArg<Vec3f>(gen, 0));
    const double angle = static_cast<double>(gen->GetArgFloat(1));
    const double len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (len <= 0.0) {
        if (asIScriptContext* ctx = asGetActiveContext()) {
            ctx->SetException("Quat::fromAxisAngle: the axis has no length");
        }
        return;
    }
    const double s = std::sin(angle * 0.5) / len;
    returnValue<Quatf>(gen, {axis[0] * s, axis[1] * s, axis[2] * s, std::cos(angle * 0.5)});
}

// --- Registration ---------------------------------------------------------------------------------------------------

#define CYBRYD_AS_TRY(expr)          \
    do {                             \
        const int cyAsResult = expr; \
        if (cyAsResult < 0) {        \
            return cyAsResult;       \
        }                            \
    } while (false)

template <class T>
int registerType(asIScriptEngine* e) {
    const char* n = Info<T>::kName;
    const std::string scalar = std::is_same_v<typename Info<T>::Scalar, f64> ? "double" : "float";
    CYBRYD_AS_TRY(e->RegisterObjectType(n, sizeof(T), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS | asOBJ_APP_CLASS_ALLFLOATS));
    constexpr std::array<const char*, 4> kNames{"x", "y", "z", "w"};
    std::string ctor = "void f(";
    for (int i = 0; i < Info<T>::kDim; ++i) {
        const std::string prop = scalar + " " + kNames[static_cast<usize>(i)];
        CYBRYD_AS_TRY(e->RegisterObjectProperty(n, prop.c_str(), static_cast<int>(sizeof(typename Info<T>::Scalar)) * i));
        ctor += (i == 0 ? "" : ", ") + prop;
    }
    ctor += ")";
    CYBRYD_AS_TRY(e->RegisterObjectBehaviour(n, asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(ctorDefault<T>), asCALL_GENERIC));
    CYBRYD_AS_TRY(e->RegisterObjectBehaviour(n, asBEHAVE_CONSTRUCT, ctor.c_str(), asFUNCTION(ctorFull<T>), asCALL_GENERIC));
    return 0;
}

template <class T>
int registerMethod(asIScriptEngine* e, const std::string& decl, void (*fn)(asIScriptGeneric*)) {
    return e->RegisterObjectMethod(Info<T>::kName, decl.c_str(), asFUNCTION(fn), asCALL_GENERIC);
}

template <class T>
int registerVectorOps(asIScriptEngine* e) {
    const std::string n = Info<T>::kName;
    const std::string s = std::is_same_v<typename Info<T>::Scalar, f64> ? "double" : "float";
    const std::string in = "const " + n + " &in";
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opAdd(" + in + ") const", &opAdd<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opSub(" + in + ") const", &opSub<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opNeg() const", &opNeg<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opMul(" + s + ") const", &opMulScalar<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opMul_r(" + s + ") const", &opMulScalar<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opMul(" + in + ") const", &opMulValue<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opDiv(" + s + ") const", &opDivScalar<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " opDiv(" + in + ") const", &opDivValue<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, "bool opEquals(" + in + ") const", &opEquals<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, s + " length() const", &length<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, s + " dot(" + in + ") const", &dotFn<T>));
    CYBRYD_AS_TRY(registerMethod<T>(e, n + " normalized() const", &normalized<T>));
    return 0;
}

} // namespace

int registerMath(asIScriptEngine* e) {
    CYBRYD_AS_TRY(registerType<Vec2f>(e));
    CYBRYD_AS_TRY(registerType<Vec3f>(e));
    CYBRYD_AS_TRY(registerType<Vec4f>(e));
    CYBRYD_AS_TRY(registerType<Quatf>(e));
    CYBRYD_AS_TRY(registerType<DVec3>(e));
    CYBRYD_AS_TRY(registerVectorOps<Vec2f>(e));
    CYBRYD_AS_TRY(registerVectorOps<Vec3f>(e));
    CYBRYD_AS_TRY(registerVectorOps<Vec4f>(e));
    CYBRYD_AS_TRY(registerVectorOps<DVec3>(e));
    CYBRYD_AS_TRY(registerMethod<Vec3f>(e, "Vec3 cross(const Vec3 &in) const", &vec3Cross));
    CYBRYD_AS_TRY(registerMethod<DVec3>(e, "Vec3 toVec3() const", &dvec3ToVec3));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "Quat opMul(const Quat &in) const", &quatMulQuat));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "Vec3 opMul(const Vec3 &in) const", &quatRotate));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "bool opEquals(const Quat &in) const", &opEquals<Quatf>));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "float length() const", &length<Quatf>));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "Quat normalized() const", &normalized<Quatf>));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "Quat conjugate() const", &quatConjugate));
    CYBRYD_AS_TRY(registerMethod<Quatf>(e, "Vec3 rotate(const Vec3 &in) const", &quatRotate));
    CYBRYD_AS_TRY(e->SetDefaultNamespace("Quat"));
    CYBRYD_AS_TRY(e->RegisterGlobalFunction("Quat identity()", asFUNCTION(quatIdentity), asCALL_GENERIC));
    CYBRYD_AS_TRY(e->RegisterGlobalFunction("Quat fromAxisAngle(const Vec3 &in axis, float radians)",
                                            asFUNCTION(quatFromAxisAngle), asCALL_GENERIC));
    CYBRYD_AS_TRY(e->SetDefaultNamespace("DVec3"));
    CYBRYD_AS_TRY(e->RegisterGlobalFunction("DVec3 fromVec3(const Vec3 &in v)", asFUNCTION(dvec3FromVec3), asCALL_GENERIC));
    CYBRYD_AS_TRY(e->SetDefaultNamespace(""));
    return 0;
}

} // namespace cybryd::angelscript::detail
