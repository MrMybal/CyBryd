/* CyBryd - src/wasm/WamrCApiStub.c
 * WAMR is built without its Wasm C API (wasm_c_api.c), yet wasm_runtime_common.c still calls wasm_trap_delete from
 * the paths that invoke C-API host functions, which CyBryd never registers. CyBrydWasm.cmake renames that call to
 * cybryd_wamr_trap_delete for the WAMR sources, so it never binds to another engine's wasm_trap_delete (Wasmtime
 * exports one), and this file gives it a body that is never reached.
 *
 * Copyright (c) 2026 MrMybal CyberAlien - MIT License
 */

struct wasm_trap_t;

void cybryd_wamr_trap_delete(struct wasm_trap_t* trap);

void cybryd_wamr_trap_delete(struct wasm_trap_t* trap) { (void)trap; }
