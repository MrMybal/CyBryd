// tests/HostileTests.cpp: misuse(n) gives the standard library and the bridge arguments they cannot use. Each call may
// fail, none may take the host down. -1 once there are no more.
using System;
using System.Globalization;
using CyBryd;

public static class Script
{
    private static readonly Action[] Calls =
    {
        () => DateTime.UtcNow.ToString("%"),
        () => DateTime.UtcNow.ToString("%\u0001"),
        () => DateTime.UtcNow.ToString("'"),
        () => DateTime.UtcNow.ToString("\\"),
        () => DateTime.UtcNow.ToString("%é"),
        () => DateTime.ParseExact("x", "", CultureInfo.InvariantCulture),
        () => new DateTime(long.MaxValue).ToString("F"),
        () => new DateTime(10000, 13, 32).ToString("F"),
        () => DateTimeOffset.FromUnixTimeSeconds(long.MinValue).ToString("O"),
        () => TimeSpan.FromSeconds(double.NaN).ToString("%"),
        () => string.Format("{9}", 1),
        () => string.Format("{0,-2147483648}", 1),
        () => 1.5.ToString("F9999999999"),
        () => new string('x', -1).ToString(),
        () => "text".Substring(int.MinValue, int.MaxValue),
        () => _ = new int[int.Parse("-1")],
        () => int.Parse("99999999999"),
        () => Convert.ToChar(-1).ToString(),
        () => checked((int)long.Parse("9999999999")).ToString(),
        () => Cy.Type(""),
        () => Cy.Type(new string('x', 1000000)),
        () => Cy.Type("a\0b"),
        () => Cy.Type(null!),
        () => Cy.Method(default, "add"),
        () => Cy.Method(Cy.Type("Counter"), null!),
        () => Cy.Field(Cy.Type("Counter"), "add"),
        () => Cy.Call(default, default),
        () => Cy.Call(Cy.Method(Cy.Type("Counter"), "add"), default, 1),
        () => Cy.CallStatic(Cy.Method(Cy.Type("Counter"), "add"), 1),
        () => Cy.CallStatic(Cy.Method(Cy.Type("Math"), "add"), new Value[1000]),
        () => Cy.Get(Cy.Method(Cy.Type("Counter"), "add"), default),
        () => Cy.Set(default, default, 1),
        () => Cy.Connect(default, default, new Action<long>(value => { })),
        () => Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), default, null!),
        () => Cy.Disconnect(default, default, -1),
        () => Cy.Construct(Cy.Type("Math")),
        () => Cy.Construct(default),
    };

    public static long misuse(long n)
    {
        if (n >= Calls.Length)
        {
            return -1;
        }
        Calls[n]();
        return 1;
    }

    public static long fine() => 7;
}
