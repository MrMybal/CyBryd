// CyBryd - angelscript/AsMath.h (internal)
// Vec2, Vec3, Vec4, Quat and DVec3 for AngelScript: POD value types laid out as the CySigyr structs, registered with
// generic functions. Declarations: AsApi.h, mathDeclarations().
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

class asIScriptEngine;

namespace cybryd::angelscript::detail {

/// Registers the math value types; a negative AngelScript error code on failure.
int registerMath(asIScriptEngine* engine);

} // namespace cybryd::angelscript::detail
