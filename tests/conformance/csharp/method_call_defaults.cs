// Conformance: method_call_defaults. Missing trailing arguments take their C++ defaults.
using CyBryd;

public static class Script
{
    public static long main()
    {
        CyRef counter = Cy.Type("Counter");
        CyRef add = Cy.Method(counter, "add");
        CyObject c = Cy.Construct(counter);
        Cy.Call(add, c, 5); // times defaults to 1
        return Cy.Call(add, c, 2, 3).AsLong();
    }
}
