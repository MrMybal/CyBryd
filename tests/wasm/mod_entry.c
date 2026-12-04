// CyBryd - tests/wasm/mod_entry.c
// The entry point of the Wasm test mod: a counter in the module's own memory. Two mods loading it each get an
// instance of their own, so each sees 1 after its onLoad.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd.h"

static int32_t counter = 0;

CY_EXPORT("onLoad") int32_t mod_on_load(void) {
    counter += 1;
    return counter;
}

CY_EXPORT("count") int32_t mod_count(void) { return counter; }
