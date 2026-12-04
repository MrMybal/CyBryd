#include "cybryd.h"

static void twice(void* ctx) {
    (void)ctx;
    cy_return_value(cy_int(cy_as_int(cy_get_arg(0)) * 2));
}

CY_EXPORT("arm") void arm(cy_object c) {
    const cy_value fn[1] = {cy_function(twice, 0)};
    (void)cy_call(cy_method(cy_type("Counter"), "store"), c, fn, 1);
}
