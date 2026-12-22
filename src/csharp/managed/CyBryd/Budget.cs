// CyBryd - csharp/managed/CyBryd/Budget.cs
// The limits of C# scripts. .NET stops no thread, counts the memory of no assembly and ends the process when a stack
// is full, so a script stops itself: CyBryd.Compiler puts a checkpoint in each loop, function and backward jump
// (Instrumenter.cs), and the calls into C++ (Cy) have one.
//
//   Checkpoint   what the compiled script runs: counts one down, looks at one flag and, at the start of a function, at
//                the stack that is left. Well under a nanosecond in a loop, about one per function.
//   Meter        the account of a script: what its current call from the host spent, and what the script holds.
//   Watcher      a thread that raises the flag when a call is due, for the scripts whose checkpoints are far apart
//                (a loop over calls into .NET that take long). It sleeps while no script runs.
//
// A call that went over a limit is over whatever the script does: each checkpoint fails from then on, and the host gets
// the limit even when the script caught the exception. A recursion that is too deep fails that call only, like in the
// other languages: a script may catch it and go on.
//
// Not covered: a single call into .NET that never comes back (Thread.Sleep(Infinite), a lock nobody releases), and the
// threads a script starts itself.
//
// Memory. One heap serves every script and .NET does not say whose an object is. A script is held to what can be
// proved against it: by how much the heap grew since its last reading, once collected, less everything the others
// allocated meanwhile. Garbage never counts, nor does what another script did; the slow leak of a script among others
// that allocate much may go unseen.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;

namespace CyBryd.Hosting;

/// <summary>Called by compiled scripts, never by hand: see Instrumenter.cs. No static initializer here: the compiled
/// code reads the fields without looking whether the class was initialized.</summary>
public static class Checkpoint
{
    /// <summary>Checkpoints left on this thread before its meter looks.</summary>
    [ThreadStatic] internal static int t_left;
    /// <summary>Negative while the watcher wants a script to look now.</summary>
    internal static int s_alarm;

    /// <summary>One turn of a loop, or a jump.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static void Loop()
    {
        if ((--t_left | Volatile.Read(ref s_alarm)) < 0)
        {
            Meter.Attention();
        }
    }

    /// <summary>The start of a function.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static void Enter()
    {
        Loop();
        if (!RuntimeHelpers.TryEnsureSufficientExecutionStack())
        {
            Meter.TooDeep();
        }
    }

    /// <summary>The same where only an expression fits: <c>Pass() ? expression : default</c>.</summary>
    public static bool Pass()
    {
        Enter();
        return true;
    }
}

/// <summary>The limits of a call from C++ (CSharpAbi.h, CallLimits); 0: none.</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct CallLimits
{
    public ulong TimeUs;
    public ulong Instructions;
    public ulong Memory;
}

/// <summary>What HostApi.Limit reports (CSharpAbi.h, LimitKind).</summary>
internal enum LimitKind
{
    Budget = 0, // time or checkpoints
    Memory = 1,
    Depth = 2,
}

/// <summary>Leaves a script that went over a limit.</summary>
internal sealed class CyLimit : Exception
{
    public readonly LimitKind Kind;

    public CyLimit(LimitKind kind) : base(Text(kind)) => Kind = kind;

    public int Code => CodeOf(Kind);

    public static int CodeOf(LimitKind kind) => kind switch
    {
        LimitKind.Memory => Codes.OutOfMemory,
        LimitKind.Depth => Codes.Overflow,
        _ => Codes.Timeout,
    };

    public static string Text(LimitKind kind) => kind switch
    {
        LimitKind.Memory => "script exceeded its memory limit",
        LimitKind.Depth => "script exceeded its call depth limit",
        _ => "script exceeded its execution limits",
    };
}

/// <summary>The account of one script. One thread at a time runs a script (the lock of its host).</summary>
internal sealed class Meter
{
    private const int FirstSlice = 4;     // checkpoints before the first look: small calls end before, and cost nothing
    private const int LongestSlice = 1 << 18; // a fraction of a millisecond of an empty loop
    private const long LeastRoom = 1 << 20;

    [ThreadStatic] private static Meter? t_current;
    /// <summary>Time of this thread that no script answers for: compiling, collecting.</summary>
    [ThreadStatic] private static long t_excused;

