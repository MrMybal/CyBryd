// CyBryd - graph/NodalRuntime.h
// The "nodal" runtime (".cygraph"): runs node graphs (Graph.h), each one interpreted or transpiled to Luau.
//
//   Interpreted  The graph is executed node by node. A live edit (hotReloadScript) applies at once and keeps the
//                values of the graph's variables (by name). Breakpoints are set on nodes (ScriptBreakpoint::nodeId)
//                and stop through IScriptDebugHook::onBreakpoint; StepOver / StepInto stop at the next node.
//   Transpiled   The graph is converted to Luau (transpileToLuau) and run by a Luau runtime the nodal runtime owns
//                (named "nodal.luau", one VM per execution context, like the "luau" runtime). Needs Luau in the
//                build (CYBRYD_WITH_LUAU), else such a graph fails to load with NotSupported.
//
// The mode is chosen per graph: its "execution" member, else NodalRuntimeOptions::execution. A transpiled graph that
// is edited live goes back to interpreted (liveEditInterprets), and setExecution() switches a loaded graph either
// way; the variables keep their values across a switch (numbers, strings, booleans, vectors, objects).
//
// In both modes, errors, limits and diagnostics point at the node: ScriptDiagnostic::nodeId is the id of the node
// that failed, with runtimeName "nodal" and the graph's path (a transpiled graph's Luau lines are mapped back through
// its source map).
//
// Limits (ScriptLimits of the context), interpreted mode: maxInstructions counts nodes run or evaluated (and every 64
// characters of the strings they join, compare or hand over), maxExecutionTimeUs is checked every 64 of these,
// maxCallDepth counts graph functions on the stack (Overflow), maxMemoryBytes what the graphs of the context hold: their
// long strings, 128 bytes for each object, the values of the calls in progress (OutOfMemory). Transpiled mode: those of
// the Luau runtime (LuauRuntime.h).
//
// Live editing in shipped games is a right of the profile: with LiveEditPolicy::ProfileRight, a hot reload needs
// ProfileRights::LiveEditing on the graph's context (PermissionDenied otherwise).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Config.h"
#include "cybryd/graph/Graph.h"

#include <memory>
#include <string_view>

namespace cybryd::graph {

inline constexpr std::string_view kRuntimeName = "nodal";
inline constexpr std::string_view kExtension = ".cygraph";

enum class LiveEditPolicy : u8 {
    Always,       ///< Every graph may be hot reloaded (editor, development builds).
    ProfileRight, ///< Only graphs whose context has ProfileRights::LiveEditing (shipped games).
};

struct NodalRuntimeOptions {
    /// Mode of the graphs that do not choose one.
    Execution execution = Execution::Interpreted;
    LiveEditPolicy liveEdit = LiveEditPolicy::Always;
    /// A live edit of a transpiled graph runs it interpreted (immediate, debuggable) until setExecution().
    bool liveEditInterprets = true;
};

class INodalRuntime : public IBrydRuntime {
public:
    /// How a loaded graph runs now.
    [[nodiscard]] virtual Result<Execution> execution(cysigyr::ScriptModuleHandle handle) const = 0;
    /// Switches a loaded graph to `mode`, keeping its variables. The graph's callables and signal connections are
    /// released, as on a hot reload.
    [[nodiscard]] virtual Status setExecution(cysigyr::ScriptModuleHandle handle, Execution mode) = 0;
};

/// A new nodal runtime, to register with BrydHost::registerRuntime.
[[nodiscard]] CYBRYD_GRAPH_API std::unique_ptr<INodalRuntime> createNodalRuntime(const NodalRuntimeOptions& options = {});

/// The nodal runtime registered on `host`, or nullptr.
[[nodiscard]] CYBRYD_GRAPH_API INodalRuntime* findNodalRuntime(BrydHost& host);

/// The graph compiler (the nodal runtime's compiler()): checks a graph against the context's profile and transpiles
/// it to Luau (artifact: Luau source, kind TextSource, with a source map naming the node of each line).
[[nodiscard]] CYBRYD_GRAPH_API std::unique_ptr<IScriptCompiler> createGraphCompiler(BrydHost& host);

} // namespace cybryd::graph
