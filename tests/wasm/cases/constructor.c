/* A constructor, as a C++ global has: run once, before anything else, and allowed to call the host. */
#include "cybryd.h"

static int32_t runs = 0;

__attribute__((constructor)) static void construct(void) {
    ++runs;
    cy_log("constructed");
}

CY_EXPORT("runs") int32_t constructed(void) { return runs; }
