// CyBryd - luau/LuauMath.cpp
// Vec2, Vec4, Quat and DVec3 for Luau. Values are immutable userdata holding the CySigyr struct itself; arithmetic
// runs in double and rounds back to the struct's precision (f32, or f64 for DVec3).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuauMath.h"

#include "lua.h"
#include "lualib.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>

namespace cybryd::luau::detail {
namespace {

using cysigyr::DVec3;
using cysigyr::Quatf;
using cysigyr::Variant;
using cysigyr::Vec2f;
using cysigyr::Vec4f;

using Comps = std::array<double, 4>;

template <class T>
struct MathInfo;
template <>
struct MathInfo<Vec2f> {
    static constexpr int kTag = kTagVec2;
    static constexpr int kDim = 2;
    static constexpr const char* kName = "Vec2";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<Vec4f> {
    static constexpr int kTag = kTagVec4;
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Vec4";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<Quatf> {
    static constexpr int kTag = kTagQuat;
    static constexpr int kDim = 4;
    static constexpr const char* kName = "Quat";
    static constexpr const char* kFormat = "%.9g";
};
template <>
struct MathInfo<DVec3> {
    static constexpr int kTag = kTagDVec3;
    static constexpr int kDim = 3;
    static constexpr const char* kName = "DVec3";
    static constexpr const char* kFormat = "%.17g";
};

Comps comps(const Vec2f& v) { return {v.x, v.y, 0.0, 0.0}; }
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
    return static_cast<const T*>(lua_touserdatatagged(L, idx, MathInfo<T>::kTag));
}

template <class T>
T checkMath(lua_State* L, int idx) {
    const T* p = testMath<T>(L, idx);
    if (p == nullptr) {
        luaL_typeerrorL(L, idx, MathInfo<T>::kName);
    }
    T out;
    std::memcpy(&out, p, sizeof(T));
    return out;
}

template <class T>
void pushValue(lua_State* L, const T& v) {
    void* memory = lua_newuserdatataggedwithmetatable(L, sizeof(T), MathInfo<T>::kTag);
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
    size_t len = 0;
    const char* key = lua_tolstring(L, idx, &len);
    if (key == nullptr || len != 1) {
        return -1;
    }
    switch (key[0]) {
    case 'x':
        return 0;
    case 'y':
        return 1;
    case 'z':
        return 2;
    case 'w':
        return 3;
    default:
        return -1;
    }
}

// --- Shared metamethods ---------------------------------------------------------------------------------------------

template <class T>
int mathIndex(lua_State* L) {
    const Comps c = comps(checkMath<T>(L, 1));
    const int i = componentIndex(L, 2);
    if (i < 0 || i >= MathInfo<T>::kDim) {
        const char* key = lua_tostring(L, 2);
        luaL_errorL(L, "%s has no member '%s'", MathInfo<T>::kName, key != nullptr ? key : "?");
    }
    lua_pushnumber(L, c[static_cast<usize>(i)]);
    return 1;
}

template <class T>
int mathNewIndex(lua_State* L) {
    luaL_errorL(L, "%s values are immutable: build a new one", MathInfo<T>::kName);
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

// --- Vectors (Vec2, Vec4, DVec3) ------------------------------------------------------------------------------------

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
    if (lua_isnumber(L, 1)) {
        pushComps<T>(L, scaled(comps(checkMath<T>(L, 2)), lua_tonumber(L, 1)));
    } else if (lua_isnumber(L, 2)) {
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
    if (lua_isnumber(L, 2)) {
        pushComps<T>(L, scaled(comps(checkMath<T>(L, 1)), 1.0 / lua_tonumber(L, 2)));
        return 1;
    }
    const Comps b = comps(checkMath<T>(L, 2));
    Comps a{};
    if (lua_isnumber(L, 1)) {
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
int vecNamecall(lua_State* L) {
    const char* method = lua_namecallatom(L, nullptr);
    const Comps a = comps(checkMath<T>(L, 1));
    constexpr int dim = MathInfo<T>::kDim;
    if (method == nullptr) {
        luaL_errorL(L, "%s method call without a name", MathInfo<T>::kName);
    }
    if (std::strcmp(method, "length") == 0) {
        lua_pushnumber(L, std::sqrt(dot(a, a, dim)));
        return 1;
    }
    if (std::strcmp(method, "dot") == 0) {
        lua_pushnumber(L, dot(a, comps(checkMath<T>(L, 2)), dim));
        return 1;
    }
    if (std::strcmp(method, "normalized") == 0) {
        const double len = std::sqrt(dot(a, a, dim));
        pushComps<T>(L, len > 0.0 ? scaled(a, 1.0 / len) : a);
        return 1;
    }
    if constexpr (std::is_same_v<T, DVec3>) {
        if (std::strcmp(method, "toVector") == 0) {
            lua_pushvector(L, static_cast<float>(a[0]), static_cast<float>(a[1]), static_cast<float>(a[2]));
            return 1;
        }
    }
    luaL_errorL(L, "%s has no method '%s'", MathInfo<T>::kName, method);
}

// --- Quaternions --------------------------------------------------------------------------------------------------

Comps quatMulComps(const Comps& a, const Comps& b) {
    // (x, y, z, w) Hamilton product a * b.
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

std::array<double, 3> rotate(const Comps& q, const std::array<double, 3>& v) {
    // v' = v + 2w (q x v) + 2 q x (q x v), q the vector part.
    const std::array<double, 3> t{2.0 * (q[1] * v[2] - q[2] * v[1]), 2.0 * (q[2] * v[0] - q[0] * v[2]),
                                  2.0 * (q[0] * v[1] - q[1] * v[0])};
    return {v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]), v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]),
            v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0])};
}

