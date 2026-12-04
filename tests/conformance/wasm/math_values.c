#include "cybryd.h"

static cy_ref body(void) { return cy_type("Body"); }
static cy_value get(cy_object b, const char* field) { return cy_read(cy_field(body(), field), b); }
static void set(cy_object b, const char* field, cy_value v) { cy_write(cy_field(body(), field), b, v); }

CY_EXPORT("write") void write(cy_object b) {
    set(b, "position", cy_v3(1, 2, 3));
    set(b, "size", cy_v2(5, 6));
    set(b, "color", cy_v4(0.25f, 0.5f, 0.75f, 1));
    set(b, "rotation", cy_q(0, 0, 0.6f, 0.8f));
    set(b, "world", cy_dv3(4e12 + 0.5, -2, 3));
    set(b, "mode", cy_int(cy_enum_value("Mode", "Run")));
    set(b, "tag", cy_str("hero"));
}

CY_EXPORT("world") double world(cy_object b) { return get(b, "world").as.dvec3.x; }

CY_EXPORT("size") float size(cy_object b) {
    const cy_vec2 s = get(b, "size").as.vec2;
    return s.x + s.y;
}

CY_EXPORT("rotation") float rotation(cy_object b) { return get(b, "rotation").as.quat.w; }

CY_EXPORT("mode") int32_t mode(cy_object b) { return (int32_t)cy_as_int(get(b, "mode")); }

CY_EXPORT("cycle") int32_t cycle(cy_object b) {
    return (int32_t)cy_as_int(cy_call(cy_method(body(), "cycle"), b, 0, 0));
}

/* A Vec3f result: the export returns nothing itself and gives the value with cy_return_value. */
CY_EXPORT("offset") void offset(cy_object b) {
    const cy_value by[1] = {cy_v3(1, 1, 1)};
    cy_return_value(cy_call(cy_method(body(), "offset"), b, by, 1));
}

/* The host string goes back to the host as is (no copy into linear memory). */
CY_EXPORT("tag") void tag(cy_object b) { cy_return_value(get(b, "tag")); }
