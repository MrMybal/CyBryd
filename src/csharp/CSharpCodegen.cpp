// CyBryd - csharp/CSharpCodegen.cpp
// The `cs.guest` target: typed C# bindings of a profile, one `<name>.cs` file compiled with the scripts, over the
// dynamic API of CyBryd.dll (Cy.*).
//
//   namespace <Name>                       PascalCase of the base name ("cy_math" -> CyMath)
//   public enum Mode : long { ... }        each exposed enum
//   public readonly struct Counter         each exposed type: wraps its CyObject (implicit conversions both ways),
//       New()                              constructible types
//       value { get; set; }                fields (set only when writable)
//       add(int amount, int times)         methods (static ones are static)
//       ConnectChanged(Delegate) / DisconnectChanged(long)
//   public static class Math               namespaces: static methods only
//
// Every wrapper resolves its reference once per script (a static field of the script's assembly) and calls Cy.*.
// Types: bool, integers, float / double, string, the math values (Vec2f -> Vec2, ...), enums, exposed types,
// callables as Delegate parameters. A member with any other type (callable results, unexposed types) is left out and
// listed as a comment and a note: the dynamic API still reaches it.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/csharp/CSharpRuntime.h"

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Codegen.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cybryd::csharp {
namespace {

using cysigyr::ParamMeta;
using cysigyr::TypeId;

enum class Kind : u8 {
    Void,
    Bool,
    Int,
    UInt64,
    Float,
    Str,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    DVec3,
    Enum,
    Object,
    Callable, ///< Parameters only.
};

struct Mapped {
    Kind kind = Kind::Void;
    std::string cs;
};

constexpr std::array<std::string_view, 77> kKeywords{
    "abstract", "as",       "base",      "bool",      "break",    "byte",     "case",       "catch",     "char",
    "checked",  "class",    "const",     "continue",  "decimal",  "default",  "delegate",   "do",        "double",
    "else",     "enum",     "event",     "explicit",  "extern",   "false",    "finally",    "fixed",     "float",
    "for",      "foreach",  "goto",      "if",        "implicit", "in",       "int",        "interface", "internal",
    "is",       "lock",     "long",      "namespace", "new",      "null",     "object",     "operator",  "out",
    "override", "params",   "private",   "protected", "public",   "readonly", "ref",        "return",    "sbyte",
    "sealed",   "short",    "sizeof",    "stackalloc", "static",  "string",   "struct",     "switch",    "this",
    "throw",    "true",     "try",       "typeof",    "uint",     "ulong",    "unchecked",  "unsafe",    "ushort",
    "using",    "virtual",  "void",      "volatile",  "while"};

bool isKeyword(std::string_view name) { return std::find(kKeywords.begin(), kKeywords.end(), name) != kKeywords.end(); }

/// A C# identifier from a script name ("game.Player" -> "game_Player"); empty when nothing is left.
std::string identifier(std::string_view name) {
    std::string id;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        id += ok ? c : '_';
    }
    if (!id.empty() && id[0] >= '0' && id[0] <= '9') {
        id.insert(id.begin(), '_');
    }
    return id;
}

/// An identifier usable as a member or parameter name (keywords escaped with @).
std::string member(std::string_view name) {
    std::string id = identifier(name);
    return !id.empty() && isKeyword(id) ? "@" + id : id;
}

/// PascalCase of a name's segments ("cy_math" -> "CyMath", "conf.full" -> "ConfFull").
std::string pascal(std::string_view name) {
    std::string out;
    bool start = true;
    for (const char c : name) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum) {
            start = true;
            continue;
        }
        out += start && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        start = false;
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) {
        out.insert(0, "Api");
    }
    return out;
}

