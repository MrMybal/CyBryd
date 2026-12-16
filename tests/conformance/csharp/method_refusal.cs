// Conformance: method_refusal. C++ methods that refuse (a failed Status or Result<T>): the call throws.
using CyBryd;

public static class Script
{
    public static long take(CyObject c, long n)
    {
        return Cy.Call(Cy.Method(Cy.Type("Counter"), "take"), c, n).AsLong();
    }

    public static long check(CyObject c, long n)
    {
        Cy.Call(Cy.Method(Cy.Type("Counter"), "check"), c, n);
        return 1;
    }
}
