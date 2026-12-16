// CyBryd - graph/Palette.cpp
// The palette of a profile (see Palette.h) and the "graph.palette" code generation target.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/graph/Palette.h"

#include "Program.h"

#include <cstdio>
#include <string>

namespace cybryd::graph {
namespace {

using cysigyr::TypeId;

std::string pinType(const ApiSurface& surface, TypeId id, const cysigyr::CallableSignature* callable) {
    if (callable != nullptr) {
        return "function";
    }
    // A fixed array, not a function-local std::unordered_map, which held heap memory until the process ended (see
    // primitiveOf in Program.cpp).
    struct PinName {
        u64 id;
        std::string_view name;
    };
    static const PinName names[] = {
        {TypeId::of<bool>().value(), "boolean"},
        {TypeId::of<i8>().value(), "number"},
        {TypeId::of<i16>().value(), "number"},
        {TypeId::of<i32>().value(), "number"},
        {TypeId::of<i64>().value(), "number"},
        {TypeId::of<u8>().value(), "number"},
        {TypeId::of<u16>().value(), "number"},
        {TypeId::of<u32>().value(), "number"},
        {TypeId::of<u64>().value(), "number"},
        {TypeId::of<f32>().value(), "number"},
        {TypeId::of<f64>().value(), "number"},
        {TypeId::of<std::string>().value(), "string"},
        {TypeId::of<std::string_view>().value(), "string"},
        {TypeId::of<cysokl::Name>().value(), "string"},
        {TypeId::of<cysokl::String>().value(), "string"},
        {TypeId::of<cysigyr::Vec2f>().value(), "Vec2"},
        {TypeId::of<cysigyr::Vec3f>().value(), "Vec3"},
        {TypeId::of<cysigyr::Vec4f>().value(), "Vec4"},
        {TypeId::of<cysigyr::Quatf>().value(), "Quat"},
        {TypeId::of<cysigyr::DVec3>().value(), "DVec3"},
        {TypeId::of<cysigyr::ScriptCallable>().value(), "function"},
    };
    for (const PinName& entry : names) {
        if (entry.id == id.value()) {
            return std::string(entry.name);
        }
    }
    for (const ExposedEnum& e : surface.enums()) {
        if (e.meta->id == id) {
            return "number";
        }
    }
    if (const ExposedType* t = surface.findType(id); t != nullptr && !t->isNamespace) {
        return std::string(t->scriptName);
    }
    return "any";
}

// Unused when CySigyr has no editor texts (CYSIGYR_WITH_EDITOR_META=0), and Clang says so.
[[maybe_unused]] const char* text(const char* s) noexcept { return s != nullptr ? s : ""; }

template <typename Meta>
void present(PaletteNode& node, const Meta& meta, std::string_view fallbackCategory) {
#if CYSIGYR_WITH_EDITOR_META
    node.category = text(meta.editor.category);
    node.displayName = text(meta.editor.displayName);
    node.tooltip = text(meta.editor.tooltip);
#else
    (void)meta;
#endif
    if (node.category.empty()) {
        node.category = std::string(fallbackCategory);
    }
    if (node.displayName.empty()) {
        node.displayName = node.type.empty() ? node.member : node.type + "." + node.member;
    }
}

PaletteNode builtin(std::string kind, std::string member, bool pure, std::string category, std::string display,
                    std::vector<PalettePin> inputs, std::vector<PalettePin> outputs) {
    PaletteNode n{};
    n.kind = std::move(kind);
    n.member = std::move(member);
    n.pure = pure;
    n.category = std::move(category);
    n.displayName = std::move(display);
    n.inputs = std::move(inputs);
    n.outputs = std::move(outputs);
    return n;
}

void builtins(Palette& p) {
    const PalettePin exec{"exec", "exec", false};
    const PalettePin then{"then", "exec", false};
    auto& n = p.nodes;
    n.push_back(builtin("entry", "", false, "Flow", "Entry", {}, {then}));
    n.push_back(builtin("return", "", false, "Flow", "Return", {exec, {"value", "any", true}}, {}));
    n.push_back(builtin("branch", "", false, "Flow", "Branch", {exec, {"cond", "any", false}},
                        {{"true", "exec", false}, {"false", "exec", false}}));
    n.push_back(builtin("while", "", false, "Flow", "While", {exec, {"cond", "any", false}},
                        {{"body", "exec", false}, {"done", "exec", false}}));
    n.push_back(builtin("for", "", false, "Flow", "For", {exec, {"first", "number", false}, {"last", "number", false}},
                        {{"body", "exec", false}, {"done", "exec", false}, {"index", "number", false}}));
    n.push_back(builtin("fail", "", false, "Flow", "Fail", {exec, {"message", "string", false}}, {}));
    n.push_back(builtin("const", "", true, "Values", "Constant", {}, {{"value", "any", false}}));
    n.push_back(builtin("var.get", "", true, "Values", "Get variable", {}, {{"value", "any", false}}));
    n.push_back(builtin("var.set", "", false, "Values", "Set variable", {exec, {"value", "any", true}},
                        {then, {"value", "any", false}}));
    n.push_back(builtin("function", "", true, "Values", "Function", {}, {{"value", "function", false}}));
    struct OpDef {
        std::string_view name, display, in, out;
        bool unary;
    };
    static constexpr OpDef ops[] = {
        {"add", "+", "number", "number", false},   {"sub", "-", "number", "number", false},
        {"mul", "*", "number", "number", false},   {"div", "/", "number", "number", false},
        {"mod", "%", "number", "number", false},   {"pow", "^", "number", "number", false},
        {"neg", "-x", "number", "number", true},   {"eq", "==", "any", "boolean", false},
        {"ne", "~=", "any", "boolean", false},     {"lt", "<", "any", "boolean", false},
        {"le", "<=", "any", "boolean", false},     {"gt", ">", "any", "boolean", false},
        {"ge", ">=", "any", "boolean", false},     {"and", "and", "any", "any", false},
        {"or", "or", "any", "any", false},         {"not", "not", "any", "boolean", true},
        {"concat", "..", "string", "string", false},
    };
    for (const OpDef& o : ops) {
        std::vector<PalettePin> in{{"a", std::string(o.in), false}};
        if (!o.unary) {
            in.push_back({"b", std::string(o.in), false});
        }
        n.push_back(builtin("op", std::string(o.name), true, "Operators", std::string(o.display), std::move(in),
                            {{"value", std::string(o.out), false}}));
    }
    static constexpr std::string_view mathTypes[] = {"Vec2", "Vec3", "Vec4", "Quat", "DVec3"};
    static constexpr u32 counts[] = {2, 3, 4, 4, 3};
    static constexpr std::string_view comps[] = {"x", "y", "z", "w"};
    for (usize i = 0; i < 5; ++i) {
        std::vector<PalettePin> in;
        for (u32 c = 0; c < counts[i]; ++c) {
            in.push_back({std::string(comps[c]), "number", false});
        }
        PaletteNode node = builtin("make", "", true, "Math", "Make " + std::string(mathTypes[i]), std::move(in),
                                   {{"value", std::string(mathTypes[i]), false}});
        node.type = std::string(mathTypes[i]);
        n.push_back(std::move(node));
    }
    for (const std::string_view c : comps) {
        n.push_back(builtin("component", std::string(c), true, "Math", "Component " + std::string(c),
                            {{"value", "any", false}}, {{"value", "number", false}}));
    }
}

void appendJsonString(std::string& out, std::string_view s) {
    out += '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += ch;
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
            out += buf;
        } else {
            out += ch;
        }
    }
    out += '"';
}

