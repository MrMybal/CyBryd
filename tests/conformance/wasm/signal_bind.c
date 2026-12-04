#include "cybryd.h"

static int32_t seen = -1;

static void onChanged(void* ctx) {
    (void)ctx;
    seen = (int32_t)cy_as_int(cy_get_arg(0));
}

CY_EXPORT("bind") void bind(cy_object c) {
    (void)cy_connect(cy_signal(cy_type("Counter"), "changed"), c, (uint32_t)(uintptr_t)onChanged, 0);
}

CY_EXPORT("last") int32_t last(void) { return seen; }
