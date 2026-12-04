/* Linear memory growth against the profile's maxMemoryBytes. */
#include "cybryd.h"

CY_EXPORT("grow") int32_t grow(int32_t pages) { return (int32_t)__builtin_wasm_memory_grow(0, (unsigned long)pages); }