void appendPins(std::string& out, const std::vector<PalettePin>& pins) {
    out += '[';
    for (usize i = 0; i < pins.size(); ++i) {
        out += i == 0 ? "{" : ", {";
        out += "\"name\": ";
        appendJsonString(out, pins[i].name);
        out += ", \"type\": ";
        appendJsonString(out, pins[i].type);
        if (pins[i].optional) {
            out += ", \"optional\": true";
        }
        out += '}';
    }
    out += ']';
}

class PaletteTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "graph.palette"; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "Node palette of a profile for graph editors (JSON)";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        CodegenOutput out{};
        const std::string base = options.name.empty() ? surface.profile().desc.name : options.name;
        out.files.push_back(GeneratedFile{base + ".palette.json", toJson(buildPalette(surface))});
        return out;
    }
};

} // namespace

Palette buildPalette(const ApiSurface& surface) {
    Palette p{};
    p.profile = surface.profile().desc.name;
    builtins(p);
    const PalettePin exec{"exec", "exec", false};
    const PalettePin then{"then", "exec", false};
    for (const ExposedType& t : surface.types()) {
        const std::string typeName(t.scriptName);
        const std::string category = t.library.empty() ? typeName : t.library;
        if (t.isConstructible) {
            PaletteNode n{};
            n.kind = "new";
            n.type = typeName;
            n.library = t.library;
            n.inputs = {exec};
            n.outputs = {then, {"result", typeName, false}};
            present(n, *t.meta, category);
            n.displayName = "New " + typeName;
            p.nodes.push_back(std::move(n));
        }
        for (const ExposedMethod& m : t.methods) {
            PaletteNode n{};
            n.kind = "call";
            n.type = typeName;
            n.member = std::string(m.scriptName);
            n.library = t.library;
            n.pure = cysokl::hasAny(m.meta->flags, cysigyr::MethodFlags::Pure);
            if (!n.pure) {
                n.inputs.push_back(exec);
                n.outputs.push_back(then);
            }
            if (!m.isStatic) {
                n.inputs.push_back({"self", typeName, false});
            }
            for (const cysigyr::ParamMeta& param : m.meta->params) {
                n.inputs.push_back({param.name, pinType(surface, param.typeId, param.callable), param.hasDefault});
            }
            if (m.meta->returnTypeId != TypeId::of<void>()) {
                n.outputs.push_back({"result", pinType(surface, m.meta->returnTypeId, m.meta->returnCallable), false});
            }
            present(n, *m.meta, category);
            p.nodes.push_back(std::move(n));
        }
        for (const ExposedField& f : t.fields) {
            const std::string type = pinType(surface, f.meta->typeId, nullptr);
            PaletteNode get{};
            get.kind = "get";
            get.type = typeName;
            get.member = std::string(f.scriptName);
            get.library = t.library;
            get.pure = true;
            get.inputs = {{"self", typeName, false}};
            get.outputs = {{"value", type, false}};
            present(get, *f.meta, category);
            if (f.writable) {
                PaletteNode set = get;
                set.kind = "set";
                set.pure = false;
                set.inputs = {exec, {"self", typeName, false}, {"value", type, false}};
                set.outputs = {then};
                set.displayName = "Set " + set.displayName;
                p.nodes.push_back(std::move(get));
                p.nodes.push_back(std::move(set));
            } else {
                p.nodes.push_back(std::move(get));
            }
        }
        for (const ExposedSignal& s : t.signals) {
            PaletteNode n{};
            n.kind = "connect";
            n.type = typeName;
            n.member = std::string(s.scriptName);
            n.library = t.library;
            n.inputs = {exec, {"self", typeName, false}, {"handler", "function", false}};
            n.outputs = {then};
            present(n, *s.meta, category);
            std::string params;
            for (const cysigyr::ParamMeta& param : s.meta->params) {
                params += (params.empty() ? "" : ", ") + param.name + ": " + pinType(surface, param.typeId, param.callable);
            }
            if (n.tooltip.empty()) {
                n.tooltip = "Calls the handler with (" + params + ")";
            }
            p.nodes.push_back(std::move(n));
        }
    }
    for (const ExposedEnum& e : surface.enums()) {
        for (const cysigyr::EnumEntry& entry : e.meta->entries) {
            PaletteNode n{};
            n.kind = "enum";
            n.type = std::string(e.scriptName);
            n.member = entry.name;
            n.library = e.library;
            n.pure = true;
            n.outputs = {{"value", "number", false}};
            n.category = e.library.empty() ? n.type : e.library;
            n.displayName = n.type + "." + entry.name;
#if CYSIGYR_WITH_EDITOR_META
            if (entry.editor.displayName != nullptr && entry.editor.displayName[0] != '\0') {
                n.displayName = entry.editor.displayName;
            }
            n.tooltip = text(entry.editor.tooltip);
#endif
            p.nodes.push_back(std::move(n));
        }
    }
    return p;
}

