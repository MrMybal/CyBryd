// CyBryd - graph/Transpiler.h (internal)
// The Luau transpiler, from a resolved Program (the runtime has one already).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "Program.h"

namespace cybryd::graph::detail {

/// NotSupported with `issues` when a name cannot be reached from Luau or a function needs too many locals.
[[nodiscard]] Result<TranspiledGraph> transpile(const Program& program, const TranspileOptions& options,
                                                std::vector<GraphIssue>& issues);

} // namespace cybryd::graph::detail
