// CyBryd - graph/GraphModel.cpp
// Reading the JSON format of graphs (structure only; Program.cpp checks it against a profile).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/graph/Graph.h"

#include "../core/Json.h"
#include "Program.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <unordered_set>

namespace cybryd::graph {
namespace {

using json::Value;

struct KindName {
    NodeKind kind;
    std::string_view name;
    std::string_view memberKey; ///< JSON member giving GraphNode::member ("" when none)
    bool hasType;               ///< takes "type"
};

constexpr std::array kKinds{
    KindName{NodeKind::Entry, "entry", "", false},          KindName{NodeKind::Return, "return", "", false},
    KindName{NodeKind::Const, "const", "", false},          KindName{NodeKind::VarGet, "var.get", "variable", false},
    KindName{NodeKind::VarSet, "var.set", "variable", false}, KindName{NodeKind::Branch, "branch", "", false},
    KindName{NodeKind::While, "while", "", false},          KindName{NodeKind::For, "for", "", false},
    KindName{NodeKind::Op, "op", "op", false},              KindName{NodeKind::Call, "call", "method", true},
    KindName{NodeKind::Get, "get", "field", true},          KindName{NodeKind::Set, "set", "field", true},
    KindName{NodeKind::New, "new", "", true},               KindName{NodeKind::Function, "function", "function", false},
    KindName{NodeKind::Connect, "connect", "signal", true}, KindName{NodeKind::Make, "make", "", true},
    KindName{NodeKind::Component, "component", "component", false},
    KindName{NodeKind::Enum, "enum", "value", true},        KindName{NodeKind::Fail, "fail", "", false},
};

const KindName* kindByName(std::string_view name) noexcept {
    for (const KindName& k : kKinds) {
        if (k.name == name) {
            return &k;
        }
    }
    return nullptr;
}

const KindName& kindInfo(NodeKind kind) noexcept {
    for (const KindName& k : kKinds) {
        if (k.kind == kind) {
            return k;
        }
    }
    return kKinds[0];
}

bool isNodeId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool isName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64) {
        return false;
    }
    for (usize i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        const bool digit = c >= '0' && c <= '9';
        if (!alpha && !(digit && i > 0)) {
            return false;
        }
    }
    return true;
}

class Reader {
public:
    explicit Reader(std::vector<GraphIssue>& issues) : issues_(issues) {}

    void issue(std::string code, std::string message, std::string_view node = {}) {
        issues_.push_back(GraphIssue{function_, std::string(node), std::move(code), std::move(message)});
    }

    /// Unknown members: everything but `allowed` and "ui".
    void members(const Value& object, std::initializer_list<std::string_view> allowed, std::string_view where,
                 std::string_view node = {}) {
        for (const auto& [key, value] : object.object) {
            bool ok = key == "ui";
            for (const std::string_view a : allowed) {
                ok = ok || key == a;
            }
            if (!ok) {
                issue("nodal:json", std::string(where) + ": unknown member '" + key + "'", node);
            }
        }
    }

    std::string string(const Value& object, std::string_view key, std::string_view where, bool required,
                       std::string_view node = {}) {
        const Value* v = object.find(key);
        if (v == nullptr) {
            if (required) {
                issue("nodal:json", std::string(where) + ": '" + std::string(key) + "' is missing", node);
            }
            return {};
        }
        if (!v->isString()) {
            issue("nodal:json", std::string(where) + ": '" + std::string(key) + "' must be a string", node);
            return {};
        }
        return v->string;
    }

    std::optional<Variant> literal(const Value& v, std::string_view where, std::string_view node) {
        switch (v.kind) {
        case Value::Kind::Null:
            return Variant();
        case Value::Kind::Bool:
            return Variant(v.boolean);
        case Value::Kind::Number:
            return Variant(v.number);
        case Value::Kind::String:
            return Variant::fromOwnedString(v.string);
        default:
            break;
        }
        issue("nodal:json", std::string(where) + ": a literal is null, a boolean, a number or a string", node);
        return std::nullopt;
    }

