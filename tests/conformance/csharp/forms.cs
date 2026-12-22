// Not a conformance case: the forms of C# the compiler puts checkpoints in, or must leave alone (Instrumenter.cs).
// check() gives the number of the first one that does not do what C# says; 0: none. tests/ConformanceCSharp.cpp
using System;
using System.Collections.Generic;
using System.Linq;
using System.Linq.Expressions;
using System.Threading.Tasks;

public static class Script
{
    private static readonly List<string> Trace = new();

    // Bodies.
    private static int Arrow(int x) => x + 1;
    private static void ArrowNothing(int x) => Trace.Add($"n{x}");
    private static int ArrowThrow(int x) => throw new ArgumentException($"t{x}");
    private static long Widened(int x) => x;
    private static object Boxed(bool b) => b ? 1 : "one";
    private static (int, string name) Pair() => (1, "two");
    private static ref int First(int[] a) => ref a[0];
    private static T Same<T>(T x) where T : notnull => x;
    private static async Task<int> LaterValue(int x) => await Task.FromResult(x) + 1;
    private static async Task Later(int x) => await Task.Run(() => Trace.Add($"a{x}"));
    private static Task NotAsync() => Task.CompletedTask;
    private static async ValueTask LaterStruct() => await Task.Yield();
    private static int Default(int x = 3, params int[] more) => x + more.Length;
    private static int Counted { get; set; } = Same(4);
    private static int Read => Counted * 2;
    private static int _field;
    private static int Both { get => _field; set => _field = value + 1; }
    private static int Lazy { get { return _field; } set { _field = value; Trace.Add("set"); } }
    private static event Action? Rung;
    private static event Action Wired { add => Rung += value; remove { Rung -= value; } }

    // Types.
    private sealed class Node
    {
        public readonly List<int> Items = new() { 1, 2 };
        public Leaf[] Leaves = { new Leaf(1), new(2), };
        public Leaf Own = new(3) { Extra = 4 };
        public Func<Leaf> Make = () => new Leaf(5);
        public Leaf? Prop { get; init; } = new Leaf(6);
        public int this[int i] => Items[i];
        public int this[string s] { get => s.Length; set => Items[0] = value; }
        public Node() : this(new Leaf(7)) => Trace.Add("node");
        private Node(Leaf leaf) { Trace.Add($"leaf{leaf.Id}"); }
        public static Node operator +(Node a, int b) { a.Items.Add(b); return a; }
        public static explicit operator int(Node n) => n.Items.Count;
        public static bool operator true(Node n) => n.Items.Count > 0;
        public static bool operator false(Node n) => n.Items.Count == 0;
    }
    private class Leaf(int id) { public int Id => id; public int Extra; public virtual string Name() => $"leaf {Id}"; }
    private sealed class Twig() : Leaf(new Leaf(8).Id + 1) { public override string Name() => "twig of " + base.Name(); }
    private struct Small { public int A = Same(5), B; public Small(int b) => B = b; public readonly int Sum() => A + B; }
    private record Card(string Suit, int Rank) { public int Double => Rank * 2; public Leaf Mark { get; } = new(Rank); }
    private interface IShape { int Sides(); int Twice() => Sides() * 2; }
    private readonly record struct Square(int Side) : IShape { public int Sides() => 4; }
    private enum Way { Left, Right }

    private static IEnumerable<int> Upto(int n) { for (int i = 0; i < n; i++) yield return i; }
    private static async IAsyncEnumerable<int> UptoLater(int n) { for (int i = 0; i < n; i++) { await Task.Yield(); yield return i; } }

    private static int Loops()
    {
        int n = 0;
        for (int i = 0; i < 3; i++) n++;
        for (int i = 0, j = 5; i < j; i++, j--) { if (i == 1) continue; n++; }
        foreach (int x in new[] { 1, 2, 3 }) if (x == 2) break; else n++;
        foreach (var (a, b) in new[] { (1, 2), (3, 4) }) n += a * b;
        do n++; while (n < 10);
        while (n < 40) { while (n % 7 != 0) n++; n++; }
        while (n < 50) { n += 3; }
        return n;
    }

    private static string Jumps(int x)
    {
        string s = "";
        switch (x)
        {
            case 0: s += "0"; goto case 2;
            case 1: s += "1"; goto default;
            case 2: s += "2"; if (s.Length < 5) goto case 0; break;
            case > 10 when x % 2 == 0: s += "even"; break;
            default: s += "d"; break;
        }
        int tries = 0;
    again:
        if (++tries < 4) goto again;
        for (int i = 0; i < 3; i++)
        {
            for (int j = 0; j < 3; j++) if (i * j == 2) goto done;
        }
    done: return s + tries;
    }

    private static int Fixed(ReadOnlySpan<int> span)
    {
        int sum = 0;
        foreach (ref readonly int x in span) sum += x;
        Span<int> own = stackalloc int[4];
        for (int i = 0; i < own.Length; i++) own[i] = i;
        lock (Trace) { checked { sum += own[3]; } }
        return sum;
    }

    private static bool Assigned(object o, out int value)
    {
        while (!(o is int)) o = 5;
        if (o is int found && found > 0) { value = found; return true; }
        value = 0;
        return false;
    }

    private static int Overloaded(Action a) { a(); return 1; }
    private static int Overloaded(Func<int> f) => 10 + f();
    private static int Overloaded(Func<Task> f) { f().Wait(); return 100; }

    private static bool Throws<T>(Action a) where T : Exception { try { a(); return false; } catch (T) { return true; } }

