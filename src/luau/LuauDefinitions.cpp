// CyBryd - luau/LuauDefinitions.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/luau/LuauDefinitions.h"

#include <array>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd::luau {
namespace {

using cysigyr::CallableSignature;
using cysigyr::ParamMeta;

constexpr std::string_view kPrelude = R"(-- Math values added by the CyBryd Luau runtime. Vec3f is Luau's own `vector`.
declare extern type Vec2 with
    x: number
    y: number
    function length(self): number
    function dot(self, other: Vec2): number
    function normalized(self): Vec2
    function __add(self, other: Vec2): Vec2
    function __sub(self, other: Vec2): Vec2
    function __mul(self, other: Vec2 | number): Vec2
    function __div(self, other: Vec2 | number): Vec2
    function __unm(self): Vec2
end

declare extern type Vec4 with
    x: number
    y: number
    z: number
    w: number
    function length(self): number
    function dot(self, other: Vec4): number
    function normalized(self): Vec4
    function __add(self, other: Vec4): Vec4
    function __sub(self, other: Vec4): Vec4
    function __mul(self, other: Vec4 | number): Vec4
    function __div(self, other: Vec4 | number): Vec4
    function __unm(self): Vec4
end

declare extern type DVec3 with
    x: number
    y: number
    z: number
    function length(self): number
    function dot(self, other: DVec3): number
    function normalized(self): DVec3
    function toVector(self): vector
    function __add(self, other: DVec3): DVec3
    function __sub(self, other: DVec3): DVec3
    function __mul(self, other: DVec3 | number): DVec3
    function __div(self, other: DVec3 | number): DVec3
    function __unm(self): DVec3
end

declare extern type Quat with
    x: number
    y: number
    z: number
    w: number
    function length(self): number
    function normalized(self): Quat
    function conjugate(self): Quat
    function rotate(self, v: vector): vector
    __mul: ((Quat, Quat) -> Quat) & ((Quat, vector) -> vector)
end

-- A whole number that a number does not hold for sure, more than 2^53 from zero: what C++ gives as a 64-bit integer
-- (an identifier, a hash) is one there. It can be kept, compared with another, used as a key and given back.
declare extern type Int64 with
    function toNumber(self): number
    function __lt(self, other: Int64): boolean
    function __le(self, other: Int64): boolean
end

declare Int64: { parse: (text: string) -> number | Int64 }
declare Vec2: { new: (x: number?, y: number?) -> Vec2 }
declare Vec4: { new: (x: number?, y: number?, z: number?, w: number?) -> Vec4 }
declare DVec3: { new: (x: number?, y: number?, z: number?) -> DVec3, fromVector: (v: vector) -> DVec3 }
declare Quat: {
    new: (x: number?, y: number?, z: number?, w: number?) -> Quat,
    identity: Quat,
    fromAxisAngle: (axis: vector, radians: number) -> Quat,
}
)";

constexpr std::array<std::string_view, 5> kReservedGlobals{"Vec2", "Vec4", "Quat", "DVec3", "Int64"};

bool isReserved(std::string_view name) {
    for (const std::string_view r : kReservedGlobals) {
        if (r == name) {
            return true;
        }
    }
    return false;
}

bool isIdentifier(std::string_view name) {
    static constexpr std::array<std::string_view, 21> kKeywords{
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "if", "in",
        "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    for (const std::string_view k : kKeywords) {
        if (k == name) {
            return false;
        }
    }
    return true;
}

