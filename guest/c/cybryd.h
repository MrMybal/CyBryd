/* CyBryd - guest/c/cybryd.h
 * The CyBryd Wasm ABI for guest code in C or C++ (clang --target=wasm32, no libc needed), and the reference of the
 * ABI for every guest language.
 *
 * A module imports these functions from the module "cybryd". All pointers are offsets in the module's linear
 * memory (exported as "memory"). Any failure (a name outside the profile, a read-only field, a destroyed object,
 * a wrong argument) traps: the guest call stops and the host gets the error. A guest never sees an error code.
 *
 *   type(name, len) -> ref                     an exposed type or namespace ("Counter", "Math")
 *   method(type, name, len) -> ref             a method (bases included), static or not
 *   field(type, name, len) -> ref              a field
 *   signal(type, name, len) -> ref             a signal
 *   enum_value(enum, len, name, len) -> i64    an enumerator ("Mode", "Run")
 *   invoke(method, self, args, argc, result)   self = 0 for a static method; result may be 0
 *   get(field, self, result)  set(field, self, value)
 *   construct(type) -> object                  a new object owned by this script
 *   release(object)                            gives an object back early (optional): not to be used again
 *   connect(signal, self, fn, ctx) -> id       fn(ctx) is called through the export cy_dispatch
 *   disconnect(signal, self, id)
 *   arg_count() -> n   arg(i, out)             arguments of the current call from the host, as cy_values
 *   return_value(value)                        the result of the current call (replaces the core result)
 *   string_take(slot, dst, capacity) -> len    copies a string the host returned (CY_STRING_HOST) and frees it
 *   log(text, len)   fail(message, len)        a message to the host's debug hook / a trap with a message
 *
 * Exports the host looks for: "memory"; "cy_dispatch(fn, ctx)" when the module hands functions to the host;
 * "cy_abi_version() -> i32", checked when present. cybryd.c defines both functions. When the module is loaded, the
 * host runs its start function, then "__post_instantiate" and "__wasm_call_ctors" when it exports them (C++ static
 * constructors: link with -Wl,--export=__wasm_call_ctors), under the limits of any call.
 *
 * Values cross as cy_value (32 bytes, 8-aligned): kind, flags, then the payload at offset 8. Objects are i64
 * handles (0 = null): only those the host gave to this instance, any other value traps. Strings from the guest point
 * into linear memory; strings from the host are held by the host (flags CY_STRING_HOST, `ptr` is a slot number) until
 * string_take copies them, or until the outermost host call returns.
 *
 * Copyright (c) 2026 MrMybal CyberAlien - MIT License
 */
#ifndef CYBRYD_GUEST_CYBRYD_H
#define CYBRYD_GUEST_CYBRYD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CY_ABI_VERSION 1

#define CY_IMPORT(name) __attribute__((import_module("cybryd"), import_name(name)))
#define CY_EXPORT(name) __attribute__((export_name(name)))

typedef uint64_t cy_object; /* ObjectHandle bits, 0 = null */
typedef uint32_t cy_ref;    /* reference returned by type / method / field / signal (never 0) */

enum cy_kind {
    CY_VOID = 0,
    CY_BOOL = 1,     /* as.i: 0 or 1 */
    CY_INT = 2,      /* as.i */
    CY_FLOAT = 3,    /* as.f (f64) */
    CY_STRING = 4,   /* as.str: UTF-8, not terminated */
    CY_OBJECT = 5,   /* as.object */
    CY_FUNCTION = 6, /* as.fn: function-table index and context, for cy_dispatch */
    CY_VEC2 = 7,
    CY_VEC3 = 8,
    CY_VEC4 = 9,
    CY_QUAT = 10,
    CY_DVEC3 = 11,
    CY_UINT = 12 /* as.u: an unsigned 64-bit value */
};

#define CY_STRING_HOST 1u /* flags of a CY_STRING held by the host: as.str.ptr is a slot for string_take */

typedef struct cy_vec2 { float x, y; } cy_vec2;
typedef struct cy_vec3 { float x, y, z; } cy_vec3;
typedef struct cy_vec4 { float x, y, z, w; } cy_vec4;
typedef struct cy_quat { float x, y, z, w; } cy_quat;
typedef struct cy_dvec3 { double x, y, z; } cy_dvec3;

