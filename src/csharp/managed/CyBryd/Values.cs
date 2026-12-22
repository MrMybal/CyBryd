// CyBryd - csharp/managed/CyBryd/Values.cs
// The values C# scripts exchange with C++: object handles, member references, math values and Value, the tagged
// union every dynamic call carries. The math structs are blittable and laid out like their C++ counterparts
// (cysigyr::Vec2f, Vec3f, Vec4f, Quatf, DVec3).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Runtime.InteropServices;

namespace CyBryd;

/// <summary>A C++ object seen by the script: its ObjectHandle bits (0 = null). The script holds one reference on
/// each object it has seen, released when it is unloaded (or earlier with <see cref="Cy.Release"/>).</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct CyObject : IEquatable<CyObject>
{
    public readonly ulong Bits;

    public CyObject(ulong bits) => Bits = bits;

    public static CyObject Null => default;
    public bool IsNull => Bits == 0;

    public bool Equals(CyObject other) => Bits == other.Bits;
    public override bool Equals(object? obj) => obj is CyObject o && Equals(o);
    public override int GetHashCode() => Bits.GetHashCode();
    public static bool operator ==(CyObject a, CyObject b) => a.Bits == b.Bits;
    public static bool operator !=(CyObject a, CyObject b) => a.Bits != b.Bits;
    public override string ToString() => IsNull ? "CyObject(null)" : $"CyObject(0x{Bits:x})";
}

