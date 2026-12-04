/* Imports a function the CyBryd ABI does not have: the runtime refuses the module at load time. */
#include "cybryd.h"

CY_IMPORT("no_such_function") int32_t cy_no_such_function(void);

CY_EXPORT("main") int32_t conf_main(void) { return cy_no_such_function(); }