typedef struct cy_value {
    uint32_t kind;
    uint32_t flags;
    union {
        int64_t i;
        uint64_t u;
        double f;
        cy_object object;
        struct { uint32_t ptr; uint32_t len; } str;
        struct { uint32_t index; uint32_t ctx; } fn;
        cy_vec2 vec2;
        cy_vec3 vec3;
        cy_vec4 vec4;
        cy_quat quat;
        cy_dvec3 dvec3;
    } as;
} cy_value;

_Static_assert(sizeof(cy_value) == 32, "cy_value is 32 bytes");

/* --- Imports ---------------------------------------------------------------------------------------------------- */

CY_IMPORT("type") cy_ref cy_type_n(const char* name, uint32_t len);
CY_IMPORT("method") cy_ref cy_method_n(cy_ref type, const char* name, uint32_t len);
CY_IMPORT("field") cy_ref cy_field_n(cy_ref type, const char* name, uint32_t len);
CY_IMPORT("signal") cy_ref cy_signal_n(cy_ref type, const char* name, uint32_t len);
CY_IMPORT("enum_value") int64_t cy_enum_value_n(const char* e, uint32_t elen, const char* name, uint32_t nlen);
/* result: 0 when the module does not want it. */
CY_IMPORT("invoke") void cy_invoke(cy_ref method, cy_object self, const cy_value* args, uint32_t argc, cy_value* result);
CY_IMPORT("get") void cy_get(cy_ref field, cy_object self, cy_value* result);
CY_IMPORT("set") void cy_set(cy_ref field, cy_object self, const cy_value* value);
CY_IMPORT("construct") cy_object cy_construct(cy_ref type);
CY_IMPORT("release") void cy_release(cy_object object);
CY_IMPORT("connect") uint64_t cy_connect(cy_ref signal, cy_object self, uint32_t fn, uint32_t ctx);
CY_IMPORT("disconnect") void cy_disconnect(cy_ref signal, cy_object self, uint64_t connection);
CY_IMPORT("arg_count") uint32_t cy_arg_count(void);
CY_IMPORT("arg") void cy_arg(uint32_t index, cy_value* out);
CY_IMPORT("return_value") void cy_return(const cy_value* value);
CY_IMPORT("string_take") uint32_t cy_string_take(uint32_t slot, char* dst, uint32_t capacity);
CY_IMPORT("log") void cy_log_n(const char* text, uint32_t len);
CY_IMPORT("fail") void cy_fail_n(const char* message, uint32_t len);

/* --- Helpers ---------------------------------------------------------------------------------------------------- */

static inline uint32_t cy_strlen(const char* s) {
    uint32_t n = 0;
    while (s[n] != 0) {
        ++n;
    }
    return n;
}

static inline cy_ref cy_type(const char* name) { return cy_type_n(name, cy_strlen(name)); }
static inline cy_ref cy_method(cy_ref type, const char* name) { return cy_method_n(type, name, cy_strlen(name)); }
static inline cy_ref cy_field(cy_ref type, const char* name) { return cy_field_n(type, name, cy_strlen(name)); }
static inline cy_ref cy_signal(cy_ref type, const char* name) { return cy_signal_n(type, name, cy_strlen(name)); }
static inline int64_t cy_enum_value(const char* e, const char* name) {
    return cy_enum_value_n(e, cy_strlen(e), name, cy_strlen(name));
}
static inline void cy_log(const char* text) { cy_log_n(text, cy_strlen(text)); }
static inline void cy_fail(const char* message) { cy_fail_n(message, cy_strlen(message)); }

