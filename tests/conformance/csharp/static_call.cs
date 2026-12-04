// Conformance: static_call. Static methods through the dynamic API.
using CyBryd;

public static class Script
{
    public static long main() => Cy.CallStatic(Cy.Method(Cy.Type("Math"), "add"), 40, 2).AsLong();

    public static float lerp() => Cy.CallStatic(Cy.Method(Cy.Type("Math"), "lerp"), 0.0, 10.0, 0.5).AsFloat();
}