class Writer {
public:
    explicit Writer(const ApiSurface& surface) : surface_(surface) {
        using cysigyr::TypeId;
        const auto add = [this](TypeId id, std::string_view luau) { names_[id.value()] = std::string(luau); };
        add(TypeId::of<void>(), "()");
        add(TypeId::of<bool>(), "boolean");
        for (const TypeId id : {TypeId::of<i8>(), TypeId::of<i16>(), TypeId::of<i32>(), TypeId::of<i64>(),
                                TypeId::of<u8>(), TypeId::of<u16>(), TypeId::of<u32>(), TypeId::of<u64>(),
                                TypeId::of<f32>(), TypeId::of<f64>()}) {
            add(id, "number");
        }
        for (const TypeId id : {TypeId::of<std::string>(), TypeId::of<std::string_view>(), TypeId::of<cysokl::Name>(),
                                TypeId::of<cysokl::String>()}) {
            add(id, "string");
        }
        add(TypeId::of<cysigyr::Vec2f>(), "Vec2");
        add(TypeId::of<cysigyr::Vec3f>(), "vector");
        add(TypeId::of<cysigyr::Vec4f>(), "Vec4");
        add(TypeId::of<cysigyr::Quatf>(), "Quat");
        add(TypeId::of<cysigyr::DVec3>(), "DVec3");
        add(TypeId::of<cysigyr::ScriptCallable>(), "(...any) -> ...any");
        for (const ExposedEnum& e : surface.enums()) {
            if (!isReserved(e.scriptName) && isIdentifier(e.scriptName)) {
                names_[e.meta->id.value()] = std::string(e.scriptName);
            }
        }
        for (const ExposedType& t : surface.types()) {
            if (!t.isNamespace && !isReserved(t.scriptName) && isIdentifier(t.scriptName)) {
                names_[t.typeId().value()] = std::string(t.scriptName);
            }
        }
    }

    std::string run() {
        out_ += "-- Luau definitions generated by CyBryd for the profile \"";
        out_ += surface_.profile().desc.name;
        out_ += "\". Do not edit: regenerate from the API surface.\n\n";
        out_ += kPrelude;
        enums();
        const std::span<const ExposedType> types = surface_.types();
        std::vector<bool> done(types.size(), false);
        for (usize i = 0; i < types.size(); ++i) {
            classInOrder(static_cast<u32>(i), done);
        }
        for (const ExposedType& t : types) {
            globalTable(t);
        }
        return std::move(out_);
    }

private:
    std::string typeName(cysigyr::TypeId id, const CallableSignature* callable) const {
        if (callable != nullptr) {
            return signatureType(*callable);
        }
        const auto it = names_.find(id.value());
        return it != names_.end() ? it->second : std::string("any");
    }

    std::string signatureType(const CallableSignature& sig) const {
        std::string text = "(";
        bool first = true;
        for (const cysigyr::TypeId p : sig.params()) {
            text += first ? "" : ", ";
            first = false;
            text += typeName(p, nullptr);
        }
        text += ") -> ";
        text += typeName(sig.returnTypeId, nullptr);
        return text;
    }

    std::string params(const cysokl::SmallVector<ParamMeta, 8>& list, bool withSelf) const {
        std::string text;
        bool first = true;
        if (withSelf) {
            text += "self";
            first = false;
        }
        for (const ParamMeta& p : list) {
            text += first ? "" : ", ";
            first = false;
            if (isIdentifier(p.name)) {
                text += p.name;
                text += ": ";
            }
            std::string type = typeName(p.typeId, p.callable);
            if (p.hasDefault) {
                type = type.find("->") != std::string::npos ? "(" + type + ")?" : type + "?";
            }
            text += type;
        }
        return text;
    }

    void enums() {
        for (const ExposedEnum& e : surface_.enums()) {
            if (isReserved(e.scriptName) || !isIdentifier(e.scriptName)) {
                skipped("enum", e.scriptName);
                continue;
            }
            out_ += "\ntype ";
            out_ += e.scriptName;
            out_ += " = number\ndeclare ";
            out_ += e.scriptName;
            out_ += ": {\n";
            for (const cysigyr::EnumEntry& entry : e.meta->entries) {
                if (!isIdentifier(entry.name)) {
                    out_ += "    -- skipped: \"" + entry.name + "\" is not a Luau identifier\n";
                    continue;
                }
                out_ += "    " + entry.name + ": " + std::string(e.scriptName) + ", -- " +
                        std::to_string(entry.value) + "\n";
            }
            out_ += "}\n";
        }
    }

    void classInOrder(u32 index, std::vector<bool>& done) {
        if (done[index]) {
            return;
        }
        done[index] = true;
        const ExposedType& t = surface_.types()[index];
        for (const u32 base : t.bases) {
            classInOrder(base, done);
        }
        declareClass(t);
    }

