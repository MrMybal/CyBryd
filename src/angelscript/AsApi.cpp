// CyBryd - angelscript/AsApi.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "AsApi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cybryd::angelscript::detail {
namespace {

using cysigyr::CallableSignature;
using cysigyr::ParamMeta;
using cysigyr::TypeId;
using Kind = AsMemberRef::Kind;

constexpr std::string_view kMath = R"(// Math values (value types). Vec3f is Vec3; DVec3 keeps f64.
class Vec2 {
    float x; float y;
    Vec2(); Vec2(float x, float y);
    Vec2 opAdd(const Vec2 &in) const; Vec2 opSub(const Vec2 &in) const; Vec2 opNeg() const;
    Vec2 opMul(float) const; Vec2 opMul_r(float) const; Vec2 opMul(const Vec2 &in) const;
    Vec2 opDiv(float) const; Vec2 opDiv(const Vec2 &in) const; bool opEquals(const Vec2 &in) const;
    float length() const; float dot(const Vec2 &in) const; Vec2 normalized() const;
}
class Vec3 {
    float x; float y; float z;
    Vec3(); Vec3(float x, float y, float z);
    Vec3 opAdd(const Vec3 &in) const; Vec3 opSub(const Vec3 &in) const; Vec3 opNeg() const;
    Vec3 opMul(float) const; Vec3 opMul_r(float) const; Vec3 opMul(const Vec3 &in) const;
    Vec3 opDiv(float) const; Vec3 opDiv(const Vec3 &in) const; bool opEquals(const Vec3 &in) const;
    float length() const; float dot(const Vec3 &in) const; Vec3 normalized() const; Vec3 cross(const Vec3 &in) const;
}
class Vec4 {
    float x; float y; float z; float w;
    Vec4(); Vec4(float x, float y, float z, float w);
    Vec4 opAdd(const Vec4 &in) const; Vec4 opSub(const Vec4 &in) const; Vec4 opNeg() const;
    Vec4 opMul(float) const; Vec4 opMul_r(float) const; Vec4 opMul(const Vec4 &in) const;
    Vec4 opDiv(float) const; Vec4 opDiv(const Vec4 &in) const; bool opEquals(const Vec4 &in) const;
    float length() const; float dot(const Vec4 &in) const; Vec4 normalized() const;
}
class DVec3 {
    double x; double y; double z;
    DVec3(); DVec3(double x, double y, double z);
    DVec3 opAdd(const DVec3 &in) const; DVec3 opSub(const DVec3 &in) const; DVec3 opNeg() const;
    DVec3 opMul(double) const; DVec3 opMul_r(double) const; DVec3 opMul(const DVec3 &in) const;
    DVec3 opDiv(double) const; DVec3 opDiv(const DVec3 &in) const; bool opEquals(const DVec3 &in) const;
    double length() const; double dot(const DVec3 &in) const; DVec3 normalized() const; Vec3 toVec3() const;
}
class Quat {
    float x; float y; float z; float w;
    Quat(); Quat(float x, float y, float z, float w);
    Quat opMul(const Quat &in) const; Vec3 opMul(const Vec3 &in) const; bool opEquals(const Quat &in) const;
    float length() const; Quat normalized() const; Quat conjugate() const; Vec3 rotate(const Vec3 &in) const;
}
namespace Quat { Quat identity(); Quat fromAxisAngle(const Vec3 &in axis, float radians); }
namespace DVec3 { DVec3 fromVec3(const Vec3 &in v); }
)";

bool isAsIdentifier(std::string_view name) {
    static constexpr std::array<std::string_view, 48> kKeywords{
        "and",    "auto",   "bool",   "break",  "case",    "cast",    "catch",    "class",  "const",  "continue",
        "default", "do",    "double", "else",   "enum",    "false",   "float",    "for",    "funcdef", "if",
        "import", "in",     "inout",  "int",    "int8",    "int16",   "int32",    "int64",  "interface", "is",
        "mixin",  "namespace", "not", "null",   "or",      "out",     "private",  "protected", "return", "switch",
        "true",   "try",    "typedef", "uint",  "void",    "while",   "xor",      "this"};
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return std::find(kKeywords.begin(), kKeywords.end(), name) == kKeywords.end() && name.substr(0, 4) != "uint";
}

