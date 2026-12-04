# Wasmtime in CyBryd

Upstream: https://github.com/bytecodealliance/wasmtime, release `v51.0.0`, prebuilt C API
`wasmtime-v51.0.0-x86_64-windows-c-api.zip` (SHA-256
`223aa083396c4501783e0013237620bc62afb37e0c695f7deea727123d649e2c`). License: Apache-2.0 with LLVM exception
(`LICENSE`).

Kept: `include/` (the C API headers), `lib/x86_64-windows/wasmtime.dll` and its import library, `LICENSE`,
`README.md`. The static library and the debug symbols of the archive are not included.

CyBryd links the shared library as an imported target (`cmake/CyBrydWasm.cmake`, `CYBRYD_WASM_WASMTIME`, OFF by
default) and installs it next to its own binaries; programs run from the build tree need
`CYBRYD_WASMTIME_RUNTIME_DIR` on their PATH (the tests get it). Linux: add the `x86_64-linux` (or
`aarch64-linux`) C API of the same release as `lib/<arch>-linux/libwasmtime.so`. No other platform has a prebuilt
library; Android uses WAMR or Wasm3.

No local change. To update: replace `include/` and `lib/` from a newer release (the C API changes between major
versions: check `src/wasm/WasmtimeEngine.cpp`), update the version in this file and in `THIRD_PARTY_NOTICES.md`,
then run `cybryd_wasm_tests`.
