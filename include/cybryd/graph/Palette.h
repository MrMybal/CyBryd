// CyBryd - graph/Palette.h
// The nodes a profile offers to a graph editor, generated from the same API surface the text languages see:
//   method (ScriptCallable)     -> "call" node, with exec pins
//   method (MethodFlags::Pure)  -> "call" node without exec pins (pure)
//   signal (ScriptBindable)     -> "connect" node: binds a function of the graph to the signal
//   field                       -> "get" node, and a "set" node when the field is writable
//   constructible type          -> "new" node
//   enum                        -> one "enum" node per value
//   EditorMeta (category, display name, tooltip) -> how the editor presents the node
// plus the built-in nodes of the format (Graph.h). The editor itself belongs to CyngineEditor: CyBryd gives it the
// palette and runs what it builds.
//
// The codegen target "graph.palette" (the nodal runtime's codegen(); `cybrydc codegen graph.palette`) writes the
// palette of a profile as JSON.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <vector>

namespace cybryd::graph {

struct PalettePin {
    std::string name;
    std::string type;      ///< "exec", "any", "boolean", "number", "string", "Vec2"..."DVec3", "function", a type name
    bool optional = false; ///< May stay unlinked (default value).
};

struct PaletteNode {
    std::string kind;   ///< The node kind of the format ("call", "get", ...)
    std::string type;   ///< Its "type" member, when it has one
    std::string member; ///< Its method, field, signal, op, component or enum value
    bool pure = false;
    std::string library;
    std::string category;    ///< EditorMeta::category, else the library ("" for built-in nodes: "Flow", "Math", ...)
    std::string displayName; ///< EditorMeta::displayName, else "Type.member"
    std::string tooltip;
    std::vector<PalettePin> inputs;
    std::vector<PalettePin> outputs;
};

struct Palette {
    std::string profile;
    std::vector<PaletteNode> nodes;
};

/// The palette of a profile: built-in nodes first, then its API in the surface's order.
[[nodiscard]] CYBRYD_GRAPH_API Palette buildPalette(const ApiSurface& surface);
/// The palette as JSON: { "format": "cybryd.palette", "version": 1, "profile": ..., "nodes": [...] }.
[[nodiscard]] CYBRYD_GRAPH_API std::string toJson(const Palette& palette);

/// The "graph.palette" code generation target: <name or profile>.palette.json.
[[nodiscard]] CYBRYD_GRAPH_API const ICodegenTarget& paletteTarget() noexcept;

} // namespace cybryd::graph