int pushRotated(lua_State* L, const Comps& q, int vectorIdx) {
    const float* v = lua_tovector(L, vectorIdx);
    const auto r = rotate(q, {v[0], v[1], v[2]});
    lua_pushvector(L, static_cast<float>(r[0]), static_cast<float>(r[1]), static_cast<float>(r[2]));
    return 1;
}

int quatMul(lua_State* L) {
    const Comps a = comps(checkMath<Quatf>(L, 1));
    if (lua_isvector(L, 2)) {
        return pushRotated(L, a, 2);
    }
    pushComps<Quatf>(L, quatMulComps(a, comps(checkMath<Quatf>(L, 2))));
    return 1;
}

int quatNamecall(lua_State* L) {
    const char* method = lua_namecallatom(L, nullptr);
    const Comps q = comps(checkMath<Quatf>(L, 1));
    if (method == nullptr) {
        luaL_errorL(L, "Quat method call without a name");
    }
    if (std::strcmp(method, "length") == 0) {
        lua_pushnumber(L, std::sqrt(dot(q, q, 4)));
        return 1;
    }
    if (std::strcmp(method, "normalized") == 0) {
        const double len = std::sqrt(dot(q, q, 4));
        pushComps<Quatf>(L, len > 0.0 ? scaled(q, 1.0 / len) : Comps{0.0, 0.0, 0.0, 1.0});
        return 1;
    }
    if (std::strcmp(method, "conjugate") == 0) {
        pushComps<Quatf>(L, {-q[0], -q[1], -q[2], q[3]});
        return 1;
    }
    if (std::strcmp(method, "rotate") == 0) {
        luaL_checktype(L, 2, LUA_TVECTOR);
        return pushRotated(L, q, 2);
    }
    luaL_errorL(L, "Quat has no method '%s'", method);
}

// --- Constructors ---------------------------------------------------------------------------------------------------

int vec2New(lua_State* L) {
    pushComps<Vec2f>(L, {luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0), 0.0, 0.0});
    return 1;
}

int vec4New(lua_State* L) {
    pushComps<Vec4f>(L, {luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0), luaL_optnumber(L, 3, 0.0),
                         luaL_optnumber(L, 4, 0.0)});
    return 1;
}

int quatNew(lua_State* L) {
    pushComps<Quatf>(L, {luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0), luaL_optnumber(L, 3, 0.0),
                         luaL_optnumber(L, 4, 1.0)});
    return 1;
}

int quatFromAxisAngle(lua_State* L) {
    luaL_checktype(L, 1, LUA_TVECTOR);
    const float* axis = lua_tovector(L, 1);
    const double angle = luaL_checknumber(L, 2);
    const double len = std::sqrt(double(axis[0]) * axis[0] + double(axis[1]) * axis[1] + double(axis[2]) * axis[2]);
    if (len <= 0.0) {
        luaL_errorL(L, "Quat.fromAxisAngle: the axis has no length");
    }
    const double s = std::sin(angle * 0.5) / len;
    pushComps<Quatf>(L, {axis[0] * s, axis[1] * s, axis[2] * s, std::cos(angle * 0.5)});
    return 1;
}

int dvec3New(lua_State* L) {
    pushComps<DVec3>(L, {luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0), luaL_optnumber(L, 3, 0.0), 0.0});
    return 1;
}