class Builder {
public:
    explicit Builder(const ApiSurface& surface) : surface_(surface) {
        const auto add = [this](TypeId id, std::string_view decl) { names_[id.value()] = std::string(decl); };
        add(TypeId::of<void>(), "void");
        add(TypeId::of<bool>(), "bool");
        add(TypeId::of<i8>(), "int8");
        add(TypeId::of<i16>(), "int16");
        add(TypeId::of<i32>(), "int");
        add(TypeId::of<i64>(), "int64");
        add(TypeId::of<u8>(), "uint8");
        add(TypeId::of<u16>(), "uint16");
        add(TypeId::of<u32>(), "uint");
        add(TypeId::of<u64>(), "uint64");
        add(TypeId::of<f32>(), "float");
        add(TypeId::of<f64>(), "double");
        for (const TypeId id : {TypeId::of<std::string>(), TypeId::of<std::string_view>(), TypeId::of<cysokl::Name>(),
                                TypeId::of<cysokl::String>()}) {
            add(id, "string");
        }
        add(TypeId::of<cysigyr::Vec2f>(), "Vec2");
        add(TypeId::of<cysigyr::Vec3f>(), "Vec3");
        add(TypeId::of<cysigyr::Vec4f>(), "Vec4");
        add(TypeId::of<cysigyr::Quatf>(), "Quat");
        add(TypeId::of<cysigyr::DVec3>(), "DVec3");
        for (const std::string_view reserved : {"string", "array", "Vec2", "Vec3", "Vec4", "Quat", "DVec3"}) {
            taken_.insert(std::string(reserved));
        }
    }

    AsPlan run() {
        for (const ExposedEnum& e : surface_.enums()) {
            addEnum(e);
        }
        for (const ExposedType& t : surface_.types()) {
            if (!t.isNamespace && claim(t.scriptName, "type")) {
                names_[t.typeId().value()] = std::string(t.scriptName) + "@";
                classTypes_.push_back(&t);
            }
        }
        for (const ExposedType* t : classTypes_) {
            addClass(*t);
        }
        // Explicit casts from each base handle to the derived types: cast<DerivedCounter>(c).
        for (const AsClass& derived : plan_.classes) {
            for (const std::string& a : derived.ancestors) {
                for (AsClass& base : plan_.classes) {
                    if (base.name == a) {
                        base.behaviours.push_back({derived.name + "@ opCast()", {Kind::Downcast, derived.name, {}}});
                    }
                }
            }
        }
        for (const ExposedType& t : surface_.types()) {
            addStatics(t);
        }
        return std::move(plan_);
    }

private:
    bool claim(std::string_view name, std::string_view what) {
        if (!isAsIdentifier(name)) {
            plan_.skipped.push_back(std::string(what) + " " + std::string(name) + ": not an AngelScript identifier");
            return false;
        }
        if (!taken_.insert(std::string(name)).second) {
            plan_.skipped.push_back(std::string(what) + " " + std::string(name) + ": the name is already used");
            return false;
        }
        return true;
    }

    void addEnum(const ExposedEnum& e) {
        if (!claim(e.scriptName, "enum")) {
            return;
        }
        AsEnum out;
        out.name = std::string(e.scriptName);
        const auto it = names_.find(e.meta->underlyingTypeId.value());
        out.underlying = it != names_.end() && it->second != "bool" && it->second != "float" && it->second != "double"
                             ? it->second
                             : std::string("int");
        if (out.underlying == "int") {
            out.underlying = "int32";
        } else if (out.underlying == "uint") {
            out.underlying = "uint32";
        }
        for (const cysigyr::EnumEntry& entry : e.meta->entries) {
            if (isAsIdentifier(entry.name)) {
                out.values.emplace_back(entry.name, entry.value);
            } else {
                plan_.skipped.push_back("enum value " + out.name + "." + entry.name + ": not an AngelScript identifier");
            }
        }
        names_[e.meta->id.value()] = out.name;
        enumMeta_[out.name] = e.meta.get();
        plan_.enums.push_back(std::move(out));
    }

