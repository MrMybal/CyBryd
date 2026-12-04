/* CyBryd - guest/c/cybryd.c
 * Compile once into every C/C++ module: the exports the host calls (cy_dispatch, cy_abi_version) and, unless
 * CYBRYD_GUEST_NO_LIBC_SHIMS is defined (a module linked with a libc), memcpy / memmove / memset / memcmp, which
 * clang emits for struct copies even in freestanding code.
 *
 * Copyright (c) 2026 MrMybal CyberAlien - MIT License
 */
#include "cybryd.h"

CY_EXPORT("cy_dispatch") void cy_dispatch(uint32_t fn, uint32_t ctx) {
    ((cy_callback)(uintptr_t)fn)((void*)(uintptr_t)ctx);
}

CY_EXPORT("cy_abi_version") uint32_t cy_abi_version(void) { return CY_ABI_VERSION; }

#ifndef CYBRYD_GUEST_NO_LIBC_SHIMS

/* no_builtin: the loops must not be turned back into calls to the functions they define. */
#define CY_NO_BUILTIN __attribute__((no_builtin))

CY_NO_BUILTIN void* memcpy(void* dst, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

CY_NO_BUILTIN void* memmove(void* dst, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) {
            d[i] = s[i];
        }
    } else {
        for (size_t i = n; i > 0; --i) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

CY_NO_BUILTIN void* memset(void* dst, int c, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    for (size_t i = 0; i < n; ++i) {
        d[i] = (unsigned char)c;
    }
    return dst;
}

CY_NO_BUILTIN int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char* x = (const unsigned char*)a;
    const unsigned char* y = (const unsigned char*)b;
    for (size_t i = 0; i < n; ++i) {
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

#endif
