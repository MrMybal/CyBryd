// CyBryd - csharp/managed/CyBryd/Marshalling.cs
// Conversions between Value, NativeValue and the parameter and return types of script methods and delegates.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace CyBryd.Hosting;

/// <summary>Values going to C++: strings are pinned UTF-8 copies, released at Dispose (after the call).</summary>
internal unsafe sealed class ValueMarshaller : IDisposable
{
    private readonly List<GCHandle> _pins;

    public ValueMarshaller(int capacity) => _pins = new List<GCHandle>(capacity);

    public NativeValue ToNative(Value v)
    {
        NativeValue n = default;
        n.Kind = (uint)v.Kind;
        switch (v.Kind)
        {
            case ValueKind.Void:
                break;
            case ValueKind.Bool:
                n.I64 = v.AsBool() ? 1 : 0;
                break;
            case ValueKind.Int:
                n.I64 = v.AsLong();
                break;
            case ValueKind.UInt:
                n.U64 = v.AsULong();
                break;
            case ValueKind.Float:
                n.F64 = v.AsDouble();
                break;
            case ValueKind.String:
            {
                byte[] bytes = Encoding.UTF8.GetBytes(v.AsString() ?? string.Empty);
                GCHandle pin = GCHandle.Alloc(bytes, GCHandleType.Pinned);
                _pins.Add(pin);
                n.Ptr = (byte*)pin.AddrOfPinnedObject();
                n.Len = bytes.Length;
                break;
            }
            case ValueKind.Object:
                n.U64 = v.AsObject().Bits;
                break;
            case ValueKind.Function:
                n.I64 = Bridge.RegisterFunction(v.AsDelegate()!);
                break;
            case ValueKind.Vec2:
            {
                Vec2 x = v.AsVec2();
                n.X = x.X;
                n.Y = x.Y;
                break;
            }
            case ValueKind.Vec3:
            {
                Vec3 x = v.AsVec3();
                n.X = x.X;
                n.Y = x.Y;
                n.Z = x.Z;
                break;
            }
            case ValueKind.Vec4:
            case ValueKind.Quat:
            {
                Vec4 x = v.AsVec4();
                n.X = x.X;
                n.Y = x.Y;
                n.Z = x.Z;
                n.W = x.W;
                break;
            }
            case ValueKind.DVec3:
            {
                DVec3 x = v.AsDVec3();
                n.DX = x.X;
                n.DY = x.Y;
                n.DZ = x.Z;
                break;
            }
        }
        return n;
    }

    public void Dispose()
    {
        foreach (GCHandle pin in _pins)
        {
            pin.Free();
        }
        _pins.Clear();
    }

    /// <summary>A value received from C++ (strings are copied: their bytes live until the next host call).</summary>
    public static Value FromNative(in NativeValue n) => (ValueKind)n.Kind switch
    {
        ValueKind.Bool => Value.Of(n.I64 != 0),
        ValueKind.Int => Value.Of(n.I64),
        ValueKind.UInt => Value.Of(n.U64),
        ValueKind.Float => Value.Of(n.F64),
        ValueKind.String => Value.Of(n.Len == 0 ? string.Empty : Encoding.UTF8.GetString(n.Ptr, checked((int)n.Len))),
        ValueKind.Object => Value.Of(new CyObject(n.U64)),
        ValueKind.Vec2 => Value.Of(new Vec2(n.X, n.Y)),
        ValueKind.Vec3 => Value.Of(new Vec3(n.X, n.Y, n.Z)),
        ValueKind.Vec4 => Value.Of(new Vec4(n.X, n.Y, n.Z, n.W)),
        ValueKind.Quat => Value.Of(new Quat(n.X, n.Y, n.Z, n.W)),
        ValueKind.DVec3 => Value.Of(new DVec3(n.DX, n.DY, n.DZ)),
        _ => Value.Void,
    };

