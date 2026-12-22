// tests/HostileTests.cpp: Gate.act(n) runs what the test decided (unload this script, reload it, ...).
using System;
using CyBryd;

public static class Script
{
    private static void Act(int what) => Cy.CallStatic(Cy.Method(Cy.Type("Gate"), "act"), what);

    private static void Store(CyObject c, Func<long, long> fn) =>
        Cy.Call(Cy.Method(Cy.Type("Counter"), "store"), c, Value.Function(fn));

    public static long leave()
    {
        Act(1);
        Act(2);
        return 5;
    }

    public static long leaveAndFail()
    {
        Act(1);
        Act(9); // refused
        return 5;
    }

    public static long cling(CyObject c)
    {
        Act(1);
        Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), c, new Action<long>(value => Act(3)));
        Store(c, x => x + 1);
        return Cy.Call(Cy.Method(Cy.Type("Counter"), "fire"), c).AsLong();
    }

    public static void listen(CyObject c) =>
        Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), c, new Action<long>(value =>
        {
            Act(1);
            Act(2);
        }));

    public static void lend(CyObject c) => Store(c, x =>
    {
        Act(1);
        Act(2);
        return x + 1;
    });

    private static readonly Action<long> Late = value => Act(3);

    public static long tie(CyObject c) => Cy.Connect(Cy.Signal(Cy.Type("Counter"), "changed"), c, Late);

    public static long cut(CyObject c, long id)
    {
        Cy.Disconnect(Cy.Signal(Cy.Type("Counter"), "changed"), c, id);
        return 1;
    }
}
