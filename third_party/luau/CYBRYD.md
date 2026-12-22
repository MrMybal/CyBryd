# Luau in CyBryd

Upstream: https://github.com/luau-lang/luau, tag `0.748`, commit `3d91c9d5c280c95bfc4be63aac46012cf861d394`
(2026-11-20). License: MIT (`LICENSE.txt`, `lua_LICENSE.txt`).

Local changes, marked `CyBryd` in the source. For the limits of a script (nothing interrupts a library function):

- `VM/src/lstrlib.cpp` calls the interrupt for the work that depends on the length of the strings (plain search, `%b`,
  repetitions, long classes), as upstream does at each step of a pattern: two strings of a few MiB kept `string.find`
  busy for hours without a safepoint.
- `lua_workcounter` (`VM/include/lua.h`) is a counter that the host adds to its own: the elements of tables that
  `next`, a `for` loop over the holes of a table and the `table` library go through, and the long strings and buffers
  that are compared, filled, copied or converted. The long functions of `VM/src/ltablib.cpp` (`sort`, `insert`,
  `remove`, `move`, `concat`) also call the interrupt as they go.

For the language of the process: `Common/include/Luau/DecimalPoint.h` (new) reads and writes numbers with '.', whatever
decimal point `setlocale` gave the C library (`Ast/src/Parser.cpp`, `VM/src/lnumutils.h`, `string.format`). In French, a
script with `1.5` in it did not compile.

The `tests`, `bench` and `fuzz` folders and the `.git` metadata were removed (not needed to build, about 12 MB). Upstream's `CMakeLists.txt` is not used: CyBryd builds Common, Ast, Bytecode,
Compiler and VM from `cmake/CyBrydLuau.cmake`. CodeGen and Analysis are kept for the planned
`CYBRYD_LUAU_CODEGEN` and `CYBRYD_LUAU_ANALYSIS` options.

To update: replace this folder with a newer tag (same removals), update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run the Luau conformance suite (`cybryd_conformance_luau`).
