#include "cybryd.h"

static cy_object owned;

CY_EXPORT("make") int32_t make(void) {
    owned = cy_construct(cy_type("Counter"));
    return 1;
}
