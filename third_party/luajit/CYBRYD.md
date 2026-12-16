# LuaJIT in CyBryd

Upstream: https://luajit.org/ (https://github.com/LuaJIT/LuaJIT), branch `v2.1`, commit
`b82d612fe6d4d9901e63cb9fb9d7ddd201b03180`: rolling release `2.1.1795877850` (`.relver` holds the release number,
the commit's time stamp). License: MIT (`COPYRIGHT`), with the Lua 5.1/5.2 license for the code derived from Lua.

Kept: `src` (with `src/host` and the `vm_*.dasc` files), `dynasm`, `COPYRIGHT`, `README`, `.relver`. Local changes:
one, marked `CyBryd:` in the source. `src/lj_err.c` gives Android's unwinder (LLVM's libunwind, as on macOS) the FDE
of the JIT-compiled code instead of the CIE: otherwise an error raised from a trace ends the process. To report
upstream. Upstream's top-level `Makefile`, `doc/` and `etc/` and the `.git` metadata are not included.

CyBryd does not use upstream's `Makefile` or `msvcbuild.bat`: `cmake/CyBrydLuaJIT.cmake` does the same steps (host
tools minilua and buildvm through `cmake/luajit-host`, DynASM, the generated headers, `luajit.h` from
`luajit_rolling.h` and `.relver`, the amalgamated `ljamalg.c`). Targets: x64 and arm64, GC64.

To update: replace these folders with a newer `v2.1` commit (same removals; write the release number of
`git show -s --format=%ct` into `.relver`), update the commit and version in this file and in
`THIRD_PARTY_NOTICES.md`, then run `cybryd_conformance_luajit` on Windows, Linux and Android.
