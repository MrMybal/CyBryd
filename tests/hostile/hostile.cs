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

    // Catches an error of C++, then fails for a reason of its own, or passes it on.
    public static long swallow(long how)
    {
        try
        {
            Act(9);
            return 0;
        }
        catch when (how != 1)
        {
        }
        string? nothing = null;
        return nothing!.Length;
    }

    // Uses an object by the bits of its handle, in each way there is.
    public static long probe(long bits, long how)
    {
        CyRef counter = Cy.Type("Counter");
        var h = new CyObject(unchecked((ulong)bits));
        switch (how)
        {
            case 0: return Cy.Get(Cy.Field(counter, "value"), h).AsLong();
            case 1: Cy.Set(Cy.Field(counter, "value"), h, 1); return 1;
            case 2: return Cy.Call(Cy.Method(counter, "add"), h, 1).AsLong();
            case 3: return Cy.CallStatic(Cy.Method(Cy.Type("Gate"), "weigh"), Value.Of(h)).AsLong();
            case 4: return Cy.Connect(Cy.Signal(counter, "changed"), h, Late);
            default: Cy.Disconnect(Cy.Signal(counter, "changed"), h, 1); return 1;
        }
    }
}