std::string toJson(const Palette& palette) {
    std::string out = "{\n  \"format\": \"cybryd.palette\",\n  \"version\": 1,\n  \"profile\": ";
    appendJsonString(out, palette.profile);
    out += ",\n  \"nodes\": [";
    for (usize i = 0; i < palette.nodes.size(); ++i) {
        const PaletteNode& n = palette.nodes[i];
        out += i == 0 ? "\n    {" : ",\n    {";
        out += "\"kind\": ";
        appendJsonString(out, n.kind);
        if (!n.type.empty()) {
            out += ", \"type\": ";
            appendJsonString(out, n.type);
        }
        if (!n.member.empty()) {
            out += ", \"member\": ";
            appendJsonString(out, n.member);
        }
        out += n.pure ? ", \"pure\": true" : ", \"pure\": false";
        if (!n.library.empty()) {
            out += ", \"library\": ";
            appendJsonString(out, n.library);
        }
        out += ", \"category\": ";
        appendJsonString(out, n.category);
        out += ", \"displayName\": ";
        appendJsonString(out, n.displayName);
        if (!n.tooltip.empty()) {
            out += ", \"tooltip\": ";
            appendJsonString(out, n.tooltip);
        }
        out += ", \"inputs\": ";
        appendPins(out, n.inputs);
        out += ", \"outputs\": ";
        appendPins(out, n.outputs);
        out += '}';
    }
    out += "\n  ]\n}\n";
    return out;
}

const ICodegenTarget& paletteTarget() noexcept {
    static const PaletteTarget target;
    return target;
}

} // namespace cybryd::graph
