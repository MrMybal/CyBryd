// CyBryd - graph/Graph.h
// Node graphs (CyBryd::Graph): the model, its JSON format, the checks against a profile, and the transpiler to Luau.
// The "nodal" runtime (NodalRuntime.h) runs them, interpreted or transpiled; Palette.h lists the nodes a profile
// offers to an editor.
//
// A graph is a set of functions. Each function is its own node graph: one `entry` node (its parameters are the
// entry's outputs), exec links that say in which order nodes run, data links that carry values. A node with exec
// pins runs when the exec flow reaches it; a pure node (no exec pins) is evaluated when a node that runs needs its
// value, at most once per running node. Values are those of Luau: nil, boolean, number (one f64 type), string,
// Vec2 / Vec3 / Vec4 / Quat / DVec3, object, function. The interpreter and the transpiled Luau code follow the same
// rules (evaluation order, truthiness, errors), so a graph behaves the same in both. An integer of C++ more than 2^53
// from zero is no number but an Int64: it can be kept, compared with another and given back (see LuauRuntime.h).
//
// Format (version 1, file extension .cygraph, ScriptSourceKind::TextSource or ::GraphJson):
//
//     {
//       "format": "cybryd.graph", "version": 1,
//       "execution": "interpreted",            // or "transpiled" (to Luau); default: the runtime's option
//       "variables": [ { "name": "count", "type": "number", "value": 0 } ],
//       "functions": [ {
//         "name": "main", "export": true,      // export: callable from C++ (default true)
//         "params": [ { "name": "c", "type": "Counter" } ],
//         "nodes": [
//           { "id": "start", "kind": "entry" },
//           { "id": "add",   "kind": "call", "type": "Counter", "method": "add", "inputs": { "amount": 5 } },
//           { "id": "done",  "kind": "return" }
//         ],
//         "links": [
//           { "from": "start.then", "to": "add.exec" },
//           { "from": "start.c",    "to": "add.self" },
//           { "from": "add.then",   "to": "done.exec" },
//           { "from": "add.result", "to": "done.value" }
//         ]
//       } ]
//     }
//
// Every object may carry "ui" (any value, for the editor: positions, colors, comments); other unknown members are
// refused. Node ids are unique in the graph ([A-Za-z0-9_-], 1 to 64 characters): diagnostics, breakpoints and the
// source map name nodes by id. "inputs" gives literal values (null, boolean, number, string) to unlinked inputs.
//
// Node kinds, with their pins (exec input "exec" on every node that has exec pins, except entry):
//   entry       out: one per parameter              exec out: then
//   return      in: value (optional)                (ends the function)
//   const       "value": literal                    out: value                          pure
//   var.get     "variable"                          out: value                          pure
//   var.set     "variable"   in: value              out: value    exec out: then
//   branch      in: cond                            exec out: true, false
//   while       in: cond                            exec out: body, done   (cond is evaluated before each turn)
//   for         in: first, last                     out: index    exec out: body, done   (first..last by 1)
//   op          "op"         in: a, b (a only for neg and not)   out: value             pure
//               add sub mul div mod pow neg (numbers), eq ne, lt le gt ge (numbers or strings),
//               and or not (Luau truthiness: only nil and false are false; and / or are lazy), concat (strings)
//   call        "type", "method"   in: self (instance methods), one per parameter
//               out: result (when the method returns a value)   exec out: then; pure when the method is
//               MethodFlags::Pure. A parameter with a default value may stay unlinked.
//   get         "type", "field"    in: self         out: value                          pure
//   set         "type", "field"    in: self, value                exec out: then
//   new         "type"                              out: result   exec out: then
//   function    "function": a function of the graph   out: value (a function value)    pure
//   connect     "type", "signal"   in: self, handler (a function value)   exec out: then
//   make        "type": Vec2 Vec3 Vec4 Quat DVec3   in: x, y (z, w)   out: value        pure
//   component   "component": x y z w                in: value     out: value            pure
//   enum        "type": an exposed enum, "value": one of its names   out: value (number)   pure
//   fail        in: message                         (raises a script error at this node)
//
// Checks (check(), and every load): format and version, unique ids, pins and links (an exec output feeds one exec
// input, a data input has at most one link or literal, required inputs are given), no exec or data cycle (loops
// are while / for nodes), at most 128 pure nodes in a row (a longer computation goes through a variable), types of
// linked pins, and the profile: each type, member, enum and signal must be visible through it (a graph using an API
// its profile does not give fails to load, with the node at fault).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cybryd::graph {

