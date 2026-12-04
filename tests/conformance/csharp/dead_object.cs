// Conformance: dead_object. A kept handle whose object died: the next use throws.
using CyBryd;

public static class Script
{
    private static CyObject s_kept;

    public static void keep(CyObject c) => s_kept = c;

    public static long poke() => Cy.Get(Cy.Field(Cy.Type("Counter"), "value"), s_kept).AsLong();
}
