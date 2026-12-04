/* Imports from a module other than "cybryd": refused at load time. */
#include "cybryd.h"

__attribute__((import_module("env"), import_name("f"))) int32_t env_f(void);
CY_EXPORT("main") int32_t m(void) { return env_f(); }
