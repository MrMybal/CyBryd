// CyBryd - csharp/managed/CyBryd.Compiler/Instrumenter.cs
// Puts the checkpoints of the limits (CyBryd.Hosting.Checkpoint, Budget.cs) in the text of a script that compiles:
//
//   Loop()    in the body of each loop, and before each goto (a goto case turns in circles too)
//   Enter()   at the start of each function: methods, constructors, operators, accessors, local functions, lambdas. Not
//             in an accessor or a method that only reads or writes a field: it calls nothing, and .NET inlines it.
//   Pass()    before each object of the script that a field initializer or the arguments of base(...) and this(...)
//             make: they run before the constructor's own body
//
// An expression body becomes a block. Everything goes on the line it was on, so the lines of the errors stay true; what
// moved in its line is written down for the columns (CyBryd.Hosting.Instrumented). Expression trees stay as they are:
// they are data, and cannot hold a block. What the compiler writes itself (the ToString of a record) has no checkpoint.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace CyBryd.Compiler;

internal sealed class Instrumenter : CSharpSyntaxWalker
{
    private const string Loop = "global::CyBryd.Hosting.Checkpoint.Loop();";
    private const string Enter = "global::CyBryd.Hosting.Checkpoint.Enter();";
    private const string Pass = "(global::CyBryd.Hosting.Checkpoint.Pass()?";

    private readonly record struct Change(int Position, string Text, int Removed);

    private readonly SemanticModel _model;
    private readonly List<Change> _changes = new();
    private bool _beforeBody; // in a field initializer, or the arguments of a constructor initializer

    private Instrumenter(SemanticModel model) => _model = model;

    /// <summary>The text of <paramref name="tree"/> with its checkpoints; <paramref name="places"/>: where it changed
    /// (Instrumented).</summary>
    public static string Instrument(SyntaxTree tree, SemanticModel model, List<int> places)
    {
        var walker = new Instrumenter(model);
        walker.Visit(tree.GetRoot());
        string source = tree.GetText().ToString();
        var text = new StringBuilder(source.Length + walker._changes.Count * 64);
        int copied = 0;
        int line = -1;
        int shift = 0;
        // At one position: in the order they were made, what closes a node before what opens the next.
        foreach (Change c in walker._changes.OrderBy(c => c.Position))
        {
            text.Append(source, copied, c.Position - copied).Append(c.Text);
            copied = c.Position + c.Removed;
            var at = tree.GetMappedLineSpan(new Microsoft.CodeAnalysis.Text.TextSpan(c.Position, 0)).StartLinePosition;
            if (at.Line != line)
            {
                line = at.Line;
                shift = 0;
            }
            places.AddRange(new[] { line + 1, at.Character + shift + 1, c.Text.Length, c.Removed });
            shift += c.Text.Length - c.Removed;
        }
        return text.Append(source, copied, source.Length - copied).ToString();
    }

    private void Put(int position, string text, int removed = 0) => _changes.Add(new Change(position, text, removed));

    // --- Loops and jumps --------------------------------------------------------------------------------------------

    public override void VisitWhileStatement(WhileStatementSyntax node)
    {
        Visit(node.Condition);
        Turn(node.Statement);
    }

    public override void VisitDoStatement(DoStatementSyntax node)
    {
        Turn(node.Statement);
        Visit(node.Condition);
    }

    public override void VisitForStatement(ForStatementSyntax node)
    {
        foreach (SyntaxNode child in node.ChildNodes())
        {
            if (child != node.Statement)
            {
                Visit(child);
            }
        }
        Turn(node.Statement);
    }

    public override void VisitForEachStatement(ForEachStatementSyntax node)
    {
        Visit(node.Expression);
        Turn(node.Statement);
    }

    public override void VisitForEachVariableStatement(ForEachVariableStatementSyntax node)
    {
        Visit(node.Expression);
        Turn(node.Statement);
    }

    private void Turn(StatementSyntax body)
    {
        if (body is BlockSyntax block)
        {
            Put(block.OpenBraceToken.Span.End, Loop);
            Visit(block);
            return;
        }
        Put(body.SpanStart, "{" + Loop);
        Visit(body);
        Put(body.Span.End, "}");
    }

    public override void VisitGotoStatement(GotoStatementSyntax node)
    {
        Put(node.SpanStart, "{" + Loop);
        base.VisitGotoStatement(node);
        Put(node.Span.End, "}");
    }

    // --- Functions --------------------------------------------------------------------------------------------------

