// CyBryd - tests/interop/Inventory.cs
// The C# side of the P11 acceptance test (tests/InteropTests.cpp): exports a Luau script calls through Interop,
// with objects owned by C++ or by the Luau script. Compiled at build time by cybrydc (what Android loads).
using CyBryd;

public static class Script
{
    private static CyObject s_kept;

    public static long addItem(CyObject c, long n) => Cy.Call(Cy.Method(Cy.Type("Counter"), "add"), c, n).AsLong();
    public static string greet(string who) => "hello " + who + " from C#";
    public static long keep(CyObject c) { s_kept = c; return 1; }
    public static long useKept() => Cy.Get(Cy.Field(Cy.Type("Counter"), "value"), s_kept).AsLong();
    public static long secret() => 42;
}
