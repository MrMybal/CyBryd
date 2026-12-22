/* tests/HostileTests.cpp: Gate.act(n) runs what the test decided (unload this script, reload it, ...). */
#include "cybryd.h"

static void act(int32_t what) {
    const cy_value args[1] = {cy_int(what)};
    (void)cy_call(cy_method(cy_type("Gate"), "act"), 0, args, 1);
}

static void store(cy_object c, cy_callback fn) {
    const cy_value args[1] = {cy_function(fn, 0)};
    (void)cy_call(cy_method(cy_type("Counter"), "store"), c, args, 1);
}

static void connect(cy_object c, cy_callback fn) {
    (void)cy_connect(cy_signal(cy_type("Counter"), "changed"), c, (uint32_t)(uintptr_t)fn, 0);
}

static void plusOne(void* ctx) {
    (void)ctx;
    cy_return_value(cy_int(cy_as_int(cy_get_arg(0)) + 1));
}

static void onChangedLate(void* ctx) {
    (void)ctx;
    act(3);
}

static void onChanged(void* ctx) {
    (void)ctx;
    act(1);
    act(2);
}

static void leavingPlusOne(void* ctx) {
    (void)ctx;
    act(1);
    act(2);
    cy_return_value(cy_int(cy_as_int(cy_get_arg(0)) + 1));
}

CY_EXPORT("leave") int32_t leave(void) {
    act(1);
    act(2);
    return 5;
}

CY_EXPORT("leaveAndFail") int32_t leaveAndFail(void) {
    act(1);
    act(9); /* refused */
    return 5;
}

CY_EXPORT("cling") int32_t cling(cy_object c) {
    act(1);
    connect(c, onChangedLate);
    store(c, plusOne);
    return (int32_t)cy_as_int(cy_call(cy_method(cy_type("Counter"), "fire"), c, 0, 0));
}

CY_EXPORT("listen") void listen(cy_object c) { connect(c, onChanged); }

CY_EXPORT("lend") void lend(cy_object c) { store(c, leavingPlusOne); }

CY_EXPORT("tie") uint64_t tie(cy_object c) {
    return cy_connect(cy_signal(cy_type("Counter"), "changed"), c, (uint32_t)(uintptr_t)onChangedLate, 0);
}

CY_EXPORT("cut") int32_t cut(cy_object c, uint64_t id) {
    cy_disconnect(cy_signal(cy_type("Counter"), "changed"), c, id);
    return 1;
}

/* Uses an object by the bits of its handle, in each way the ABI has. */
CY_EXPORT("probe") int64_t probe(cy_object h, int32_t how) {
    const cy_ref counter = cy_type("Counter");
    const cy_value one[1] = {cy_int(1)};
    const cy_value self[1] = {cy_obj(h)};
    cy_value out;
    switch (how) {
    case 0: cy_get(cy_field(counter, "value"), h, &out); return cy_as_int(out);
    case 1: cy_set(cy_field(counter, "value"), h, one); return 1;
    case 2: return cy_as_int(cy_call(cy_method(counter, "add"), h, one, 1));
    case 3: return cy_as_int(cy_call(cy_method(cy_type("Gate"), "weigh"), 0, self, 1));
    case 4: connect(h, onChangedLate); return 1;
    default: cy_disconnect(cy_signal(counter, "changed"), h, 1); return 1;
    }
}

/* Gives the imports arguments they cannot use: addresses and lengths outside of the memory, members that are not what
 * they say, handles of nothing. Each call may trap, none may take the host down. -1 once there are no more. */
CY_EXPORT("misuse") int64_t misuse(int64_t n) {
    static const uint32_t places[] = {0u, 1u, 0x7ffffff0u, 0x80000000u, 0xfffffff0u, 0xffffffffu};
    enum { PLACES = sizeof places / sizeof *places, CALLS = 21 };
    const cy_ref counter = cy_type("Counter");
    if (n >= (int64_t)CALLS * PLACES * PLACES) {
        return -1;
    }
    const uint32_t len = places[n % PLACES];
    const char* at = (const char*)(uintptr_t)places[n / PLACES % PLACES];
    const cy_ref ref = (cy_ref)len;
    cy_value* value = (cy_value*)(uintptr_t)(uint32_t)(uintptr_t)at;
    cy_value odd[1] = {cy_int(1)};
    switch (n / (PLACES * PLACES)) {
    case 0: (void)cy_type_n(at, len); break;
    case 1: (void)cy_method_n(counter, at, len); break;
    case 2: (void)cy_method_n(ref, at, 1); break;
    case 3: (void)cy_field_n(counter, at, len); break;
    case 4: (void)cy_signal_n(counter, at, len); break;
    case 5: (void)cy_enum_value_n(at, len, at, len); break;
    case 6: cy_invoke(ref, 0, value, 1, value); break;
    case 7: cy_invoke(cy_method(cy_type("Math"), "add"), 0, value, len, odd); break;
    case 8: cy_invoke(cy_method(cy_type("Gate"), "act"), 0, odd, 1, value); break;
    case 9: cy_get(ref, ref, value); break;
    case 10: cy_set(cy_field(counter, "value"), ref, value); break;
    case 11: (void)cy_construct(ref); break;
    case 12: cy_release(((cy_object)len << 32) | (uint32_t)(uintptr_t)at); break;
    case 13: (void)cy_connect(ref, ref, len, len); break;
    case 14: cy_disconnect(cy_signal(counter, "changed"), ref, ref); break;
    case 15: cy_arg(len, value); break;
    case 16: cy_return(value); break;
    case 17: (void)cy_string_take(len, (char*)(uintptr_t)(uint32_t)(uintptr_t)at, len); break;
    case 18: cy_log_n(at, len); break;
    case 19: cy_fail_n(at, len); break;
    default: /* a value of a kind that does not exist, a string that is not there */
        odd[0].kind = len;
        odd[0].as.str.ptr = (uint32_t)(uintptr_t)at;
        odd[0].as.str.len = len;
        cy_invoke(cy_method(cy_type("Gate"), "act"), 0, odd, 1, 0);
        break;
    }
    return 1;
}

