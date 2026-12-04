// Conformance: callable_invalidated. A delegate kept by C++ stops working once its script is unloaded.
using System;
using CyBryd;

public static class Script
{
    public static void arm(CyObject c)
    {
        Func<long, long> twice = x => x * 2;
        Cy.Call(Cy.Method(Cy.Type("Counter"), "store"), c, Value.Function(twice));
    }
}