    private readonly ScriptInstance _script;

    public Meter(ScriptInstance script)
    {
        _script = script;
        _heapMark = GC.GetTotalMemory(false);
        _totalMark = GC.GetTotalAllocatedBytes(false);
    }

    // The current call from the host (nested ones share it).
    private int _depth;
    private LimitKind? _stopped;
    private long _left;          // checkpoints it may still pass, less those of the current slice
    private int _slice;          // what Checkpoint.t_left started from
    private int _pace;           // how long the next slice is to be
    private long _timeLimit;     // Stopwatch ticks, 0: none
    private long _start;
    private long _jitAtStart;
    private long _excusedAtStart;

    // The memory, since the last reading of the heap.
    private long _memoryLimit;   // bytes, 0: none
    private long _held;          // what was proved to be the script's at that reading
    private long _heapMark;      // the heap then
    private long _totalMark;     // what the process had allocated then
    private long _own;           // allocated by the script since
    private long _room;          // read the heap once _own is above
    private long _threadMark;    // what the thread had allocated when the script went on
    private long _readAt;
    private long _ceiling;       // over its limit: above this it runs no more; 0: it is not

    // --- Called by the bridge ----------------------------------------------------------------------------------------

    /// <summary>A call from the host into the script starts; false: refused, it holds too much memory.
    /// <paramref name="outer"/> is the meter to give back to <see cref="Leave"/>.</summary>
    public bool Enter(in CallLimits limits, out Meter? outer)
    {
        outer = t_current;
        outer?.Pause();
        t_current = this;
        if (_depth++ != 0)
        {
            Resume();
            return true;
        }
        _stopped = null;
        _left = limits.Instructions == 0 ? long.MaxValue : (long)Math.Min(limits.Instructions, long.MaxValue / 2);
        _timeLimit = limits.TimeUs == 0 ? 0 : (long)Math.Min(limits.TimeUs * (double)Stopwatch.Frequency / 1e6, long.MaxValue / 4);
        long memory = (long)Math.Min(limits.Memory, long.MaxValue / 4);
        if (memory != _memoryLimit)
        {
            _memoryLimit = memory;
            _room = _memoryLimit == 0 ? long.MaxValue : Math.Max(_memoryLimit - _held, _memoryLimit / 16);
        }
        _start = Stopwatch.GetTimestamp();
        _jitAtStart = JitInfo.GetCompilationTime(true).Ticks;
        _excusedAtStart = t_excused;
        _threadMark = GC.GetAllocatedBytesForCurrentThread();
        _running = true;
        _pace = FirstSlice;
        Checkpoint.t_left = _slice = (int)Math.Min(_left, _pace);
        // A script that holds too much still runs, to let go of it; but each call that fails may leave a little more.
        if (_memoryLimit != 0 && _ceiling != 0 && _held > _ceiling)
        {
            if (Stopwatch.GetElapsedTime(_readAt) > TimeSpan.FromSeconds(1))
            {
                ReadHeap();
            }
            if (_ceiling != 0 && _held > _ceiling)
            {
                Note(LimitKind.Memory);
                return false;
            }
        }
        return true;
    }

    /// <summary>The call ended with <paramref name="code"/>; gives the code of the limit it went over, if any.</summary>
    public int Leave(Meter? outer, int code)
    {
        Pause();
        if (--_depth == 0)
        {
            Watcher.Remove(this);
            if (_stopped == LimitKind.Memory)
            {
                ReadHeap(); // without what the call itself held, which goes back to .NET at once
            }
            else if (_stopped == null && _memoryLimit != 0 && TooMuch())
            {
                Note(LimitKind.Memory);
            }
        }
        if (_stopped is LimitKind kind)
        {
            code = CyLimit.CodeOf(kind);
        }
        t_current = outer;
        outer?.Resume();
        return code;
    }

    /// <summary>True once the current call went over a limit: reported, and nothing of the script runs any more.</summary>
    public bool Stopped => _stopped != null;

    /// <summary>The current thread works for the host, not for the script that called it (it compiles).</summary>
    public static long Suspend()
    {
        t_current?.Pause();
        return Stopwatch.GetTimestamp();
    }

    public static void Continue(long suspended)
    {
        t_excused += Stopwatch.GetTimestamp() - suspended;
        t_current?.Resume();
    }

