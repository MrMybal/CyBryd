#include "cybryd.h"

/* A C++ method that refuses (a failed Status or Result<T>) traps the call: the host gets the method's message. */
CY_EXPORT("take") int32_t conf_take(cy_object c, int32_t n) {
    const cy_value amount[1] = {cy_int(n)};
    return (int32_t)cy_as_int(cy_call(cy_method(cy_type("Counter"), "take"), c, amount, 1));
}

CY_EXPORT("check") int32_t conf_check(cy_object c, int32_t n) {
    const cy_value minimum[1] = {cy_int(n)};
    (void)cy_call(cy_method(cy_type("Counter"), "check"), c, minimum, 1);
    return 1;
}