inline constexpr std::string_view kGraphFormat = "cybryd.graph";
inline constexpr u32 kGraphFormatVersion = 1;

enum class Execution : u8 {
    Interpreted, ///< Run by the nodal interpreter: immediate live edits, node by node debugging.
    Transpiled,  ///< Converted to Luau and run by a Luau VM: faster, for shipped graphs.
};

[[nodiscard]] CYBRYD_GRAPH_API std::string_view toString(Execution execution) noexcept;

enum class NodeKind : u8 {
    Entry,
    Return,
    Const,
    VarGet,
    VarSet,
    Branch,
    While,
    For,
    Op,
    Call,
    Get,
    Set,
    New,
    Function,
    Connect,
    Make,
    Component,
    Enum,
    Fail,
};

/// The JSON name of a kind ("var.get").
[[nodiscard]] CYBRYD_GRAPH_API std::string_view toString(NodeKind kind) noexcept;

struct GraphNode {
    std::string id;
    NodeKind kind = NodeKind::Const;
    std::string type;   ///< call, get, set, new, connect, make, enum
    std::string member; ///< method, field, signal, variable, function, op, component or enum value, by kind
    Variant value;      ///< const: the literal (numbers are f64)
    std::vector<std::pair<std::string, Variant>> inputs; ///< literals of unlinked inputs
};

struct GraphLink {
    std::string fromNode, fromPin;
    std::string toNode, toPin;
};

struct GraphParam {
    std::string name;
    std::string type; ///< Empty: any value.
};

struct GraphFunction {
    std::string name;
    bool exported = true;
    std::vector<GraphParam> params;
    std::vector<GraphNode> nodes;
    std::vector<GraphLink> links;
};

struct GraphVariable {
    std::string name;
    std::string type; ///< Empty: any value.
    Variant initial;  ///< nil, boolean, number (f64) or string
};

/// A problem found in a graph, located by function and node when it has one.
struct GraphIssue {
    std::string function;
    std::string nodeId;
    std::string code;    ///< "nodal:<what>", stable: "nodal:json", "nodal:link", "nodal:type", "nodal:api", ...
    std::string message;
};

struct Graph {
    u32 version = kGraphFormatVersion;
    bool hasExecution = false; ///< Whether the file chose its execution mode.
    Execution execution = Execution::Interpreted;
    std::vector<GraphVariable> variables;
    std::vector<GraphFunction> functions;

    /// Reads a graph (structure only: check() validates it against a profile). InvalidData with the problems in
    /// `issues`; VersionMismatch for a format version newer than this CyBryd reads. Older versions are migrated
    /// to the current one as they are read (version 1 is the first).
    [[nodiscard]] CYBRYD_GRAPH_API static Result<Graph> parse(std::string_view json, std::vector<GraphIssue>* issues = nullptr);

    [[nodiscard]] CYBRYD_GRAPH_API const GraphFunction* findFunction(std::string_view name) const noexcept;
};

/// Every problem of `graph` against the profile of `surface` (empty: the graph loads).
[[nodiscard]] CYBRYD_GRAPH_API std::vector<GraphIssue> check(const Graph& graph, const ApiSurface& surface);

/// Luau source for a graph, and the line of each node.
struct TranspiledGraph {
    std::string luau;
    /// One entry per generated line that runs a node: generatedLine (1-based) and nodeId.
    std::vector<SourceMapEntry> sourceMap;

    /// The node of a generated line (the closest mapped line at or above it), empty when none.
    [[nodiscard]] CYBRYD_GRAPH_API std::string_view nodeAt(u32 line) const noexcept;
};

struct TranspileOptions {
    /// Path written into the source map entries (sourcePath).
    std::string sourcePath;
    /// Adds the hidden exports `__cybryd_get(name)` and `__cybryd_set(name, value)` that read and write the graph's
    /// variables: the nodal runtime uses them to keep variables when a graph changes execution mode.
    bool variableAccess = true;
};

/// Converts a checked graph to Luau. InvalidData with `issues` when the graph does not pass check(), NotSupported
/// when it uses a name Luau cannot reach (not an identifier, or one of Luau's reserved globals) or needs more
/// locals than a Luau function holds.
[[nodiscard]] CYBRYD_GRAPH_API Result<TranspiledGraph> transpileToLuau(const Graph& graph, const ApiSurface& surface,
                                                                       const TranspileOptions& options = {},
                                                                       std::vector<GraphIssue>* issues = nullptr);

} // namespace cybryd::graph
