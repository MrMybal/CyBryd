# Luau in CyBryd

Upstream: https://github.com/luau-lang/luau, tag `0.748`, commit `3d91c9d5c280c95bfc4be63aac46012cf861d394`
(2026-11-20). License: MIT (`LICENSE.txt`, `lua_LICENSE.txt`).

Local changes: none to the sources. The `tests`, `bench` and `fuzz` folders and the `.git` metadata were removed
(not needed to build, about 12 MB). Upstream's `CMakeLists.txt` is not used: CyBryd builds Common, Ast, Bytecode,
Compiler and VM from `cmake/CyBrydLuau.cmake`. CodeGen and Analysis are kept for the planned
`CYBRYD_LUAU_CODEGEN` and `CYBRYD_LUAU_ANALYSIS` options.

To update: replace this folder with a newer tag (same removals), update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run the Luau conformance suite (`cybryd_conformance_luau`).
