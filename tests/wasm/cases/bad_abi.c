/* Claims an ABI version this host does not speak: refused at load time. */
#include "cybryd.h"

CY_EXPORT("cy_abi_version") int32_t abi(void) { return 99; }
CY_EXPORT("main") int32_t m(void) { return 1; }
