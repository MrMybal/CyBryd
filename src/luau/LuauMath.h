// CyBryd - luau/LuauMath.h (internal)
// The math value types the Luau runtime adds next to Luau's own `vector` (which carries Vec3f): Vec2, Vec4, Quat and
// DVec3, as immutable tagged userdata with arithmetic, and their global constructor tables. See LuauRuntime.h for
// what scripts see.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <cysigyr/core/Variant.h>

#include <optional>

struct lua_State;

namespace cybryd::luau::detail {

// Userdata tags of the math values; LuauRuntime.cpp uses 1 to 4.
constexpr int kTagVec2 = 5;
constexpr int kTagVec4 = 6;
constexpr int kTagQuat = 7;
constexpr int kTagDVec3 = 8;

/// Registers the metatables and the global tables Vec2, Vec4, Quat and DVec3. Runs inside a protected call, before
/// the globals are sandboxed.
void openMath(lua_State* L);

/// Pushes a Vec2f, Vec4f, Quatf or DVec3 variant; false (nothing pushed) for any other kind.
bool pushMath(lua_State* L, const cysigyr::Variant& value);

/// The math value at `idx` as a variant, or nullopt when it is not one.
std::optional<cysigyr::Variant> toMath(lua_State* L, int idx);

/// Direct access for static bindings (T: Vec2f, Vec4f, Quatf or DVec3): reads the value at `idx` (false when it is
/// not a T) / pushes a new one.
template <class T>
bool readMathValue(lua_State* L, int idx, T& out);
template <class T>
void pushMathValue(lua_State* L, const T& value);

} // namespace cybryd::luau::detail
