// CyBryd - luajit/LuaJitCommon.h (internal)
// What the LuaJIT runtime's sources share: the kinds of CyBryd userdata, recognized by their metatable (Lua 5.1 has
// no userdata tags), and the error model.
//
// Error model: LuaJIT raises Lua errors by unwinding (SEH on Windows, DWARF on Linux, its internal unwinder on
// Android). C++ code never raises one with C++ objects alive in its frame: a C function reports a failure by throwing ScriptError (a C++
// exception), and guarded<F> turns it into a Lua error once F's frame is gone. Every C function given to LuaJIT
// goes through guarded<>. Calls from C++ into a VM go through lua_cpcall, so no Lua error reaches the host.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"
#include "cybryd/sdk/Numbers.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#include "luajit.h"
}

#include <cysigyr/core/Variant.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace cybryd::luajit::detail {

/// Kinds of the userdata the runtime creates. Each kind has one metatable per VM, marked with its kind.
enum class Kind : int {
    None = 0,
    Object,
    Type,
    Signal,
    Callable,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    DVec3,
    Int64,
    Count
};

/// A failure inside a C function, turned into a Lua error by guarded<>. Its message (without position: guarded adds
/// it) waits in gErrorMessage: guarded catches without binding the exception object, which clang-cl's ASan
/// misplaces in catch funclets.
struct ScriptError {};

inline thread_local char gErrorMessage[512];

[[noreturn]] inline void throwError(std::string_view message) {
    const size_t n = message.size() < sizeof(gErrorMessage) ? message.size() : sizeof(gErrorMessage) - 1;
    std::memcpy(gErrorMessage, message.data(), n);
    gErrorMessage[n] = '\0';
    throw ScriptError{};
}

/// The registry key of a kind's metatable, and the key marking a metatable with its kind.
inline char gMetatableKeys[static_cast<int>(Kind::Count)];
inline char gKindKey;

/// Pushes the metatable of `kind` (nil before registerMetatable).
inline void pushMetatable(lua_State* L, Kind kind) {
    lua_pushlightuserdata(L, &gMetatableKeys[static_cast<int>(kind)]);
    lua_rawget(L, LUA_REGISTRYINDEX);
}

/// Marks the table at the top as the metatable of `kind`, locks it from scripts and registers it. Pops it.
inline void registerMetatable(lua_State* L, Kind kind) {
    lua_pushlightuserdata(L, &gKindKey);
    lua_pushinteger(L, static_cast<lua_Integer>(kind));
    lua_rawset(L, -3);
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_pushlightuserdata(L, &gMetatableKeys[static_cast<int>(kind)]);
    lua_insert(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// The kind of the value at `idx` (Kind::None for anything that is not CyBryd userdata).
inline Kind kindOf(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TUSERDATA || lua_getmetatable(L, idx) == 0) {
        return Kind::None;
    }
    lua_pushlightuserdata(L, &gKindKey);
    lua_rawget(L, -2);
    const auto kind = static_cast<Kind>(lua_tointeger(L, -1));
    lua_pop(L, 2);
    return kind;
}

/// The block of the userdata at `idx` when it is of `kind`, else nullptr.
inline void* toKind(lua_State* L, int idx, Kind kind) {
    return kindOf(L, idx) == kind ? lua_touserdata(L, idx) : nullptr;
}

/// A new userdata of `kind` (its metatable set), left on the stack.
inline void* newKind(lua_State* L, Kind kind, size_t size) {
    void* block = lua_newuserdata(L, size);
    pushMetatable(L, kind);
    lua_setmetatable(L, -2);
    return block;
}

/// Runs F; a ScriptError or std::exception becomes a Lua error with the caller's position, raised after F's frame
/// is gone. Lua errors raised inside F (scripts it calls through lua_call) pass through untouched.
template <int (*F)(lua_State*)>
int guarded(lua_State* L) {
    char message[512];
    {
        try {
            return F(L);
        } catch (const ScriptError&) {
            std::snprintf(message, sizeof(message), "%s", gErrorMessage);
        } catch (const std::bad_alloc&) {
            std::snprintf(message, sizeof(message), "not enough memory");
        } catch (const std::exception&) {
            std::snprintf(message, sizeof(message), "C++ exception");
        }
    }
    luaL_where(L, 1);
    lua_pushstring(L, message);
    lua_concat(L, 2);
    return lua_error(L);
}

/// Checks done the guarded way (luaL_check* would raise with C++ objects alive).
inline double checkNumber(lua_State* L, int idx, const char* what) {
    if (lua_type(L, idx) != LUA_TNUMBER) {
        throwError(std::string("bad argument #") + std::to_string(idx) + " (" + what + " expected, got " +
                   luaL_typename(L, idx) + ")");
    }
    return lua_tonumber(L, idx);
}

inline double optNumber(lua_State* L, int idx, double fallback) {
    return lua_isnoneornil(L, idx) ? fallback : checkNumber(L, idx, "number");
}

inline std::string_view checkString(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TSTRING) {
        throwError(std::string("bad argument #") + std::to_string(idx) + " (string expected, got " +
                   luaL_typename(L, idx) + ")");
    }
    size_t len = 0;
    const char* s = lua_tolstring(L, idx, &len);
    return {s, len};
}

// --- Math values (LuaJitMath.cpp) ---------------------------------------------------------------------------------

/// Registers the metatables of the math values and fills the table at the top of the stack with the constructor
/// tables Vec2, Vec3, Vec4, Quat and DVec3.
void openMath(lua_State* L);

/// Pushes a Vec2f, Vec3f, Vec4f, Quatf or DVec3 variant; false (nothing pushed) for any other kind.
bool pushMath(lua_State* L, const cysigyr::Variant& value);

/// The math value at `idx` as a variant, or nullopt when it is not one.
std::optional<cysigyr::Variant> toMath(lua_State* L, int idx);

/// Direct access for static bindings (T: Vec2f, Vec3f, Vec4f, Quatf or DVec3).
template <class T>
bool readMathValue(lua_State* L, int idx, T& out);
template <class T>
void pushMathValue(lua_State* L, const T& value);

// --- Integers a number cannot hold (LuaJitInt64.cpp) ---------------------------------------------------------------

/// Registers their metatable and adds the table Int64 (Int64.parse) to the table at the top of the stack.
void openInt64(lua_State* L);

/// Pushes a number when it holds `value` for sure, else an Int64.
void pushInteger(lua_State* L, const Integer64& value);

/// The Int64 at `idx`, nullopt when the value there is not one.
[[nodiscard]] std::optional<Integer64> toInt64(lua_State* L, int idx);

// --- Compiler helpers (LuaJitCompiler.cpp) -------------------------------------------------------------------------

/// A diagnostic from a Lua error message ("path:12: message").
[[nodiscard]] cysigyr::ScriptDiagnostic diagnosticFromMessage(std::string_view message, std::string_view virtualPath,
                                                              std::string_view code);

} // namespace cybryd::luajit::detail
