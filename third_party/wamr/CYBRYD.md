# WAMR in CyBryd

Upstream: https://github.com/bytecodealliance/wasm-micro-runtime, tag `WAMR-2.4.6`, archive
`wamr-2.4.6.tar.gz` (SHA-256 `6a8de3f74671a72698b4bd61a96c1ce8966db077b2adad7b720757cfd9caff62`).
License: Apache-2.0 with LLVM exception (`LICENSE`); `ATTRIBUTIONS.md` lists the third-party code WAMR contains
and ships with it.

Kept: `core/iwasm` (`common`, `include`, `interpreter`, and the `aot` and `compilation` folders, whose headers the
common code includes even without AOT), `core/shared` (`utils`, `mem-alloc`, and the `android`, `common`, `darwin`,
`include`, `linux` and `windows` platforms), `core/config.h`, `core/version.h`. Not included: the other
platforms, `product-mini`, samples, tests, `wamr-compiler`, the language bindings and the documentation.

CyBryd builds it from `cmake/CyBrydWasm.cmake` as one static library: fast interpreter, no AOT or JIT, no WASI and
no libc, bulk memory and reference types, software bounds checks (WAMR installs no signal handler in the host
process) and instruction metering. Clang and GCC builds use computed-goto dispatch. `wasm_c_api.c` is left out;
the one call the common code still makes into it (`wasm_trap_delete`, on the C-API host function path CyBryd
never uses) is renamed by a compile definition to a stub in `src/wasm/WamrCApiStub.c`, so it never binds to the
`wasm_trap_delete` Wasmtime exports when both engines are built.

Local changes (marked `CyBryd patch` in the source):

- `core/iwasm/interpreter/wasm_interp_fast.c`: the switch-based dispatch loop (used when the compiler has no
  computed goto, such as MSVC) also runs `CHECK_INSTRUCTION_LIMIT()`. Upstream only counts instructions in the
  computed-goto dispatch, so an MSVC build never stopped an endless loop.
- `wasm_runtime_set_instruction_refill` (`core/iwasm/include/wasm_export.h`): when the instruction count reaches 0, the
  interpreter asks the host for more before it ends the execution. CyBryd reads the clock there: nothing else could stop
  a module that calls no host function when only its time is limited.
- `core/iwasm/interpreter/wasm_interp_fast.c`: a call that a native function makes into the module goes on with the
  same count (upstream gives each one the whole limit again), and the instructions that go through a block of memory or
  a table (`memory.fill`, `memory.copy`, `memory.init`, `memory.grow`, `table.*`) count for its size.

To update: replace these folders from a newer release, re-apply the patch, update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run `cybryd_wasm_tests` (conformance and limits on every engine).
