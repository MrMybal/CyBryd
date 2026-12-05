// CyBryd - luajit/LuaJitMath.cpp
// Vec2, Vec3, Vec4, Quat and DVec3 for LuaJIT. Values are immutable userdata holding the CySigyr struct itself;
// arithmetic runs in double and rounds back to the struct's precision (f32, or f64 for DVec3). Methods are found
// through __index (`v:length()` is `v.length(v)` in Lua 5.1).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuaJitCommon.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <type_traits>

namespace cybryd::luajit::detail {
namespace {

using cysigyr::DVec3;
using cysigyr::Quatf;
using cysigyr::Variant;
using cysigyr::Vec2f;
using cysigyr::Vec3f;
using cysigyr::Vec4f;

using Comps = std::array<double, 4>;

template <class T>
struct MathInfo;
template <>
struct MathInfo<Vec2f> {
    static constexpr Kind kKind = Kind::Vec2;
    static constexpr int kDim = 2;
    static constexpr const char* kName = "Vec2";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<Vec3f> {
    static constexpr Kind kKind = Kind::Vec3;
    static constexpr int kDim = 3;
    static constexpr const char* kName = "Vec3";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<Vec4f> {
    static constexpr Kind kKind = Kind::Vec4;
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Vec4";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<Quatf> {
    static constexpr Kind kKind = Kind::Quat;
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Quat";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<DVec3> {
    static constexpr Kind kKind = Kind::DVec3;
    static constexpr int kDim = 3;
    static constexpr const char* kName = "DVec3";
    static constexpr const char* kFormat = "%.17g";
};

Comps comps(const Vec2f& v) { return {v.x, v.y, 0.0, 0.0}; }
Comps comps(const Vec3f& v) { return {v.x, v.y, v.z, 0.0}; }
Comps comps(const Vec4f& v) { return {v.x, v.y, v.z, v.w}; }
Comps comps(const Quatf& q) { return {q.x, q.y, q.z, q.w}; }
Comps comps(const DVec3& v) { return {v.x, v.y, v.z, 0.0}; }

template <class T>
T make(const Comps& c);
template <>
Vec2f make<Vec2f>(const Comps& c) {
    return {static_cast<f32>(c[0]), static_cast<f32>(c[1])};
}
template <>
Vec3f make<Vec3f>(const Comps& c) {
    return {static_cast<f32>(c[0]), static_cast<f32>(c[1]), static_cast<f32>(c[2])};
}
template <>
Vec4f make<Vec4f>(const Comps& c) {
    return {static_cast<f32>(c[0]), static_cast<f32>(c[1]), static_cast<f32>(c[2]), static_cast<f32>(c[3])};
}
template <>
Quatf make<Quatf>(const Comps& c) {
    return {static_cast<f32>(c[0]), static_cast<f32>(c[1]), static_cast<f32>(c[2]), static_cast<f32>(c[3])};
}
template <>
DVec3 make<DVec3>(const Comps& c) {
    return {c[0], c[1], c[2]};
}

template <class T>
const T* testMath(lua_State* L, int idx) {
    return static_cast<const T*>(toKind(L, idx, MathInfo<T>::kKind));
}

template <class T>
T checkMath(lua_State* L, int idx) {
    const T* p = testMath<T>(L, idx);
    if (p == nullptr) {
        throwError(std::string("bad argument #") + std::to_string(idx) + " (" + MathInfo<T>::kName + " expected, got " +
                   luaL_typename(L, idx) + ")");
    }
    T out;
    std::memcpy(&out, p, sizeof(T));
    return out;
}

template <class T>
void pushValue(lua_State* L, const T& v) {
    void* memory = newKind(L, MathInfo<T>::kKind, sizeof(T));
    std::memcpy(memory, &v, sizeof(T));
}

template <class T>
void pushComps(lua_State* L, const Comps& c) {
    pushValue(L, make<T>(c));
}

double dot(const Comps& a, const Comps& b, int dim) {
    double s = 0.0;
    for (int i = 0; i < dim; ++i) {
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

/// Index of a component name ("x", "y", "z", "w"), or -1.
int componentIndex(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TSTRING) {
        return -1;
    }
    size_t len = 0;
    const char* key = lua_tolstring(L, idx, &len);
    if (len != 1) {
        return -1;
    }
    switch (key[0]) {
    case 'x': return 0;
    case 'y': return 1;
    case 'z': return 2;
    case 'w': return 3;
    default: return -1;
    }
}

// --- Shared metamethods ---------------------------------------------------------------------------------------------

/// __index: a component, else a method of the type (upvalue 1: the method table).
template <class T>
int mathIndex(lua_State* L) {
    const Comps c = comps(checkMath<T>(L, 1));
    const int i = componentIndex(L, 2);
    if (i >= 0 && i < MathInfo<T>::kDim) {
        lua_pushnumber(L, c[static_cast<usize>(i)]);
        return 1;
    }
    lua_pushvalue(L, 2);
    lua_rawget(L, lua_upvalueindex(1));
    if (lua_isnil(L, -1)) {
        const char* key = lua_tostring(L, 2);
        throwError(std::string(MathInfo<T>::kName) + " has no member '" + (key != nullptr ? key : "?") + "'");
    }
    return 1;
}

template <class T>
int mathNewIndex(lua_State*) {
    throwError(std::string(MathInfo<T>::kName) + " values are immutable: build a new one");
}

template <class T>
int mathEq(lua_State* L) {
    const T* a = testMath<T>(L, 1);
    const T* b = testMath<T>(L, 2);
    lua_pushboolean(L, a != nullptr && b != nullptr && comps(*a) == comps(*b));
    return 1;
}

template <class T>
int mathToString(lua_State* L) {
    const Comps c = comps(checkMath<T>(L, 1));
    std::string text = MathInfo<T>::kName;
    text += '(';
    for (int i = 0; i < MathInfo<T>::kDim; ++i) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), MathInfo<T>::kFormat, c[static_cast<usize>(i)]);
        text += i == 0 ? "" : ", ";
        text += buffer;
    }
    text += ')';
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

// --- Vectors (Vec2, Vec3, Vec4, DVec3) ------------------------------------------------------------------------------

template <class T>
int vecAdd(lua_State* L) {
    const Comps a = comps(checkMath<T>(L, 1));
    const Comps b = comps(checkMath<T>(L, 2));
    pushComps<T>(L, {a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]});
    return 1;
}

template <class T>
int vecSub(lua_State* L) {
    const Comps a = comps(checkMath<T>(L, 1));
    const Comps b = comps(checkMath<T>(L, 2));
    pushComps<T>(L, {a[0] - b[0], a[1] - b[1], a[2] - b[2], a[3] - b[3]});
    return 1;
}

template <class T>
int vecMul(lua_State* L) {
    if (lua_type(L, 1) == LUA_TNUMBER) {
        pushComps<T>(L, scaled(comps(checkMath<T>(L, 2)), lua_tonumber(L, 1)));
    } else if (lua_type(L, 2) == LUA_TNUMBER) {
        pushComps<T>(L, scaled(comps(checkMath<T>(L, 1)), lua_tonumber(L, 2)));
    } else {
        const Comps a = comps(checkMath<T>(L, 1));
        const Comps b = comps(checkMath<T>(L, 2));
        pushComps<T>(L, {a[0] * b[0], a[1] * b[1], a[2] * b[2], a[3] * b[3]});
    }
    return 1;
}

template <class T>
int vecDiv(lua_State* L) {
    if (lua_type(L, 2) == LUA_TNUMBER) {
        pushComps<T>(L, scaled(comps(checkMath<T>(L, 1)), 1.0 / lua_tonumber(L, 2)));
        return 1;
    }
    const Comps b = comps(checkMath<T>(L, 2));
    Comps a{};
    if (lua_type(L, 1) == LUA_TNUMBER) {
        a.fill(lua_tonumber(L, 1));
    } else {
        a = comps(checkMath<T>(L, 1));
    }
    Comps out{};
    for (int i = 0; i < MathInfo<T>::kDim; ++i) {
        out[static_cast<usize>(i)] = a[static_cast<usize>(i)] / b[static_cast<usize>(i)];
    }
    pushComps<T>(L, out);
    return 1;
}

template <class T>
int vecUnm(lua_State* L) {
    pushComps<T>(L, scaled(comps(checkMath<T>(L, 1)), -1.0));
    return 1;
}

template <class T>
int vecLength(lua_State* L) {
    const Comps a = comps(checkMath<T>(L, 1));
    lua_pushnumber(L, std::sqrt(dot(a, a, MathInfo<T>::kDim)));
    return 1;
}

template <class T>
int vecDot(lua_State* L) {
    lua_pushnumber(L, dot(comps(checkMath<T>(L, 1)), comps(checkMath<T>(L, 2)), MathInfo<T>::kDim));
    return 1;
}

template <class T>
int vecNormalized(lua_State* L) {
    const Comps a = comps(checkMath<T>(L, 1));
    const double len = std::sqrt(dot(a, a, MathInfo<T>::kDim));
    pushComps<T>(L, len > 0.0 ? scaled(a, 1.0 / len) : a);
    return 1;
}

int dvec3ToVector(lua_State* L) {
    pushComps<Vec3f>(L, comps(checkMath<DVec3>(L, 1)));
    return 1;
}

// --- Quaternions --------------------------------------------------------------------------------------------------

Comps quatMulComps(const Comps& a, const Comps& b) {
    // (x, y, z, w) Hamilton product a * b.
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

Comps rotate(const Comps& q, const Comps& v) {
    // v' = v + 2w (q x v) + 2 q x (q x v), q the vector part.
    const std::array<double, 3> t{2.0 * (q[1] * v[2] - q[2] * v[1]), 2.0 * (q[2] * v[0] - q[0] * v[2]),
                                  2.0 * (q[0] * v[1] - q[1] * v[0])};
    return {v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]), v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]),
            v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]), 0.0};
}