/// <summary>A type, method, field or signal of the script's profile, resolved by <see cref="Cy.Type"/>,
/// <see cref="Cy.Method"/>, <see cref="Cy.Field"/> or <see cref="Cy.Signal"/>. Valid in the script that resolved it.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct CyRef : IEquatable<CyRef>
{
    internal readonly uint Id;

    internal CyRef(uint id) => Id = id;

    public bool IsValid => Id != 0;
    public bool Equals(CyRef other) => Id == other.Id;
    public override bool Equals(object? obj) => obj is CyRef r && Equals(r);
    public override int GetHashCode() => (int)Id;
    public override string ToString() => $"CyRef({Id})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Vec2 : IEquatable<Vec2>
{
    public float X, Y;
    public Vec2(float x, float y) { X = x; Y = y; }
    public bool Equals(Vec2 o) => X == o.X && Y == o.Y;
    public override bool Equals(object? obj) => obj is Vec2 v && Equals(v);
    public override int GetHashCode() => HashCode.Combine(X, Y);
    public override string ToString() => $"({X}, {Y})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Vec3 : IEquatable<Vec3>
{
    public float X, Y, Z;
    public Vec3(float x, float y, float z) { X = x; Y = y; Z = z; }
    public bool Equals(Vec3 o) => X == o.X && Y == o.Y && Z == o.Z;
    public override bool Equals(object? obj) => obj is Vec3 v && Equals(v);
    public override int GetHashCode() => HashCode.Combine(X, Y, Z);
    public override string ToString() => $"({X}, {Y}, {Z})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Vec4 : IEquatable<Vec4>
{
    public float X, Y, Z, W;
    public Vec4(float x, float y, float z, float w) { X = x; Y = y; Z = z; W = w; }
    public bool Equals(Vec4 o) => X == o.X && Y == o.Y && Z == o.Z && W == o.W;
    public override bool Equals(object? obj) => obj is Vec4 v && Equals(v);
    public override int GetHashCode() => HashCode.Combine(X, Y, Z, W);
    public override string ToString() => $"({X}, {Y}, {Z}, {W})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Quat : IEquatable<Quat>
{
    public float X, Y, Z, W;
    public Quat(float x, float y, float z, float w) { X = x; Y = y; Z = z; W = w; }
    public static Quat Identity => new(0, 0, 0, 1);
    public bool Equals(Quat o) => X == o.X && Y == o.Y && Z == o.Z && W == o.W;
    public override bool Equals(object? obj) => obj is Quat q && Equals(q);
    public override int GetHashCode() => HashCode.Combine(X, Y, Z, W);
    public override string ToString() => $"({X}, {Y}, {Z}, {W})";
}

[StructLayout(LayoutKind.Sequential)]
public struct DVec3 : IEquatable<DVec3>
{
    public double X, Y, Z;
    public DVec3(double x, double y, double z) { X = x; Y = y; Z = z; }
    public bool Equals(DVec3 o) => X == o.X && Y == o.Y && Z == o.Z;
    public override bool Equals(object? obj) => obj is DVec3 v && Equals(v);
    public override int GetHashCode() => HashCode.Combine(X, Y, Z);
    public override string ToString() => $"({X}, {Y}, {Z})";
}

/// <summary>Kinds of <see cref="Value"/> (the same numbers as the Wasm ABI's cy_kind).</summary>
public enum ValueKind : uint
{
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
}

/// <summary>Any value a dynamic call passes or returns. Converts implicitly from the C# types it can hold.</summary>
public readonly struct Value
{
    private readonly long _bits;     // Bool, Int, UInt (reinterpreted), Float (bit pattern of the double)
    private readonly DVec3 _math;    // Vec2/3/4, Quat (as floats in X..W of a Vec4 kept in _vec4), DVec3
    private readonly Vec4 _vec4;
    private readonly object? _ref;   // string, Delegate

    public ValueKind Kind { get; }

    private Value(ValueKind kind, long bits = 0, object? reference = null, Vec4 vec4 = default, DVec3 math = default)
    {
        Kind = kind;
        _bits = bits;
        _ref = reference;
        _vec4 = vec4;
        _math = math;
    }

    public static Value Void => default;
    public static Value Of(bool v) => new(ValueKind.Bool, v ? 1 : 0);
    public static Value Of(long v) => new(ValueKind.Int, v);
    public static Value Of(ulong v) => new(ValueKind.UInt, unchecked((long)v));
    public static Value Of(double v) => new(ValueKind.Float, BitConverter.DoubleToInt64Bits(v));
    public static Value Of(string? v) => v is null ? default : new(ValueKind.String, 0, v);
    public static Value Of(CyObject v) => new(ValueKind.Object, unchecked((long)v.Bits));
    public static Value Of(Vec2 v) => new(ValueKind.Vec2, vec4: new Vec4(v.X, v.Y, 0, 0));
    public static Value Of(Vec3 v) => new(ValueKind.Vec3, vec4: new Vec4(v.X, v.Y, v.Z, 0));
    public static Value Of(Vec4 v) => new(ValueKind.Vec4, vec4: v);
    public static Value Of(Quat v) => new(ValueKind.Quat, vec4: new Vec4(v.X, v.Y, v.Z, v.W));
    public static Value Of(DVec3 v) => new(ValueKind.DVec3, math: v);
    /// <summary>A script function given to C++ (a callable argument): called back with converted arguments.</summary>
    public static Value Function(Delegate fn) => new(ValueKind.Function, 0, fn ?? throw new ArgumentNullException(nameof(fn)));

    public static implicit operator Value(bool v) => Of(v);
    public static implicit operator Value(int v) => Of((long)v);
    public static implicit operator Value(long v) => Of(v);
    public static implicit operator Value(uint v) => Of((long)v);
    public static implicit operator Value(ulong v) => Of(v);
    public static implicit operator Value(float v) => Of((double)v);
    public static implicit operator Value(double v) => Of(v);
    public static implicit operator Value(string? v) => Of(v);
    public static implicit operator Value(CyObject v) => Of(v);
    public static implicit operator Value(Vec2 v) => Of(v);
    public static implicit operator Value(Vec3 v) => Of(v);
    public static implicit operator Value(Vec4 v) => Of(v);
    public static implicit operator Value(Quat v) => Of(v);
    public static implicit operator Value(DVec3 v) => Of(v);

    public bool IsVoid => Kind == ValueKind.Void;

    public bool AsBool() => Kind switch
    {
        ValueKind.Bool or ValueKind.Int or ValueKind.UInt => _bits != 0,
        ValueKind.Float => AsDouble() != 0,
        _ => false,
    };

    /// <summary>The number as an integer (0 when it is none; the whole part of a floating-point number). A number the
    /// type cannot hold is a CyException (out of range), never another number: the same for the methods below.</summary>
    public long AsLong() => Kind switch
    {
        ValueKind.Bool or ValueKind.Int => _bits,
        ValueKind.UInt => _bits >= 0 ? _bits : throw OutOfRange("long"),
        ValueKind.Float => AsDouble() is >= -9223372036854775808.0 and < 9223372036854775808.0
            ? (long)AsDouble()
            : throw OutOfRange("long"),
        _ => 0,
    };

    public int AsInt()
    {
        long v = AsLong();
        return v is >= int.MinValue and <= int.MaxValue ? (int)v : throw OutOfRange("int");
    }

    public ulong AsULong() => Kind switch
    {
        ValueKind.UInt => unchecked((ulong)_bits),
        ValueKind.Bool or ValueKind.Int => _bits >= 0 ? (ulong)_bits : throw OutOfRange("ulong"),
        ValueKind.Float => AsDouble() is > -1.0 and < 18446744073709551616.0 ? (ulong)AsDouble() : throw OutOfRange("ulong"),
        _ => 0,
    };

    private CyException OutOfRange(string type) => new(Hosting.Codes.OutOfRange, $"{ToObject()} is out of the range of {type}");

    public double AsDouble() => Kind switch
    {
        ValueKind.Float => BitConverter.Int64BitsToDouble(_bits),
        ValueKind.Int or ValueKind.Bool => _bits,
        ValueKind.UInt => unchecked((ulong)_bits),
        _ => 0,
    };

    public float AsFloat()
    {
        double v = AsDouble();
        float f = (float)v;
        return float.IsInfinity(f) && double.IsFinite(v) ? throw OutOfRange("float") : f;
    }
    public string? AsString() => Kind == ValueKind.String ? (string?)_ref : null;
    public CyObject AsObject() => Kind == ValueKind.Object ? new CyObject(unchecked((ulong)_bits)) : default;
    public Delegate? AsDelegate() => Kind == ValueKind.Function ? (Delegate?)_ref : null;
    public Vec2 AsVec2() => new(_vec4.X, _vec4.Y);
    public Vec3 AsVec3() => new(_vec4.X, _vec4.Y, _vec4.Z);
    public Vec4 AsVec4() => _vec4;
    public Quat AsQuat() => new(_vec4.X, _vec4.Y, _vec4.Z, _vec4.W);
    public DVec3 AsDVec3() => _math;

    /// <summary>The value as a boxed C# object of its natural type (null for Void).</summary>
    public object? ToObject() => Kind switch
    {
        ValueKind.Void => null,
        ValueKind.Bool => AsBool(),
        ValueKind.Int => AsLong(),
        ValueKind.UInt => AsULong(),
        ValueKind.Float => AsDouble(),
        ValueKind.String => AsString(),
        ValueKind.Object => AsObject(),
        ValueKind.Function => AsDelegate(),
        ValueKind.Vec2 => AsVec2(),
        ValueKind.Vec3 => AsVec3(),
        ValueKind.Vec4 => AsVec4(),
        ValueKind.Quat => AsQuat(),
        ValueKind.DVec3 => AsDVec3(),
        _ => null,
    };

    public override string ToString() => Kind == ValueKind.Void ? "void" : $"{Kind}: {ToObject()}";
}

/// <summary>A failed call into C++ (a member outside the profile, a dead object, a wrong argument...). Not caught,
/// it fails the script's call from the host with the same error code.</summary>
public class CyException : Exception
{
    /// <summary>The CySokl ErrorCode of the failure.</summary>
    public int Code { get; }

    public CyException(int code, string message) : base(message) => Code = code;
}

/// <summary>Names a public static method of a script as an export with another name than its own.</summary>
[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
public sealed class CyExportAttribute : Attribute
{
    public string Name { get; }
    public CyExportAttribute(string name) => Name = name;
}

/// <summary>Keeps a public static method, or every method of a type (generated bindings), out of the script's
/// exports.</summary>
[AttributeUsage(AttributeTargets.Method | AttributeTargets.Class | AttributeTargets.Struct, AllowMultiple = false)]
public sealed class CyHiddenAttribute : Attribute
{
}
