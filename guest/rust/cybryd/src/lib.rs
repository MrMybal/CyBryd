//! CyBryd Wasm guest SDK for Rust (ABI version 1). The reference of the ABI is guest/c/cybryd.h; this crate is the
//! same thing for Rust: the imports of the module "cybryd", the 32-byte `Value` (`cy_value`), and the exports a
//! module needs (`cy_dispatch`, `cy_abi_version`).
//!
//! ```ignore
//! #![no_std]
//! use cybryd::Value;
//!
//! #[no_mangle]
//! pub extern "C" fn on_start(player: cybryd::Object) -> i32 {
//!     let t = cybryd::type_ref("Player");
//!     let heal = cybryd::method(t, "heal");
//!     cybryd::call(heal, player, &[Value::int(10)]).as_int() as i32
//! }
//! ```
//!
//! Generated typed bindings (`cybrydc codegen wasm.guest`) are a `.rs` file to `include!` next to this crate.
//!
//! Copyright (c) 2026 MrMybal CyberAlien - MIT License
#![no_std]

use core::ffi::c_void;
use core::sync::atomic::{AtomicU32, Ordering};

pub const ABI_VERSION: i32 = 1;

/// ObjectHandle bits; 0 is null.
pub type Object = u64;
/// A reference returned by `type_ref`, `method`, `field`, `signal` (never 0).
pub type Ref = u32;
/// A guest function given to the host: called with its context through `cy_dispatch`; it reads its arguments
/// with `arg` and returns with `return_value`.
pub type Callback = extern "C" fn(ctx: *mut c_void);

pub mod kind {
    pub const VOID: u32 = 0;
    pub const BOOL: u32 = 1;
    pub const INT: u32 = 2;
    pub const FLOAT: u32 = 3;
    pub const STRING: u32 = 4;
    pub const OBJECT: u32 = 5;
    pub const FUNCTION: u32 = 6;
    pub const VEC2: u32 = 7;
    pub const VEC3: u32 = 8;
    pub const VEC4: u32 = 9;
    pub const QUAT: u32 = 10;
    pub const DVEC3: u32 = 11;
    pub const UINT: u32 = 12;
}