    Graph read(const Value& root) {
        Graph g{};
        if (!root.isObject()) {
            issue("nodal:json", "a graph is a JSON object");
            return g;
        }
        members(root, {"format", "version", "execution", "variables", "functions"}, "graph");
        const Value* format = root.find("format");
        if (format == nullptr || !format->isString() || format->string != kGraphFormat) {
            issue("nodal:format", "'format' must be \"cybryd.graph\"");
        }
        if (const std::string execution = string(root, "execution", "graph", false); !execution.empty()) {
            g.hasExecution = true;
            if (execution == "interpreted") {
                g.execution = Execution::Interpreted;
            } else if (execution == "transpiled") {
                g.execution = Execution::Transpiled;
            } else {
                issue("nodal:json", "'execution' is \"interpreted\" or \"transpiled\"");
            }
        }
        readVariables(root, g);
        const Value* functions = root.find("functions");
        if (functions == nullptr || !functions->isArray()) {
            issue("nodal:json", "'functions' must be an array");
            return g;
        }
        std::unordered_set<std::string> names;
        for (const Value& f : functions->array) {
            GraphFunction fn = readFunction(f);
            if (!fn.name.empty() && !names.insert(fn.name).second) {
                issue("nodal:name", "two functions are named '" + fn.name + "'");
            }
            g.functions.push_back(std::move(fn));
            function_.clear();
        }
        return g;
    }

private:
    void readVariables(const Value& root, Graph& g) {
        const Value* vars = root.find("variables");
        if (vars == nullptr) {
            return;
        }
        if (!vars->isArray()) {
            issue("nodal:json", "'variables' must be an array");
            return;
        }
        std::unordered_set<std::string> names;
        for (const Value& v : vars->array) {
            if (!v.isObject()) {
                issue("nodal:json", "a variable is an object");
                continue;
            }
            members(v, {"name", "type", "value"}, "variable");
            GraphVariable var{};
            var.name = string(v, "name", "variable", true);
            var.type = string(v, "type", "variable", false);
            if (!var.name.empty() && !isName(var.name)) {
                issue("nodal:name", "variable '" + var.name + "': not a valid name");
            }
            if (!var.name.empty() && !names.insert(var.name).second) {
                issue("nodal:name", "two variables are named '" + var.name + "'");
            }
            if (const Value* value = v.find("value")) {
                if (auto lit = literal(*value, "variable '" + var.name + "'", {})) {
                    var.initial = std::move(*lit);
                }
            }
            g.variables.push_back(std::move(var));
        }
    }

    GraphFunction readFunction(const Value& f) {
        GraphFunction fn{};
        if (!f.isObject()) {
            issue("nodal:json", "a function is an object");
            return fn;
        }
        fn.name = string(f, "name", "function", true);
        function_ = fn.name;
        members(f, {"name", "export", "params", "nodes", "links"}, "function");
        if (!fn.name.empty() && (!isName(fn.name) || fn.name.starts_with("__"))) {
            issue("nodal:name", "function '" + fn.name + "': not a valid name (names starting with __ are reserved)");
        }
        if (const Value* e = f.find("export")) {
            if (e->kind != Value::Kind::Bool) {
                issue("nodal:json", "'export' must be a boolean");
            } else {
                fn.exported = e->boolean;
            }
        }
        if (const Value* params = f.find("params")) {
            if (!params->isArray()) {
                issue("nodal:json", "'params' must be an array");
            } else {
                std::unordered_set<std::string> names;
                for (const Value& p : params->array) {
                    if (!p.isObject()) {
                        issue("nodal:json", "a parameter is an object");
                        continue;
                    }
                    members(p, {"name", "type"}, "parameter");
                    GraphParam param{string(p, "name", "parameter", true), string(p, "type", "parameter", false)};
                    if (!param.name.empty() && (!isName(param.name) || param.name == "then" || param.name == "exec")) {
                        issue("nodal:name", "parameter '" + param.name + "': not a valid name");
                    } else if (!param.name.empty() && !names.insert(param.name).second) {
                        issue("nodal:name", "two parameters are named '" + param.name + "'");
                    }
                    fn.params.push_back(std::move(param));
                }
            }
        }
        const Value* nodes = f.find("nodes");
        if (nodes == nullptr || !nodes->isArray()) {
            issue("nodal:json", "'nodes' must be an array");
        } else {
            for (const Value& n : nodes->array) {
                if (auto node = readNode(n)) {
                    fn.nodes.push_back(std::move(*node));
                }
            }
        }
        if (const Value* links = f.find("links")) {
            if (!links->isArray()) {
                issue("nodal:json", "'links' must be an array");
            } else {
                for (const Value& l : links->array) {
                    if (auto link = readLink(l)) {
                        fn.links.push_back(std::move(*link));
                    }
                }
            }
        }
        return fn;
    }

    std::optional<GraphNode> readNode(const Value& n) {
        if (!n.isObject()) {
            issue("nodal:json", "a node is an object");
            return std::nullopt;
        }
        GraphNode node{};
        node.id = string(n, "id", "node", true);
        if (node.id.empty()) {
            return std::nullopt;
        }
        if (!isNodeId(node.id)) {
            issue("nodal:json", "node id '" + node.id + "': use 1 to 64 of [A-Za-z0-9_-]");
            return std::nullopt;
        }
        const std::string kindName = string(n, "kind", "node", true, node.id);
        const KindName* kind = kindByName(kindName);
        if (kind == nullptr) {
            if (!kindName.empty()) {
                issue("nodal:kind", "unknown node kind '" + kindName + "'", node.id);
            }
            return std::nullopt;
        }
        node.kind = kind->kind;
        const std::string where = "node '" + node.id + "'";
        std::vector<std::string_view> allowed{"id", "kind", "inputs"};
        if (kind->hasType) {
            allowed.push_back("type");
            node.type = string(n, "type", where, true, node.id);
        }
        if (!kind->memberKey.empty()) {
            allowed.push_back(kind->memberKey);
            node.member = string(n, kind->memberKey, where, true, node.id);
        }
        if (node.kind == NodeKind::Const) {
            allowed.push_back("value");
            if (const Value* v = n.find("value")) {
                if (auto lit = literal(*v, where, node.id)) {
                    node.value = std::move(*lit);
                }
            } else {
                issue("nodal:json", where + ": 'value' is missing", node.id);
            }
        }
        for (const auto& [key, value] : n.object) {
            bool ok = key == "ui";
            for (const std::string_view a : allowed) {
                ok = ok || key == a;
            }
            if (!ok) {
                issue("nodal:json", where + ": unknown member '" + key + "'", node.id);
            }
        }
        if (const Value* inputs = n.find("inputs")) {
            if (!inputs->isObject()) {
                issue("nodal:json", where + ": 'inputs' must be an object", node.id);
            } else {
                for (const auto& [pin, value] : inputs->object) {
                    if (auto lit = literal(value, where + " input '" + pin + "'", node.id)) {
                        node.inputs.emplace_back(pin, std::move(*lit));
                    }
                }
            }
        }
        return node;
    }

