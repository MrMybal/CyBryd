// Conformance: inheritance. Inherited members through the derived type.
using CyBryd;

public static class Script
{
    public static long main()
    {
        CyRef derived = Cy.Type("DerivedCounter");
        CyObject d = Cy.Construct(derived);
        Cy.Call(Cy.Method(derived, "add"), d, 4);
        return Cy.Call(Cy.Method(derived, "doubleValue"), d).AsLong();
    }
}