/// Flags of a string held by the host: the pointer is a slot for `string_take`.
pub const STRING_HOST: u32 = 1;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vec2 {
    pub x: f32,
    pub y: f32,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vec4 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
    pub w: f32,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Quat {
    pub x: f32,
    pub y: f32,
    pub z: f32,
    pub w: f32,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct DVec3 {
    pub x: f64,
    pub y: f64,
    pub z: f64,
}

/// `cy_value`: kind, flags and a 24-byte payload (32 bytes, 8-aligned).
#[repr(C, align(8))]
#[derive(Clone, Copy, Debug, Default)]
pub struct Value {
    pub kind: u32,
    pub flags: u32,
    pub payload: [u8; 24],
}

const _: () = assert!(core::mem::size_of::<Value>() == 32);

impl Value {
    fn with<T: Copy>(kind: u32, payload: T) -> Value {
        let mut v = Value { kind, flags: 0, payload: [0; 24] };
        // SAFETY: every payload type is at most 24 bytes and needs at most 8-byte alignment, which `payload` has
        // (offset 8 in an 8-aligned struct).
        unsafe { core::ptr::write(v.payload.as_mut_ptr() as *mut T, payload) };
        v
    }
    fn read<T: Copy>(&self) -> T {
        // SAFETY: see `with`; the payload bytes are always initialized.
        unsafe { core::ptr::read(self.payload.as_ptr() as *const T) }
    }

    pub fn void() -> Value {
        Value::default()
    }
    pub fn bool(b: bool) -> Value {
        Value::with(kind::BOOL, b as i64)
    }
    pub fn int(i: i64) -> Value {
        Value::with(kind::INT, i)
    }
    pub fn uint(u: u64) -> Value {
        Value::with(kind::UINT, u)
    }
    pub fn float(f: f64) -> Value {
        Value::with(kind::FLOAT, f)
    }
    pub fn object(o: Object) -> Value {
        Value::with(kind::OBJECT, o)
    }
    /// A guest string: the host copies it during the call that receives it.
    pub fn str(s: &str) -> Value {
        Value::with(kind::STRING, [s.as_ptr() as u32, s.len() as u32])
    }
    pub fn vec2(v: Vec2) -> Value {
        Value::with(kind::VEC2, v)
    }
    pub fn vec3(v: Vec3) -> Value {
        Value::with(kind::VEC3, v)
    }
    pub fn vec4(v: Vec4) -> Value {
        Value::with(kind::VEC4, v)
    }
    pub fn quat(q: Quat) -> Value {
        Value::with(kind::QUAT, q)
    }
    pub fn dvec3(v: DVec3) -> Value {
        Value::with(kind::DVEC3, v)
    }
    pub fn function(f: Callback, ctx: *mut c_void) -> Value {
        Value::with(kind::FUNCTION, [f as usize as u32, ctx as usize as u32])
    }

    /// A number of any numeric kind (0 otherwise).
    pub fn as_int(&self) -> i64 {
        match self.kind {
            kind::FLOAT => self.read::<f64>() as i64,
            kind::BOOL | kind::INT | kind::UINT => self.read::<i64>(),
            _ => 0,
        }
    }
    pub fn as_uint(&self) -> u64 {
        match self.kind {
            kind::FLOAT => self.read::<f64>() as u64,
            _ => self.as_int() as u64,
        }
    }
    pub fn as_float(&self) -> f64 {
        match self.kind {
            kind::FLOAT => self.read::<f64>(),
            kind::UINT => self.read::<u64>() as f64,
            kind::BOOL | kind::INT => self.read::<i64>() as f64,
            _ => 0.0,
        }
    }
    pub fn as_bool(&self) -> bool {
        self.as_int() != 0
    }
    pub fn as_object(&self) -> Object {
        if self.kind == kind::OBJECT {
            self.read::<u64>()
        } else {
            0
        }
    }
    pub fn as_vec2(&self) -> Vec2 {
        if self.kind == kind::VEC2 { self.read() } else { Vec2::default() }
    }
    pub fn as_vec3(&self) -> Vec3 {
        if self.kind == kind::VEC3 { self.read() } else { Vec3::default() }
    }
    pub fn as_vec4(&self) -> Vec4 {
        if self.kind == kind::VEC4 { self.read() } else { Vec4::default() }
    }
    pub fn as_quat(&self) -> Quat {
        if self.kind == kind::QUAT { self.read() } else { Quat::default() }
    }
    pub fn as_dvec3(&self) -> DVec3 {
        if self.kind == kind::DVEC3 { self.read() } else { DVec3::default() }
    }
}

mod sys {
    use super::{Object, Ref, Value};

    #[link(wasm_import_module = "cybryd")]
    extern "C" {
        #[link_name = "type"]
        pub fn type_n(name: *const u8, len: u32) -> Ref;
        #[link_name = "method"]
        pub fn method_n(ty: Ref, name: *const u8, len: u32) -> Ref;
        #[link_name = "field"]
        pub fn field_n(ty: Ref, name: *const u8, len: u32) -> Ref;
        #[link_name = "signal"]
        pub fn signal_n(ty: Ref, name: *const u8, len: u32) -> Ref;
        #[link_name = "enum_value"]
        pub fn enum_value_n(e: *const u8, elen: u32, name: *const u8, nlen: u32) -> i64;
        pub fn invoke(method: Ref, this: Object, args: *const Value, argc: u32, result: *mut Value);
        pub fn get(field: Ref, this: Object, result: *mut Value);
        pub fn set(field: Ref, this: Object, value: *const Value);
        pub fn construct(ty: Ref) -> Object;
        pub fn release(object: Object);
        pub fn connect(signal: Ref, this: Object, f: u32, ctx: u32) -> u64;
        pub fn disconnect(signal: Ref, this: Object, connection: u64);
        pub fn arg_count() -> u32;
        pub fn arg(index: u32, out: *mut Value);
        pub fn return_value(value: *const Value);
        pub fn string_take(slot: u32, dst: *mut u8, capacity: u32) -> u32;
        pub fn log(text: *const u8, len: u32);
        pub fn fail(message: *const u8, len: u32);
    }
}

// Every import traps on failure: the guest never sees an error code.

pub fn type_ref(name: &str) -> Ref {
    unsafe { sys::type_n(name.as_ptr(), name.len() as u32) }
}
pub fn method(ty: Ref, name: &str) -> Ref {
    unsafe { sys::method_n(ty, name.as_ptr(), name.len() as u32) }
}
pub fn field(ty: Ref, name: &str) -> Ref {
    unsafe { sys::field_n(ty, name.as_ptr(), name.len() as u32) }
}
pub fn signal(ty: Ref, name: &str) -> Ref {
    unsafe { sys::signal_n(ty, name.as_ptr(), name.len() as u32) }
}
pub fn enum_value(enum_name: &str, name: &str) -> i64 {
    unsafe { sys::enum_value_n(enum_name.as_ptr(), enum_name.len() as u32, name.as_ptr(), name.len() as u32) }
}
/// Calls a method (`this` = 0 for a static method or a namespace function).
pub fn call(method: Ref, this: Object, args: &[Value]) -> Value {
    let mut result = Value::void();
    unsafe { sys::invoke(method, this, args.as_ptr(), args.len() as u32, &mut result) };
    result
}
pub fn read(field: Ref, this: Object) -> Value {
    let mut result = Value::void();
    unsafe { sys::get(field, this, &mut result) };
    result
}
pub fn write(field: Ref, this: Object, value: Value) {
    unsafe { sys::set(field, this, &value) }
}
pub fn construct(ty: Ref) -> Object {
    unsafe { sys::construct(ty) }
}
/// Gives an object back early (it is otherwise released when the script unloads): not to be used again.
pub fn release(object: Object) {
    unsafe { sys::release(object) }
}
pub fn connect(signal: Ref, this: Object, f: Callback, ctx: *mut c_void) -> u64 {
    unsafe { sys::connect(signal, this, f as usize as u32, ctx as usize as u32) }
}
pub fn disconnect(signal: Ref, this: Object, connection: u64) {
    unsafe { sys::disconnect(signal, this, connection) }
}
/// Arguments of the current host call (an export, a callable, a signal listener).
pub fn arg_count() -> u32 {
    unsafe { sys::arg_count() }
}
pub fn arg(index: u32) -> Value {
    let mut v = Value::void();
    unsafe { sys::arg(index, &mut v) };
    v
}
/// The result of the current host call, instead of the export's own result.
pub fn return_value(value: Value) {
    unsafe { sys::return_value(&value) }
}
pub fn log(text: &str) {
    unsafe { sys::log(text.as_ptr(), text.len() as u32) }
}
/// Fails the current call with a message: traps, never returns.
pub fn fail(message: &str) -> ! {
    unsafe { sys::fail(message.as_ptr(), message.len() as u32) };
    core::arch::wasm32::unreachable()
}
/// A string value into `dst`; returns its full length (it may be longer than `dst`). A host string is freed.
pub fn string_copy(v: &Value, dst: &mut [u8]) -> usize {
    if v.kind != kind::STRING {
        return 0;
    }
    let [ptr, len]: [u32; 2] = v.read();
    if v.flags & STRING_HOST != 0 {
        return unsafe { sys::string_take(ptr, dst.as_mut_ptr(), dst.len() as u32) } as usize;
    }
    let n = core::cmp::min(len as usize, dst.len());
    // SAFETY: a guest string points into this module's memory.
    unsafe { core::ptr::copy_nonoverlapping(ptr as usize as *const u8, dst.as_mut_ptr(), n) };
    len as usize
}

/// A reference resolved once, on first use (generated bindings keep one per member).
pub struct LazyRef(AtomicU32);

impl LazyRef {
    pub const fn new() -> LazyRef {
        LazyRef(AtomicU32::new(0))
    }
    pub fn get(&self, resolve: impl FnOnce() -> Ref) -> Ref {
        let r = self.0.load(Ordering::Relaxed);
        if r != 0 {
            return r;
        }
        let r = resolve();
        self.0.store(r, Ordering::Relaxed);
        r
    }
}

impl Default for LazyRef {
    fn default() -> Self {
        LazyRef::new()
    }
}

/// Called by the host to run a guest function (callable, signal listener).
#[no_mangle]
pub extern "C" fn cy_dispatch(f: u32, ctx: u32) {
    // SAFETY: `f` is a function-table index the guest gave as a Callback (Value::function, connect).
    let f: Callback = unsafe { core::mem::transmute::<usize, Callback>(f as usize) };
    f(ctx as usize as *mut c_void)
}

#[no_mangle]
pub extern "C" fn cy_abi_version() -> i32 {
    ABI_VERSION
}

#[cfg(all(feature = "panic-handler", target_arch = "wasm32", not(test)))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    fail("Rust panic")
}