    void declareClass(const ExposedType& t) {
        if (t.isNamespace) {
            return;
        }
        if (isReserved(t.scriptName) || !isIdentifier(t.scriptName)) {
            skipped("type", t.scriptName);
            return;
        }
        out_ += "\ndeclare extern type ";
        out_ += t.scriptName;
        if (!t.bases.empty()) {
            const ExposedType& base = surface_.types()[t.bases.front()];
            if (!base.isNamespace && !isReserved(base.scriptName) && isIdentifier(base.scriptName)) {
                out_ += " extends ";
                out_ += base.scriptName;
            }
        }
        out_ += " with\n";
        for (const ExposedField& f : t.fields) {
            if (!member(f.scriptName)) {
                continue;
            }
            out_ += f.writable ? "    " : "    read ";
            out_ += std::string(f.scriptName) + ": " + typeName(f.meta->typeId, nullptr) + "\n";
        }
        for (const ExposedSignal& s : t.signals) {
            if (!member(s.scriptName)) {
                continue;
            }
            out_ += "    read " + std::string(s.scriptName) + ": { connect: (self: any, fn: (" +
                    params(s.meta->params, false) + ") -> ()) -> number, disconnect: (self: any, id: number) -> () }\n";
        }
        for (const ExposedMethod& m : t.methods) {
            if (m.isStatic || !member(m.scriptName)) {
                continue;
            }
            out_ += "    function " + std::string(m.scriptName) + "(" + params(m.meta->params, true) +
                    "): " + typeName(m.meta->returnTypeId, m.meta->returnCallable) + "\n";
        }
        out_ += "end\n";
    }

    void globalTable(const ExposedType& t) {
        if (isReserved(t.scriptName) || !isIdentifier(t.scriptName)) {
            return; // already listed as skipped
        }
        std::vector<std::string> entries;
        if (t.isConstructible) {
            entries.push_back("new: () -> " + std::string(t.scriptName));
        }
        for (const ExposedMethod& m : t.methods) {
            if (!m.isStatic || !isIdentifier(m.scriptName)) {
                continue;
            }
            entries.push_back(std::string(m.scriptName) + ": (" + params(m.meta->params, false) + ") -> " +
                              typeName(m.meta->returnTypeId, m.meta->returnCallable));
        }
        if (entries.empty()) {
            return;
        }
        out_ += "\ndeclare ";
        out_ += t.scriptName;
        out_ += ": {\n";
        for (const std::string& e : entries) {
            out_ += "    " + e + ",\n";
        }
        out_ += "}\n";
    }

    bool member(std::string_view name) {
        if (isIdentifier(name)) {
            return true;
        }
        out_ += "    -- skipped: \"" + std::string(name) + "\" is not a Luau identifier\n";
        return false;
    }

    void skipped(std::string_view what, std::string_view name) {
        out_ += "\n-- skipped ";
        out_ += what;
        out_ += " \"";
        out_ += name;
        out_ += isReserved(name) ? "\": the name is a reserved global\n" : "\": not a Luau identifier\n";
    }

    const ApiSurface& surface_;
    std::unordered_map<u64, std::string> names_;
    std::string out_;
};

} // namespace

std::string generateDefinitions(const ApiSurface& surface) { return Writer(surface).run(); }

namespace {

class DefinitionsTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return kDefinitionsTarget; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "Luau definitions of a profile (.d.luau) for luau-lsp, Luau Analysis and editors";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        try {
            CodegenOutput out;
            const std::string base = options.name.empty() ? surface.profile().desc.name : options.name;
            out.files.push_back({base + ".d.luau", generateDefinitions(surface)});
            return out;
        } catch (const std::bad_alloc&) {
            return Status(ErrorCode::OutOfMemory, "Out of memory while generating definitions");
        }
    }
};

} // namespace

const ICodegenTarget& definitionsTarget() noexcept {
    static const DefinitionsTarget target;
    return target;
}

} // namespace cybryd::luau