    std::optional<GraphLink> readLink(const Value& l) {
        if (!l.isObject()) {
            issue("nodal:json", "a link is an object");
            return std::nullopt;
        }
        members(l, {"from", "to"}, "link");
        const std::string from = string(l, "from", "link", true);
        const std::string to = string(l, "to", "link", true);
        const usize a = from.find('.');
        const usize b = to.find('.');
        if (a == std::string::npos || b == std::string::npos || a == 0 || b == 0 || a + 1 == from.size() ||
            b + 1 == to.size()) {
            if (!from.empty() && !to.empty()) {
                issue("nodal:link", "link '" + from + "' -> '" + to + "': pins are written \"node.pin\"");
            }
            return std::nullopt;
        }
        return GraphLink{from.substr(0, a), from.substr(a + 1), to.substr(0, b), to.substr(b + 1)};
    }

    std::vector<GraphIssue>& issues_;
    std::string function_;
};

/// Migrations of older format versions to the current one, applied in order before reading. Version 1 is the
/// first: nothing to migrate yet.
void migrate(Value& root, u32 fromVersion) {
    (void)root;
    (void)fromVersion;
}

} // namespace

std::string_view toString(Execution execution) noexcept {
    return execution == Execution::Transpiled ? "transpiled" : "interpreted";
}

std::string_view toString(NodeKind kind) noexcept { return kindInfo(kind).name; }

const GraphFunction* Graph::findFunction(std::string_view name) const noexcept {
    for (const GraphFunction& f : functions) {
        if (f.name == name) {
            return &f;
        }
    }
    return nullptr;
}

Result<Graph> Graph::parse(std::string_view text, std::vector<GraphIssue>* issues) {
    std::vector<GraphIssue> local;
    std::vector<GraphIssue>& out = issues != nullptr ? *issues : local;
    const usize before = out.size();
    std::string error;
    json::Limits limits{};
    limits.maxBytes = 64u << 20;
    limits.maxDepth = 16;
    auto parsed = json::parse(text, &error, limits);
    if (parsed.failed()) {
        out.push_back(GraphIssue{{}, {}, "nodal:json", "malformed JSON: " + error});
        return Status(ErrorCode::InvalidData, "Malformed graph JSON");
    }
    Value root = std::move(parsed).value();
    u32 version = 0;
    if (const Value* v = root.isObject() ? root.find("version") : nullptr;
        v != nullptr && v->kind == Value::Kind::Number && v->number >= 1 && std::floor(v->number) == v->number) {
        version = v->number > 1e6 ? 1000000u : static_cast<u32>(v->number);
    } else {
        out.push_back(GraphIssue{{}, {}, "nodal:format", "'version' must be a positive integer"});
        return Status(ErrorCode::InvalidData, "Graph without a valid version");
    }
    if (version > kGraphFormatVersion) {
        out.push_back(GraphIssue{{}, {}, "nodal:version",
                                 "format version " + std::to_string(version) + " is newer than this CyBryd reads (" +
                                     std::to_string(kGraphFormatVersion) + ")"});
        return Status(ErrorCode::VersionMismatch, "Graph made by a newer CyBryd");
    }
    if (version < kGraphFormatVersion) {
        migrate(root, version);
    }
    Reader reader(out);
    Graph g = reader.read(root);
    g.version = kGraphFormatVersion;
    if (out.size() != before) {
        return Status(ErrorCode::InvalidData, "Invalid graph (see the issues)");
    }
    return g;
}

std::vector<GraphIssue> check(const Graph& graph, const ApiSurface& surface) {
    std::vector<GraphIssue> issues;
    (void)detail::buildProgram(graph, surface, issues);
    return issues;
}

std::string_view TranspiledGraph::nodeAt(u32 line) const noexcept {
    std::string_view best;
    u32 bestLine = 0;
    for (const SourceMapEntry& e : sourceMap) {
        if (e.generatedLine <= line && e.generatedLine >= bestLine) {
            best = e.nodeId;
            bestLine = e.generatedLine;
        }
    }
    return best;
}

} // namespace cybryd::graph
