# Wasmtime in CyBryd

Upstream: https://github.com/bytecodealliance/wasmtime, release `v51.0.0`, prebuilt C APIs (SHA-256 of the archives,
as GitHub publishes them for the release):

- `wasmtime-v51.0.0-x86_64-windows-c-api.zip`: `223aa083396c4501783e0013237620bc62afb37e0c695f7deea727123d649e2c`;
- `wasmtime-v51.0.0-x86_64-linux-c-api.tar.xz`: `515694e57d8b376f536280a7343a69b976e83d1ce6fb57bdb87c658b18b356d3`
  (`libwasmtime.so`: `e3b6f82a76730979875b0c336e573583e1bd9deb052ac44be771e19b1dc51e00`, as shipped, not stripped).

License: Apache-2.0 with LLVM exception (`LICENSE`, the same file in both archives).

Kept: `include/` (the C API headers, identical in both archives but for line endings), `lib/x86_64-windows/wasmtime.dll`
and its import library, `lib/x86_64-linux/libwasmtime.so`, `LICENSE`, `README.md`. The static libraries, the `min`
variant and the debug symbols of the archives are not included.

CyBryd links the shared library as an imported target (`cmake/CyBrydWasm.cmake`, `CYBRYD_WASM_WASMTIME`, OFF by
default) and installs it next to its own binaries; programs run from the build tree need
`CYBRYD_WASMTIME_RUNTIME_DIR` on their PATH (the tests get it; on Linux the build tree's RPATH finds it). Linux
arm64: add the `aarch64-linux` C API of the same release as `lib/aarch64-linux/libwasmtime.so`. No other platform
has a prebuilt library; Android uses WAMR or Wasm3.

No local change. To update: replace `include/` and `lib/` from a newer release (the C API changes between major
versions: check `src/wasm/WasmtimeEngine.cpp`), update the version in this file and in `THIRD_PARTY_NOTICES.md`,
then run `cybryd_wasm_tests`.
