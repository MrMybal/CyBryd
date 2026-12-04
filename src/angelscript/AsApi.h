// CyBryd - angelscript/AsApi.h (internal)
// What AngelScript code sees of a profile, as AngelScript declarations: computed once from the ApiSurface and
// used both to register the API in an engine (AngelScriptRuntime.cpp) and to write the `.as` declarations file
// (AngelScriptDeclarations.cpp), so the two never disagree.
//
// Mapping
//   bool, int8..int64, uint8..uint64, float, double   the C++ arithmetic types
//   string                                            std::string, std::string_view, cysokl::String, cysokl::Name
//   Vec2 Vec3 Vec4 Quat DVec3                         CySigyr math values (value types, see AsMath.h)
//   enum X                                            exposed enums
//   X@                                                exposed object types (reference types over ObjectHandle)
//   fn_<ret>_<params>@                                typed callables (ScriptFunction<R(Args...)>), as funcdefs
//   Signal_<params>@                                  signals: connect(fn) -> uint64, disconnect(uint64)
// Fields become `property` accessors (get_x / set_x); a read-only field has no setter. Methods of exposed bases
// are repeated on derived types; a derived handle converts to its bases implicitly and back with cast<>().
// Static methods live in a namespace named after the type (`Math::add(1, 2)`); constructible types have a
// factory (`Counter@ c = Counter();`). Members whose types do not map are left out and listed in `skipped`.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"

#include <string>
#include <vector>

namespace cybryd::angelscript::detail {

/// What a registered function stands for; the auxiliary pointer of its generic thunk.
struct AsMemberRef {
    enum class Kind : u8 {
        Get,     ///< field getter
        Set,     ///< field setter
        Method,  ///< instance method
        Static,  ///< static method (namespace function)
        Factory, ///< constructor
        Signal,  ///< signal getter
        Upcast,  ///< implicit conversion to a base handle
        Downcast ///< explicit conversion to a derived handle (null when the object is not one)
    };
    Kind kind = Kind::Method;
    std::string typeName; ///< Script name of the exposed type (the target type for Downcast).
    std::string member;   ///< Script name of the member.
};

struct AsFunction {
    std::string decl;
    AsMemberRef ref;
};

struct AsClass {
    std::string name;
    bool constructible = false;
    std::vector<std::string> ancestors; ///< Exposed bases, nearest first.
    std::vector<AsFunction> methods;    ///< Accessors, methods and signal getters (own members, then bases').
    std::vector<AsFunction> behaviours; ///< Factory and casts (decl only; registered as behaviours or methods).
};

struct AsNamespace {
    std::string name;
    std::vector<AsFunction> functions;
};

struct AsEnum {
    std::string name;
    std::string underlying; ///< "int32", "uint8", ...
    std::vector<std::pair<std::string, i64>> values;
};

struct AsSignalType {
    std::string name;    ///< Signal_int
    std::string funcdef; ///< fn_void_int
};

struct AsPlan {
    std::vector<AsEnum> enums;
    std::vector<AsClass> classes;
    std::vector<std::string> funcdefs; ///< Full declarations: "int fn_int_int(int)".
    std::vector<AsSignalType> signals;
    std::vector<AsNamespace> namespaces;
    std::vector<std::string> skipped; ///< "Counter.secret: reason"
};

[[nodiscard]] AsPlan buildPlan(const ApiSurface& surface);

/// AngelScript declarations of the built-in math value types (the text the `.as` file starts with).
[[nodiscard]] std::string_view mathDeclarations() noexcept;

} // namespace cybryd::angelscript::detail
