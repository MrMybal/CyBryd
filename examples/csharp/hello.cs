// CyBryd C# example script: an export called by C++, a C++ object driven through the dynamic API, a delegate
// connected to a C++ signal. Compiled on the desktop (`cybrydc compile --runtime csharp`), loaded on any device.
using System;
using CyBryd;

public static class Hello
{
    private static long s_changes;

    /// <summary>Greets the host and counts with its Counter: returns the counter's final value.</summary>
    public static long run(CyObject counter, string who)
    {
        Cy.Log($"hello {who}, from C# on {System.Runtime.InteropServices.RuntimeInformation.FrameworkDescription}");
        CyRef type = Cy.Type("Counter");
        Cy.Connect(Cy.Signal(type, "changed"), counter, new Action<long>(_ => s_changes++));
        CyRef add = Cy.Method(type, "add");
        for (int i = 1; i <= 10; ++i)
        {
            Cy.Call(add, counter, i);
        }
        return Cy.Get(Cy.Field(type, "value"), counter).AsLong();
    }

    /// <summary>How many times the counter's `changed` signal reached the script.</summary>
    public static long changes() => s_changes;
}
