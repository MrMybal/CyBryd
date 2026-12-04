#include "cybryd.h"

static cy_object kept;

CY_EXPORT("keep") void keep(cy_object c) { kept = c; }

CY_EXPORT("poke") int32_t poke(void) {
    return (int32_t)cy_as_int(cy_read(cy_field(cy_type("Counter"), "value"), kept));
}