int quatMul(lua_State* L) {
    const Comps a = comps(checkMath<Quatf>(L, 1));
    if (testMath<Vec3f>(L, 2) != nullptr) {
        pushComps<Vec3f>(L, rotate(a, comps(checkMath<Vec3f>(L, 2))));
        return 1;
    }
    pushComps<Quatf>(L, quatMulComps(a, comps(checkMath<Quatf>(L, 2))));
    return 1;
}

int quatLength(lua_State* L) {
    const Comps q = comps(checkMath<Quatf>(L, 1));
    lua_pushnumber(L, std::sqrt(dot(q, q, 4)));
    return 1;
}

int quatNormalized(lua_State* L) {
    const Comps q = comps(checkMath<Quatf>(L, 1));
    const double len = std::sqrt(dot(q, q, 4));
    pushComps<Quatf>(L, len > 0.0 ? scaled(q, 1.0 / len) : Comps{0.0, 0.0, 0.0, 1.0});
    return 1;
}

int quatConjugate(lua_State* L) {
    const Comps q = comps(checkMath<Quatf>(L, 1));
    pushComps<Quatf>(L, {-q[0], -q[1], -q[2], q[3]});
    return 1;
}

int quatRotate(lua_State* L) {
    const Comps q = comps(checkMath<Quatf>(L, 1));
    pushComps<Vec3f>(L, rotate(q, comps(checkMath<Vec3f>(L, 2))));
    return 1;
}

