// CyBryd - luau/LuauCompile.h (private)
// Source -> Luau bytecode, shared by the runtime and the stand-alone compiler.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <optional>
#include <string>
#include <string_view>

namespace cybryd::luau::detail {

struct CompiledChunk {
    std::string bytecode;                          ///< Valid bytecode when `error` is empty.
    std::optional<cysigyr::ScriptDiagnostic> error; ///< Syntax / compile error, with its line.
};

[[nodiscard]] CompiledChunk compileSource(std::string_view source, std::string_view virtualPath, int optimizationLevel,
                                          int debugLevel);

/// A diagnostic from a Luau error message ("path:12: message" or ":12: message").
[[nodiscard]] cysigyr::ScriptDiagnostic diagnosticFromMessage(std::string_view message, std::string_view virtualPath,
                                                              std::string_view code);

} // namespace cybryd::luau::detail
