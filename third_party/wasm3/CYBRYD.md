# Wasm3 in CyBryd

Upstream: https://github.com/wasm3/wasm3, tag `v0.9.0`, archive `wasm3-0.9.0.tar.gz` (SHA-256
`cab79ce74bcac25bbf80b5ebe14af9795b9bac30b05ee8f620a3bc8002f3b8e6`). License: MIT (`LICENSE`).

Kept: `source/` (the interpreter), `LICENSE`, `README.md`. Not included: platforms, examples, tests, the WASI and
libc bindings (`d_m3HasWASI=0`), the documentation.

CyBryd builds it from `cmake/CyBrydWasm.cmake` as one static library. The yield hook `m3_Yield` is renamed to
`cybryd_wasm3_yield` on every source but `m3_core.c` (which keeps Wasm3's empty default): CyBryd's adapter
(`src/wasm/Wasm3Engine.cpp`) defines it to count the instruction budget and check the deadline.

Local changes (marked `CyBryd patch` in the source, active with `d_m3CyBrydLoopYield=1`):

- `source/m3_exec.h`: `ContinueLoop` and `ContinueLoopIf` call the yield hook. Upstream only calls it at function
  calls, so a loop without calls could not be stopped by a budget or a deadline.
- `source/m3_exec.h`: `MemCopy`, `MemFill`, `MemInit` and `MemGrow` tell the host the bytes they go through
  (`cybryd_wasm3_charge`, defined by the adapter), which count against the limits.

CyBryd does not use Wasm3's `memoryLimit` (it caps the allocation but still reports the growth to the module); the
adapter lowers the memory's maximum page count instead, so `memory.grow` past the limit returns -1.

To update: replace `source/` from a newer release, re-apply the patch, update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run `cybryd_wasm_tests`.
