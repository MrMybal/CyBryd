#include "cybryd.h"

CY_EXPORT("main") int32_t conf_main(void) {
    const cy_ref add = cy_method(cy_type("Math"), "add");
    const cy_value args[2] = {cy_int(40), cy_int(2)};
    return (int32_t)cy_as_int(cy_call(add, 0, args, 2));
}

CY_EXPORT("lerp") float conf_lerp(void) {
    const cy_ref lerp = cy_method(cy_type("Math"), "lerp");
    const cy_value args[3] = {cy_float(0), cy_float(10), cy_float(0.5)};
    return (float)cy_as_float(cy_call(lerp, 0, args, 3));
}
