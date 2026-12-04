// CyBryd - codegen/Codegen.h
// CyBryd::Codegen: the language-independent code generation targets and helpers.
//
//   cpp.static   static bindings for the members of a profile (optionally of some libraries only): one .h and one
//                .cpp to compile into the program, with `<name>_register(host)` to install them. Needs a
//                NativeBindingMap (C++ names of the types, headers to include). Members whose types have no
//                static form (objects, strings, callables, signals...) are left out and stay dynamic.
//
// The generated code calls members by name with arguments that convert to the parameter types, so an overloaded
// C++ member is ambiguous there: map it to another name (NativeBindingMap::members) or to "" to leave it out.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <filesystem>
#include <memory>

namespace cybryd::codegen {

inline constexpr std::string_view kCppStaticTarget = "cpp.static";

[[nodiscard]] CYBRYD_CODEGEN_API std::unique_ptr<ICodegenTarget> createCppStaticTarget();

/// Writes the files under `directory` (created if needed). A file whose content did not change is not rewritten,
/// so build systems do not rebuild what depends on it.
[[nodiscard]] CYBRYD_CODEGEN_API Status writeFiles(const CodegenOutput& output, const std::filesystem::path& directory);

} // namespace cybryd::codegen
