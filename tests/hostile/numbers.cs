// tests/HostileTests.cpp: whole numbers of 64 bits come and go as they are, and none is cut to fit.
using System;
using CyBryd;

public static class Script
{
    private static ulong Serial() => Cy.CallStatic(Cy.Method(Cy.Type("Gate"), "serial")).AsULong();

    public static long echo(long x) => x;
    public static ulong fetch() => Serial();
    public static long known(ulong id) =>
        id == Serial() && Cy.CallStatic(Cy.Method(Cy.Type("Gate"), "same"), id).AsBool() ? 1 : 0;

    public enum Small : byte
    {
        None = 0,
        Last = 255,
    }

    public enum Large : ulong
    {
        Last = ulong.MaxValue,
    }

    public static long tiny(sbyte x) => x;
    public static long small(ushort x) => x;
    public static long whole(int x) => x;
    public static ulong natural(ulong x) => x;
    public static float real(float x) => x;
    public static long choice(Small x) => (long)x;
    public static Large largest() => Large.Last;

    // Whatever the decimal point of the process.
    public static long half() => 1.5 * 2 == 3 && Value.Of(1.5).AsDouble() == 1.5 ? 0 : 1;

    // What a value asked for as a type that cannot hold it does: the number of the first check that fails, else 0.
    public static long large()
    {
        Func<object>[] refused =
        {
            () => Value.Of(1L << 40).AsInt(), () => Value.Of(-1L).AsULong(), () => Value.Of(ulong.MaxValue).AsLong(),
            () => Value.Of(1e300).AsLong(), () => Value.Of(1e300).AsFloat(), () => Value.Of(1e300).AsULong(),
            () => Value.Of(double.NaN).AsLong(),
        };
        for (int i = 0; i < refused.Length; i++)
        {
            try
            {
                refused[i]();
                return i + 1;
            }
            catch (CyException e) when (e.Code == 3) // out of range
            {
            }
        }
        return Value.Of(ulong.MaxValue).AsULong() == ulong.MaxValue && Value.Of(1e19).AsULong() == 10000000000000000000 &&
               Value.Of(-7.9).AsInt() == -7 && float.IsInfinity(Value.Of(double.PositiveInfinity).AsFloat()) ? 0 : 100;
    }
}