    public static long check()
    {
        int n = 0;
        bool Bad(bool right) { ++n; return !right; }

        if (Bad(Arrow(1) == 2)) return n;
        ArrowNothing(3);
        if (Bad(Trace[^1] == "n3")) return n;
        if (Bad(Throws<ArgumentException>(() => ArrowThrow(1)))) return n;
        if (Bad(Widened(5) == 5L && Boxed(true) is 1 && Boxed(false) is "one")) return n;
        if (Bad(Pair().name == "two" && Same("x") == "x" && Default() == 3 && Default(1, 2, 3) == 3)) return n;
        int[] a = { 1, 2 };
        First(a) = 9;
        if (Bad(a[0] == 9)) return n;
        if (Bad(LaterValue(4).Result == 5)) return n;
        Later(7).Wait();
        NotAsync().Wait();
        LaterStruct().AsTask().Wait();
        if (Bad(Trace[^1] == "a7")) return n;
        Both = 4;
        if (Bad(Counted == 4 && Read == 8 && Both == 5)) return n;
        Lazy = 6;
        if (Bad(Lazy == 6 && Trace[^1] == "set")) return n;
        int rung = 0;
        Action ring = () => rung++;
        Wired += ring;
        Rung?.Invoke();
        Wired -= ring;
        if (Bad(rung == 1 && Rung == null)) return n;

        Trace.Clear();
        var node = new Node();
        if (Bad(string.Join(",", Trace) == "leaf7,node")) return n;
        if (Bad(node.Leaves[1].Id == 2 && node.Own.Extra == 4 && node.Make().Id == 5 && node.Prop!.Id == 6)) return n;
        node["abc"] = 7;
        if (Bad(node[0] == 7 && node["abc"] == 3 && (int)(node + 4) == 3)) return n;
        if (node) n++; else return ++n;
        if (Bad(new Twig().Name() == "twig of leaf 9")) return n;
        if (Bad(new Small(2).Sum() == 7)) return n;
        var card = new Card("hearts", 3) with { Rank = 4 };
        if (Bad(card.Double == 8 && card.Mark.Id == 3 && card.ToString().Contains("hearts"))) return n;
        if (Bad(((IShape)new Square(2)).Twice() == 8)) return n;

        if (Bad(Loops() == 52)) return n;
        if (Bad(Jumps(0) == "0202024")) return n;
        if (Bad(Jumps(1) == "1d4" && Jumps(12) == "even4")) return n;
        if (Bad(Fixed(new[] { 1, 2 }) == 6)) return n;
        if (Bad(Assigned("text", out int v) && v == 5)) return n;
        if (Bad(Upto(4).Sum() == 6)) return n;
        int late = 0;
        async Task Collect() { await foreach (int x in UptoLater(4)) late += x; }
        Collect().Wait();
        if (Bad(late == 6)) return n;

        // Lambdas: what they return decides the overload, and expression trees are data.
        int seen = 0;
        if (Bad(Overloaded(() => { seen++; }) == 1 && Overloaded(() => 5) == 15 && Overloaded(() => seen++) == 11)) return n;
        if (Bad(Overloaded(async () => await Task.Yield()) == 100)) return n;
        Expression<Func<int, int>> tree = x => x * 2 + 1;
        if (Bad(tree.Body is BinaryExpression && tree.Compile()(4) == 9)) return n;
        Expression<Func<IEnumerable<int>, int>> deep = xs => xs.Count(x => x > 1);
        if (Bad(deep.Compile()(new[] { 1, 2, 3 }) == 2)) return n;
        IQueryable<int> query = new[] { 1, 2, 3 }.AsQueryable().Where(x => x != 2);
        if (Bad(query.Sum() == 4)) return n;
        var natural = (int x) => x + 1;
        Func<int, Func<int, int>> curried = x => y => x * 10 + y;
        Func<int> old = delegate { return 7; };
        Func<string?> empty = () => null;
        Action<int> discard = _ => Arrow(1);
        discard(1);
        if (Bad(natural(1) == 2 && curried(3)(4) == 34 && old() == 7 && empty() == null)) return n;
        if (Bad((from x in Upto(6) where x % 2 == 0 orderby -x select x * x).First() == 16)) return n;
        if (Bad($"{Upto(5).Count(x => x > 2):D3}|{(card.Rank > 3 ? "big" : "small"),5}" == "002|  big")) return n;
        if (Bad($$"""{{Upto(3).Select(x => $"<{x}>").Aggregate((p, q) => p + q)}}""" == "<0><1><2>")) return n;
        static int Fact(int x) => x <= 1 ? 1 : x * Fact(x - 1);
        int Outer(int x) { int Inner(int y) => y + x; return Inner(1); }
        if (Bad(Fact(5) == 120 && Outer(2) == 3)) return n;
        Way way = Way.Right;
        string turn = way switch { Way.Left => "l", Way.Right when seen > 0 => "r", _ => throw new InvalidOperationException() };
        if (Bad(turn == "r")) return n;
        if (Bad(Throws<InvalidOperationException>(() => _ = (Way)5 switch { Way.Left => 1, _ => throw new InvalidOperationException() }))) return n;
#pragma warning disable CS0162
        while (true) { if (seen > 1) break; seen++; }
        if (true) goto end; else return ++n;
    end:
        return 0;
    }

    // One line, for the column of the error.
    public static int fail(int x) { int y = 0; while (true) { if (y == x) throw new InvalidOperationException("here"); y++; } }
    public static int failArrow(int[] x) => x.Select(i => i + 1).Where(i => i > 0).Sum() + new int[1].First(i => i > 5);
}