    public override void VisitMethodDeclaration(MethodDeclarationSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    public override void VisitOperatorDeclaration(OperatorDeclarationSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    public override void VisitConversionOperatorDeclaration(ConversionOperatorDeclarationSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    public override void VisitDestructorDeclaration(DestructorDeclarationSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    public override void VisitAccessorDeclaration(AccessorDeclarationSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    public override void VisitLocalFunctionStatement(LocalFunctionStatementSyntax node) => Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);

    public override void VisitConstructorDeclaration(ConstructorDeclarationSyntax node)
    {
        BeforeBody(node.Initializer);
        Function(node, node.Body, node.ExpressionBody, node.SemicolonToken);
    }

    private void Function(SyntaxNode node, BlockSyntax? body, ArrowExpressionClauseSyntax? arrow, SyntaxToken semicolon)
    {
        if (body != null)
        {
            if (!IsLeaf(body))
            {
                Put(body.OpenBraceToken.Span.End, Enter);
                InBody(body);
            }
        }
        else if (arrow != null && !IsLeaf(arrow))
        {
            Arrow(arrow, semicolon, "{", "}", _model.GetDeclaredSymbol(node) as IMethodSymbol);
        }
    }

    public override void VisitPropertyDeclaration(PropertyDeclarationSyntax node)
    {
        Visit(node.AccessorList);
        Getter(node.ExpressionBody, node.SemicolonToken);
        if (!node.Modifiers.Any(SyntaxKind.StaticKeyword))
        {
            BeforeBody(node.Initializer);
        }
        else
        {
            Visit(node.Initializer);
        }
    }

    public override void VisitIndexerDeclaration(IndexerDeclarationSyntax node)
    {
        Visit(node.AccessorList);
        Getter(node.ExpressionBody, node.SemicolonToken);
    }

    private void Getter(ArrowExpressionClauseSyntax? arrow, SyntaxToken semicolon)
    {
        if (arrow != null && !IsLeaf(arrow))
        {
            Arrow(arrow, semicolon, "{get{", "}}", null);
        }
    }

    /// <summary>"=> expression;" as a block. <paramref name="method"/>: null for a getter.</summary>
    private void Arrow(ArrowExpressionClauseSyntax arrow, SyntaxToken semicolon, string open, string close, IMethodSymbol? method)
    {
        Put(arrow.ArrowToken.SpanStart, open + Enter + Return(arrow.Expression, method), arrow.ArrowToken.Span.Length);
        InBody(arrow.Expression);
        Put(semicolon.Span.End, close);
    }

    private static string Return(ExpressionSyntax value, IMethodSymbol? method)
    {
        bool nothing = value is ThrowExpressionSyntax || method is { ReturnsVoid: true } ||
                       method is { IsAsync: true, ReturnType: INamedTypeSymbol { IsGenericType: false } };
        return nothing ? "" : "return ";
    }

    public override void VisitSimpleLambdaExpression(SimpleLambdaExpressionSyntax node) => Lambda(node);
    public override void VisitParenthesizedLambdaExpression(ParenthesizedLambdaExpressionSyntax node) => Lambda(node);
    public override void VisitAnonymousMethodExpression(AnonymousMethodExpressionSyntax node) => Lambda(node);

    private void Lambda(AnonymousFunctionExpressionSyntax node)
    {
        if (node.Block is BlockSyntax block)
        {
            Put(block.OpenBraceToken.Span.End, Enter);
            InBody(block);
        }
        else if (node.ExpressionBody is ExpressionSyntax value &&
                 _model.GetTypeInfo(node).ConvertedType?.ContainingNamespace?.ToDisplayString() != "System.Linq.Expressions")
        {
            Put(value.SpanStart, "{" + Enter + Return(value, _model.GetSymbolInfo(node).Symbol as IMethodSymbol));
            InBody(value);
            Put(value.Span.End, ";}");
        }
    }

    private void InBody(SyntaxNode body)
    {
        bool outside = _beforeBody;
        _beforeBody = false;
        Visit(body);
        _beforeBody = outside;
    }

    /// <summary>A body that reads or writes a field and calls nothing.</summary>
    private bool IsLeaf(SyntaxNode body)
    {
        foreach (SyntaxNode n in body.DescendantNodesAndSelf())
        {
            switch (n)
            {
                case ArrowExpressionClauseSyntax or BlockSyntax or ReturnStatementSyntax or ExpressionStatementSyntax:
                case ParenthesizedExpressionSyntax or LiteralExpressionSyntax or ThisExpressionSyntax:
                case MemberAccessExpressionSyntax or PredefinedTypeSyntax:
                case AssignmentExpressionSyntax when n.IsKind(SyntaxKind.SimpleAssignmentExpression):
                    continue;
                case IdentifierNameSyntax when _model.GetSymbolInfo(n).Symbol is
                        IFieldSymbol or ILocalSymbol or IParameterSymbol or ITypeSymbol or INamespaceSymbol:
                    continue;
                default:
                    return false;
            }
        }
        return true;
    }

    // --- Before the body of a constructor ---------------------------------------------------------------------------

    public override void VisitFieldDeclaration(FieldDeclarationSyntax node)
    {
        if (node.Modifiers.Any(SyntaxKind.StaticKeyword) || node.Modifiers.Any(SyntaxKind.ConstKeyword))
        {
            base.VisitFieldDeclaration(node);
        }
        else
        {
            BeforeBody(node.Declaration);
        }
    }

    public override void VisitPrimaryConstructorBaseType(PrimaryConstructorBaseTypeSyntax node) => BeforeBody(node.ArgumentList);

    private void BeforeBody(SyntaxNode? node)
    {
        bool outside = _beforeBody;
        _beforeBody = true;
        Visit(node);
        _beforeBody = outside;
    }

    public override void VisitObjectCreationExpression(ObjectCreationExpressionSyntax node) => Creation(node);
    public override void VisitImplicitObjectCreationExpression(ImplicitObjectCreationExpressionSyntax node) => Creation(node);

    private void Creation(BaseObjectCreationExpressionSyntax node)
    {
        bool guard = _beforeBody && _model.GetTypeInfo(node).Type is { DeclaringSyntaxReferences.Length: > 0 };
        if (guard)
        {
            Put(node.SpanStart, Pass);
        }
        Visit(node.ArgumentList);
        Visit(node.Initializer);
        if (guard)
        {
            Put(node.Span.End, ":default!)");
        }
    }
}
