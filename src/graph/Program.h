// CyBryd - graph/Program.h (internal)
// A graph checked against a profile and resolved: pins in a fixed order per node kind, links turned into indices,
// API members resolved to the surface. The interpreter and the transpiler both run from a Program, so they see the
// same nodes, pins, evaluation order and types.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/graph/Graph.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::graph::detail {

inline constexpr u32 kNone = ~0u;
/// The longest chain of pure nodes of a function: it is evaluated by recursion, on the caller's stack.
inline constexpr u32 kMaxDataDepth = 128;

enum class VType : u8 { Any, Nil, Boolean, Number, String, Vec2, Vec3, Vec4, Quat, DVec3, Function, Object };

struct PinType {
    VType kind = VType::Any;
    const ExposedType* object = nullptr; ///< kind Object: the type (nullptr: any object)
};

[[nodiscard]] std::string describe(PinType type);

enum class Op : u8 { Add, Sub, Mul, Div, Mod, Pow, Neg, Eq, Ne, Lt, Le, Gt, Ge, And, Or, Not, Concat };
enum class MathKind : u8 { Vec2, Vec3, Vec4, Quat, DVec3 };

[[nodiscard]] bool isUnary(Op op) noexcept;
[[nodiscard]] u32 componentCount(MathKind kind) noexcept;

struct Input {
    enum class From : u8 {
        Nothing, ///< nil (optional input left unlinked)
        Node,    ///< output `pin` of node `node`
        Literal, ///< `literal`
        Default, ///< a method parameter left to its default value (trailing: not passed at all)
    };
    std::string name;
    PinType type;
    bool optional = false;
    From from = From::Nothing;
    u32 node = kNone;
    u32 pin = 0;
    Variant literal; ///< nil, boolean, f64, string, or a parameter's default value
};

struct Node {
    NodeKind kind = NodeKind::Const;
    std::string id;
    bool exec = false; ///< Runs in the exec flow; otherwise pure (evaluated on demand).
    std::vector<Input> inputs;
    std::vector<std::string> outputs;
    std::vector<PinType> outputTypes;
    std::vector<bool> outputRead; ///< Whether a link reads the output.
    std::vector<u32> slots;       ///< exec nodes: the frame slot of each data output
    std::vector<std::string> execOutputs;
    std::vector<u32> next;        ///< per exec output: the node it leads to, or kNone
    u32 incoming = 0;             ///< exec links into this node
    bool unresolved = false;      ///< Its API member or name was not found: its pins are unknown, links to it are not checked

    const ExposedType* type = nullptr;
    const ExposedMethod* method = nullptr;
    const ExposedField* field = nullptr;
    const ExposedSignal* signal = nullptr;
    const ExposedEnum* enumType = nullptr;
    std::string member; ///< script name of the member, variable or function
    u32 index = 0;      ///< variable or function index; component index (0..3)
    Op op = Op::Add;
    MathKind math = MathKind::Vec3;
    Variant constant;   ///< const and enum nodes (numbers as f64)
    bool instance = false;  ///< call: needs self
    bool hasResult = false; ///< call: returns a value
};

struct Function {
    std::string name;
    bool exported = true;
    std::vector<std::string> params;
    std::vector<Node> nodes;
    u32 entry = kNone;
    u32 slotCount = 0;
};

struct Variable {
    std::string name;
    PinType type;
    Variant initial;
};

struct Program {
    std::vector<Function> functions;
    std::vector<Variable> variables;
    bool hasExecution = false;
    Execution execution = Execution::Interpreted;
    /// The surface the members point into; kept alive with the program (set by the runtime).
    std::shared_ptr<const ApiSurface> surface;

    [[nodiscard]] u32 findFunction(std::string_view name) const noexcept;
    [[nodiscard]] u32 findVariable(std::string_view name) const noexcept;
};

/// Checks `graph` against `surface` and resolves it. Problems go to `issues`; the program is usable only when no
/// issue was added.
[[nodiscard]] std::unique_ptr<Program> buildProgram(const Graph& graph, const ApiSurface& surface,
                                                    std::vector<GraphIssue>& issues);

/// Numbers as f64, names as strings: the values a graph holds.
[[nodiscard]] Variant normalizeLiteral(const Variant& value);

} // namespace cybryd::graph::detail
