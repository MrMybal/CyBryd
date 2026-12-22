// tests/HostileTests.cpp: code that runs when the script is loaded, before the test lets it succeed or fail.
using System;
using System.Runtime.CompilerServices;
using CyBryd;

public static class Script
{
    private static CyObject s_counter;

    [ModuleInitializer]
    internal static void Start()
    {
        CyRef gate = Cy.Type("Gate");
        Func<long, long> plusHundred = x => x + 100;
        Cy.CallStatic(Cy.Method(gate, "keep"), Value.Function(plusHundred));
        s_counter = Cy.Construct(Cy.Type("Counter"));
        Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), s_counter,
                   new Action<long>(value => Cy.CallStatic(Cy.Method(gate, "act"), 3)));
        Cy.CallStatic(Cy.Method(gate, "act"), 7);
    }

    public static void bump() => Cy.Call(Cy.Method(Cy.Type("Counter"), "add"), s_counter, 1);

    public static long leave() => 6;
}
