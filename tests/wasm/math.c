/* The P4 acceptance module, C side: cy.math through the generated bindings (cy_math.h). tests/wasm/math.rs is the
 * same module in Rust; ConformanceWasm.cpp checks both against the same calls made natively. */
#include "cy_math.h"

static cy_vec3 v3(float x, float y, float z) {
    cy_vec3 v = {x, y, z};
    return v;
}

CY_EXPORT("dot") float math_dot(void) { return VecMath_dot(v3(1, 2, 3), v3(4, 5, 6)); }

CY_EXPORT("cross_length") float math_cross_length(void) {
    return VecMath_length(VecMath_cross(v3(1, 2, 3), v3(4, 5, 6)));
}

CY_EXPORT("pipeline") float math_pipeline(cy_object t) {
    Transform_set_scale(t, 2.0f);
    Transform_translate(t, v3(1, 2, 3));
    const cy_quat quarter = {0.0f, 0.0f, 0.70710678f, 0.70710678f};
    Transform_set_rotation(t, quarter);
    const cy_vec3 p = Transform_apply(t, v3(1, 0, 0));
    const cy_vec3 n = VecMath_normalize(p);
    return VecMath_dot(n, VecMath_axis(Axis_Y)) + (float)VecMath_clampi(7, 0, 5) + VecMath_lerp(0.0f, 10.0f, 0.25f) +
           Transform_get_position(t).z;
}

CY_EXPORT("distance") double math_distance(void) {
    const cy_dvec3 a = {1e12, 0.0, 0.0};
    const cy_dvec3 b = {1e12 + 3.0, 4.0, 0.0};
    return VecMath_distance(a, b);
}

CY_EXPORT("fresh") int32_t math_fresh(void) {
    const cy_object t = Transform_new();
    int32_t r = Transform_isIdentity(t) ? 1 : 0;
    Transform_translate(t, v3(1, 0, 0));
    r += Transform_isIdentity(t) ? 10 : 0;
    cy_release(t);
    return r;
}

/* A Vec3f result, through cy_return_value. */
CY_EXPORT("rotated") void math_rotated(void) {
    const cy_quat quarter = {0.0f, 0.0f, 0.70710678f, 0.70710678f};
    const cy_vec3 r = VecMath_rotate(quarter, VecMath_axis(Axis_X));
    cy_return_value(cy_v3(r.x, r.y, r.z));
}
