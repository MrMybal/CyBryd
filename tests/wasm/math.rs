// The P4 acceptance module, Rust side: cy.math through the generated bindings (cy_math.rs, path in CY_MATH_RS at
// build time). tests/wasm/math.c is the same module in C; ConformanceWasm.cpp checks both against native calls.
#![no_std]

include!(env!("CY_MATH_RS"));

use cybryd::{DVec3, Object, Quat, Value, Vec3};

fn v3(x: f32, y: f32, z: f32) -> Vec3 {
    Vec3 { x, y, z }
}

const QUARTER: Quat = Quat { x: 0.0, y: 0.0, z: 0.707_106_78, w: 0.707_106_78 };

#[no_mangle]
pub extern "C" fn dot() -> f32 {
    VecMath::dot(v3(1.0, 2.0, 3.0), v3(4.0, 5.0, 6.0))
}

#[no_mangle]
pub extern "C" fn cross_length() -> f32 {
    VecMath::length(VecMath::cross(v3(1.0, 2.0, 3.0), v3(4.0, 5.0, 6.0)))
}

#[no_mangle]
pub extern "C" fn pipeline(t: Object) -> f32 {
    Transform::set_scale(t, 2.0);
    Transform::translate(t, v3(1.0, 2.0, 3.0));
    Transform::set_rotation(t, QUARTER);
    let p = Transform::apply(t, v3(1.0, 0.0, 0.0));
    let n = VecMath::normalize(p);
    VecMath::dot(n, VecMath::axis(Axis::Y))
        + VecMath::clampi(7, 0, 5) as f32
        + VecMath::lerp(0.0, 10.0, 0.25)
        + Transform::get_position(t).z
}

#[no_mangle]
pub extern "C" fn distance() -> f64 {
    VecMath::distance(DVec3 { x: 1e12, y: 0.0, z: 0.0 }, DVec3 { x: 1e12 + 3.0, y: 4.0, z: 0.0 })
}

#[no_mangle]
pub extern "C" fn fresh() -> i32 {
    let t = Transform::new();
    let mut r = if Transform::isIdentity(t) { 1 } else { 0 };
    Transform::translate(t, v3(1.0, 0.0, 0.0));
    r += if Transform::isIdentity(t) { 10 } else { 0 };
    cybryd::release(t);
    r
}

#[no_mangle]
pub extern "C" fn rotated() {
    let r = VecMath::rotate(QUARTER, VecMath::axis(Axis::X));
    cybryd::return_value(Value::vec3(r));
}
