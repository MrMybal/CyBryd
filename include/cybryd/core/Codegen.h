// CyBryd - Codegen.h
// Code generation targets: from the API surface of a profile, a target writes files for the language's tools
// (Luau `.d.luau` definitions, AngelScript `as.predefined` declarations) or for the C++ build (`cpp.static`: static
// bindings, see StaticBinding.h). Each runtime brings its own target (IBrydRuntime::codegen()); more targets are
// registered on the host (BrydHost::registerCodegenTarget). The cybrydc tool runs them from the command line.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd {

class ApiSurface;

/// C++ names the generator of static bindings needs: the reflection knows canonical names (`game.Player`), not the
/// C++ spelling (`game::Player`), nor the headers that declare it.
struct NativeBindingMap {
    std::vector<std::string> includes;                   ///< Headers the generated C++ includes (`<...>` or `"..."` added).
    std::unordered_map<std::string, std::string> types;  ///< Canonical type name -> qualified C++ name.
    /// "Canonical.member" -> C++ member name, when the reflected name differs from the C++ one.
    std::unordered_map<std::string, std::string> members;

    void addType(std::string canonicalName, std::string cppName) { types[std::move(canonicalName)] = std::move(cppName); }
};

struct CodegenOptions {
    /// Base name of the generated files and symbols; each target has its default.
    std::string name;
    /// Only the members of these libraries (empty: the whole profile). Declaration targets always describe the
    /// whole profile (that is what a script sees) and ignore it.
    std::vector<std::string> libraries;
    /// Needed by `cpp.static`.
    const NativeBindingMap* native = nullptr;
    /// The registry the surface comes from; BrydHost::generate sets it.
    const cysigyr::TypeRegistry* registry = nullptr;
};

struct GeneratedFile {
    std::string path; ///< Relative path (a file name).
    std::string content;
};

struct CodegenOutput {
    std::vector<GeneratedFile> files;
    std::vector<std::string> notes; ///< What was left out, and why.
};

class ICodegenTarget {
public:
    virtual ~ICodegenTarget() = default;
    /// Unique name, `<language>.<what>`: "luau.definitions", "angelscript.declarations", "cpp.static".
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual std::string_view description() const noexcept = 0;
    [[nodiscard]] virtual Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const = 0;
};

} // namespace cybryd