int dvec3FromVector(lua_State* L) {
    luaL_checktype(L, 1, LUA_TVECTOR);
    const float* v = lua_tovector(L, 1);
    pushComps<DVec3>(L, {v[0], v[1], v[2], 0.0});
    return 1;
}

// --- Registration ---------------------------------------------------------------------------------------------------

void setFn(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setfield(L, -2, name);
}

/// Common metatable entries; leaves the metatable on the stack.
template <class T>
void beginMetatable(lua_State* L) {
    lua_newtable(L);
    setFn(L, "__index", &mathIndex<T>);
    setFn(L, "__newindex", &mathNewIndex<T>);
    setFn(L, "__eq", &mathEq<T>);
    setFn(L, "__tostring", &mathToString<T>);
    lua_pushstring(L, MathInfo<T>::kName);
    lua_setfield(L, -2, "__type");
}

void endMetatable(lua_State* L, int tag) {
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setreadonly(L, -1, 1);
    lua_setuserdatametatable(L, tag);
}

template <class T>
void registerVector(lua_State* L) {
    beginMetatable<T>(L);
    setFn(L, "__add", &vecAdd<T>);
    setFn(L, "__sub", &vecSub<T>);
    setFn(L, "__mul", &vecMul<T>);
    setFn(L, "__div", &vecDiv<T>);
    setFn(L, "__unm", &vecUnm<T>);
    setFn(L, "__namecall", &vecNamecall<T>);
    endMetatable(L, MathInfo<T>::kTag);
}

void setGlobalTable(lua_State* L, const char* name) {
    lua_setreadonly(L, -1, 1);
    lua_setglobal(L, name);
}

} // namespace

void openMath(lua_State* L) {
    registerVector<Vec2f>(L);
    registerVector<Vec4f>(L);
    registerVector<DVec3>(L);
    beginMetatable<Quatf>(L);
    setFn(L, "__mul", &quatMul);
    setFn(L, "__namecall", &quatNamecall);
    endMetatable(L, kTagQuat);

    lua_newtable(L);
    setFn(L, "new", &vec2New);
    setGlobalTable(L, "Vec2");

    lua_newtable(L);
    setFn(L, "new", &vec4New);
    setGlobalTable(L, "Vec4");

    lua_newtable(L);
    setFn(L, "new", &quatNew);
    setFn(L, "fromAxisAngle", &quatFromAxisAngle);
    pushValue(L, Quatf{});
    lua_setfield(L, -2, "identity");
    setGlobalTable(L, "Quat");

    lua_newtable(L);
    setFn(L, "new", &dvec3New);
    setFn(L, "fromVector", &dvec3FromVector);
    setGlobalTable(L, "DVec3");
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
template bool readMathValue<Vec4f>(lua_State*, int, Vec4f&);
template bool readMathValue<Quatf>(lua_State*, int, Quatf&);
template bool readMathValue<DVec3>(lua_State*, int, DVec3&);
template void pushMathValue<Vec2f>(lua_State*, const Vec2f&);
template void pushMathValue<Vec4f>(lua_State*, const Vec4f&);
template void pushMathValue<Quatf>(lua_State*, const Quatf&);
template void pushMathValue<DVec3>(lua_State*, const DVec3&);

bool pushMath(lua_State* L, const Variant& value) {
    using K = cysigyr::VariantKind;
    switch (value.kind()) {
    case K::Vec2f:
        pushValue(L, value.tryGet<Vec2f>().value_or(Vec2f{}));
        return true;
    case K::Vec4f:
        pushValue(L, value.tryGet<Vec4f>().value_or(Vec4f{}));
        return true;
    case K::Quatf:
        pushValue(L, value.tryGet<Quatf>().value_or(Quatf{}));
        return true;
    case K::DVec3:
        pushValue(L, value.tryGet<DVec3>().value_or(DVec3{}));
        return true;
    default:
        return false;
    }
}

std::optional<Variant> toMath(lua_State* L, int idx) {
    switch (lua_userdatatag(L, idx)) {
    case kTagVec2:
        return Variant(checkMath<Vec2f>(L, idx));
    case kTagVec4:
        return Variant(checkMath<Vec4f>(L, idx));
    case kTagQuat:
        return Variant(checkMath<Quatf>(L, idx));
    case kTagDVec3:
        return Variant(checkMath<DVec3>(L, idx));
    default:
        return std::nullopt;
    }
}

} // namespace cybryd::luau::detail
