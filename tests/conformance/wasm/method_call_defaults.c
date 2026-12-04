#include "cybryd.h"

CY_EXPORT("main") int32_t conf_main(void) {
    const cy_ref counter = cy_type("Counter");
    const cy_ref add = cy_method(counter, "add");
    const cy_object c = cy_construct(counter);
    const cy_value five[1] = {cy_int(5)}; /* times defaults to 1 */
    (void)cy_call(add, c, five, 1);
    const cy_value args[2] = {cy_int(2), cy_int(3)};
    return (int32_t)cy_as_int(cy_call(add, c, args, 2));
}
