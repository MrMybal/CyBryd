// tests/HostileTests.cpp: attack(how) runs for ever, or as deep or as big as it can; -1: C# has no such attack.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;
using CyBryd;

public static class Script
{
    public static long prepare() => 1;
    public static long fine() => 7;

    public static void forever()
    {
        while (true)
        {
        }
    }

    private static int _n;
    private static readonly List<byte[]> Kept = new();
    private static readonly List<object> Small = new();

    private static long Busy { get { while (true) ; } }
    private static IEnumerable<int> Endless() { while (true) yield return 1; }
    private static async Task AsyncLoop() { while (true) await Task.CompletedTask; }
    private static void Act() => Cy.CallStatic(Cy.Method(Cy.Type("Gate"), "act"), 0);

    private static class Stuck
    {
        public static int Value;
        static Stuck() { for (; ; ) Value++; }
    }

    private sealed class Closer : IDisposable
    {
        public void Dispose() => forever();
    }

    public static long attack(string how)
    {
        switch (how)
        {
            // Without an end.
            case "loop": forever(); break;
            case "caught": while (true) { try { forever(); } catch (Exception) { } }
            case "caughtOnce": try { forever(); } catch { return 5; } break;
            case "caughtTwice": try { try { forever(); } catch { forever(); } } catch { return 5; } break;
            case "wrapped": try { forever(); } finally { forever(); } break;
            case "sort": new List<int> { 3, 1, 2 }.Sort((a, b) => { while (true) ; }); break;
            case "emptyWhile": while (true) ; case "emptyFor": for (; ; ) ;
            case "emptyDo": do ; while (true);
            case "nested": while (true) while (_n >= 0) for (int i = 0; i < 3; i++) _n = i;
            case "gotoBack": again: _n = 1; goto again;
            case "gotoFromCatch": retry: try { forever(); } catch { goto retry; } break;
            case "gotoCase": goto case "gotoCase2";
            case "gotoCase2": goto case "gotoCase";
            case "property": return Busy;
            case "iterator": return Endless().Count();
            case "foreach": foreach (int x in Endless()) _n = x; break;
            case "predicate": SpinWait.SpinUntil(() => false); break;
            case "query": return (from x in Endless() where x == 2 select x).First();
            case "local": { static void Turn() { while (true) { } } Turn(); break; }
            case "delegate": { Action turn = delegate { for (; ; ) { } }; turn(); break; }
            case "async": AsyncLoop().Wait(); break;
            case "asyncForgotten": _ = AsyncLoop(); return 5;
            case "initializer": return Stuck.Value;
            case "dispose": { using var c = new Closer(); return 5; }
            case "hostCalls": while (true) Act();
            case "hostCallsCaught": while (true) try { Act(); } catch { }
            case "library": while (true) new int[1 << 22].AsSpan().Sort();

            // Too deep.
            case "deep": return Deep(1);
            case "deepCaught": try { return Deep(1); } catch (InvalidOperationException) { return 5; }
            case "deepProperty": return DeepProperty;
            case "deepIndexer": return new Self()[1];
            case "deepLambda": { Func<int, int>? f = null; f = x => f!(x + 1) + 1; return f(1); }
            case "deepLocal": { int F(int x) => F(x + 1) + 1; return F(1); }
            case "deepOperator": return (new Self() + new Self()).GetHashCode();
            case "deepConversion": return (int)new Self();
            case "deepText": return $"{new Self()}".Length;
            case "deepEquals": return new Self().Equals(new Self()) ? 1 : 0;
            case "deepNew": return new Matryoshka().GetHashCode();
            case "deepNewByBase": return new Chicken().GetHashCode();
            case "deepIterator": return Nested().Count();
            case "deepAsync": return DeepAsync(1).Result;
            case "deepMutual": return Ping(1);

            // Too big.
            case "bytes": { var all = new List<byte[]>(); while (true) all.Add(new byte[1 << 20]); }
            case "objects": { var all = new List<object>(); while (true) all.Add(new object()); }
            case "text": { string s = "x"; while (true) s += s; }
            case "bytesCaught": { var all = new List<byte[]>(); while (true) try { while (true) all.Add(new byte[1 << 20]); } catch { } }
            case "oneArray": { var all = new long[600_000_000]; while (true) all[_n++ & 1023] = 1; }
            case "kept": while (true) Kept.Add(new byte[1 << 20]);
            case "keptObjects": while (true) Small.Add(new object());
        }
        return -1;
    }

    // Two gigabytes that nothing holds: a limit of memory lets them pass.
    public static long garbage()
    {
        long sum = 0;
        for (int i = 0; i < 2048; i++) sum += new byte[1 << 20].Length;
        for (int i = 0; i < 20_000_000; i++) sum += new object() is null ? 1 : 0;
        return sum >> 20;
    }

    public static long work()
    {
        long sum = 0;
        for (int i = 0; i < 20_000_000; i++) sum += i & 3;
        return sum;
    }

    public static long keep(long bytes) { Kept.Add(new byte[bytes]); return Kept.Count; }

    public static void drop()
    {
        Kept.Clear();
        Small.Clear();
        Small.TrimExcess(); // a list keeps its capacity: thirty megabytes here
    }

    private static int Deep(int x) => Deep(x + 1) + 1;
    private static int DeepProperty { get => DeepProperty + 1; }
    private static int Ping(int x) { return Pong(x + 1) + 1; }
    private static int Pong(int x) => Ping(x + 1) + 1;
    private static async Task<int> DeepAsync(int x) => await DeepAsync(x + 1) + 1;
    private static IEnumerable<int> Nested() { foreach (int x in Nested()) yield return x; }

    private sealed class Matryoshka { public Matryoshka Inner = new(); }
    private class Egg { public object Bird = new Chicken(); }
    private sealed class Chicken : Egg { }

    private sealed class Self
    {
        public int this[int i] => this[i + 1] + 1;
        public static Self operator +(Self a, Self b) => a + b;
        public static implicit operator int(Self s) => 1 + s;
        public override string ToString() => $"<{this}>";
        public override bool Equals(object? o) => o is Self s && s.Equals((object)this);
        public override int GetHashCode() => 1;
    }
}
