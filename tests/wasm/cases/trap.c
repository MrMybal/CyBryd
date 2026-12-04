/* A guest trap fails the call, not the script. */
#include "cybryd.h"

CY_EXPORT("boom") void boom(void) { __builtin_trap(); }
CY_EXPORT("ok") int32_t ok(void) { return 1; }
