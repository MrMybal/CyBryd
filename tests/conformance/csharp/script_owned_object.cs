// Conformance: script_owned_object. An object made by the script dies with it.
using CyBryd;

public static class Script
{
    private static CyObject s_owned;

    public static int make()
    {
        s_owned = Cy.Construct(Cy.Type("Counter"));
        return 1;
    }
}
