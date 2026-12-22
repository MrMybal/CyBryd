// CyBryd - luajit/LuaJitInt64.cpp
// The integers a number cannot hold (Integer64), for LuaJIT: userdata holding the integer. Equal ones are the same
// userdata, kept in a weak table, so that they are equal and the same key of a table.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuaJitCommon.h"

#include <string>

namespace cybryd::luajit::detail {
namespace {

char gCacheKey; ///< its address is the registry key of the weak table

Integer64 checkInt64(lua_State* L, int idx) {
    const auto v = toInt64(L, idx);
    if (!v) {
        throwError(std::string("bad argument #") + std::to_string(idx) + " (Int64 expected, got " + luaL_typename(L, idx) +
                   ")");
    }
    return *v;
}

int int64ToString(lua_State* L) {
    const std::string text = checkInt64(L, 1).text();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

int int64Less(lua_State* L) {
    lua_pushboolean(L, checkInt64(L, 1) < checkInt64(L, 2) ? 1 : 0);
    return 1;
}

int int64LessEqual(lua_State* L) {
    lua_pushboolean(L, checkInt64(L, 2) < checkInt64(L, 1) ? 0 : 1);
    return 1;
}

int int64ToNumber(lua_State* L) {
    lua_pushnumber(L, checkInt64(L, 1).number());
    return 1;
}

int int64Parse(lua_State* L) {
    const auto v = Integer64::parse(checkString(L, 1));
    if (!v) {
        throwError("bad argument #1 to 'parse' (not a 64-bit integer)");
    }
    pushInteger(L, *v);
    return 1;
}

template <int (*F)(lua_State*)>
void setFunction(lua_State* L, const char* name) {
    lua_pushcfunction(L, &guarded<F>);
    lua_setfield(L, -2, name);
}

} // namespace

void openInt64(lua_State* L) {
    lua_pushlightuserdata(L, &gCacheKey);
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    setFunction<int64ToString>(L, "__tostring");
    setFunction<int64Less>(L, "__lt");
    setFunction<int64LessEqual>(L, "__le");
    lua_newtable(L);
    setFunction<int64ToNumber>(L, "toNumber");
    lua_setfield(L, -2, "__index");
    registerMetatable(L, Kind::Int64);

    lua_newtable(L);
    setFunction<int64Parse>(L, "parse");
    lua_setfield(L, -2, "Int64");
}

void pushInteger(lua_State* L, const Integer64& value) {
    if (value.isExact()) {
        lua_pushnumber(L, value.number());
        return;
    }
    char key[sizeof(u64) + 1];
    const u64 bits = value.bits();
    std::memcpy(key, &bits, sizeof(bits));
    key[sizeof(bits)] = value.isNegative() ? '-' : '+';
    lua_pushlightuserdata(L, &gCacheKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushlstring(L, key, sizeof(key));
    lua_pushvalue(L, -1);
    lua_rawget(L, -3);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        void* const memory = newKind(L, Kind::Int64, sizeof(Integer64));
        std::memcpy(memory, &value, sizeof(value));
        lua_pushvalue(L, -2);
        lua_pushvalue(L, -2);
        lua_rawset(L, -5);
    }
    lua_replace(L, -3); // the cache
    lua_pop(L, 1);      // the key
}

std::optional<Integer64> toInt64(lua_State* L, int idx) {
    const void* const memory = toKind(L, idx, Kind::Int64);
    if (memory == nullptr) {
        return std::nullopt;
    }
    Integer64 v(i64{0});
    std::memcpy(&v, memory, sizeof(v));
    return v;
}

} // namespace cybryd::luajit::detail