static inline cy_value cy_void(void) { cy_value v = {0}; return v; }
static inline cy_value cy_bool(bool b) { cy_value v = {0}; v.kind = CY_BOOL; v.as.i = b ? 1 : 0; return v; }
static inline cy_value cy_int(int64_t i) { cy_value v = {0}; v.kind = CY_INT; v.as.i = i; return v; }
static inline cy_value cy_uint(uint64_t u) { cy_value v = {0}; v.kind = CY_UINT; v.as.u = u; return v; }
static inline cy_value cy_float(double f) { cy_value v = {0}; v.kind = CY_FLOAT; v.as.f = f; return v; }
static inline cy_value cy_obj(cy_object o) { cy_value v = {0}; v.kind = CY_OBJECT; v.as.object = o; return v; }
static inline cy_value cy_str_n(const char* s, uint32_t len) {
    cy_value v = {0};
    v.kind = CY_STRING;
    v.as.str.ptr = (uint32_t)(uintptr_t)s;
    v.as.str.len = len;
    return v;
}
static inline cy_value cy_str(const char* s) { return cy_str_n(s, cy_strlen(s)); }
static inline cy_value cy_v2(float x, float y) { cy_value v = {0}; v.kind = CY_VEC2; v.as.vec2.x = x; v.as.vec2.y = y; return v; }
static inline cy_value cy_v3(float x, float y, float z) {
    cy_value v = {0};
    v.kind = CY_VEC3;
    v.as.vec3.x = x; v.as.vec3.y = y; v.as.vec3.z = z;
    return v;
}
static inline cy_value cy_v4(float x, float y, float z, float w) {
    cy_value v = {0};
    v.kind = CY_VEC4;
    v.as.vec4.x = x; v.as.vec4.y = y; v.as.vec4.z = z; v.as.vec4.w = w;
    return v;
}
static inline cy_value cy_q(float x, float y, float z, float w) {
    cy_value v = {0};
    v.kind = CY_QUAT;
    v.as.quat.x = x; v.as.quat.y = y; v.as.quat.z = z; v.as.quat.w = w;
    return v;
}
static inline cy_value cy_dv3(double x, double y, double z) {
    cy_value v = {0};
    v.kind = CY_DVEC3;
    v.as.dvec3.x = x; v.as.dvec3.y = y; v.as.dvec3.z = z;
    return v;
}

/* A guest function for the host: fn(ctx) runs when C++ calls it; it reads its arguments with cy_arg and returns
 * with cy_return. */
typedef void (*cy_callback)(void* ctx);
static inline cy_value cy_function(cy_callback fn, void* ctx) {
    cy_value v = {0};
    v.kind = CY_FUNCTION;
    v.as.fn.index = (uint32_t)(uintptr_t)fn;
    v.as.fn.ctx = (uint32_t)(uintptr_t)ctx;
    return v;
}

/* Numbers of any numeric kind. */
static inline int64_t cy_as_int(cy_value v) {
    switch (v.kind) {
    case CY_FLOAT: return (int64_t)v.as.f;
    case CY_BOOL:
    case CY_INT:
    case CY_UINT: return v.as.i;
    default: return 0;
    }
}
static inline uint64_t cy_as_uint(cy_value v) {
    return v.kind == CY_FLOAT ? (uint64_t)v.as.f : (uint64_t)cy_as_int(v);
}
static inline double cy_as_float(cy_value v) {
    switch (v.kind) {
    case CY_FLOAT: return v.as.f;
    case CY_UINT: return (double)v.as.u;
    case CY_BOOL:
    case CY_INT: return (double)v.as.i;
    default: return 0.0;
    }
}

static inline cy_value cy_call(cy_ref method, cy_object self, const cy_value* args, uint32_t argc) {
    cy_value r;
    cy_invoke(method, self, args, argc, &r);
    return r;
}
static inline cy_value cy_read(cy_ref field, cy_object self) {
    cy_value r;
    cy_get(field, self, &r);
    return r;
}
static inline void cy_write(cy_ref field, cy_object self, cy_value value) { cy_set(field, self, &value); }
static inline cy_value cy_get_arg(uint32_t index) {
    cy_value v;
    cy_arg(index, &v);
    return v;
}
static inline void cy_return_value(cy_value value) { cy_return(&value); }

/* A string value into `dst` (at most capacity bytes, not terminated); returns its full length. A host string is
 * copied and freed; a guest string is copied from memory. */
static inline uint32_t cy_string_copy(cy_value v, char* dst, uint32_t capacity) {
    if (v.kind != CY_STRING) {
        return 0;
    }
    if (v.flags & CY_STRING_HOST) {
        return cy_string_take(v.as.str.ptr, dst, capacity);
    }
    const char* src = (const char*)(uintptr_t)v.as.str.ptr;
    for (uint32_t i = 0; i < v.as.str.len && i < capacity; ++i) {
        dst[i] = src[i];
    }
    return v.as.str.len;
}

#ifdef __cplusplus
}
#endif

#endif /* CYBRYD_GUEST_CYBRYD_H */
