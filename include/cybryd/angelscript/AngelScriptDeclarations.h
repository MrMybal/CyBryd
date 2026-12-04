// CyBryd - angelscript/AngelScriptDeclarations.h
// The AngelScript declarations of a profile's API, for editors and language servers (the `as.predefined` file of
// the AngelScript language servers): exactly what the runtime registers in an engine built for that profile, as
// declarations without bodies.
//
//   auto surface = host.surface(*host.contextOf("Mod"));
//   std::string text = cybryd::angelscript::generateDeclarations(*surface.value());
//
// Output: the math value types, enums, funcdefs of typed callables, signal types, one `class` per exposed type
// (property accessors, methods, constructor, casts) and one `namespace` per type with static methods. Members left
// out because their types have no AngelScript equivalent are listed as comments at the end.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <string>

namespace cybryd::angelscript {

[[nodiscard]] CYBRYD_ANGELSCRIPT_API std::string generateDeclarations(const ApiSurface& surface);

inline constexpr std::string_view kDeclarationsTarget = "angelscript.declarations";

/// The codegen target of the AngelScript runtime ("angelscript.declarations", also the runtime's codegen()): one
/// file, `as.predefined` (the name the language servers look for), or `<name>.as.predefined` when
/// CodegenOptions::name is set.
[[nodiscard]] CYBRYD_ANGELSCRIPT_API const ICodegenTarget& declarationsTarget() noexcept;

} // namespace cybryd::angelscript
