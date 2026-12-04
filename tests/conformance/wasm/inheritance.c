#include "cybryd.h"

CY_EXPORT("main") int32_t conf_main(void) {
    const cy_ref derived = cy_type("DerivedCounter");
    const cy_object d = cy_construct(derived);
    const cy_value four[1] = {cy_int(4)};
    (void)cy_call(cy_method(derived, "add"), d, four, 1);
    return (int32_t)cy_as_int(cy_call(cy_method(derived, "doubleValue"), d, 0, 0));
}
