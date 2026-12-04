// Conformance: engine_object. An object owned by C++, read, written and called.
using CyBryd;

public static class Script
{
    public static long main(CyObject c)
    {
        CyRef counter = Cy.Type("Counter");
        CyRef value = Cy.Field(counter, "value");
        Cy.Set(value, c, Cy.Get(value, c).AsLong() + 1);
        Cy.Call(Cy.Method(counter, "add"), c, 10);
        return Cy.Get(Cy.Field(counter, "id"), c).AsLong();
    }
}
