# LuaJIT in CyBryd

Upstream: https://luajit.org/ (https://github.com/LuaJIT/LuaJIT), branch `v2.1`, commit
`b82d612fe6d4d9901e63cb9fb9d7ddd201b03180`: rolling release `2.1.1795877850` (`.relver` holds the release number,
the commit's time stamp). License: MIT (`COPYRIGHT`), with the Lua 5.1/5.2 license for the code derived from Lua.

Kept: `src` (with `src/host` and the `vm_*.dasc` files), `dynasm`, `COPYRIGHT`, `README`, `.relver`. Upstream's
top-level `Makefile`, `doc/` and `etc/` and the `.git` metadata are not included. Local changes, marked `CyBryd:` in the
source:

- `src/lj_err.c` gives Android's unwinder (LLVM's libunwind, as on macOS) the FDE of the JIT-compiled code instead of
  the CIE: otherwise an error raised from a trace ends the process. To report upstream.
- `src/lj_err.c` runs the handler of an `xpcall` with the hooks on, even for an error that a hook raised: a handler that
  looped was out of reach of the count hook.
- `src/lib_string.c` counts the work of `string.find`, `match`, `gmatch` and `gsub` as instructions and runs the count
  hook meanwhile (`lj_dispatch_work` in `src/lj_dispatch.c`): `string.find(("a"):rep(60), "a*a*a*a*a*a*a*b")` ran for
  hours, out of reach of the limits. The strings of 64 KiB and more that a script makes are counted too (`lj_str_new` in
  `src/lj_str.c`), as is the work of `table.insert`, `sort`, `concat` and `maxn` (`src/lib_table.c`), of `tonumber` and
  of the comparison of long strings: `table.insert(t, -2147483648, 1)` held the host for 15 seconds. The holes that
  `next` and `pairs` skip are not counted, they are the machine code of the VM: only a time limit sees them.
  `luaJIT_charge` and `luaJIT_charged` (`src/luajit_rolling.h`) let the host count its own work.

CyBryd builds with `LUAJIT_SECURITY_STRID=0`: `pairs` visits a table in the same order at each run.

CyBryd does not use upstream's `Makefile` or `msvcbuild.bat`: `cmake/CyBrydLuaJIT.cmake` does the same steps (host
tools minilua and buildvm through `cmake/luajit-host`, DynASM, the generated headers, `luajit.h` from
`luajit_rolling.h` and `.relver`, the amalgamated `ljamalg.c`). Targets: x64 and arm64, GC64.

To update: replace these folders with a newer `v2.1` commit (same removals; write the release number of
`git show -s --format=%ct` into `.relver`), update the commit and version in this file and in
`THIRD_PARTY_NOTICES.md`, then run `cybryd_conformance_luajit` on Windows, Linux and Android.
