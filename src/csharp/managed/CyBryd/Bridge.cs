// CyBryd - csharp/managed/CyBryd/Bridge.cs
// The managed half of the C# runtime: the entry points C++ calls (load, unload, invoke, dispatch, compile), the
// loaded scripts and their exports, and the functions scripts hand to C++.
//
// Each script is one assembly in its own collectible AssemblyLoadContext; CyBryd.dll itself lives in the default
// context, so every script sees the same CyBryd types. Unloading a script drops its context: C++ has already
// released what the script held (objects, connections, callables) by then.
//
// The bridge runs on the thread of the host's call: a script is "current" while C++ runs one of its exports or
// functions, and the host functions (Cy.*) act on that script. Its limits hold through the checkpoints its compiler
// put in it (Budget.cs). Scripts are trusted code all the same (all of .NET is theirs): run third-party code in the
// Wasm runtime instead.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

[assembly: InternalsVisibleTo("CyBryd.Compiler")]

namespace CyBryd.Hosting;

/// <summary>One loaded script: its context, assembly, exports and the functions it gave to C++.</summary>
internal sealed class ScriptInstance
{
    public int Id;
    public string Path = string.Empty;
    public AssemblyLoadContext? Context;
    public Assembly? Assembly;
    public readonly Dictionary<string, MethodInfo> Exports = new(StringComparer.Ordinal);
    public readonly List<Delegate?> Functions = new();
    public readonly List<int> FunctionRefs = new();
    public readonly Dictionary<Delegate, long> FunctionIds = new(ReferenceEqualityComparer.Instance);
    public readonly Meter Meter;
    /// <summary>Where the compiler put its checkpoints (Instrumented.Columns), read for the first error.</summary>
    public Instrumented? Checkpoints;

    public ScriptInstance() => Meter = new Meter(this);

    /// <summary>Parameters of the methods called so far (reflection allocates them on every query).</summary>
    public readonly Dictionary<MethodInfo, ParameterInfo[]> Signatures = new();
    /// <summary>The Invoke method of each delegate type called so far.</summary>
    public readonly Dictionary<Type, MethodInfo> InvokeMethods = new();

    public ParameterInfo[] ParametersOf(MethodInfo method)
    {
        lock (Signatures)
        {
            if (!Signatures.TryGetValue(method, out ParameterInfo[]? parameters))
            {
                parameters = method.GetParameters();
                Signatures.Add(method, parameters);
            }
            return parameters;
        }
    }

    public MethodInfo InvokeOf(Delegate fn)
    {
        lock (InvokeMethods)
        {
            Type type = fn.GetType();
            if (!InvokeMethods.TryGetValue(type, out MethodInfo? invoke))
            {
                invoke = type.GetMethod("Invoke")!;
                InvokeMethods.Add(type, invoke);
            }
            return invoke;
        }
    }
}

internal sealed class ScriptLoadContext : AssemblyLoadContext
{
    private static readonly Assembly Sdk = typeof(Cy).Assembly;

    public ScriptLoadContext(string name, bool collectible) : base(name, collectible)
    {
    }

    protected override Assembly? Load(AssemblyName name) =>
        string.Equals(name.Name, Sdk.GetName().Name, StringComparison.Ordinal) ? Sdk : null;
}

/// <summary>A compiler message (Roslyn diagnostic) as the compiler backend gives it.</summary>
internal readonly record struct CompileMessage(int Severity, string Message, int Line, int Column, int EndLine,
                                               int EndColumn, string Code);

/// <summary>The C# compiler (CyBryd.Compiler.dll over Roslyn), loaded on first use. Desktop and editor only.</summary>
internal interface ICompilerBackend
{
    byte[]? Compile(string path, string source, IReadOnlyList<string> references, bool debugInfo,
                    List<CompileMessage> messages);
}

/// <summary>The mark of an assembly with checkpoints, a resource of it: where its text was added to, for the columns of
/// the errors (the compiler adds no line). Four numbers per place: line, column in the compiled text, characters
/// added, characters removed.</summary>
internal sealed class Instrumented
{
    public const string Resource = "cybryd.checkpoints";

    private readonly int[] _places;

    private Instrumented(int[] places) => _places = places;

    public static bool Marks(Assembly assembly) => assembly.GetManifestResourceInfo(Resource) != null;

