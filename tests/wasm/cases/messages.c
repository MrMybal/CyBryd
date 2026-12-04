/* cy_log / cy_fail, and strings both ways: host strings in (cy_arg), a guest string out (cy_return_value). */
#include "cybryd.h"

CY_EXPORT("say") void say(void) { cy_log("hello from wasm"); }
CY_EXPORT("refuse") void refuse(void) { cy_fail("refused by the guest"); }

static char buffer[256];

/* concat("ab", "cd") -> "ab+cd": the arguments are not parameters of the export; it reads them with cy_arg. */
CY_EXPORT("concat") void concat(void) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < cy_arg_count(); ++i) {
        if (i != 0 && n < sizeof(buffer)) {
            buffer[n++] = '+';
        }
        const uint32_t len = cy_string_copy(cy_get_arg(i), buffer + n, (uint32_t)sizeof(buffer) - n);
        n += len < sizeof(buffer) - n ? len : (uint32_t)sizeof(buffer) - n;
    }
    cy_return_value(cy_str_n(buffer, n));
}