/* Never ends by itself, or not before long. No call into the host, but for "nested". */
static volatile uint32_t sink;

static uint32_t deep(uint32_t n) { return n < 2 ? n : deep(n - 1) + deep(n - 2) + sink; }

static uint32_t large(void) { /* at least 48 MiB, asked once */
    if (__builtin_wasm_memory_size(0) < 800) {
        (void)__builtin_wasm_memory_grow(0, 800);
    }
    return (uint32_t)(__builtin_wasm_memory_size(0) - 40) << 16;
}

#define FILL __builtin_memset((void*)(40u << 16), (int)sink, bytes);
#define FILLS_8 FILL FILL FILL FILL FILL FILL FILL FILL
#define FILLS_64 FILLS_8 FILLS_8 FILLS_8 FILLS_8 FILLS_8 FILLS_8 FILLS_8 FILLS_8
#define FILLS_512 FILLS_64 FILLS_64 FILLS_64 FILLS_64 FILLS_64 FILLS_64 FILLS_64 FILLS_64

static void again(void* ctx) {
    (void)ctx;
    for (uint32_t i = 0; i < 100000; ++i) {
        ++sink;
    }
    cy_return_value(cy_int(1));
}

CY_EXPORT("attackWith") int64_t attackWith(int64_t how, cy_object c) {
    uint32_t bytes;
    switch (how) {
    case 0: for (;;) { ++sink; }
    case 1: return deep(60);
    case 2: for (bytes = large();;) { FILL }
    case 3: for (bytes = large() / 2;;) { __builtin_memcpy((void*)(40u << 16), (void*)((40u << 16) + bytes), bytes); }
    case 4: bytes = large(); FILLS_512 FILLS_512 return 1;
    case 5: while (__builtin_wasm_memory_grow(0, 1) != (__SIZE_TYPE__)-1) { } return 1;
    case 6: /* each turn is a call of its own from the host */
        store(c, again);
        for (;;) {
            (void)cy_call(cy_method(cy_type("Counter"), "fire"), c, 0, 0);
        }
    default: return -1;
    }
}

CY_EXPORT("fine") int32_t fine(void) { return 7; }

/* Whole numbers of 64 bits come and go as they are, and none is cut to fit. */
static uint64_t serial(void) { return cy_as_uint(cy_call(cy_method(cy_type("Gate"), "serial"), 0, 0, 0)); }

CY_EXPORT("echo") int64_t echo(int64_t x) { return x; }

CY_EXPORT("fetch") void fetch(void) { cy_return_value(cy_uint(serial())); }

CY_EXPORT("known") int32_t known(uint64_t id) {
    const cy_value args[1] = {cy_uint(id)};
    return id == serial() && cy_as_int(cy_call(cy_method(cy_type("Gate"), "same"), 0, args, 1)) ? 1 : 0;
}

CY_EXPORT("whole") int32_t whole(int32_t x) { return x; }

CY_EXPORT("real") float real(float x) { return x; }

/* Strings of C++ that a module does not take. how: 0 leaves them, 1 takes each, 2 does not even ask for them, 3 takes
 * the first one again after the others. */
CY_EXPORT("hoard") int32_t hoard(int32_t how, int32_t count) {
    static char text[1u << 20];
    const cy_ref method = cy_method(cy_type("Gate"), "text");
    const cy_value args[1] = {cy_int((int64_t)sizeof(text))};
    cy_value first;
    for (int32_t i = 0; i < count; ++i) {
        cy_value r;
        cy_invoke(method, 0, args, 1, how == 2 ? 0 : &r);
        if (i == 0) {
            first = r;
        }
        if ((how & 1) != 0 && cy_string_copy(r, text, sizeof(text)) != sizeof(text)) {
            return -1;
        }
    }
    if (how == 3) {
        cy_string_copy(first, text, sizeof(text));
    }
    return count;
}
