// CyBryd - luau/LuauDefinitions.h
// Luau definition files (.d.luau) for a profile's API surface, for luau-lsp, Luau Analysis and editors: what a
// script loaded under that profile sees, with types.
//
//   auto surface = host.surface(*host.contextOf("Mod"));
//   std::string text = cybryd::luau::generateDefinitions(*surface.value());
//
// Output, in order:
//   - the math values the runtime adds (Vec2, Vec4, Quat, DVec3) as classes and constructor tables;
//   - each exposed enum: `type Mode = number` and `declare Mode: { Idle: number, ... }`;
//   - each exposed type with instances: `declare extern type Counter [extends Base] with ... end` (fields,
//     methods with `self`, signals as read-only `{connect, disconnect}`), bases before derived types;
//   - each type with a constructor or static methods: `declare Counter: { new: () -> Counter, ... }`.
// Types: numbers -> number, bool -> boolean, strings and cysokl::Name -> string, Vec3f -> vector, enums -> their
// alias, exposed types -> their class, typed callables -> function types, anything else -> any. Parameters with a
// default are optional (`T?`). Read-only fields are `read` properties. Members whose script name is not a
// Luau identifier, and types hidden by a reserved global name (Vec2, Vec4, Quat, DVec3), are listed as comments.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <string>

namespace cybryd::luau {

[[nodiscard]] CYBRYD_LUAU_API std::string generateDefinitions(const ApiSurface& surface);

inline constexpr std::string_view kDefinitionsTarget = "luau.definitions";

/// The codegen target of the Luau runtime ("luau.definitions", also LuauRuntime::codegen()): one file,
/// `<name>.d.luau` (name: CodegenOptions::name, else the profile name).
[[nodiscard]] CYBRYD_LUAU_API const ICodegenTarget& definitionsTarget() noexcept;

} // namespace cybryd::luau
