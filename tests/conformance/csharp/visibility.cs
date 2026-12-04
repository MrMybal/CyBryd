// Conformance: visibility. Every probe resolves its member at run time; a member outside the profile throws.
using CyBryd;

public static class Script
{
    public static void writeId(CyObject c) => Cy.Set(Cy.Field(Cy.Type("Counter"), "id"), c, 1);

    public static long readSecret(CyObject c) => Cy.Get(Cy.Field(Cy.Type("Counter"), "secret"), c).AsLong();

    public static long callHidden(CyObject c) => Cy.Call(Cy.Method(Cy.Type("Counter"), "hiddenMethod"), c).AsLong();

    public static void callAdmin(CyObject c) => Cy.Call(Cy.Method(Cy.Type("Counter"), "adminReset"), c);

    public static long useExtra() => Cy.CallStatic(Cy.Method(Cy.Type("Extra"), "ping")).AsLong();

    public static long useUntagged()
    {
        CyRef untagged = Cy.Type("Untagged");
        CyObject u = Cy.Construct(untagged);
        return Cy.Get(Cy.Field(untagged, "x"), u).AsLong();
    }
}
