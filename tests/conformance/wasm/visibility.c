/* Visibility through the dynamic path: one module, every probe resolves its member at run time and traps when the
 * profile does not expose it. */
#include "cybryd.h"

CY_EXPORT("writeId") void writeId(cy_object c) { cy_write(cy_field(cy_type("Counter"), "id"), c, cy_int(1)); }

CY_EXPORT("readSecret") int32_t readSecret(cy_object c) {
    return (int32_t)cy_as_int(cy_read(cy_field(cy_type("Counter"), "secret"), c));
}

CY_EXPORT("callHidden") int32_t callHidden(cy_object c) {
    return (int32_t)cy_as_int(cy_call(cy_method(cy_type("Counter"), "hiddenMethod"), c, 0, 0));
}

CY_EXPORT("callAdmin") void callAdmin(cy_object c) {
    (void)cy_call(cy_method(cy_type("Counter"), "adminReset"), c, 0, 0);
}

CY_EXPORT("useExtra") int32_t useExtra(void) {
    return (int32_t)cy_as_int(cy_call(cy_method(cy_type("Extra"), "ping"), 0, 0, 0));
}

CY_EXPORT("useUntagged") int32_t useUntagged(void) {
    const cy_ref untagged = cy_type("Untagged");
    const cy_object u = cy_construct(untagged);
    return (int32_t)cy_as_int(cy_read(cy_field(untagged, "x"), u));
}
