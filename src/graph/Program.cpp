// CyBryd - graph/Program.cpp
// Checks a graph against a profile and resolves it into a Program (see Program.h and the format in Graph.h).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "Program.h"

#include "cybryd/sdk/Numbers.h"

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace cybryd::graph::detail {
namespace {

using cysigyr::TypeId;

// A fixed array, not a function-local std::unordered_map: the map was built at its first use and held heap memory
// until the process ended. Twenty-two entries, looked up when a graph is compiled: a linear search.
struct PrimitiveType {
    u64 id;
    VType kind;
};

const VType* primitiveOf(TypeId id) {
    static const PrimitiveType table[] = {
        {TypeId::of<void>().value(), VType::Nil},
        {TypeId::of<bool>().value(), VType::Boolean},
        {TypeId::of<i8>().value(), VType::Number},
        {TypeId::of<i16>().value(), VType::Number},
        {TypeId::of<i32>().value(), VType::Number},
        {TypeId::of<i64>().value(), VType::Number},
        {TypeId::of<u8>().value(), VType::Number},
        {TypeId::of<u16>().value(), VType::Number},
        {TypeId::of<u32>().value(), VType::Number},
        {TypeId::of<u64>().value(), VType::Number},
        {TypeId::of<f32>().value(), VType::Number},
        {TypeId::of<f64>().value(), VType::Number},
        {TypeId::of<std::string>().value(), VType::String},
        {TypeId::of<std::string_view>().value(), VType::String},
        {TypeId::of<cysokl::Name>().value(), VType::String},
        {TypeId::of<cysokl::String>().value(), VType::String},
        {TypeId::of<cysigyr::Vec2f>().value(), VType::Vec2},
        {TypeId::of<cysigyr::Vec3f>().value(), VType::Vec3},
        {TypeId::of<cysigyr::Vec4f>().value(), VType::Vec4},
        {TypeId::of<cysigyr::Quatf>().value(), VType::Quat},
        {TypeId::of<cysigyr::DVec3>().value(), VType::DVec3},
        {TypeId::of<cysigyr::ScriptCallable>().value(), VType::Function},
    };
    for (const PrimitiveType& entry : table) {
        if (entry.id == id.value()) {
            return &entry.kind;
        }
    }
    return nullptr;
}

struct NamedType {
    std::string_view name;
    VType kind;
};

constexpr NamedType kNamedTypes[] = {
    {"any", VType::Any},       {"boolean", VType::Boolean}, {"number", VType::Number}, {"string", VType::String},
    {"Vec2", VType::Vec2},     {"Vec3", VType::Vec3},       {"Vec4", VType::Vec4},     {"Quat", VType::Quat},
    {"DVec3", VType::DVec3},   {"function", VType::Function}, {"object", VType::Object},
};

struct OpName {
    std::string_view name;
    Op op;
};

constexpr OpName kOps[] = {
    {"add", Op::Add}, {"sub", Op::Sub}, {"mul", Op::Mul}, {"div", Op::Div}, {"mod", Op::Mod}, {"pow", Op::Pow},
    {"neg", Op::Neg}, {"eq", Op::Eq},   {"ne", Op::Ne},   {"lt", Op::Lt},   {"le", Op::Le},   {"gt", Op::Gt},
    {"ge", Op::Ge},   {"and", Op::And}, {"or", Op::Or},   {"not", Op::Not}, {"concat", Op::Concat},
};

VType literalType(const Variant& v) noexcept {
    using K = cysigyr::VariantKind;
    if (const auto large = Integer64::of(v); large && !large->isExact()) {
        return VType::Any; // no number (see normalizeLiteral)
    }
    switch (v.kind()) {
    case K::Void:
        return VType::Nil;
    case K::Bool:
        return VType::Boolean;
    case K::StringView:
    case K::OwnedString:
    case K::Name:
        return VType::String;
    case K::Vec2f:
        return VType::Vec2;
    case K::Vec3f:
        return VType::Vec3;
    case K::Vec4f:
        return VType::Vec4;
    case K::Quatf:
        return VType::Quat;
    case K::DVec3:
        return VType::DVec3;
    case K::Callable:
        return VType::Function;
    default:
        break;
    }
    return v.asF64().has_value() ? VType::Number : VType::Any;
}

template <typename Vec>
u32 indexOf(const Vec& names, std::string_view name) noexcept {
    for (usize i = 0; i < std::size(names); ++i) {
        if (names[i] == name) {
            return static_cast<u32>(i);
        }
    }
    return kNone;
}

class Builder {
public:
    Builder(const Graph& graph, const ApiSurface& surface, std::vector<GraphIssue>& issues)
        : graph_(graph), surface_(surface), issues_(issues) {
        for (const ExposedEnum& e : surface.enums()) {
            enums_.insert(e.meta->id.value());
        }
    }

    std::unique_ptr<Program> run() {
        auto program = std::make_unique<Program>();
        program->hasExecution = graph_.hasExecution;
        program->execution = graph_.execution;
        for (const GraphVariable& v : graph_.variables) {
            Variable var{};
            var.name = v.name;
            var.initial = normalizeLiteral(v.initial);
            fn_.clear();
            if (auto t = namedType(v.type, {})) {
                var.type = *t;
                if (!assignable(PinType{literalType(var.initial), nullptr}, var.type) &&
                    literalType(var.initial) != VType::Nil) {
                    issue({}, "nodal:type", "variable '" + v.name + "' is " + describe(var.type) + " but its value is " +
                                                describe(PinType{literalType(var.initial), nullptr}));
                }
            }
            program->variables.push_back(std::move(var));
        }
        for (const GraphFunction& f : graph_.functions) {
            program->functions.push_back(Function{f.name, f.exported, {}, {}, kNone, 0});
        }
        std::unordered_set<std::string> ids;
        for (const GraphFunction& f : graph_.functions) {
            for (const GraphNode& n : f.nodes) {
                if (!ids.insert(n.id).second) {
                    fn_ = f.name;
                    issue(n.id, "nodal:id", "node id '" + n.id + "' is used twice");
                }
            }
        }
        program_ = program.get();
        for (usize i = 0; i < graph_.functions.size(); ++i) {
            function(graph_.functions[i], program->functions[i]);
        }
        return program;
    }

private:
    void issue(std::string_view node, std::string code, std::string message) {
        issues_.push_back(GraphIssue{fn_, std::string(node), std::move(code), std::move(message)});
    }

    std::optional<PinType> namedType(std::string_view name, std::string_view node) {
        if (name.empty()) {
            return PinType{};
        }
        for (const NamedType& t : kNamedTypes) {
            if (t.name == name) {
                return PinType{t.kind, nullptr};
            }
        }
        if (const ExposedType* t = surface_.findType(name); t != nullptr && !t->isNamespace) {
            return PinType{VType::Object, t};
        }
        issue(node, "nodal:type", "unknown type '" + std::string(name) + "' (not a value type nor a type of the profile)");
        return std::nullopt;
    }

    PinType typeOfId(TypeId id, const cysigyr::CallableSignature* callable) const {
        if (callable != nullptr) {
            return PinType{VType::Function, nullptr};
        }
        if (const VType* primitive = primitiveOf(id)) {
            return PinType{*primitive, nullptr};
        }
        if (enums_.contains(id.value())) {
            return PinType{VType::Number, nullptr};
        }
        if (const ExposedType* t = surface_.findType(id); t != nullptr && !t->isNamespace) {
            return PinType{VType::Object, t};
        }
        return PinType{};
    }

    bool derives(const ExposedType* from, const ExposedType* to) const {
        if (from == to) {
            return true;
        }
        for (const u32 b : from->bases) {
            if (derives(&surface_.types()[b], to)) {
                return true;
            }
        }
        return false;
    }

    bool assignable(PinType from, PinType to) const {
        if (from.kind == VType::Any || to.kind == VType::Any) {
            return true;
        }
        if (from.kind != to.kind) {
            return false;
        }
        if (from.kind == VType::Object && from.object != nullptr && to.object != nullptr) {
            return derives(from.object, to.object);
        }
        return true;
    }

    const ExposedType* apiType(const GraphNode& n) {
        const ExposedType* t = surface_.findType(n.type);
        if (t == nullptr) {
            issue(n.id, "nodal:api", "type '" + n.type + "' is not visible in this profile");
        }
        return t;
    }

    /// Pins and members of one node.
    Node makeNode(const GraphNode& g) {
        Node n{};
        n.kind = g.kind;
        n.id = g.id;
        const auto in = [&n](std::string name, PinType type, bool optional = false) {
            Input i{};
            i.name = std::move(name);
            i.type = type;
            i.optional = optional;
            n.inputs.push_back(std::move(i));
        };
        const auto out = [&n](std::string name, PinType type) {
            n.outputs.push_back(std::move(name));
            n.outputTypes.push_back(type);
        };
        const auto execOuts = [&n](std::initializer_list<std::string_view> names) {
            n.exec = true;
            for (const std::string_view s : names) {
                n.execOutputs.emplace_back(s);
            }
        };
        const PinType number{VType::Number, nullptr};
        const PinType any{};
        switch (g.kind) {
        case NodeKind::Entry: {
            execOuts({"then"});
            const GraphFunction* f = graph_.findFunction(fn_);
            if (f != nullptr) {
                for (const GraphParam& p : f->params) {
                    out(p.name, namedType(p.type, g.id).value_or(PinType{}));
                }
            }
            break;
        }
        case NodeKind::Return:
            execOuts({});
            in("value", any, true);
            break;
        case NodeKind::Const:
            n.constant = normalizeLiteral(g.value);
            out("value", PinType{literalType(n.constant), nullptr});
            break;
        case NodeKind::VarGet:
        case NodeKind::VarSet: {
            n.index = program_->findVariable(g.member);
            n.member = g.member;
            PinType t{};
            if (n.index == kNone) {
                issue(g.id, "nodal:name", "unknown variable '" + g.member + "'");
            } else {
                t = program_->variables[n.index].type;
            }
            if (g.kind == NodeKind::VarSet) {
                execOuts({"then"});
                in("value", t, true);
            }
            out("value", t);
            break;
        }
        case NodeKind::Branch:
            execOuts({"true", "false"});
            in("cond", any);
            break;
        case NodeKind::While:
            execOuts({"body", "done"});
            in("cond", any);
            break;
        case NodeKind::For:
            execOuts({"body", "done"});
            in("first", number);
            in("last", number);
            out("index", number);
            break;
        case NodeKind::Op: {
            bool found = false;
            for (const OpName& o : kOps) {
                if (o.name == g.member) {
                    n.op = o.op;
                    found = true;
                }
            }
            if (!found) {
                issue(g.id, "nodal:op", "unknown op '" + g.member + "'");
            }
            n.member = g.member;
            switch (n.op) {
            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::Mod:
            case Op::Pow:
                in("a", number);
                in("b", number);
                out("value", number);
                break;
            case Op::Neg:
                in("a", number);
                out("value", number);
                break;
            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
                in("a", any, true);
                in("b", any, true);
                out("value", PinType{VType::Boolean, nullptr});
                break;
            case Op::And:
            case Op::Or:
                in("a", any, true);
                in("b", any, true);
                out("value", any);
                break;
            case Op::Not:
                in("a", any, true);
                out("value", PinType{VType::Boolean, nullptr});
                break;
            case Op::Concat:
                in("a", PinType{VType::String, nullptr});
                in("b", PinType{VType::String, nullptr});
                out("value", PinType{VType::String, nullptr});
                break;
            }
            break;
        }
        case NodeKind::Call: {
            n.type = apiType(g);
            if (n.type == nullptr) {
                break;
            }
            n.method = surface_.findMethod(*n.type, g.member);
            if (n.method == nullptr) {
                issue(g.id, "nodal:api", std::string(n.type->scriptName) + " has no method '" + g.member + "' in this profile");
                break;
            }
            n.member = std::string(n.method->scriptName);
            const cysigyr::MethodMeta& m = *n.method->meta;
            if (!cysokl::hasAny(m.flags, cysigyr::MethodFlags::Pure)) {
                execOuts({"then"});
            }
            n.instance = !n.method->isStatic;
            if (n.instance) {
                in("self", PinType{VType::Object, n.type});
            }
            for (const cysigyr::ParamMeta& p : m.params) {
                in(p.name, typeOfId(p.typeId, p.callable), p.hasDefault);
            }
            n.hasResult = m.returnTypeId != TypeId::of<void>();
            if (n.hasResult) {
                out("result", typeOfId(m.returnTypeId, m.returnCallable));
            }
            break;
        }
        case NodeKind::Get:
        case NodeKind::Set: {
            n.type = apiType(g);
            if (n.type == nullptr) {
                break;
            }
            n.field = surface_.findField(*n.type, g.member);
            if (n.field == nullptr) {
                issue(g.id, "nodal:api", std::string(n.type->scriptName) + " has no field '" + g.member + "' in this profile");
                break;
            }
            n.member = std::string(n.field->scriptName);
            const PinType t = typeOfId(n.field->meta->typeId, nullptr);
            in("self", PinType{VType::Object, n.type});
            if (g.kind == NodeKind::Get) {
                out("value", t);
            } else {
                if (!n.field->writable) {
                    issue(g.id, "nodal:api", "field '" + n.member + "' of " + std::string(n.type->scriptName) + " is read-only");
                }
                execOuts({"then"});
                in("value", t);
            }
            break;
        }
        case NodeKind::New:
            execOuts({"then"});
            n.type = apiType(g);
            if (n.type != nullptr && !n.type->isConstructible) {
                issue(g.id, "nodal:api", std::string(n.type->scriptName) + " cannot be constructed by scripts");
            }
            out("result", PinType{VType::Object, n.type});
            break;
        case NodeKind::Function:
            n.index = program_->findFunction(g.member);
            n.member = g.member;
            if (n.index == kNone) {
                issue(g.id, "nodal:name", "unknown function '" + g.member + "'");
            }
            out("value", PinType{VType::Function, nullptr});
            break;
        case NodeKind::Connect:
            execOuts({"then"});
            n.type = apiType(g);
            if (n.type == nullptr) {
                break;
            }
            n.signal = surface_.findSignal(*n.type, g.member);
            if (n.signal == nullptr) {
                issue(g.id, "nodal:api", std::string(n.type->scriptName) + " has no signal '" + g.member + "' in this profile");
                break;
            }
            n.member = std::string(n.signal->scriptName);
            in("self", PinType{VType::Object, n.type});
            in("handler", PinType{VType::Function, nullptr});
            break;
        case NodeKind::Make: {
            static constexpr std::pair<std::string_view, MathKind> kinds[] = {
                {"Vec2", MathKind::Vec2}, {"Vec3", MathKind::Vec3}, {"Vec4", MathKind::Vec4},
                {"Quat", MathKind::Quat}, {"DVec3", MathKind::DVec3}};
            bool found = false;
            for (const auto& [name, kind] : kinds) {
                if (name == g.type) {
                    n.math = kind;
                    found = true;
                }
            }
            if (!found) {
                issue(g.id, "nodal:type", "make builds Vec2, Vec3, Vec4, Quat or DVec3, not '" + g.type + "'");
            }
            static constexpr std::string_view names[] = {"x", "y", "z", "w"};
            for (u32 i = 0; i < componentCount(n.math); ++i) {
                in(std::string(names[i]), number);
            }
            static constexpr VType types[] = {VType::Vec2, VType::Vec3, VType::Vec4, VType::Quat, VType::DVec3};
            out("value", PinType{types[static_cast<u32>(n.math)], nullptr});
            break;
        }
        case NodeKind::Component: {
            static constexpr std::string_view names[] = {"x", "y", "z", "w"};
            n.index = indexOf(names, g.member);
            if (n.index == kNone) {
                issue(g.id, "nodal:name", "component is x, y, z or w, not '" + g.member + "'");
                n.index = 0;
            }
            n.member = g.member;
            in("value", any);
            out("value", number);
            break;
        }
        case NodeKind::Enum: {
            n.enumType = surface_.findEnum(g.type);
            if (n.enumType == nullptr) {
                issue(g.id, "nodal:api", "enum '" + g.type + "' is not visible in this profile");
            } else if (const cysigyr::EnumEntry* e = n.enumType->meta->findByName(g.member); e == nullptr) {
                issue(g.id, "nodal:api", "enum " + g.type + " has no value '" + g.member + "'");
            } else {
                n.constant = Variant(static_cast<f64>(e->value));
            }
            n.member = g.member;
            out("value", number);
            break;
        }
        case NodeKind::Fail:
            execOuts({});
            in("message", PinType{VType::String, nullptr});
            break;
        }
        n.outputRead.assign(n.outputs.size(), false);
        n.next.assign(n.execOutputs.size(), kNone);
        return n;
    }

    void function(const GraphFunction& g, Function& f) {
        fn_ = g.name;
        for (const GraphParam& p : g.params) {
            f.params.push_back(p.name);
        }
        std::unordered_map<std::string, u32> index;
        for (const GraphNode& gn : g.nodes) {
            index.emplace(gn.id, static_cast<u32>(f.nodes.size()));
            const usize before = issues_.size();
            f.nodes.push_back(makeNode(gn));
            f.nodes.back().unresolved = issues_.size() != before;
            if (gn.kind == NodeKind::Entry) {
                if (f.entry != kNone) {
                    issue(gn.id, "nodal:entry", "function '" + g.name + "' has two entry nodes");
                }
                f.entry = static_cast<u32>(f.nodes.size() - 1);
            }
        }
        if (f.entry == kNone) {
            issue({}, "nodal:entry", "function '" + g.name + "' has no entry node");
        }
        // Literals.
        for (usize i = 0; i < g.nodes.size(); ++i) {
            Node& n = f.nodes[i];
            if (n.unresolved) {
                continue;
            }
            for (const auto& [pin, value] : g.nodes[i].inputs) {
                const u32 k = indexOfInput(n, pin);
                if (k == kNone) {
                    issue(n.id, "nodal:link", "node '" + n.id + "' has no input '" + pin + "'");
                    continue;
                }
                Input& input = n.inputs[k];
                input.from = Input::From::Literal;
                input.literal = normalizeLiteral(value);
                const VType t = literalType(input.literal);
                if (!(t == VType::Nil && (input.optional || input.type.kind == VType::Object ||
                                          input.type.kind == VType::Function)) &&
                    !assignable(PinType{t, nullptr}, input.type)) {
                    issue(n.id, "nodal:type", "input '" + pin + "' of '" + n.id + "' takes " + describe(input.type) +
                                                  ", not " + describe(PinType{t, nullptr}));
                }
            }
        }
        // Links.
        for (const GraphLink& l : g.links) {
            const auto a = index.find(l.fromNode);
            const auto b = index.find(l.toNode);
            if (a == index.end() || b == index.end()) {
                issue(a == index.end() ? std::string_view{} : std::string_view(l.toNode), "nodal:link",
                      "link '" + l.fromNode + "." + l.fromPin + "' -> '" + l.toNode + "." + l.toPin + "': no node '" +
                          (a == index.end() ? l.fromNode : l.toNode) + "' in function '" + g.name + "'");
                continue;
            }
            Node& from = f.nodes[a->second];
            Node& to = f.nodes[b->second];
            if (from.unresolved || to.unresolved) {
                continue; // already reported at that node: no cascade of link errors
            }
            if (const u32 e = indexOf(from.execOutputs, l.fromPin); e != kNone) {
                if (l.toPin != "exec" || !to.exec || to.kind == NodeKind::Entry) {
                    issue(from.id, "nodal:link", "exec output '" + from.id + "." + l.fromPin +
                                                     "' must lead to an exec input ('<node>.exec' of a node with exec pins)");
                } else if (from.next[e] != kNone) {
                    issue(from.id, "nodal:link", "exec output '" + from.id + "." + l.fromPin + "' already leads to '" +
                                                     f.nodes[from.next[e]].id + "'");
                } else {
                    from.next[e] = b->second;
                    ++to.incoming;
                }
                continue;
            }
            const u32 o = indexOf(from.outputs, l.fromPin);
            if (o == kNone) {
                issue(from.id, "nodal:link", "node '" + from.id + "' has no output '" + l.fromPin + "'");
                continue;
            }
            const u32 k = indexOfInput(to, l.toPin);
            if (k == kNone) {
                issue(to.id, "nodal:link", "node '" + to.id + "' has no input '" + l.toPin + "'");
                continue;
            }
            Input& input = to.inputs[k];
            if (input.from != Input::From::Nothing) {
                issue(to.id, "nodal:link", "input '" + to.id + "." + l.toPin + "' has two sources");
                continue;
            }
            input.from = Input::From::Node;
            input.node = a->second;
            input.pin = o;
            from.outputRead[o] = true;
            if (!assignable(from.outputTypes[o], input.type)) {
                issue(to.id, "nodal:type", "input '" + l.toPin + "' of '" + to.id + "' takes " + describe(input.type) +
                                               ", but '" + from.id + "." + l.fromPin + "' gives " +
                                               describe(from.outputTypes[o]));
            }
        }
        // Defaults and required inputs.
        for (Node& n : f.nodes) {
            if (n.kind == NodeKind::Call && n.method != nullptr) {
                const auto& params = n.method->meta->params;
                const usize first = n.instance ? 1u : 0u;
                bool trailing = true;
                for (usize k = n.inputs.size(); k-- > first;) {
                    Input& input = n.inputs[k];
                    const cysigyr::ParamMeta& p = params[k - first];
                    if (input.from != Input::From::Nothing) {
                        trailing = false;
                        continue;
                    }
                    if (!p.hasDefault) {
                        continue;
                    }
                    input.from = trailing ? Input::From::Default : Input::From::Literal;
                    input.literal = normalizeLiteral(p.defaultValue);
                }
            }
            for (const Input& input : n.inputs) {
                if (input.from == Input::From::Nothing && !input.optional && !n.unresolved) {
                    issue(n.id, "nodal:link", "input '" + input.name + "' of '" + n.id + "' is not linked");
                }
            }
            if (n.kind == NodeKind::Component && n.inputs[0].from == Input::From::Node) {
                const PinType t = f.nodes[n.inputs[0].node].outputTypes[n.inputs[0].pin];
                const u32 count = t.kind == VType::Vec2 ? 2u : (t.kind == VType::Vec3 || t.kind == VType::DVec3) ? 3u : 4u;
                const bool math = t.kind == VType::Any || t.kind == VType::Vec2 || t.kind == VType::Vec3 ||
                                  t.kind == VType::Vec4 || t.kind == VType::Quat || t.kind == VType::DVec3;
                if (!math || n.index >= count) {
                    issue(n.id, "nodal:type", describe(t) + " has no component '" + n.member + "'");
                }
            }
        }
        cycles(f);
        dataDepth(f);
        for (Node& n : f.nodes) {
            if (n.exec) {
                for (usize o = 0; o < n.outputs.size(); ++o) {
                    n.slots.push_back(f.slotCount++);
                }
            }
        }
    }

    static u32 indexOfInput(const Node& n, std::string_view name) noexcept {
        for (usize i = 0; i < n.inputs.size(); ++i) {
            if (n.inputs[i].name == name) {
                return static_cast<u32>(i);
            }
        }
        return kNone;
    }

    /// No exec cycle (loops are while / for nodes), no data cycle between pure nodes.
    void cycles(const Function& f) {
        const usize count = f.nodes.size();
        std::vector<u8> state(count, 0); // 0 new, 1 on the stack, 2 done
        for (usize start = 0; start < count; ++start) {
            if (state[start] != 0) {
                continue;
            }
            std::vector<std::pair<u32, u32>> stack{{static_cast<u32>(start), 0}};
            state[start] = 1;
            while (!stack.empty()) {
                auto& [node, edge] = stack.back();
                const Node& n = f.nodes[node];
                if (edge < n.next.size()) {
                    const u32 to = n.next[edge++];
                    if (to == kNone) {
                        continue;
                    }
                    if (state[to] == 1) {
                        issue(f.nodes[to].id, "nodal:cycle",
                              "exec cycle through '" + f.nodes[to].id + "' (use a while or for node to loop)");
                        state[to] = 2;
                    } else if (state[to] == 0) {
                        state[to] = 1;
                        stack.emplace_back(to, 0);
                    }
                    continue;
                }
                state[node] = 2;
                stack.pop_back();
            }
        }
        std::fill(state.begin(), state.end(), u8{0});
        for (usize start = 0; start < count; ++start) {
            if (state[start] != 0 || f.nodes[start].exec) {
                continue;
            }
            std::vector<std::pair<u32, u32>> stack{{static_cast<u32>(start), 0}};
            state[start] = 1;
            while (!stack.empty()) {
                auto& [node, edge] = stack.back();
                const Node& n = f.nodes[node];
                if (edge < n.inputs.size()) {
                    const Input& input = n.inputs[edge++];
                    if (input.from != Input::From::Node || f.nodes[input.node].exec) {
                        continue;
                    }
                    if (state[input.node] == 1) {
                        issue(f.nodes[input.node].id, "nodal:cycle", "data cycle through '" + f.nodes[input.node].id + "'");
                        state[input.node] = 2;
                    } else if (state[input.node] == 0) {
                        state[input.node] = 1;
                        stack.emplace_back(input.node, 0);
                    }
                    continue;
                }
                state[node] = 2;
                stack.pop_back();
            }
        }
    }

    /// Refuses a chain of pure nodes longer than kMaxDataDepth.
    void dataDepth(const Function& f) {
        const usize count = f.nodes.size();
        std::vector<u32> depth(count, 0); // 0: not known yet
        for (usize start = 0; start < count; ++start) {
            if (depth[start] != 0) {
                continue;
            }
            std::vector<std::pair<u32, u32>> stack{{static_cast<u32>(start), 0}};
            depth[start] = 1;
            while (!stack.empty()) {
                const u32 node = stack.back().first;
                const Node& n = f.nodes[node];
                if (stack.back().second < n.inputs.size()) {
                    const Input& input = n.inputs[stack.back().second];
                    if (input.from != Input::From::Node || f.nodes[input.node].exec) {
                        ++stack.back().second;
                    } else if (depth[input.node] == 0) {
                        depth[input.node] = 1;
                        stack.emplace_back(input.node, 0); // the edge is read again once this input is known
                    } else {
                        depth[node] = std::max(depth[node], depth[input.node] + 1);
                        ++stack.back().second;
                    }
                    continue;
                }
                stack.pop_back();
                if (!n.exec && depth[node] == kMaxDataDepth + 1) { // the first node over the limit, once per chain
                    issue(n.id, "nodal:depth",
                          "more than " + std::to_string(kMaxDataDepth) + " data nodes in a row before '" + n.id +
                              "' (keep an intermediate result in a variable)");
                }
            }
        }
    }

    const Graph& graph_;
    const ApiSurface& surface_;
    std::vector<GraphIssue>& issues_;
    std::unordered_set<u64> enums_;
    Program* program_ = nullptr;
    std::string fn_;
};

} // namespace

std::string describe(PinType type) {
    switch (type.kind) {
    case VType::Any:
        return "any";
    case VType::Nil:
        return "nil";
    case VType::Boolean:
        return "boolean";
    case VType::Number:
        return "number";
    case VType::String:
        return "string";
    case VType::Vec2:
        return "Vec2";
    case VType::Vec3:
        return "Vec3";
    case VType::Vec4:
        return "Vec4";
    case VType::Quat:
        return "Quat";
    case VType::DVec3:
        return "DVec3";
    case VType::Function:
        return "function";
    case VType::Object:
        return type.object != nullptr ? std::string(type.object->scriptName) : std::string("object");
    }
    return "any";
}

bool isUnary(Op op) noexcept { return op == Op::Neg || op == Op::Not; }

u32 componentCount(MathKind kind) noexcept {
    switch (kind) {
    case MathKind::Vec2:
        return 2;
    case MathKind::Vec3:
    case MathKind::DVec3:
        return 3;
    case MathKind::Vec4:
    case MathKind::Quat:
        return 4;
    }
    return 3;
}

u32 Program::findFunction(std::string_view name) const noexcept {
    for (usize i = 0; i < functions.size(); ++i) {
        if (functions[i].name == name) {
            return static_cast<u32>(i);
        }
    }
    return kNone;
}

u32 Program::findVariable(std::string_view name) const noexcept {
    for (usize i = 0; i < variables.size(); ++i) {
        if (variables[i].name == name) {
            return static_cast<u32>(i);
        }
    }
    return kNone;
}

Variant normalizeLiteral(const Variant& value) {
    using K = cysigyr::VariantKind;
    switch (value.kind()) {
    case K::F32:
    case K::F64:
        return Variant(value.asF64().value_or(0.0));
    case K::I8:
    case K::I16:
    case K::I32:
    case K::I64:
    case K::U8:
    case K::U16:
    case K::U32:
    case K::U64:
    case K::Enum: {
        const Integer64 v = Integer64::of(value).value_or(Integer64(i64{0}));
        return v.isExact() ? Variant(v.number()) : v.variant();
    }
    case K::Name:
        return Variant::fromOwnedString(value.tryGet<cysokl::Name>().value_or(cysokl::Name{}).view());
    case K::StringView:
        return Variant::fromOwnedString(value.asStringView().value_or(std::string_view{}));
    default:
        break;
    }
    return value;
}

std::unique_ptr<Program> buildProgram(const Graph& graph, const ApiSurface& surface, std::vector<GraphIssue>& issues) {
    Builder builder(graph, surface, issues);
    return builder.run();
}

} // namespace cybryd::graph::detail
