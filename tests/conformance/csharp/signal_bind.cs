// Conformance: signal_bind. A delegate connected to a signal receives its argument.
using System;
using CyBryd;

public static class Script
{
    private static long s_seen = -1;

    public static void bind(CyObject c) =>
        Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), c, new Action<long>(value => s_seen = value));

    public static long last() => s_seen;
}
