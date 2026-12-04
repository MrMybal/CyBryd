# CyBryd Debugger (VS Code)

Debugs the Luau, AngelScript and nodal graph scripts of CyBryd through the Debug Adapter Protocol server of
`CyBryd::Debug` (built with `CYBRYD_WITH_DEBUG=ON`).

- **Launch**: VS Code starts `cybrydc debug --stdio --profile <profile>`; the adapter loads `program` once the
  breakpoints are set, calls `entry`, and ends the session when it returns. Use a project's own `cybrydc` (the
  `cybrydc` setting) to get its types and profiles.
- **Attach**: the application runs a `cybryd::debug::DapServer` on a loopback port (`DapListener::listen(4711)`);
  VS Code connects to it while the application runs its scripts as usual.

Breakpoints, stepping (over, into, out), pause, the call stack, variables (locals, upvalues, globals, tables,
script objects, arrays) and watch expressions (names and fields: `player.stats.hp`) work in all three languages.
Script errors stop the thread with the exception filters ("Uncaught script errors", "All script errors").
Graphs break on nodes: run **CyBryd: Set node breakpoints of this graph** with the node ids.

Install for development: copy or link this folder into `~/.vscode/extensions/cybryd-debug` and reload VS Code
(no build step, no dependency).

Paths: a script is known to the runtimes by its virtual path. With `sourceRoot`, a file under that folder maps to
the path relative to it (`D:/game/scripts/ai.luau` → `scripts/ai.luau` with the root `D:/game`).