// --- Constructors ---------------------------------------------------------------------------------------------------

int vec2New(lua_State* L) {
    pushComps<Vec2f>(L, {optNumber(L, 1, 0.0), optNumber(L, 2, 0.0), 0.0, 0.0});
    return 1;
}

int vec3New(lua_State* L) {
    pushComps<Vec3f>(L, {optNumber(L, 1, 0.0), optNumber(L, 2, 0.0), optNumber(L, 3, 0.0), 0.0});
    return 1;
}

int vec4New(lua_State* L) {
    pushComps<Vec4f>(L, {optNumber(L, 1, 0.0), optNumber(L, 2, 0.0), optNumber(L, 3, 0.0), optNumber(L, 4, 0.0)});
    return 1;
}

int quatNew(lua_State* L) {
    pushComps<Quatf>(L, {optNumber(L, 1, 0.0), optNumber(L, 2, 0.0), optNumber(L, 3, 0.0), optNumber(L, 4, 1.0)});
    return 1;
}

int quatFromAxisAngle(lua_State* L) {
    const Comps axis = comps(checkMath<Vec3f>(L, 1));
    const double angle = checkNumber(L, 2, "number");
    const double len = std::sqrt(dot(axis, axis, 3));
    if (len <= 0.0) {
        throwError("Quat.fromAxisAngle: the axis has no length");
    }
    const double s = std::sin(angle * 0.5) / len;
    pushComps<Quatf>(L, {axis[0] * s, axis[1] * s, axis[2] * s, std::cos(angle * 0.5)});
    return 1;
}

int dvec3New(lua_State* L) {
    pushComps<DVec3>(L, {optNumber(L, 1, 0.0), optNumber(L, 2, 0.0), optNumber(L, 3, 0.0), 0.0});
    return 1;
}

int dvec3FromVector(lua_State* L) {
    pushComps<DVec3>(L, comps(checkMath<Vec3f>(L, 1)));
    return 1;
}

// --- Registration ---------------------------------------------------------------------------------------------------

template <int (*F)(lua_State*)>
void setFn(lua_State* L, const char* name) {
    lua_pushcfunction(L, &guarded<F>);
    lua_setfield(L, -2, name);
}

/// The metatable of T: __index over the method table at the top of the stack (popped), shared metamethods.
/// Leaves the metatable on the stack.
template <class T>
void beginMetatable(lua_State* L) {
    lua_newtable(L);
    lua_insert(L, -2);
    lua_pushcclosure(L, &guarded<mathIndex<T>>, 1);
    lua_setfield(L, -2, "__index");
    setFn<mathNewIndex<T>>(L, "__newindex");
    setFn<mathEq<T>>(L, "__eq");
    setFn<mathToString<T>>(L, "__tostring");
}