    /// AngelScript type of a value, nullopt when it does not map.
    std::optional<std::string> typeDecl(TypeId id, const CallableSignature* callable) {
        if (callable != nullptr) {
            std::optional<std::string> fn = funcdef(*callable);
            if (!fn) {
                return std::nullopt;
            }
            return *fn + "@";
        }
        const auto it = names_.find(id.value());
        if (it == names_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    static std::string simpleName(std::string decl) {
        if (!decl.empty() && decl.back() == '@') {
            decl.pop_back();
        }
        return decl;
    }

    /// Name of the funcdef for a typed callable (registered once).
    std::optional<std::string> funcdef(const CallableSignature& sig) {
        std::optional<std::string> ret = typeDecl(sig.returnTypeId, nullptr);
        if (!ret) {
            return std::nullopt;
        }
        std::string name = "fn_" + simpleName(*ret);
        std::string params;
        for (const TypeId p : sig.params()) {
            std::optional<std::string> decl = typeDecl(p, nullptr);
            if (!decl || *decl == "void") {
                return std::nullopt;
            }
            name += "_" + simpleName(*decl);
            params += params.empty() ? "" : ", ";
            params += *decl;
        }
        if (funcdefs_.insert(name).second) {
            plan_.funcdefs.push_back(*ret + " " + name + "(" + params + ")");
        }
        return name;
    }

    /// Signal handle type for a signal's parameters.
    std::optional<std::string> signalType(const cysokl::SmallVector<ParamMeta, 8>& params) {
        std::string name = "Signal";
        std::string fnName = "fn_void";
        std::string fnParams;
        for (const ParamMeta& p : params) {
            std::optional<std::string> decl = typeDecl(p.typeId, p.callable);
            if (!decl || *decl == "void") {
                return std::nullopt;
            }
            name += "_" + simpleName(*decl);
            fnName += "_" + simpleName(*decl);
            fnParams += fnParams.empty() ? "" : ", ";
            fnParams += *decl;
        }
        if (signals_.insert(name).second) {
            if (funcdefs_.insert(fnName).second) {
                plan_.funcdefs.push_back("void " + fnName + "(" + fnParams + ")");
            }
            plan_.signals.push_back({name, fnName});
        }
        return name + "@";
    }

    /// AngelScript literal of a default argument, nullopt when there is none.
    std::optional<std::string> literal(const Variant& v, const std::string& type) const {
        using K = cysigyr::VariantKind;
        switch (v.kind()) {
        case K::Bool:
            return v.asBool().value_or(false) ? "true" : "false";
        case K::I8:
        case K::I16:
        case K::I32:
        case K::I64:
        case K::U8:
        case K::U16:
        case K::U32:
        case K::U64:
            if (const auto i = v.asI64()) {
                return std::to_string(*i);
            }
            return std::nullopt;
        case K::F32:
        case K::F64: {
            const double d = v.asF64().value_or(0.0);
            if (!std::isfinite(d)) {
                return std::nullopt;
            }
            char buffer[40];
            std::snprintf(buffer, sizeof(buffer), "%.17g", d);
            std::string text = buffer;
            if (text.find_first_of(".e") == std::string::npos) {
                text += ".0";
            }
            return type == "float" ? text + "f" : text;
        }
        case K::StringView:
        case K::OwnedString:
        case K::Name: {
            std::string text = "\"";
            const std::string_view s = v.kind() == K::Name ? v.tryGet<cysokl::Name>().value_or(cysokl::Name{}).view()
                                                           : v.asStringView().value_or("");
            for (const char c : s) {
                if (c == '"' || c == '\\') {
                    text += '\\';
                }
                text += c;
            }
            return text + "\"";
        }
        case K::Enum: {
            const auto meta = enumMeta_.find(type);
            const auto e = v.tryGet<cysigyr::EnumValue>();
            if (meta == enumMeta_.end() || !e) {
                return std::nullopt;
            }
            const cysigyr::EnumEntry* entry = meta->second->findByValue(e->value);
            return entry != nullptr ? std::optional<std::string>(type + "::" + entry->name) : std::nullopt;
        }
        default:
            return std::nullopt;
        }
    }

    /// "(int amount, int times = 1)", nullopt when a parameter does not map.
    std::optional<std::string> paramList(const cysokl::SmallVector<ParamMeta, 8>& params) {
        std::string text = "(";
        for (usize i = 0; i < params.size(); ++i) {
            const ParamMeta& p = params[i];
            std::optional<std::string> decl = typeDecl(p.typeId, p.callable);
            if (!decl || *decl == "void") {
                return std::nullopt;
            }
            text += i == 0 ? "" : ", ";
            text += *decl;
            if (isAsIdentifier(p.name)) {
                text += " " + p.name;
            }
            if (p.hasDefault) { // AngelScript defaults must be trailing
                bool trailing = true;
                for (usize j = i; j < params.size(); ++j) {
                    trailing = trailing && params[j].hasDefault;
                }
                if (trailing) {
                    if (std::optional<std::string> lit = literal(p.defaultValue, *decl)) {
                        text += " = " + *lit;
                    }
                }
            }
        }
        return text + ")";
    }

    void skip(const ExposedType& t, std::string_view member, std::string_view reason) {
        plan_.skipped.push_back(std::string(t.scriptName) + "." + std::string(member) + ": " + std::string(reason));
    }

    /// Instance members of `t` and of its exposed bases (own first), into `out`.
    void collectMembers(const ExposedType& owner, const ExposedType& t, AsClass& out,
                        std::unordered_set<std::string>& seen) {
        for (const ExposedField& f : t.fields) {
            if (!isAsIdentifier(f.scriptName) || !seen.insert(std::string(f.scriptName)).second) {
                continue;
            }
            std::optional<std::string> decl = typeDecl(f.meta->typeId, nullptr);
            if (!decl || *decl == "void") {
                skip(owner, f.scriptName, "field type has no AngelScript equivalent");
                continue;
            }
            const std::string name(f.scriptName);
            out.methods.push_back({*decl + " get_" + name + "() const property", {Kind::Get, std::string(owner.scriptName), name}});
            if (f.writable) {
                out.methods.push_back(
                    {"void set_" + name + "(" + *decl + " value) property", {Kind::Set, std::string(owner.scriptName), name}});
            }
        }
        for (const ExposedSignal& s : t.signals) {
            if (!isAsIdentifier(s.scriptName) || !seen.insert(std::string(s.scriptName)).second) {
                continue;
            }
            std::optional<std::string> type = signalType(s.meta->params);
            if (!type) {
                skip(owner, s.scriptName, "signal parameters have no AngelScript equivalent");
                continue;
            }
            const std::string name(s.scriptName);
            out.methods.push_back(
                {*type + " get_" + name + "() const property", {Kind::Signal, std::string(owner.scriptName), name}});
        }
        for (const ExposedMethod& m : t.methods) {
            if (m.isStatic || !isAsIdentifier(m.scriptName) || !seen.insert(std::string(m.scriptName)).second) {
                continue;
            }
            std::optional<std::string> ret = typeDecl(m.meta->returnTypeId, m.meta->returnCallable);
            std::optional<std::string> params = paramList(m.meta->params);
            if (!ret || !params) {
                skip(owner, m.scriptName, "a parameter or the result has no AngelScript equivalent");
                continue;
            }
            out.methods.push_back({*ret + " " + std::string(m.scriptName) + *params,
                                   {Kind::Method, std::string(owner.scriptName), std::string(m.scriptName)}});
        }
        for (const u32 base : t.bases) {
            collectMembers(owner, surface_.types()[base], out, seen);
        }
    }

    void ancestorsOf(const ExposedType& t, std::vector<std::string>& out) const {
        for (const u32 base : t.bases) {
            const ExposedType& b = surface_.types()[base];
            const auto it = names_.find(b.typeId().value());
            if (!b.isNamespace && it != names_.end() &&
                std::find(out.begin(), out.end(), std::string(b.scriptName)) == out.end()) {
                out.emplace_back(b.scriptName);
            }
            ancestorsOf(b, out);
        }
    }

    void addClass(const ExposedType& t) {
        AsClass out;
        out.name = std::string(t.scriptName);
        out.constructible = t.isConstructible;
        ancestorsOf(t, out.ancestors);
        std::unordered_set<std::string> seen;
        collectMembers(t, t, out, seen);
        if (out.constructible) {
            out.behaviours.push_back({out.name + "@ f()", {Kind::Factory, out.name, {}}});
        }
        for (const std::string& a : out.ancestors) {
            out.behaviours.push_back({a + "@ opImplCast()", {Kind::Upcast, a, {}}});
        }
        plan_.classes.push_back(std::move(out));
    }

    void addStatics(const ExposedType& t) {
        const bool hasStatics = std::any_of(t.methods.begin(), t.methods.end(),
                                            [](const ExposedMethod& m) { return m.isStatic; });
        if (!hasStatics) {
            return;
        }
        // A class keeps its statics in a namespace of the same name; a namespace type claims its name here.
        const bool isClass = std::find(classTypes_.begin(), classTypes_.end(), &t) != classTypes_.end();
        if (!isClass && (t.isNamespace ? !claim(t.scriptName, "namespace") : true)) {
            return;
        }
        AsNamespace ns;
        ns.name = std::string(t.scriptName);
        for (const ExposedMethod& m : t.methods) {
            if (!m.isStatic || !isAsIdentifier(m.scriptName)) {
                continue;
            }
            std::optional<std::string> ret = typeDecl(m.meta->returnTypeId, m.meta->returnCallable);
            std::optional<std::string> params = paramList(m.meta->params);
            if (!ret || !params) {
                skip(t, m.scriptName, "a parameter or the result has no AngelScript equivalent");
                continue;
            }
            ns.functions.push_back(
                {*ret + " " + std::string(m.scriptName) + *params, {Kind::Static, ns.name, std::string(m.scriptName)}});
        }
        if (!ns.functions.empty()) {
            plan_.namespaces.push_back(std::move(ns));
        }
    }

    const ApiSurface& surface_;
    AsPlan plan_;
    std::unordered_map<u64, std::string> names_;
    std::unordered_map<std::string, const cysigyr::EnumMeta*> enumMeta_;
    std::unordered_set<std::string> taken_;
    std::unordered_set<std::string> funcdefs_;
    std::unordered_set<std::string> signals_;
    std::vector<const ExposedType*> classTypes_;
};

} // namespace

AsPlan buildPlan(const ApiSurface& surface) { return Builder(surface).run(); }

std::string_view mathDeclarations() noexcept { return kMath; }

} // namespace cybryd::angelscript::detail