    public static byte[] Write(List<int> places) => MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(places)).ToArray();

    public static Instrumented Read(Assembly assembly)
    {
        using Stream? stream = assembly.GetManifestResourceStream(Resource);
        byte[] bytes = new byte[stream?.Length ?? 0];
        stream?.ReadExactly(bytes);
        return new Instrumented(MemoryMarshal.Cast<byte, int>(bytes).ToArray());
    }

    /// <summary>The column in the script's own text.</summary>
    public int Column(int line, int column)
    {
        int shift = 0;
        for (int i = 0; i + 3 < _places.Length; i += 4)
        {
            if (_places[i] != line || column < _places[i + 1])
            {
                continue;
            }
            if (column < _places[i + 1] + _places[i + 2])
            {
                return _places[i + 1] - shift;
            }
            shift += _places[i + 2] - _places[i + 3];
        }
        return column - shift;
    }
}

internal static unsafe class Bridge
{
    internal static HostApi Host;

    private static readonly object Gate = new();
    private static readonly Dictionary<int, ScriptInstance> Scripts = new();
    private static int _nextId;
    private static bool _collectible = true;
    private static readonly Dictionary<string, string> Config = new(StringComparer.Ordinal);
    private static ICompilerBackend? _compiler;
    private static string? _compilerError;
    private static string[]? _references;

    [ThreadStatic] private static ScriptInstance? t_current;

    // --- Bootstrap ------------------------------------------------------------------------------------------------

    /// <summary>CoreCLR: called once through hostfxr. Copies the host table and fills the bridge table.</summary>
    [UnmanagedCallersOnly]
    public static int Initialize(HostApi* host, ManagedApi* api, byte* config, int configLength)
    {
        try
        {
            return InitializeCore(host, api, config, configLength);
        }
        catch
        {
            return Codes.Internal;
        }
    }

    /// <summary>Mono: the same, called with mono_runtime_invoke (pointers as IntPtr).</summary>
    public static int InitializeMono(IntPtr host, IntPtr api, IntPtr config, int configLength) =>
        InitializeCore((HostApi*)host, (ManagedApi*)api, (byte*)config, configLength);

    private static int InitializeCore(HostApi* host, ManagedApi* api, byte* config, int configLength)
    {
        if (host == null || api == null || host->Version != HostApi.CurrentVersion || host->Size < sizeof(HostApi) ||
            api->Size < sizeof(ManagedApi))
        {
            return Codes.InvalidArgument;
        }
        Host = *host;
        string text = configLength > 0 ? Encoding.UTF8.GetString(config, configLength) : string.Empty;
        foreach (string line in text.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            int eq = line.IndexOf('=');
            if (eq > 0)
            {
                Config[line[..eq].Trim()] = line[(eq + 1)..].Trim();
            }
        }
        _collectible = !Config.TryGetValue("collectible", out string? c) || c != "0";
        api->Version = ManagedApi.CurrentVersion;
        api->Load = &Load;
        api->Unload = &Unload;
        api->Invoke = &Invoke;
        api->Dispatch = &Dispatch;
        api->ReleaseFunction = &ReleaseFunction;
        api->Compile = &Compile;
        api->HasExport = &HasExport;
        return Codes.Ok;
    }

    // --- Entry points ---------------------------------------------------------------------------------------------

