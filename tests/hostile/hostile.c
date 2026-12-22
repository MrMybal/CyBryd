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