    /// <summary>A value as an argument of type <paramref name="type"/> (a parameter of an export or a delegate).
    /// </summary>
    public static object? ToParameter(Value v, Type type)
    {
        if (type == typeof(Value))
        {
            return v;
        }
        if (type == typeof(object))
        {
            return v.ToObject();
        }
        Type? nullable = Nullable.GetUnderlyingType(type);
        if (nullable != null)
        {
            return v.IsVoid ? null : ToParameter(v, nullable);
        }
        if (type.IsEnum)
        {
            Type underlying = Enum.GetUnderlyingType(type);
            if (underlying == typeof(ulong) && v.Kind == ValueKind.Int)
            {
                return Enum.ToObject(type, unchecked((ulong)v.AsLong())); // an enum value of C++ keeps its bits
            }
            return Enum.ToObject(type, ToParameter(v, underlying)!);
        }
        switch (Type.GetTypeCode(type))
        {
            case TypeCode.Boolean: RequireNumber(v, type); return v.AsBool();
            case TypeCode.SByte: return (sbyte)Integer(v, type, sbyte.MinValue, sbyte.MaxValue);
            case TypeCode.Byte: return (byte)Integer(v, type, byte.MinValue, byte.MaxValue);
            case TypeCode.Int16: return (short)Integer(v, type, short.MinValue, short.MaxValue);
            case TypeCode.UInt16: return (ushort)Integer(v, type, ushort.MinValue, ushort.MaxValue);
            case TypeCode.Int32: return (int)Integer(v, type, int.MinValue, int.MaxValue);
            case TypeCode.UInt32: return (uint)Integer(v, type, uint.MinValue, uint.MaxValue);
            case TypeCode.Int64: RequireNumber(v, type); return v.AsLong();
            case TypeCode.UInt64: RequireNumber(v, type); RequireWhole(v, type); return v.AsULong();
            case TypeCode.Single: RequireNumber(v, type); return v.AsFloat();
            case TypeCode.Double: RequireNumber(v, type); return v.AsDouble();
            case TypeCode.String:
                if (v.Kind != ValueKind.String && !v.IsVoid)
                {
                    throw Mismatch(v, type);
                }
                return v.AsString();
        }
        if (type == typeof(CyObject))
        {
            if (v.Kind != ValueKind.Object && !v.IsVoid)
            {
                throw Mismatch(v, type);
            }
            return v.AsObject();
        }
        if (type == typeof(Vec2) && v.Kind == ValueKind.Vec2) return v.AsVec2();
        if (type == typeof(Vec3) && v.Kind == ValueKind.Vec3) return v.AsVec3();
        if (type == typeof(Vec4) && v.Kind == ValueKind.Vec4) return v.AsVec4();
        if (type == typeof(Quat) && v.Kind == ValueKind.Quat) return v.AsQuat();
        if (type == typeof(DVec3) && v.Kind == ValueKind.DVec3) return v.AsDVec3();
        if (typeof(Delegate).IsAssignableFrom(type) && v.AsDelegate() is Delegate d && type.IsInstanceOfType(d))
        {
            return d;
        }
        throw Mismatch(v, type);
    }

    /// <summary>The value of a script method's or delegate's result.</summary>
    public static Value FromResult(object? result) => result switch
    {
        null => Value.Void,
        Value v => v,
        bool b => Value.Of(b),
        sbyte x => Value.Of((long)x),
        byte x => Value.Of((long)x),
        short x => Value.Of((long)x),
        ushort x => Value.Of((long)x),
        int x => Value.Of((long)x),
        uint x => Value.Of((long)x),
        long x => Value.Of(x),
        ulong x => Value.Of(x),
        float x => Value.Of((double)x),
        double x => Value.Of(x),
        string s => Value.Of(s),
        CyObject o => Value.Of(o),
        Vec2 x => Value.Of(x),
        Vec3 x => Value.Of(x),
        Vec4 x => Value.Of(x),
        Quat x => Value.Of(x),
        DVec3 x => Value.Of(x),
        Enum e => e.GetTypeCode() == TypeCode.UInt64 ? Value.Of(Convert.ToUInt64(e)) : Value.Of(Convert.ToInt64(e)),
        Delegate d => Value.Function(d),
        _ => throw new CyException(Codes.NotSupported, $"A {result.GetType().Name} cannot cross to C++"),
    };

    /// <summary>An integer for a parameter whose type goes from <paramref name="least"/> to <paramref name="most"/>:
    /// refused when it does not fit, never cut, as for a parameter of C++.</summary>
    private static long Integer(Value v, Type type, long least, long most)
    {
        RequireNumber(v, type);
        if (least == 0)
        {
            RequireWhole(v, type);
        }
        long x = v.AsLong();
        return x >= least && x <= most
            ? x
            : throw new CyException(Codes.OutOfRange, $"{x} is out of the range of {type.Name}");
    }

    private static void RequireWhole(Value v, Type type)
    {
        if (v.Kind == ValueKind.Float && Math.Truncate(v.AsDouble()) != v.AsDouble())
        {
            throw Mismatch(v, type);
        }
    }

    private static void RequireNumber(Value v, Type type)
    {
        if (v.Kind is not (ValueKind.Bool or ValueKind.Int or ValueKind.UInt or ValueKind.Float or ValueKind.Void))
        {
            throw Mismatch(v, type);
        }
    }

    private static CyException Mismatch(Value v, Type type) =>
        new(Codes.InvalidArgument, $"Cannot pass a {v.Kind} value as {type.Name}");
}