    [UnmanagedCallersOnly]
    private static int Load(void* sink, byte* path, int pathLength, byte* bytes, int length, int isSource,
                            CallLimits* limits, int* outId)
    {
        string where = Utf8(path, pathLength);
        try
        {
            byte[] image;
            if (isSource != 0)
            {
                string source = Utf8(bytes, length);
                var messages = new List<CompileMessage>();
                long suspended = Meter.Suspend(); // a script may have asked for this load
                byte[]? compiled;
                int status;
                try
                {
                    compiled = CompileSource(where, source, true, messages, out status);
                }
                finally
                {
                    Meter.Continue(suspended);
                }
                foreach (CompileMessage m in messages)
                {
                    Diagnostic(sink, m);
                }
                if (status != Codes.Ok)
                {
                    return status;
                }
                if (compiled == null)
                {
                    return Codes.InvalidData;
                }
                image = compiled;
            }
            else
            {
                image = new ReadOnlySpan<byte>(bytes, length).ToArray();
            }
            return LoadImage(sink, where, image, *limits, outId);
        }
        catch (Exception e)
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Error, e.Message, 0, 0, 0, 0, "csharp:load"));
            return Codes.Internal;
        }
    }

    private static int LoadImage(void* sink, string path, byte[] image, in CallLimits limits, int* outId)
    {
        var script = new ScriptInstance { Path = path };
        lock (Gate)
        {
            script.Id = ++_nextId;
        }
        string name = $"cybryd:{script.Id}:{System.IO.Path.GetFileName(path)}";
        try
        {
            script.Context = new ScriptLoadContext(name, _collectible);
        }
        catch (NotSupportedException)
        {
            _collectible = false; // runtimes without collectible contexts (some Mono builds)
            script.Context = new ScriptLoadContext(name, false);
        }
        try
        {
            script.Assembly = script.Context.LoadFromStream(new MemoryStream(image, false));
        }
        catch (BadImageFormatException e)
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Error, "not a .NET assembly: " + e.Message, 0, 0, 0, 0,
                                                "csharp:image"));
            Drop(script);
            return Codes.InvalidData;
        }
        catch (FileLoadException e)
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Error, e.Message, 0, 0, 0, 0, "csharp:image"));
            Drop(script);
            return Codes.InvalidData;
        }
        if (!FindExports(sink, script))
        {
            Drop(script);
            return Codes.InvalidData;
        }
        if (!Instrumented.Marks(script.Assembly))
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Warning,
                "this assembly was not compiled by CyBryd: its limits hold only where it calls C++ (compile it with " +
                "cybrydc)", 0, 0, 0, 0, "csharp:checkpoints"));
        }
        lock (Gate)
        {
            Scripts.Add(script.Id, script);
        }
        // Module initializers run now, as the script (they may call the host).
        int code = Run(script, null, null, null, 0, limits);
        if (code != Codes.Ok)
        {
            lock (Gate)
            {
                Scripts.Remove(script.Id);
            }
            Drop(script);
            return code;
        }
        *outId = script.Id;
        return Codes.Ok;
    }


    /// <summary>Exports: the public static methods of the script's public types (CyExport renames one, CyHidden
    /// leaves out a method or a whole type). Two methods with one export name refuse the script.</summary>
    private static bool FindExports(void* sink, ScriptInstance script)
    {
        bool ok = true;
        Type[] types;
        try
        {
            types = script.Assembly!.GetExportedTypes();
        }
        catch (Exception e)
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Error, e.Message, 0, 0, 0, 0, "csharp:image"));
            return false;
        }
        foreach (Type type in types)
        {
            if (type.IsGenericTypeDefinition || type.GetCustomAttribute<CyHiddenAttribute>() != null)
            {
                continue;
            }
            foreach (MethodInfo m in type.GetMethods(BindingFlags.Public | BindingFlags.Static | BindingFlags.DeclaredOnly))
            {
                if (m.IsSpecialName || m.IsGenericMethodDefinition || m.GetCustomAttribute<CyHiddenAttribute>() != null)
                {
                    continue;
                }
                string export = m.GetCustomAttribute<CyExportAttribute>()?.Name ?? m.Name;
                if (script.Exports.TryGetValue(export, out MethodInfo? other))
                {
                    Diagnostic(sink, new CompileMessage((int)Severity.Error,
                        $"export '{export}' is defined twice ({other.DeclaringType?.FullName}.{other.Name} and " +
                        $"{type.FullName}.{m.Name}): rename one with [CyExport] or hide it with [CyHidden]",
                        0, 0, 0, 0, "csharp:export"));
                    ok = false;
                    continue;
                }
                script.Exports.Add(export, m);
            }
        }
        return ok;
    }

    [UnmanagedCallersOnly]
    private static int Unload(int scriptId)
    {
        ScriptInstance? script;
        lock (Gate)
        {
            if (!Scripts.Remove(scriptId, out script))
            {
                return Codes.NotFound;
            }
        }
        Drop(script);
        return Codes.Ok;
    }

    private static void Drop(ScriptInstance script)
    {
        lock (script.Functions)
        {
            script.Functions.Clear();
            script.FunctionRefs.Clear();
            script.FunctionIds.Clear();
        }
        script.Exports.Clear();
        lock (script.Signatures)
        {
            script.Signatures.Clear();
        }
        lock (script.InvokeMethods)
        {
            script.InvokeMethods.Clear();
        }
        script.Assembly = null;
        AssemblyLoadContext? context = script.Context;
        script.Context = null;
        if (context is { IsCollectible: true })
        {
            context.Unload();
        }
    }

    [UnmanagedCallersOnly]
    private static int HasExport(int scriptId, byte* name, int nameLength)
    {
        ScriptInstance? script = Find(scriptId);
        return script != null && script.Exports.ContainsKey(Utf8(name, nameLength)) ? 1 : 0;
    }

    [UnmanagedCallersOnly]
    private static int Invoke(int scriptId, byte* name, int nameLength, NativeValue* args, int argc, CallLimits* limits)
    {
        ScriptInstance? script = Find(scriptId);
        if (script == null)
        {
            return Codes.NotFound;
        }
        string export = Utf8(name, nameLength);
        if (!script.Exports.TryGetValue(export, out MethodInfo? method))
        {
            return Codes.NotFound;
        }
        return Run(script, method, null, args, argc, *limits);
    }

    [UnmanagedCallersOnly]
    private static int Dispatch(int scriptId, long fn, NativeValue* args, int argc, CallLimits* limits)
    {
        ScriptInstance? script = Find(scriptId);
        if (script == null)
        {
            return Codes.InvalidState;
        }
        Delegate? target;
        lock (script.Functions)
        {
            target = fn > 0 && fn <= script.Functions.Count ? script.Functions[(int)fn - 1] : null;
        }
        if (target == null)
        {
            return Codes.InvalidState;
        }
        return Run(script, script.InvokeOf(target), target, args, argc, *limits);
    }

    [UnmanagedCallersOnly]
    private static void ReleaseFunction(int scriptId, long fn)
    {
        ScriptInstance? script = Find(scriptId);
        if (script == null)
        {
            return;
        }
        lock (script.Functions)
        {
            int index = (int)fn - 1;
            if (index < 0 || index >= script.Functions.Count || script.Functions[index] == null)
            {
                return;
            }
            if (--script.FunctionRefs[index] == 0)
            {
                script.FunctionIds.Remove(script.Functions[index]!);
                script.Functions[index] = null;
            }
        }
    }

    [UnmanagedCallersOnly]
    private static int Compile(void* sink, byte* path, int pathLength, byte* source, int sourceLength, int debugInfo)
    {
        long suspended = Meter.Suspend();
        try
        {
            var messages = new List<CompileMessage>();
            byte[]? image = CompileSource(Utf8(path, pathLength), Utf8(source, sourceLength), debugInfo != 0, messages,
                                          out int status);
            foreach (CompileMessage m in messages)
            {
                Diagnostic(sink, m);
            }
            if (status == Codes.Unavailable)
            {
                return status;
            }
            if (image != null) // null: errors, in the diagnostics
            {
                fixed (byte* p = image)
                {
                    Host.Emit(sink, p, image.Length);
                }
            }
            return Codes.Ok;
        }
        catch (Exception e)
        {
            Diagnostic(sink, new CompileMessage((int)Severity.Error, e.Message, 0, 0, 0, 0, "csharp:compiler"));
            return Codes.Internal;
        }
        finally
        {
            Meter.Continue(suspended);
        }
    }

    // --- Calls into scripts ---------------------------------------------------------------------------------------

    /// <summary>Runs an export (target null), a script function or the module initializers (method null) of a script on
    /// this thread, under its limits; gives the error code of what stopped it.</summary>
    private static int Run(ScriptInstance script, MethodInfo? method, Delegate? target, NativeValue* args, int argc,
                           in CallLimits limits)
    {
        ScriptInstance? previous = t_current;
        t_current = script;
        int code = Codes.Ok;
        if (script.Meter.Enter(limits, out Meter? outer))
        {
            try
            {
                if (method != null)
                {
                    Call(script, method, target, args, argc);
                }
                else
                {
                    RuntimeHelpers.RunModuleConstructor(script.Assembly!.ManifestModule.ModuleHandle);
                }
            }
            catch (Exception e)
            {
                code = Fail(script, e);
            }
        }
        code = script.Meter.Leave(outer, code); // the limit it went over, whatever it did of the exception
        t_current = previous;
        return code;
    }

    /// <summary>With the host's arguments; the result goes back through HostApi.SetResult.</summary>

    private static void Call(ScriptInstance script, MethodInfo method, Delegate? target, NativeValue* args, int argc)
    {
        ParameterInfo[] parameters = script.ParametersOf(method);
        // A listener may ignore trailing arguments (a signal's payload); an export may not.
        int count = target != null ? Math.Min(argc, parameters.Length) : argc;
        if (count > parameters.Length)
        {
            throw new CyException(Codes.InvalidArgument,
                $"{method.Name} takes {parameters.Length} argument(s), {argc} given");
        }
        object?[] values = new object?[parameters.Length];
        for (int i = 0; i < parameters.Length; ++i)
        {
            if (i < count)
            {
                values[i] = ValueMarshaller.ToParameter(ValueMarshaller.FromNative(args[i]), parameters[i].ParameterType);
            }
            else if (parameters[i].HasDefaultValue)
            {
                values[i] = parameters[i].DefaultValue;
            }
            else
            {
                throw new CyException(Codes.InvalidArgument,
                    $"{method.Name} takes {parameters.Length} argument(s), {argc} given");
            }
        }
        object? result = method.Invoke(target, BindingFlags.DoNotWrapExceptions, null, values, null);
        if (method.ReturnType != typeof(void) && !script.Meter.Stopped)
        {
            using var marshal = new ValueMarshaller(1);
            NativeValue native = marshal.ToNative(ValueMarshaller.FromResult(result));
            Cy.Check(Host.SetResult(&native));
        }
    }

    /// <summary>Reports an exception that left a script and gives the error code of the failed call.</summary>
    private static int Fail(ScriptInstance script, Exception e)
    {
        if (script.Meter.Stopped)
        {
            return Codes.Internal; // whatever it became on its way out: the limit is what the host gets (Meter.Leave)
        }
        // What failed, not the wrapper .NET puts around it (an exception in an initializer is one of the script's too).
        while (e is TargetInvocationException or TypeInitializationException or AggregateException { InnerExceptions.Count: 1 } &&
               e.InnerException is Exception inner)
        {
            e = inner;
        }
        if (e is InsufficientExecutionStackException)
        {
            e = new CyLimit(LimitKind.Depth); // .NET found it before the script
        }
        switch (e)
        {
            case CyLimit limit:
                // A recursion, that no script caught, or the initializer of a class that went over a limit in another call.
                Report(Severity.Error, limit.Message, "csharp:limit", e, script);
                Host.Limit((int)limit.Kind);
                return limit.Code;
            case CyFailure:
                return Codes.Cancelled; // Cy.Fail already reported its message
            case CyException cy:
                Report(Severity.Error, cy.Message, "csharp:runtime", e, script);
                return cy.Code;
            default:
                Report(Severity.Error, $"{e.GetType().FullName}: {e.Message}", "csharp:exception", e, script);
                return e is OutOfMemoryException ? Codes.OutOfMemory : Codes.Internal;
        }
    }

    // --- Services of the Cy API -------------------------------------------------------------------------------

    /// <summary>The number of a script function given to C++ (its slot in the current script's table, counted:
    /// C++ releases each callable it made through ReleaseFunction).</summary>
    internal static long RegisterFunction(Delegate fn)
    {
        ArgumentNullException.ThrowIfNull(fn);
        ScriptInstance script = t_current ??
            throw new CyException(Codes.InvalidState, "No script is running on this thread");
        lock (script.Functions)
        {
            if (script.FunctionIds.TryGetValue(fn, out long id))
            {
                ++script.FunctionRefs[(int)id - 1];
                return id;
            }
            int free = script.Functions.IndexOf(null);
            if (free < 0)
            {
                script.Functions.Add(fn);
                script.FunctionRefs.Add(1);
                free = script.Functions.Count - 1;
            }
            else
            {
                script.Functions[free] = fn;
                script.FunctionRefs[free] = 1;
            }
            script.FunctionIds[fn] = free + 1;
            return free + 1;
        }
    }

    internal static void Report(Severity severity, string message, string code, Exception e, ScriptInstance script) =>
        Report(severity, message, code, new StackTrace(e, true), script);

    internal static void Report(Severity severity, string message, string code, StackTrace? trace = null,
                                ScriptInstance? script = null)
    {
        int line = 0;
        int column = 0;
        if (trace != null && script?.Assembly is Assembly assembly)
        {
            foreach (StackFrame frame in trace.GetFrames())
            {
                if (frame.GetMethod()?.Module.Assembly == assembly && frame.GetFileLineNumber() > 0)
                {
                    script.Checkpoints ??= Instrumented.Read(assembly);
                    line = frame.GetFileLineNumber();
                    column = script.Checkpoints.Column(line, frame.GetFileColumnNumber());
                    break;
                }
            }
        }
        byte[] m = Encoding.UTF8.GetBytes(message);
        byte[] c = Encoding.UTF8.GetBytes(code);
        fixed (byte* pm = m)
        fixed (byte* pc = c)
        {
            Host.Log((int)severity, pm, m.Length, pc, c.Length, line, column);
        }
    }

    internal static string LastError()
    {
        byte* buffer = stackalloc byte[512];
        int length = Host.LastError(buffer, 512);
        if (length <= 512)
        {
            return Utf8(buffer, Math.Max(length, 0));
        }
        byte[] large = new byte[length];
        fixed (byte* p = large)
        {
            length = Math.Min(Host.LastError(p, large.Length), large.Length);
            return Utf8(p, length);
        }
    }

    // --- Compiler -------------------------------------------------------------------------------------------------

    private static byte[]? CompileSource(string path, string source, bool debugInfo, List<CompileMessage> messages,
                                         out int status)
    {
        ICompilerBackend? compiler = Compiler();
        if (compiler == null)
        {
            messages.Add(new CompileMessage((int)Severity.Error,
                "no C# compiler: " + (_compilerError ?? "unavailable") +
                " (load precompiled assemblies, or compile with cybrydc on a desktop with the .NET SDK)",
                0, 0, 0, 0, "csharp:compiler"));
            status = Codes.Unavailable;
            return null;
        }
        status = Codes.Ok;
        byte[]? image = compiler.Compile(path, source, References(), debugInfo, messages);
        if (image == null)
        {
            status = Codes.InvalidData;
        }
        return image;
    }

    private static ICompilerBackend? Compiler()
    {
        lock (Gate)
        {
            if (_compiler != null || _compilerError != null)
            {
                return _compiler;
            }
            try
            {
                string here = System.IO.Path.GetDirectoryName(typeof(Bridge).Assembly.Location) ?? ".";
                string assembly = System.IO.Path.Combine(here, "CyBryd.Compiler.dll");
                string? roslyn = Config.GetValueOrDefault("roslyn");
                if (string.IsNullOrEmpty(roslyn))
                {
                    roslyn = FindRoslyn();
                }
                if (!File.Exists(assembly))
                {
                    _compilerError = $"{assembly} is missing";
                }
                else if (roslyn == null || !File.Exists(System.IO.Path.Combine(roslyn, "Microsoft.CodeAnalysis.CSharp.dll")))
                {
                    _compilerError = "Roslyn (Microsoft.CodeAnalysis.CSharp.dll) not found: install the .NET SDK";
                }
                else
                {
                    var context = new CompilerLoadContext(roslyn);
                    Type? type = context.LoadFromAssemblyPath(assembly).GetType("CyBryd.Compiler.RoslynCompiler");
                    _compiler = type != null ? (ICompilerBackend?)Activator.CreateInstance(type) : null;
                    _compilerError = _compiler == null ? "CyBryd.Compiler.RoslynCompiler not found" : null;
                }
            }
            catch (Exception e)
            {
                _compilerError = e.Message;
            }
            return _compiler;
        }
    }

    /// <summary>The Roslyn of the newest .NET SDK this runtime can run (its compiler targets a .NET version at
    /// most the running one).</summary>
    private static string? FindRoslyn()
    {
        string? root = DotnetRoot();
        if (root == null || !Directory.Exists(System.IO.Path.Combine(root, "sdk")))
        {
            return null;
        }
        int major = Environment.Version.Major;
        string? best = null;
        Version? bestVersion = null;
        foreach (string sdk in Directory.GetDirectories(System.IO.Path.Combine(root, "sdk")))
        {
            string bincore = System.IO.Path.Combine(sdk, "Roslyn", "bincore");
            string config = System.IO.Path.Combine(bincore, "csc.runtimeconfig.json");
            if (!Version.TryParse(System.IO.Path.GetFileName(sdk).Split('-')[0], out Version? version) || !File.Exists(config))
            {
                continue;
            }
            string text = File.ReadAllText(config);
            int at = text.IndexOf("\"tfm\": \"net", StringComparison.Ordinal);
            if (at < 0 || !Version.TryParse(text.Substring(at + 11, text.IndexOf('"', at + 11) - at - 11), out Version? tfm) ||
                tfm.Major > major)
            {
                continue;
            }
            if (bestVersion == null || version > bestVersion)
            {
                best = bincore;
                bestVersion = version;
            }
        }
        return best;
    }

    private static string? DotnetRoot()
    {
        string? root = Config.GetValueOrDefault("dotnet_root");
        if (!string.IsNullOrEmpty(root))
        {
            return root;
        }
        // The runtime's own install: <root>/shared/Microsoft.NETCore.App/<version>/System.Private.CoreLib.dll
        string? core = System.IO.Path.GetDirectoryName(typeof(object).Assembly.Location);
        return core != null ? System.IO.Path.GetFullPath(System.IO.Path.Combine(core, "..", "..", "..")) : null;
    }

    /// <summary>The major version of .NET CyBryd.dll was built for (its TargetFramework, ".NETCoreApp,Version=v9.0").</summary>
    private static int TargetMajor()
    {
        string? framework = typeof(Bridge).Assembly
            .GetCustomAttribute<System.Runtime.Versioning.TargetFrameworkAttribute>()?.FrameworkName;
        int at = framework?.IndexOf("Version=v", StringComparison.Ordinal) ?? -1;
        if (at >= 0 && Version.TryParse(framework!.Substring(at + "Version=v".Length), out Version? v))
        {
            return v.Major;
        }
        return Environment.Version.Major;
    }

    /// <summary>What scripts compile against: the reference assemblies of the SDK for the .NET version CyBryd.dll
    /// targets when present (scripts then run on every runtime from that version, Mono on Android included), else the
    /// running runtime's assemblies.</summary>
    private static IReadOnlyList<string> References()
    {
        lock (Gate)
        {
            if (_references != null)
            {
                return _references;
            }
            var list = new List<string>();
            string? dir = Config.GetValueOrDefault("references");
            if (string.IsNullOrEmpty(dir) && DotnetRoot() is string root)
            {
                string packs = System.IO.Path.Combine(root, "packs", "Microsoft.NETCore.App.Ref");
                // The reference assemblies of the .NET version CyBryd.dll targets (that of the SDK that built it).
                int major = TargetMajor();
                Version? best = null;
                if (Directory.Exists(packs))
                {
                    foreach (string pack in Directory.GetDirectories(packs))
                    {
                        string candidate = System.IO.Path.Combine(pack, "ref", $"net{major}.0");
                        if (Version.TryParse(System.IO.Path.GetFileName(pack).Split('-')[0], out Version? v) &&
                            v.Major == major && Directory.Exists(candidate) && (best == null || v > best))
                        {
                            best = v;
                            dir = candidate;
                        }
                    }
                }
            }
            if (!string.IsNullOrEmpty(dir) && Directory.Exists(dir))
            {
                list.AddRange(Directory.GetFiles(dir, "*.dll"));
            }
            else if (AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") is string tpa)
            {
                list.AddRange(tpa.Split(System.IO.Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries));
            }
            list.Add(typeof(Cy).Assembly.Location);
            _references = list.ToArray();
            return _references;
        }
    }

    private sealed class CompilerLoadContext : AssemblyLoadContext
    {
        private readonly string _roslyn;

        public CompilerLoadContext(string roslyn) : base("cybryd:compiler", false) => _roslyn = roslyn;

        protected override Assembly? Load(AssemblyName name)
        {
            if (string.Equals(name.Name, typeof(Cy).Assembly.GetName().Name, StringComparison.Ordinal))
            {
                return typeof(Cy).Assembly;
            }
            string candidate = System.IO.Path.Combine(_roslyn, name.Name + ".dll");
            return File.Exists(candidate) ? LoadFromAssemblyPath(candidate) : null;
        }
    }

    // --- Helpers ------------------------------------------------------------------------------------------------

    private static ScriptInstance? Find(int scriptId)
    {
        lock (Gate)
        {
            return Scripts.GetValueOrDefault(scriptId);
        }
    }

    private static string Utf8(byte* p, int length) => length > 0 ? Encoding.UTF8.GetString(p, length) : string.Empty;

    private static void Diagnostic(void* sink, in CompileMessage m)
    {
        byte[] message = Encoding.UTF8.GetBytes(m.Message);
        byte[] code = Encoding.UTF8.GetBytes(m.Code);
        fixed (byte* pm = message)
        fixed (byte* pc = code)
        {
            Host.Diagnostic(sink, m.Severity, pm, message.Length, m.Line, m.Column, m.EndLine, m.EndColumn, pc,
                            code.Length);
        }
    }
}
