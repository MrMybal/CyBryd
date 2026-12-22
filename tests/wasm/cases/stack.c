/* Traps that leave a large frame on the module's own stack (64 KiB, in linear memory). */
#include "cybryd.h"

static uint32_t fill(uint32_t seed, int32_t trap) {
    volatile uint32_t frame[1024];
    for (uint32_t i = 0; i < 1024; ++i) {
        frame[i] = seed + i;
    }
    if (trap) {
        __builtin_trap();
    }
    return frame[1023] - frame[0];
}

CY_EXPORT("crash") uint32_t crash(void) { return fill(1, 1); }
CY_EXPORT("steady") uint32_t steady(void) { return fill(7, 0); }
