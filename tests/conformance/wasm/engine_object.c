#include "cybryd.h"

CY_EXPORT("main") int32_t conf_main(cy_object c) {
    const cy_ref counter = cy_type("Counter");
    const cy_ref value = cy_field(counter, "value");
    cy_write(value, c, cy_int(cy_as_int(cy_read(value, c)) + 1));
    const cy_value ten[1] = {cy_int(10)};
    (void)cy_call(cy_method(counter, "add"), c, ten, 1);
    return (int32_t)cy_as_int(cy_read(cy_field(counter, "id"), c));
}