std::string literal(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

class Writer {
public:
    Writer(const ApiSurface& surface, const CodegenOptions& options) : surface_(surface), options_(options) {
        const auto add = [this](TypeId id, Kind k, std::string_view cs) { types_[id.value()] = Mapped{k, std::string(cs)}; };
        add(TypeId::of<void>(), Kind::Void, "void");
        add(TypeId::of<bool>(), Kind::Bool, "bool");
        add(TypeId::of<i8>(), Kind::Int, "sbyte");
        add(TypeId::of<i16>(), Kind::Int, "short");
        add(TypeId::of<i32>(), Kind::Int, "int");
        add(TypeId::of<i64>(), Kind::Int, "long");
        add(TypeId::of<u8>(), Kind::Int, "byte");
        add(TypeId::of<u16>(), Kind::Int, "ushort");
        add(TypeId::of<u32>(), Kind::Int, "uint");
        add(TypeId::of<u64>(), Kind::UInt64, "ulong");
        add(TypeId::of<f32>(), Kind::Float, "float");
        add(TypeId::of<f64>(), Kind::Float, "double");
        for (const TypeId id : {TypeId::of<std::string>(), TypeId::of<std::string_view>(), TypeId::of<cysokl::Name>(),
                                TypeId::of<cysokl::String>()}) {
            add(id, Kind::Str, "string");
        }
        add(TypeId::of<cysigyr::Vec2f>(), Kind::Vec2, "Vec2");
        add(TypeId::of<cysigyr::Vec3f>(), Kind::Vec3, "Vec3");
        add(TypeId::of<cysigyr::Vec4f>(), Kind::Vec4, "Vec4");
        add(TypeId::of<cysigyr::Quatf>(), Kind::Quat, "Quat");
        add(TypeId::of<cysigyr::DVec3>(), Kind::DVec3, "DVec3");
        for (const ExposedEnum& e : surface.enums()) {
            const std::string id = identifier(e.scriptName);
            if (!id.empty()) {
                add(e.meta->id, Kind::Enum, id);
            }
        }
        for (const ExposedType& t : surface.types()) {
            const std::string id = identifier(t.scriptName);
            if (!t.isNamespace && !id.empty()) {
                add(t.typeId(), Kind::Object, id);
            }
        }
    }

    CodegenOutput run() {
        const std::string base = options_.name.empty() ? surface_.profile().desc.name : options_.name;
        const std::string& profile = surface_.profile().desc.name;
        out_ += "// <auto-generated />\n// CyBryd C# bindings for the profile \"" + profile + "\" (" + base +
                ".cs). Generated: do not edit, regenerate with\n// `cybrydc codegen cs.guest`. Compile it with the "
                "scripts that use it; needs CyBryd.dll (bridge version " + std::to_string(kBridgeVersion) + ").\n";
        out_ += "#nullable enable\n#pragma warning disable CS1591, IDE1006\nusing System;\nusing CyBryd;\n\n";
        out_ += "namespace " + pascal(base) + ";\n";
        for (const ExposedEnum& e : surface_.enums()) {
            if (selected(e.library)) {
                enumeration(e);
            }
        }
        for (const ExposedType& t : surface_.types()) {
            if (selected(t.library)) {
                type(t);
            }
        }
        CodegenOutput out;
        out.files.push_back({base + ".cs", std::move(out_)});
        out.notes = std::move(notes_);
        return out;
    }

private:
    bool selected(std::string_view library) const {
        return options_.libraries.empty() ||
               std::find(options_.libraries.begin(), options_.libraries.end(), library) != options_.libraries.end();
    }

    void enumeration(const ExposedEnum& e) {
        const std::string id = identifier(e.scriptName);
        if (id.empty()) {
            skip(e.scriptName, "the enum name is empty");
            return;
        }
        out_ += "\n/// <summary>enum <c>" + std::string(e.scriptName) + "</c></summary>\npublic enum " + id + " : long\n{\n";
        std::unordered_set<std::string> seen;
        for (const cysigyr::EnumEntry& entry : e.meta->entries) {
            const std::string name = member(entry.name);
            if (name.empty() || !seen.insert(name).second) {
                continue;
            }
            out_ += "    " + name + " = " + std::to_string(entry.value) + ",\n";
        }
        out_ += "}\n";
    }

    const Mapped* map(TypeId id, const cysigyr::CallableSignature* callable) const {
        if (callable != nullptr) {
            static const Mapped kDelegate{Kind::Callable, "Delegate"};
            return &kDelegate;
        }
        const auto it = types_.find(id.value());
        return it != types_.end() ? &it->second : nullptr;
    }

    static std::string toValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Enum: return "Value.Of((long)" + v + ")";
        case Kind::Object: return "Value.Of(" + v + ".Object)";
        case Kind::Callable: return "Value.Function(" + v + ")";
        case Kind::Int: return "Value.Of((long)" + v + ")";
        case Kind::Float: return "Value.Of((double)" + v + ")";
        case Kind::Void: return "Value.Void";
        default: return "Value.Of(" + v + ")";
        }
    }

    static std::string fromValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Bool: return v + ".AsBool()";
        case Kind::Int: return "(" + m.cs + ")" + v + ".AsLong()";
        case Kind::UInt64: return v + ".AsULong()";
        case Kind::Float: return "(" + m.cs + ")" + v + ".AsDouble()";
        case Kind::Str: return v + ".AsString() ?? string.Empty";
        case Kind::Vec2: return v + ".AsVec2()";
        case Kind::Vec3: return v + ".AsVec3()";
        case Kind::Vec4: return v + ".AsVec4()";
        case Kind::Quat: return v + ".AsQuat()";
        case Kind::DVec3: return v + ".AsDVec3()";
        case Kind::Enum: return "(" + m.cs + ")" + v + ".AsLong()";
        case Kind::Object: return "new " + m.cs + "(" + v + ".AsObject())";
        case Kind::Callable:
        case Kind::Void: break;
        }
        return v;
    }

    void type(const ExposedType& t) {
        const std::string id = identifier(t.scriptName);
        if (id.empty()) {
            skip(t.scriptName, "the type name is empty");
            return;
        }
        const std::string scriptName(t.scriptName);
        used_.clear();
        if (t.isNamespace) {
            out_ += "\n/// <summary>namespace <c>" + scriptName + "</c></summary>\n[CyHidden]\npublic static class " + id + "\n{\n";
        } else {
            out_ += "\n/// <summary>type <c>" + scriptName + "</c></summary>\n[CyHidden]\npublic readonly struct " + id + " : IEquatable<" +
                    id + ">\n{\n";
            out_ += "    public readonly CyObject Object;\n";
            out_ += "    public " + id + "(CyObject obj) => Object = obj;\n";
            out_ += "    public bool IsNull => Object.IsNull;\n";
            out_ += "    public static implicit operator CyObject(" + id + " x) => x.Object;\n";
            out_ += "    public static explicit operator " + id + "(CyObject o) => new(o);\n";
            out_ += "    public bool Equals(" + id + " other) => Object == other.Object;\n";
            out_ += "    public override bool Equals(object? obj) => obj is " + id + " x && Equals(x);\n";
            out_ += "    public override int GetHashCode() => Object.GetHashCode();\n";
            used_.insert({"Object", "IsNull", "Equals", "GetHashCode", "TypeRef", "ToString", id});
        }
        out_ += "    private static CyRef s_type;\n";
        out_ += "    public static CyRef TypeRef => s_type.IsValid ? s_type : (s_type = Cy.Type(" + literal(scriptName) + "));\n";
        if (t.isConstructible && !t.isNamespace) {
            out_ += "    /// <summary>A new object owned by the script.</summary>\n";
            out_ += "    public static " + id + " New() => new(Cy.Construct(TypeRef));\n";
            used_.insert("New");
        }
        usize index = 0;
        for (const ExposedField& f : t.fields) {
            field(t, id, f, index++);
        }
        for (const ExposedMethod& m : t.methods) {
            method(t, m, index++);
        }
        for (const ExposedSignal& s : t.signals) {
            signal(t, s, index++);
        }
        out_ += "}\n";
    }

    bool claim(const ExposedType& t, std::string_view scriptMember, const std::string& name) {
        if (name.empty() || name == "@" || !used_.insert(name).second) {
            skipMember(t, scriptMember, "the C# name is empty or already used");
            return false;
        }
        return true;
    }

    void field(const ExposedType& t, const std::string& id, const ExposedField& f, usize index) {
        const std::string name = member(f.scriptName);
        const Mapped* m = map(f.meta->typeId, nullptr);
        if (m == nullptr || m->kind == Kind::Void || m->kind == Kind::Callable) {
            skipMember(t, f.scriptName, "field type has no typed wrapper");
            return;
        }
        if (t.isNamespace || name == id || !claim(t, f.scriptName, name)) {
            if (t.isNamespace || name == id) {
                skipMember(t, f.scriptName, "the field has no typed wrapper here");
            }
            return;
        }
        const std::string cache = "s_f" + std::to_string(index);
        const std::string ref = "(" + cache + ".IsValid ? " + cache + " : (" + cache + " = Cy.Field(TypeRef, " +
                                literal(f.scriptName) + ")))";
        out_ += "    private static CyRef " + cache + ";\n";
        out_ += "    public " + m->cs + " " + name + "\n    {\n        get => " + fromValue(*m, "Cy.Get(" + ref + ", Object)") +
                ";\n";
        if (f.writable) {
            out_ += "        set => Cy.Set(" + ref + ", Object, " + toValue(*m, "value") + ");\n";
        }
        out_ += "    }\n";
    }

    void method(const ExposedType& t, const ExposedMethod& em, usize index) {
        const std::string name = member(em.scriptName);
        const Mapped* ret = map(em.meta->returnTypeId, em.meta->returnCallable);
        if (ret == nullptr || ret->kind == Kind::Callable) {
            skipMember(t, em.scriptName, "return type has no typed wrapper");
            return;
        }
        std::vector<std::pair<const Mapped*, std::string>> params;
        std::unordered_set<std::string> names;
        for (usize i = 0; i < em.meta->params.size(); ++i) {
            const ParamMeta& p = em.meta->params[i];
            const Mapped* m = map(p.typeId, p.callable);
            if (m == nullptr || m->kind == Kind::Void) {
                skipMember(t, em.scriptName, "a parameter type has no typed wrapper");
                return;
            }
            std::string pname = member(p.name);
            if (pname.empty() || pname == "cyArgs" || !names.insert(pname).second) {
                pname = "arg" + std::to_string(i);
            }
            params.emplace_back(m, pname);
        }
        if (!claim(t, em.scriptName, name)) {
            return;
        }
        const bool isStatic = em.isStatic || t.isNamespace;
        const std::string cache = "s_m" + std::to_string(index);
        std::string signature;
        std::string args;
        for (const auto& [m, pname] : params) {
            signature += (signature.empty() ? "" : ", ") + m->cs + " " + pname;
            args += ", " + toValue(*m, pname);
        }
        out_ += "    private static CyRef " + cache + ";\n";
        out_ += "    public " + std::string(isStatic ? "static " : "") + ret->cs + " " + name + "(" + signature + ")\n    {\n";
        out_ += "        if (!" + cache + ".IsValid) " + cache + " = Cy.Method(TypeRef, " + literal(em.scriptName) + ");\n";
        const std::string call = "Cy.Call(" + cache + ", " + (isStatic ? std::string("default") : std::string("Object")) + args + ")";
        if (ret->kind == Kind::Void) {
            out_ += "        " + call + ";\n    }\n";
        } else {
            out_ += "        return " + fromValue(*ret, call) + ";\n    }\n";
        }
    }

    void signal(const ExposedType& t, const ExposedSignal& s, usize index) {
        const std::string pascalName = pascal(s.scriptName);
        if (t.isNamespace) {
            skipMember(t, s.scriptName, "the signal has no typed wrapper");
            return;
        }
        if (!claim(t, s.scriptName, "Connect" + pascalName) || !claim(t, s.scriptName, "Disconnect" + pascalName)) {
            return;
        }
        const std::string cache = "s_s" + std::to_string(index);
        const std::string ref = "(" + cache + ".IsValid ? " + cache + " : (" + cache + " = Cy.Signal(TypeRef, " +
                                literal(s.scriptName) + ")))";
        out_ += "    private static CyRef " + cache + ";\n";
        out_ += "    /// <summary>Connects a listener to <c>" + std::string(s.scriptName) +
                "</c>: its parameters receive the signal's arguments.</summary>\n";
        out_ += "    public long Connect" + pascalName + "(Delegate listener) => Cy.Connect(" + ref + ", Object, listener);\n";
        out_ += "    public void Disconnect" + pascalName + "(long connection) => Cy.Disconnect(" + ref +
                ", Object, connection);\n";
    }

    void skipMember(const ExposedType& t, std::string_view m, std::string_view why) {
        skip(std::string(t.scriptName) + "." + std::string(m), why);
    }

    void skip(std::string_view what, std::string_view why) {
        const std::string line = "skipped " + std::string(what) + ": " + std::string(why);
        out_ += "// " + line + " (use the dynamic API)\n";
        notes_.push_back(line);
    }

    const ApiSurface& surface_;
    const CodegenOptions& options_;
    std::unordered_map<u64, Mapped> types_;
    std::unordered_set<std::string> used_;
    std::string out_;
    std::vector<std::string> notes_;
};

class GuestTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return kGuestTarget; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "Typed C# bindings of a profile over CyBryd.dll: <name>.cs";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        try {
            return Writer(surface, options).run();
        } catch (const std::bad_alloc&) {
            return Status(ErrorCode::OutOfMemory, "Out of memory while generating C# bindings");
        }
    }
};

} // namespace

const ICodegenTarget& guestBindingsTarget() {
    static const GuestTarget target;
    return target;
}

} // namespace cybryd::csharp
