/* Rough engine comparison (Wasm_Benchmark): pure guest code, and calls into C++ through the ABI. */
#include "cybryd.h"

/* xorshift: integer work, a loop, no memory traffic. */
CY_EXPORT("compute") int32_t compute(int32_t n) {
    uint32_t x = 2463534242u;
    for (int32_t i = 0; i < n; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    return (int32_t)x;
}

/* n calls of Math.add(i, 1) (profile conf.full). */
CY_EXPORT("calls") int32_t calls(int32_t n) {
    const cy_ref add = cy_method(cy_type("Math"), "add");
    int32_t sum = 0;
    for (int32_t i = 0; i < n; ++i) {
        const cy_value args[2] = {cy_int(i), cy_int(1)};
        sum += (int32_t)cy_as_int(cy_call(add, 0, args, 2));
    }
    return sum;
}
