// CyBryd - csharp/managed/CyBryd/Interop.cs
// The native boundary of the C# runtime: the 32-byte value both sides exchange, the table of host functions C++
// gives the bridge (HostApi) and the table of bridge entry points C++ calls (ManagedApi). Both tables mirror
// src/csharp/CSharpAbi.h field for field; their Version changes whenever one of them changes.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Runtime.InteropServices;

namespace CyBryd.Hosting;

/// <summary>A value as it crosses the boundary: kind, flags, then 24 bytes of payload at offset 8. Strings point to
/// UTF-8 bytes (pinned by the side that passes them, valid for the call); objects are ObjectHandle bits; functions
/// are numbers in the calling script's function table.</summary>
[StructLayout(LayoutKind.Explicit, Size = 32)]
internal unsafe struct NativeValue
{
    [FieldOffset(0)] public uint Kind;
    [FieldOffset(4)] public uint Flags;
    [FieldOffset(8)] public long I64;
    [FieldOffset(8)] public ulong U64;
    [FieldOffset(8)] public double F64;
    [FieldOffset(8)] public byte* Ptr;
    [FieldOffset(16)] public long Len;
    [FieldOffset(8)] public float X;
    [FieldOffset(12)] public float Y;
    [FieldOffset(16)] public float Z;
    [FieldOffset(20)] public float W;
    [FieldOffset(8)] public double DX;
    [FieldOffset(16)] public double DY;
    [FieldOffset(24)] public double DZ;
}

/// <summary>Kinds of member references (HostApi.Ref).</summary>
internal enum RefKind
{
    Type = 0,
    Method = 1,
    Field = 2,
    Signal = 3,
}

/// <summary>Severity of HostApi.Log and HostApi.Diagnostic (cysigyr::ScriptDiagnosticSeverity).</summary>
internal enum Severity
{
    Info = 0,
    Warning = 1,
    Error = 2,
}

/// <summary>CySokl error codes used by the bridge (cysokl::ErrorCode).</summary>
internal static class Codes
{
    public const int Ok = 0;
    public const int InvalidArgument = 2;
    public const int OutOfRange = 3;
    public const int OutOfMemory = 4;
    public const int NotFound = 5;
    public const int NotSupported = 7;
    public const int Timeout = 10;
    public const int Cancelled = 12;
    public const int InvalidData = 13;
    public const int Overflow = 15;
    public const int InvalidState = 16;
    public const int Unavailable = 18;
    public const int Internal = 19;
}

/// <summary>Host functions given by C++ (CSharpAbi.h, CyCsHostApi). Each returns an ErrorCode (0 = success); the
/// message of the last failure on the calling thread is read with LastError. They act on the script whose call
/// from the host is running on this thread.</summary>
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct HostApi
{
    public const uint CurrentVersion = 2;

    public uint Size;
    public uint Version;
    public delegate* unmanaged<int, uint, byte*, int, uint*, int> Ref;
    public delegate* unmanaged<byte*, int, byte*, int, long*, int> EnumValue;
    public delegate* unmanaged<uint, ulong, NativeValue*, int, NativeValue*, int> Invoke;
    public delegate* unmanaged<uint, ulong, NativeValue*, int> Get;
    public delegate* unmanaged<uint, ulong, NativeValue*, int> Set;
    public delegate* unmanaged<uint, ulong*, int> Construct;
    public delegate* unmanaged<ulong, int> Release;
    public delegate* unmanaged<uint, ulong, long, long*, int> Connect;
    public delegate* unmanaged<uint, ulong, long, int> Disconnect;
    public delegate* unmanaged<NativeValue*, int> SetResult;
    public delegate* unmanaged<int, byte*, int, byte*, int, int, int, int> Log;
    public delegate* unmanaged<byte*, int, int> LastError;
    public delegate* unmanaged<void*, int, byte*, int, int, int, int, int, byte*, int, void> Diagnostic;
    public delegate* unmanaged<void*, byte*, long, void> Emit;
    public delegate* unmanaged<int, void> Limit;
}

/// <summary>Bridge entry points C++ calls (CSharpAbi.h, CyCsManagedApi), filled by Bridge.Initialize.</summary>
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ManagedApi
{
    public const uint CurrentVersion = 2;

    public uint Size;
    public uint Version;
    public delegate* unmanaged<void*, byte*, int, byte*, int, int, CallLimits*, int*, int> Load;
    public delegate* unmanaged<int, int> Unload;
    public delegate* unmanaged<int, byte*, int, NativeValue*, int, CallLimits*, int> Invoke;
    public delegate* unmanaged<int, long, NativeValue*, int, CallLimits*, int> Dispatch;
    public delegate* unmanaged<int, long, void> ReleaseFunction;
    public delegate* unmanaged<void*, byte*, int, byte*, int, int, int> Compile;
    public delegate* unmanaged<int, byte*, int, int> HasExport;
}
