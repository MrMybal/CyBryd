#include "cybryd.h"

static void plusOne(void* ctx) {
    (void)ctx;
    cy_return_value(cy_int(cy_as_int(cy_get_arg(0)) + 1));
}

CY_EXPORT("main") int32_t conf_main(cy_object c) {
    const cy_value fn[1] = {cy_function(plusOne, 0)};
    return (int32_t)cy_as_int(cy_call(cy_method(cy_type("Counter"), "apply"), c, fn, 1));
}
