// CyBryd - luau/LuauInt64.h (internal)
// How the Luau runtime shows the integers a number cannot hold (Integer64): values of type Int64, made of the integer
// itself (light userdata), so that two equal ones are the same value and the same key of a table.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/sdk/Numbers.h"

#include <optional>

struct lua_State;

namespace cybryd::luau::detail {

/// Registers the type and its global table (Int64.parse). Runs inside a protected call, before the globals are sandboxed.
void openInt64(lua_State* L);

/// Pushes a number when it holds `value` for sure, else an Int64.
void pushInteger(lua_State* L, const Integer64& value);

/// The Int64 at `idx`, nullopt when the value there is not one.
[[nodiscard]] std::optional<Integer64> toInt64(lua_State* L, int idx);

} // namespace cybryd::luau::detail
