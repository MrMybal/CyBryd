#include "cybryd.h"

CY_EXPORT("spin") void spin(void) {
    volatile int32_t n = 0;
    for (;;) {
        n = n + 1;
    }
}
