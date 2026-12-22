// CyBryd - csharp/managed/CyBryd.Compiler/RoslynCompiler.cs
// C# scripts to assemblies with Roslyn, in process. Editor, desktop and build machines only: the device loads the
// assemblies (`cybrydc compile`), it never compiles. Roslyn comes from the .NET SDK (sdk/<version>/Roslyn/bincore),
// loaded by the bridge into its own context.
//
// A script is compiled twice: as it is written, for its errors, then with the checkpoints of the limits (Instrumenter)
// for the assembly.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Collections.Generic;
using System.Collections.Immutable;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using CyBryd.Hosting;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.Emit;
using Microsoft.CodeAnalysis.Text;

namespace CyBryd.Compiler;

internal sealed class RoslynCompiler : ICompilerBackend
{
    private readonly Dictionary<string, MetadataReference> _cache = new(StringComparer.OrdinalIgnoreCase);

    public byte[]? Compile(string path, string source, IReadOnlyList<string> references, bool debugInfo,
                           List<CompileMessage> messages)
    {
        var parse = new CSharpParseOptions(LanguageVersion.Latest);
        SourceText text = SourceText.From(source, Encoding.UTF8);
        SyntaxTree tree = CSharpSyntaxTree.ParseText(text, parse, path);
        string name = AssemblyName(path);
        var options = new CSharpCompilationOptions(
            OutputKind.DynamicallyLinkedLibrary,
            optimizationLevel: debugInfo ? OptimizationLevel.Debug : OptimizationLevel.Release,
            nullableContextOptions: NullableContextOptions.Enable,
            allowUnsafe: false,
            deterministic: true);
        CSharpCompilation compilation = CSharpCompilation.Create(name, new[] { tree }, Metadata(references), options);
        bool good = Tell(compilation.GetDiagnostics(), messages);
        if (!good)
        {
            return null;
        }

        var places = new List<int>();
        string instrumented = Instrumenter.Instrument(tree, compilation.GetSemanticModel(tree), places);
        SyntaxTree run = CSharpSyntaxTree.ParseText(SourceText.From(instrumented, Encoding.UTF8), parse, path);
        byte[] mark = Instrumented.Write(places);
        // The debug information names the script's own text, whose lines are the same.
        EmbeddedText[]? texts = debugInfo ? new[] { EmbeddedText.FromSource(path, text) } : null;
        byte[]? image = Emit(compilation.ReplaceSyntaxTree(tree, run), texts, out ImmutableArray<Diagnostic> problems,
                             new ResourceDescription(Instrumented.Resource, () => new MemoryStream(mark), true));
        if (image != null)
        {
            return image;
        }
        // Not expected: the script is good, so what was added to it is not.
        image = Emit(compilation, texts, out ImmutableArray<Diagnostic> own);
        if (image == null)
        {
            Tell(own, messages);
            return null;
        }
        messages.Add(new CompileMessage((int)Severity.Warning,
            "the checkpoints of the limits do not fit in this script, which will run without: " +
            problems.First(d => d.Severity == DiagnosticSeverity.Error).GetMessage(CultureInfo.InvariantCulture),
            0, 0, 0, 0, "csharp:checkpoints"));
        return image;
    }

    private static byte[]? Emit(CSharpCompilation compilation, EmbeddedText[]? texts, out ImmutableArray<Diagnostic> diagnostics,
                                params ResourceDescription[] resources)
    {
        using var image = new MemoryStream();
        var options = new EmitOptions(debugInformationFormat: DebugInformationFormat.Embedded);
        EmitResult result = compilation.Emit(image, options: options, embeddedTexts: texts, manifestResources: resources);
        diagnostics = result.Diagnostics;
        return result.Success ? image.ToArray() : null;
    }

    /// <summary>Gives the messages of the compiler; false when one is an error.</summary>
    private static bool Tell(ImmutableArray<Diagnostic> diagnostics, List<CompileMessage> messages)
    {
        bool good = true;
        foreach (Diagnostic d in diagnostics)
        {
            good &= d.Severity != DiagnosticSeverity.Error;
            if (d.Severity == DiagnosticSeverity.Hidden || (d.Severity == DiagnosticSeverity.Warning && d.WarningLevel > 4))
            {
                continue;
            }
            FileLinePositionSpan span = d.Location.GetLineSpan();
            bool located = d.Location.IsInSource;
            messages.Add(new CompileMessage(
                d.Severity switch
                {
                    DiagnosticSeverity.Error => (int)Severity.Error,
                    DiagnosticSeverity.Warning => (int)Severity.Warning,
                    _ => (int)Severity.Info,
                },
                d.GetMessage(CultureInfo.InvariantCulture),
                located ? span.StartLinePosition.Line + 1 : 0,
                located ? span.StartLinePosition.Character + 1 : 0,
                located ? span.EndLinePosition.Line + 1 : 0,
                located ? span.EndLinePosition.Character : 0,
                "csharp:" + d.Id));
        }
        return good;
    }

    private IEnumerable<MetadataReference> Metadata(IReadOnlyList<string> paths)
    {
        lock (_cache)
        {
            var list = new List<MetadataReference>(paths.Count);
            foreach (string p in paths)
            {
                if (!_cache.TryGetValue(p, out MetadataReference? r))
                {
                    try
                    {
                        r = MetadataReference.CreateFromFile(p);
                    }
                    catch (Exception)
                    {
                        continue; // native files in a runtime directory
                    }
                    _cache.Add(p, r);
                }
                list.Add(r);
            }
            return list;
        }
    }

    private static string AssemblyName(string path)
    {
        string stem = Path.GetFileNameWithoutExtension(path);
        var sb = new StringBuilder("cyscript.");
        foreach (char c in stem)
        {
            sb.Append(char.IsLetterOrDigit(c) || c == '_' ? c : '_');
        }
        return sb.ToString();
    }
}
