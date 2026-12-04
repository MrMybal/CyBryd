// Conformance: callable_roundtrip. A delegate given to C++ and called back.
using System;
using CyBryd;

public static class Script
{
    public static long main(CyObject c)
    {
        Func<long, long> plusOne = x => x + 1;
        return Cy.Call(Cy.Method(Cy.Type("Counter"), "apply"), c, Value.Function(plusOne)).AsLong();
    }
}
