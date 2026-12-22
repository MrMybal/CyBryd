// CyBryd - luau/LuauInt64.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuauInt64.h"

#include "lua.h"
#include "lualib.h"

#include <cstdint>

namespace cybryd::luau::detail {
namespace {

static_assert(sizeof(void*) == sizeof(u64), "an Int64 is a pointer-sized value");

// Tags of the light userdata a script can hold. The runtime's own have the tag 0 and stay out of reach.
constexpr int kTagPositive = 1;
constexpr int kTagNegative = 2;

Integer64 checkInt64(lua_State* L, int idx) {
    const std::optional<Integer64> v = toInt64(L, idx);
    if (!v) {
        luaL_typeerrorL(L, idx, "Int64");
    }
    return *v;
}

int int64ToString(lua_State* L) {
    const std::string text = checkInt64(L, 1).text();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

int int64Less(lua_State* L) {
    lua_pushboolean(L, checkInt64(L, 1) < checkInt64(L, 2));
    return 1;
}

int int64LessEqual(lua_State* L) {
    lua_pushboolean(L, !(checkInt64(L, 2) < checkInt64(L, 1)));
    return 1;
}

int int64ToNumber(lua_State* L) {
    lua_pushnumber(L, checkInt64(L, 1).number());
    return 1;
}

int int64Parse(lua_State* L) {
    size_t length = 0;
    const char* text = luaL_checklstring(L, 1, &length);
    const std::optional<Integer64> v = Integer64::parse({text, length});
    if (!v) {
        luaL_argerrorL(L, 1, "not a 64-bit integer");
    }
    pushInteger(L, *v);
    return 1;
}

void setFunction(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setfield(L, -2, name);
}

} // namespace

void openInt64(lua_State* L) {
    lua_setlightuserdataname(L, kTagPositive, "Int64");
    lua_setlightuserdataname(L, kTagNegative, "Int64");
    lua_pushlightuserdata(L, nullptr);
    lua_newtable(L); // the metatable of every light userdata
    setFunction(L, "__tostring", &int64ToString);
    setFunction(L, "__lt", &int64Less);
    setFunction(L, "__le", &int64LessEqual);
    lua_newtable(L);
    setFunction(L, "toNumber", &int64ToNumber);
    lua_setreadonly(L, -1, 1);
    lua_setfield(L, -2, "__index");
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setreadonly(L, -1, 1);
    lua_setmetatable(L, -2);
    lua_pop(L, 1);

    lua_newtable(L);
    setFunction(L, "parse", &int64Parse);
    lua_setreadonly(L, -1, 1);
    lua_setglobal(L, "Int64");
}

void pushInteger(lua_State* L, const Integer64& value) {
    if (value.isExact()) {
        lua_pushnumber(L, value.number());
        return;
    }
    lua_pushlightuserdatatagged(L, reinterpret_cast<void*>(static_cast<std::uintptr_t>(value.bits())),
                                value.isNegative() ? kTagNegative : kTagPositive);
}

std::optional<Integer64> toInt64(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TLIGHTUSERDATA) {
        return std::nullopt;
    }
    const auto bits = static_cast<u64>(reinterpret_cast<std::uintptr_t>(lua_tolightuserdata(L, idx)));
    switch (lua_lightuserdatatag(L, idx)) {
    case kTagPositive: return Integer64(bits);
    case kTagNegative: return Integer64(static_cast<i64>(bits));
    default: return std::nullopt;
    }
}

} // namespace cybryd::luau::detail