template <class T>
void registerVector(lua_State* L) {
    lua_newtable(L); // methods
    setFn<vecLength<T>>(L, "length");
    setFn<vecDot<T>>(L, "dot");
    setFn<vecNormalized<T>>(L, "normalized");
    if constexpr (std::is_same_v<T, DVec3>) {
        setFn<dvec3ToVector>(L, "toVector");
    }
    beginMetatable<T>(L);
    setFn<vecAdd<T>>(L, "__add");
    setFn<vecSub<T>>(L, "__sub");
    setFn<vecMul<T>>(L, "__mul");
    setFn<vecDiv<T>>(L, "__div");
    setFn<vecUnm<T>>(L, "__unm");
    registerMetatable(L, MathInfo<T>::kKind);
}

} // namespace

void openMath(lua_State* L) {
    registerVector<Vec2f>(L);
    registerVector<Vec3f>(L);
    registerVector<Vec4f>(L);
    registerVector<DVec3>(L);
    lua_newtable(L); // Quat methods
    setFn<quatLength>(L, "length");
    setFn<quatNormalized>(L, "normalized");
    setFn<quatConjugate>(L, "conjugate");
    setFn<quatRotate>(L, "rotate");
    beginMetatable<Quatf>(L);
    setFn<quatMul>(L, "__mul");
    registerMetatable(L, Kind::Quat);

    lua_newtable(L);
    setFn<vec2New>(L, "new");
    lua_setfield(L, -2, "Vec2");

    lua_newtable(L);
    setFn<vec3New>(L, "new");
    lua_setfield(L, -2, "Vec3");

    lua_newtable(L);
    setFn<vec4New>(L, "new");
    lua_setfield(L, -2, "Vec4");

    lua_newtable(L);
    setFn<quatNew>(L, "new");
    setFn<quatFromAxisAngle>(L, "fromAxisAngle");
    pushValue(L, Quatf{});
    lua_setfield(L, -2, "identity");
    lua_setfield(L, -2, "Quat");

    lua_newtable(L);
    setFn<dvec3New>(L, "new");
    setFn<dvec3FromVector>(L, "fromVector");
    lua_setfield(L, -2, "DVec3");
}

template <class T>
bool readMathValue(lua_State* L, int idx, T& out) {
    const T* p = testMath<T>(L, idx);
    if (p == nullptr) {
        return false;
    }
    std::memcpy(&out, p, sizeof(T));
    return true;
}

template <class T>
void pushMathValue(lua_State* L, const T& value) {
    pushValue(L, value);
}

template bool readMathValue<Vec2f>(lua_State*, int, Vec2f&);
template bool readMathValue<Vec3f>(lua_State*, int, Vec3f&);
template bool readMathValue<Vec4f>(lua_State*, int, Vec4f&);
template bool readMathValue<Quatf>(lua_State*, int, Quatf&);
template bool readMathValue<DVec3>(lua_State*, int, DVec3&);
template void pushMathValue<Vec2f>(lua_State*, const Vec2f&);
template void pushMathValue<Vec3f>(lua_State*, const Vec3f&);
template void pushMathValue<Vec4f>(lua_State*, const Vec4f&);
template void pushMathValue<Quatf>(lua_State*, const Quatf&);
template void pushMathValue<DVec3>(lua_State*, const DVec3&);

bool pushMath(lua_State* L, const Variant& value) {
    using K = cysigyr::VariantKind;
    switch (value.kind()) {
    case K::Vec2f: pushValue(L, value.tryGet<Vec2f>().value_or(Vec2f{})); return true;
    case K::Vec3f: pushValue(L, value.tryGet<Vec3f>().value_or(Vec3f{})); return true;
    case K::Vec4f: pushValue(L, value.tryGet<Vec4f>().value_or(Vec4f{})); return true;
    case K::Quatf: pushValue(L, value.tryGet<Quatf>().value_or(Quatf{})); return true;
    case K::DVec3: pushValue(L, value.tryGet<DVec3>().value_or(DVec3{})); return true;
    default: return false;
    }
}

std::optional<Variant> toMath(lua_State* L, int idx) {
    switch (kindOf(L, idx)) {
    case Kind::Vec2: return Variant(checkMath<Vec2f>(L, idx));
    case Kind::Vec3: return Variant(checkMath<Vec3f>(L, idx));
    case Kind::Vec4: return Variant(checkMath<Vec4f>(L, idx));
    case Kind::Quat: return Variant(checkMath<Quatf>(L, idx));
    case Kind::DVec3: return Variant(checkMath<DVec3>(L, idx));
    default: return std::nullopt;
    }
}

} // namespace cybryd::luajit::detail