    // --- Called by the checkpoints -----------------------------------------------------------------------------------

    [MethodImpl(MethodImplOptions.NoInlining)]
    internal static void Attention()
    {
        Meter? meter = t_current;
        if (meter == null)
        {
            Checkpoint.t_left = int.MaxValue; // a thread of the script's own
        }
        else if (Checkpoint.t_left < 0 || meter._raised) // else the flag is up for another thread
        {
            meter.Look();
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    internal static void TooDeep() => throw new CyLimit(LimitKind.Depth);

    private void Look()
    {
        Count();
        if (_raised)
        {
            Watcher.Lower(this);
        }
        if (_stopped is LimitKind kind)
        {
            throw new CyLimit(kind);
        }
        if (_left < 0 || (_timeLimit != 0 && Stopwatch.GetTimestamp() > Due()))
        {
            Stop(LimitKind.Budget);
        }
        _pace = Math.Min(_pace * 2, LongestSlice);
        if (_memoryLimit != 0)
        {
            long allocated = -_own;
            CountMemory();
            allocated += _own;
            if (TooMuch())
            {
                Stop(LimitKind.Memory);
            }
            if (allocated > _memoryLimit / 16)
            {
                _pace = Math.Max(1, (int)(_pace * (_memoryLimit / 16.0 / allocated))); // to stop near the limit
            }
        }
        if (_timeLimit != 0 || _memoryLimit != 0)
        {
            Volatile.Write(ref _dueAt, _timeLimit != 0 ? Due() : long.MaxValue);
            Volatile.Write(ref _loudAt, _memoryLimit != 0 ? GC.GetTotalAllocatedBytes(false) + _room - _own : long.MaxValue);
            Watcher.Add(this);
        }
        Checkpoint.t_left = _slice = (int)Math.Min(_left, _pace);
    }

    private void Stop(LimitKind kind)
    {
        Note(kind);
        throw new CyLimit(kind);
    }

    private unsafe void Note(LimitKind kind)
    {
        _stopped = kind;
        Bridge.Report(Severity.Error, CyLimit.Text(kind), "csharp:limit", new StackTrace(true), _script);
        Bridge.Host.Limit((int)kind);
    }

    private void Count()
    {
        _left -= (long)_slice - Checkpoint.t_left;
        Checkpoint.t_left = _slice = 0; // the next checkpoint looks
    }

    /// <summary>When the time of the call is over: compiling its code (the first call of everything) is not its own.</summary>
    private long Due() => _start + _timeLimit + (t_excused - _excusedAtStart) +
        (long)((JitInfo.GetCompilationTime(true).Ticks - _jitAtStart) * ((double)Stopwatch.Frequency / TimeSpan.TicksPerSecond));

    private void Pause()
    {
        Count();
        CountMemory();
        _running = false;
        if (_raised)
        {
            Watcher.Lower(this);
        }
    }

    private void Resume()
    {
        _threadMark = GC.GetAllocatedBytesForCurrentThread();
        _running = true;
        Checkpoint.t_left = _slice = 0;
    }

    // --- Memory -----------------------------------------------------------------------------------------------------

    private void CountMemory()
    {
        long now = GC.GetAllocatedBytesForCurrentThread();
        _own += now - _threadMark;
        _threadMark = now;
    }

    private long Others() => Math.Max(0, GC.GetTotalAllocatedBytes(false) - _totalMark - _own);

    /// <summary>What the script surely holds if the heap is <paramref name="heap"/>.</summary>
    private long Proved(long heap) => _held + heap - _heapMark - Others();

    /// <summary>Whether the script holds more than its limit. Cheap while it allocated less than that; then the heap
    /// as it is tells, garbage included, and only when that is too much a collection does.</summary>
    private bool TooMuch()
    {
        if (_own <= _room)
        {
            return false;
        }
        if (Proved(GC.GetTotalMemory(false)) > _memoryLimit)
        {
            long start = Stopwatch.GetTimestamp();
            GC.Collect(0, GCCollectionMode.Forced, true);
            bool over = Proved(GC.GetTotalMemory(false)) > _memoryLimit;
            t_excused += Stopwatch.GetTimestamp() - start;
            if (over)
            {
                ReadHeap();
                return _held > _memoryLimit;
            }
        }
        _room = _own + Math.Max(_memoryLimit / 8, LeastRoom);
        return false;
    }

    /// <summary>Collects, and proves what the script holds.</summary>
    private void ReadHeap()
    {
        long start = Stopwatch.GetTimestamp();
        Sentinel.Leave();
        GC.Collect(2, GCCollectionMode.Forced, true);
        if (Proved(GC.GetTotalMemory(false)) > _memoryLimit)
        {
            // Objects with a finalizer outlive the collection that finds them. Not WaitForPendingFinalizers: a
            // finalizer of a script may never end.
            Sentinel.Wait(TimeSpan.FromMilliseconds(100));
            GC.Collect(2, GCCollectionMode.Forced, true);
        }
        long heap = GC.GetTotalMemory(false);
        _held = Math.Max(0, Proved(heap));
        _heapMark = heap;
        _totalMark = GC.GetTotalAllocatedBytes(false);
        _own = 0;
        _threadMark = GC.GetAllocatedBytesForCurrentThread();
        _room = _memoryLimit == 0 ? long.MaxValue : Math.Max(_memoryLimit - _held, _memoryLimit / 16);
        _ceiling = _held <= _memoryLimit ? 0 : _ceiling != 0 ? _ceiling : _held + _memoryLimit / 4;
        _readAt = Stopwatch.GetTimestamp();
        t_excused += _readAt - start;
    }

    /// <summary>An object nobody holds, finalized after those found dead before it.</summary>
    private sealed class Sentinel
    {
        private static readonly ManualResetEventSlim Seen = new(false);

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Leave()
        {
            Seen.Reset();
            _ = new Sentinel();
        }

        public static void Wait(TimeSpan most) => Seen.Wait(most);

        ~Sentinel() => Seen.Set();
    }

    // --- The watcher ------------------------------------------------------------------------------------------------

    private volatile bool _running;
    private volatile bool _raised;
    private bool _watched;                // under the lock of the watcher
    private long _dueAt = long.MaxValue;  // look once the clock is there
    private long _loudAt = long.MaxValue; // look once the process allocated that much

    private static class Watcher
    {
        private const int IdleTurns = 64; // it stays awake a little: the scripts of a game run at every frame

        private static readonly object Gate = new();
        private static readonly List<Meter> Watched = new();
        private static bool s_started;
        private static bool s_asleep;

        public static void Add(Meter meter)
        {
            if (meter._watched)
            {
                return;
            }
            lock (Gate)
            {
                meter._watched = true;
                Watched.Add(meter);
                if (!s_started)
                {
                    s_started = true;
                    new Thread(Run) { IsBackground = true, Name = "CyBryd C# limits", Priority = ThreadPriority.AboveNormal }
                        .UnsafeStart();
                }
                else if (s_asleep)
                {
                    Monitor.Pulse(Gate);
                }
            }
        }

        public static void Remove(Meter meter)
        {
            if (!meter._watched)
            {
                return;
            }
            lock (Gate)
            {
                meter._watched = false;
                Watched.Remove(meter);
                meter._raised = false;
                SetAlarm();
            }
        }

        public static void Lower(Meter meter)
        {
            lock (Gate)
            {
                meter._raised = false;
                SetAlarm();
            }
        }

        private static void SetAlarm()
        {
            bool raised = false;
            foreach (Meter m in Watched)
            {
                raised |= m._raised;
            }
            Volatile.Write(ref Checkpoint.s_alarm, raised ? int.MinValue : 0);
        }

        private static void Run()
        {
            int idle = 0;
            while (true)
            {
                lock (Gate)
                {
                    idle = Watched.Count == 0 ? idle + 1 : 0;
                    if (idle > IdleTurns)
                    {
                        s_asleep = true;
                        while (Watched.Count == 0)
                        {
                            Monitor.Wait(Gate);
                        }
                        s_asleep = false;
                        idle = 0;
                    }
                    long now = Stopwatch.GetTimestamp();
                    long allocated = GC.GetTotalAllocatedBytes(false);
                    foreach (Meter m in Watched)
                    {
                        if (m._running && (now >= Volatile.Read(ref m._dueAt) || allocated >= Volatile.Read(ref m._loudAt)))
                        {
                            m._raised = true;
                        }
                    }
                    SetAlarm();
                }
                Thread.Sleep(1);
            }
        }
    }
}
