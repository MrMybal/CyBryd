// CyBryd - csharp/CSharpAbi.h
// The boundary between the C# runtime and its managed bridge (CyBryd.dll): the 32-byte value both sides exchange,
// the host functions C++ gives the bridge and the bridge entry points C++ calls. Mirrors
// src/csharp/managed/CyBryd/Interop.cs field for field; a change to either table bumps its version on both sides.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <cstddef>
#include <cstdint>

namespace cybryd::csharp::abi {

/// Value kinds: the numbers of the Wasm ABI (guest/c/cybryd.h, cy_kind).
enum class Kind : u32 {
    Void = 0,
    Bool = 1,
    Int = 2,
    Float = 3,
    String = 4,
    Object = 5,
    Function = 6,
    Vec2 = 7,
    Vec3 = 8,
    Vec4 = 9,
    Quat = 10,
    DVec3 = 11,
    UInt = 12,
};

/// A value across the boundary: kind, flags, 24 bytes of payload at offset 8. A string is {const u8* bytes,
/// i64 length} (the passing side keeps the bytes alive for the call); an object, its ObjectHandle bits; a
/// function, its number in the calling script's function table.
struct StringRef {
    const u8* bytes;
    i64 length;
};

struct alignas(8) Value {
    u32 kind;
    u32 flags;
    union {
        i64 i;
        u64 u;
        f64 f;
        StringRef str;
        f32 v[4];
        f64 d[3];
    };
};
static_assert(sizeof(Value) == 32);
static_assert(offsetof(Value, i) == 8);

enum class RefKind : i32 {
    Type = 0,
    Method = 1,
    Field = 2,
    Signal = 3,
};

inline constexpr u32 kHostApiVersion = 2;
inline constexpr u32 kManagedApiVersion = 2;

/// The limits of a call into a script (CyBryd.Hosting.CallLimits); 0: none. Those of the outermost call hold for the
/// calls nested in it.
struct CallLimits {
    u64 timeUs;
    u64 instructions;
    u64 memory;
};

/// What a script went over (CyBryd.Hosting.LimitKind).
enum class LimitKind : i32 {
    Budget = 0,
    Memory = 1,
    Depth = 2,
};

/// Host functions (CyBryd.Hosting.HostApi). Each returns a cysokl::ErrorCode (0 = success) and acts on the script
/// whose call from C++ runs on the calling thread; last_error gives the message of the thread's last failure.
struct HostApi {
    u32 size;
    u32 version;
    i32 (*ref)(i32 kind, u32 typeRef, const u8* name, i32 length, u32* out);
    i32 (*enumValue)(const u8* enumName, i32 enumLength, const u8* name, i32 length, i64* out);
    i32 (*invoke)(u32 method, u64 self, const Value* args, i32 argc, Value* result);
    i32 (*get)(u32 field, u64 self, Value* result);
    i32 (*set)(u32 field, u64 self, const Value* value);
    i32 (*construct)(u32 type, u64* out);
    i32 (*release)(u64 handle);
    i32 (*connect)(u32 signal, u64 self, i64 fn, i64* outId);
    i32 (*disconnect)(u32 signal, u64 self, i64 id);
    i32 (*setResult)(const Value* value);
    i32 (*log)(i32 severity, const u8* message, i32 length, const u8* code, i32 codeLength, i32 line, i32 column);
    i32 (*lastError)(u8* buffer, i32 capacity);
    void (*diagnostic)(void* sink, i32 severity, const u8* message, i32 length, i32 line, i32 column, i32 endLine,
                       i32 endColumn, const u8* code, i32 codeLength);
    void (*emit)(void* sink, const u8* bytes, i64 length);
    void (*limit)(i32 kind);
};

/// Bridge entry points (CyBryd.Hosting.ManagedApi), filled by Bridge.Initialize. Return cysokl::ErrorCode values.
struct ManagedApi {
    u32 size;
    u32 version;
    i32 (*load)(void* sink, const u8* path, i32 pathLength, const u8* bytes, i32 length, i32 isSource,
                const CallLimits* limits, i32* outId);
    i32 (*unload)(i32 scriptId);
    i32 (*invoke)(i32 scriptId, const u8* name, i32 nameLength, const Value* args, i32 argc, const CallLimits* limits);
    i32 (*dispatch)(i32 scriptId, i64 fn, const Value* args, i32 argc, const CallLimits* limits);
    void (*releaseFunction)(i32 scriptId, i64 fn);
    i32 (*compile)(void* sink, const u8* path, i32 pathLength, const u8* source, i32 sourceLength, i32 debugInfo);
    i32 (*hasExport)(i32 scriptId, const u8* name, i32 nameLength);
};

/// Bridge.Initialize(HostApi*, ManagedApi*, config, configLength): `config` is "key=value" lines (dotnet_root,
/// roslyn, references, collectible).
using InitializeFn = i32 (*)(const HostApi* host, ManagedApi* api, const u8* config, i32 configLength);

} // namespace cybryd::csharp::abi
