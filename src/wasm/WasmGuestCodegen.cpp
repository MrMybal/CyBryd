// CyBryd - wasm/WasmGuestCodegen.cpp
// The `wasm.guest` target: typed bindings of a profile for guest code, over the SDKs of guest/c and guest/rust.
//
//   <name>.h   C / C++: `Type_method(self, ...)`, `Type_static(...)`, `Type_get_field(self)`,
//              `Type_set_field(self, v)`, `Type_new()`, `Type_connect_signal(self, fn, ctx)` and
//              `Type_disconnect_signal(self, id)`, enum constants `Enum_Value`.
//   <name>.rs  Rust: one module per type with the same functions (`Type::method(this, ...)`), enum constants in a
//              module per enum. Meant for `include!` in a crate that depends on the `cybryd` crate.
//
// Every wrapper resolves its reference once (by name, cached in the instance's memory) and calls the generic ABI.
// Types: bool, integers, f32 / f64, the math values (Vec2f -> cy_vec2, ...), enums -> int64, exposed types ->
// object handles; strings only as parameters (`const char*` / `&str`). A member with any other type (callables,
// string results, unexposed types) is left out and listed as a comment and a note: the generic ABI still reaches it.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/wasm/WasmRuntime.h"

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/Codegen.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd::wasm {
namespace {

using cysigyr::ParamMeta;
using cysigyr::TypeId;

enum class Kind : u8 {
    Void,
    Bool,
    Int,   ///< Any integer (`ctype` / `rtype` give the width).
    Float, ///< f32 / f64.
    Str,   ///< Parameters only.
    Vec2,
    Vec3,
    Vec4,
    Quat,
    DVec3,
    Enum,
    Object,
};

struct Mapped {
    Kind kind = Kind::Void;
    std::string ctype;
    std::string rtype;
};

constexpr std::array<std::string_view, 34> kCKeywords{
    "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
    "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed",
    "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while"};
constexpr std::array<std::string_view, 38> kRustKeywords{
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false", "fn",
    "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "Self",
    "static", "struct", "super", "trait", "true", "type", "unsafe", "use", "where", "while"};

bool contains(std::span<const std::string_view> list, std::string_view name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

bool isIdentifier(std::string_view name) {
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

/// A C / Rust identifier from a script name ("game.Player" -> "game_Player"); empty when nothing is left.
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

/// A parameter name both languages accept.
std::string paramName(const ParamMeta& p, usize index) {
    if (isIdentifier(p.name) && !contains(kCKeywords, p.name) && !contains(kRustKeywords, p.name) && p.name != "self" &&
        p.name != "this") {
        return p.name;
    }
    return "arg" + std::to_string(index);
}

/// A Rust function name: raw identifier for a keyword, nothing for the few that cannot be raw.
std::optional<std::string> rustName(std::string_view name) {
    if (name == "self" || name == "Self" || name == "crate" || name == "super") {
        return std::nullopt;
    }
    return contains(kRustKeywords, name) ? "r#" + std::string(name) : std::string(name);
}

std::string cString(std::string_view text) {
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
        const auto add = [this](TypeId id, Kind k, std::string_view c, std::string_view r) {
            types_[id.value()] = Mapped{k, std::string(c), std::string(r)};
        };
        add(TypeId::of<void>(), Kind::Void, "void", "()");
        add(TypeId::of<bool>(), Kind::Bool, "bool", "bool");
        add(TypeId::of<i8>(), Kind::Int, "int8_t", "i8");
        add(TypeId::of<i16>(), Kind::Int, "int16_t", "i16");
        add(TypeId::of<i32>(), Kind::Int, "int32_t", "i32");
        add(TypeId::of<i64>(), Kind::Int, "int64_t", "i64");
        add(TypeId::of<u8>(), Kind::Int, "uint8_t", "u8");
        add(TypeId::of<u16>(), Kind::Int, "uint16_t", "u16");
        add(TypeId::of<u32>(), Kind::Int, "uint32_t", "u32");
        add(TypeId::of<u64>(), Kind::Int, "uint64_t", "u64");
        add(TypeId::of<f32>(), Kind::Float, "float", "f32");
        add(TypeId::of<f64>(), Kind::Float, "double", "f64");
        for (const TypeId id : {TypeId::of<std::string>(), TypeId::of<std::string_view>(), TypeId::of<cysokl::Name>(),
                                TypeId::of<cysokl::String>()}) {
            add(id, Kind::Str, "const char*", "&str");
        }
        add(TypeId::of<cysigyr::Vec2f>(), Kind::Vec2, "cy_vec2", "cybryd::Vec2");
        add(TypeId::of<cysigyr::Vec3f>(), Kind::Vec3, "cy_vec3", "cybryd::Vec3");
        add(TypeId::of<cysigyr::Vec4f>(), Kind::Vec4, "cy_vec4", "cybryd::Vec4");
        add(TypeId::of<cysigyr::Quatf>(), Kind::Quat, "cy_quat", "cybryd::Quat");
        add(TypeId::of<cysigyr::DVec3>(), Kind::DVec3, "cy_dvec3", "cybryd::DVec3");
        for (const ExposedEnum& e : surface.enums()) {
            add(e.meta->id, Kind::Enum, "int64_t", "i64");
        }
        for (const ExposedType& t : surface.types()) {
            if (!t.isNamespace) {
                add(t.typeId(), Kind::Object, "cy_object", "cybryd::Object");
            }
        }
    }

    CodegenOutput run() {
        const std::string base = options_.name.empty() ? surface_.profile().desc.name : options_.name;
        const std::string guard = "CYBRYD_GUEST_" + upper(identifier(base)) + "_H";
        header(base, guard);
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
        c_ += "\n#ifdef __cplusplus\n}\n#endif\n\n#endif /* " + guard + " */\n";
        CodegenOutput out;
        out.files.push_back({base + ".h", std::move(c_)});
        out.files.push_back({base + ".rs", std::move(rust_)});
        out.notes = std::move(notes_);
        return out;
    }

private:
    static std::string upper(std::string s) {
        for (char& c : s) {
            if (c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
        }
        return s;
    }

    bool selected(std::string_view library) const {
        return options_.libraries.empty() ||
               std::find(options_.libraries.begin(), options_.libraries.end(), library) != options_.libraries.end();
    }

    void header(std::string_view base, const std::string& guard) {
        const std::string& profile = surface_.profile().desc.name;
        c_ += "/* CyBryd Wasm guest bindings for the profile \"" + profile + "\" (" + std::string(base) +
              ".h). Generated: do not edit,\n * regenerate with `cybrydc codegen wasm.guest`. Needs guest/c/cybryd.h "
              "(CyBryd ABI " + std::to_string(kAbiVersion) + "). */\n";
        c_ += "#ifndef " + guard + "\n#define " + guard + "\n\n#include \"cybryd.h\"\n\n";
        c_ += "#ifdef __cplusplus\nextern \"C\" {\n#endif\n";
        rust_ += "// CyBryd Wasm guest bindings for the profile \"" + profile + "\" (" + std::string(base) +
                 ".rs). Generated: do not edit,\n// regenerate with `cybrydc codegen wasm.guest`. Include it with "
                 "`include!` in a crate depending on `cybryd`\n// (CyBryd ABI " + std::to_string(kAbiVersion) +
                 ").\n";
    }

    void enumeration(const ExposedEnum& e) {
        const std::string id = identifier(e.scriptName);
        if (id.empty()) {
            skip(e.scriptName, "the enum name is empty");
            return;
        }
        c_ += "\n/* enum " + std::string(e.scriptName) + " */\n";
        rust_ += "\n/// enum `" + std::string(e.scriptName) + "`\n#[allow(non_snake_case, non_upper_case_globals, "
                 "dead_code)]\npub mod " + id + " {\n";
        for (const cysigyr::EnumEntry& entry : e.meta->entries) {
            const std::string name = identifier(entry.name);
            if (name.empty()) {
                continue;
            }
            c_ += "#define " + id + "_" + name + " INT64_C(" + std::to_string(entry.value) + ")\n";
            const std::optional<std::string> rname = rustName(name);
            if (rname) {
                rust_ += "    pub const " + *rname + ": i64 = " + std::to_string(entry.value) + ";\n";
            }
        }
        rust_ += "}\n";
    }

    const Mapped* map(TypeId id, const cysigyr::CallableSignature* callable) const {
        if (callable != nullptr) {
            return nullptr;
        }
        const auto it = types_.find(id.value());
        return it != types_.end() ? &it->second : nullptr;
    }

    // --- C -------------------------------------------------------------------------------------------------------

    static std::string cToValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Bool: return "cy_bool(" + v + ")";
        case Kind::Int:
        case Kind::Enum: return (m.ctype == "uint64_t" ? "cy_uint(" : "cy_int((int64_t)") + v + ")";
        case Kind::Float: return "cy_float((double)" + v + ")";
        case Kind::Str: return "cy_str(" + v + ")";
        case Kind::Vec2: return "cy_v2(" + v + ".x, " + v + ".y)";
        case Kind::Vec3: return "cy_v3(" + v + ".x, " + v + ".y, " + v + ".z)";
        case Kind::Vec4: return "cy_v4(" + v + ".x, " + v + ".y, " + v + ".z, " + v + ".w)";
        case Kind::Quat: return "cy_q(" + v + ".x, " + v + ".y, " + v + ".z, " + v + ".w)";
        case Kind::DVec3: return "cy_dv3(" + v + ".x, " + v + ".y, " + v + ".z)";
        case Kind::Object: return "cy_obj(" + v + ")";
        case Kind::Void: break;
        }
        return "cy_void()";
    }

    static std::string cFromValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Bool: return "cy_as_int(" + v + ") != 0";
        case Kind::Int:
        case Kind::Enum: return "(" + m.ctype + ")cy_as_int(" + v + ")";
        case Kind::Float: return "(" + m.ctype + ")cy_as_float(" + v + ")";
        case Kind::Vec2: return v + ".as.vec2";
        case Kind::Vec3: return v + ".as.vec3";
        case Kind::Vec4: return v + ".as.vec4";
        case Kind::Quat: return v + ".as.quat";
        case Kind::DVec3: return v + ".as.dvec3";
        case Kind::Object: return v + ".as.object";
        case Kind::Str:
        case Kind::Void: break;
        }
        return v;
    }

    // --- Rust ----------------------------------------------------------------------------------------------------

    static std::string rToValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Bool: return "cybryd::Value::bool(" + v + ")";
        case Kind::Int:
        case Kind::Enum: return m.rtype == "u64" ? "cybryd::Value::uint(" + v + ")" : "cybryd::Value::int(" + v + " as i64)";
        case Kind::Float: return "cybryd::Value::float(" + v + " as f64)";
        case Kind::Str: return "cybryd::Value::str(" + v + ")";
        case Kind::Vec2: return "cybryd::Value::vec2(" + v + ")";
        case Kind::Vec3: return "cybryd::Value::vec3(" + v + ")";
        case Kind::Vec4: return "cybryd::Value::vec4(" + v + ")";
        case Kind::Quat: return "cybryd::Value::quat(" + v + ")";
        case Kind::DVec3: return "cybryd::Value::dvec3(" + v + ")";
        case Kind::Object: return "cybryd::Value::object(" + v + ")";
        case Kind::Void: break;
        }
        return "cybryd::Value::void()";
    }

    static std::string rFromValue(const Mapped& m, const std::string& v) {
        switch (m.kind) {
        case Kind::Bool: return v + ".as_int() != 0";
        case Kind::Int:
        case Kind::Enum: return v + ".as_int() as " + m.rtype;
        case Kind::Float: return v + ".as_float() as " + m.rtype;
        case Kind::Vec2: return v + ".as_vec2()";
        case Kind::Vec3: return v + ".as_vec3()";
        case Kind::Vec4: return v + ".as_vec4()";
        case Kind::Quat: return v + ".as_quat()";
        case Kind::DVec3: return v + ".as_dvec3()";
        case Kind::Object: return v + ".as_object()";
        case Kind::Str:
        case Kind::Void: break;
        }
        return v;
    }

    // --- Types ---------------------------------------------------------------------------------------------------

    void type(const ExposedType& t) {
        const std::string id = identifier(t.scriptName);
        if (id.empty()) {
            skip(t.scriptName, "the type name is empty");
            return;
        }
        const std::string scriptName(t.scriptName);
        c_ += "\n/* " + std::string(t.isNamespace ? "namespace " : "type ") + scriptName + " */\n";
        c_ += "static inline cy_ref " + id + "__type(void) {\n    static cy_ref r;\n    if (r == 0) {\n        r = "
              "cy_type(" + cString(scriptName) + ");\n    }\n    return r;\n}\n";
        rust_ += "\n/// " + std::string(t.isNamespace ? "namespace" : "type") + " `" + scriptName +
                 "`\n#[allow(non_snake_case, non_upper_case_globals, dead_code, unused_imports, clippy::all)]\npub mod " + id +
                 " {\n    use super::*;\n    static TYPE: cybryd::LazyRef = cybryd::LazyRef::new();\n"
                 "    pub fn type_ref() -> cybryd::Ref {\n        TYPE.get(|| cybryd::type_ref(" + cString(scriptName) +
                 "))\n    }\n";
        if (t.isConstructible) {
            c_ += "static inline cy_object " + id + "_new(void) { return cy_construct(" + id + "__type()); }\n";
            rust_ += "    pub fn new() -> cybryd::Object {\n        cybryd::construct(type_ref())\n    }\n";
        }
        for (const ExposedField& f : t.fields) {
            field(t, id, f);
        }
        for (const ExposedMethod& m : t.methods) {
            method(t, id, m);
        }
        for (const ExposedSignal& s : t.signals) {
            signal(t, id, s);
        }
        rust_ += "}\n";
    }

    void field(const ExposedType& t, const std::string& id, const ExposedField& f) {
        const std::string member = identifier(f.scriptName);
        const Mapped* m = map(f.meta->typeId, nullptr);
        if (member.empty() || m == nullptr || m->kind == Kind::Str || m->kind == Kind::Void) {
            skipMember(t, f.scriptName, "field type has no typed wrapper");
            return;
        }
        const std::string name(f.scriptName);
        const std::string ref = "        r = cy_field(" + id + "__type(), " + cString(name) + ");\n";
        c_ += "static inline cy_ref " + id + "__field_" + member + "(void) {\n    static cy_ref r;\n    if (r == 0) {\n" +
              ref + "    }\n    return r;\n}\n";
        c_ += "static inline " + m->ctype + " " + id + "_get_" + member + "(cy_object self) {\n    cy_value v = cy_read(" +
              id + "__field_" + member + "(), self);\n    return " + cFromValue(*m, "v") + ";\n}\n";
        rust_ += "    static FIELD_" + member + ": cybryd::LazyRef = cybryd::LazyRef::new();\n";
        const std::string rref = "FIELD_" + member + ".get(|| cybryd::field(type_ref(), " + cString(name) + "))";
        rust_ += "    pub fn get_" + member + "(this: cybryd::Object) -> " + m->rtype + " {\n        let v = cybryd::read(" +
                 rref + ", this);\n        " + rFromValue(*m, "v") + "\n    }\n";
        if (f.writable) {
            c_ += "static inline void " + id + "_set_" + member + "(cy_object self, " + m->ctype + " value) {\n    "
                  "cy_write(" + id + "__field_" + member + "(), self, " + cToValue(*m, "value") + ");\n}\n";
            rust_ += "    pub fn set_" + member + "(this: cybryd::Object, value: " + m->rtype + ") {\n        "
                     "cybryd::write(" + rref + ", this, " + rToValue(*m, "value") + ");\n    }\n";
        }
    }

    void method(const ExposedType& t, const std::string& id, const ExposedMethod& em) {
        const std::string member = identifier(em.scriptName);
        const std::optional<std::string> rname = rustName(member);
        const Mapped* ret = map(em.meta->returnTypeId, em.meta->returnCallable);
        if (member.empty() || !rname || ret == nullptr || ret->kind == Kind::Str) {
            skipMember(t, em.scriptName, "return type has no typed wrapper");
            return;
        }
        if (t.isConstructible && member == "new") {
            skipMember(t, em.scriptName, "the name is the constructor's");
            return;
        }
        std::vector<std::pair<const Mapped*, std::string>> params;
        for (usize i = 0; i < em.meta->params.size(); ++i) {
            const ParamMeta& p = em.meta->params[i];
            const Mapped* m = map(p.typeId, p.callable);
            if (m == nullptr || m->kind == Kind::Void) {
                skipMember(t, em.scriptName, "a parameter type has no typed wrapper");
                return;
            }
            params.emplace_back(m, paramName(p, i));
        }
        const bool isStatic = em.isStatic || t.isNamespace;
        const std::string name(em.scriptName);
        const usize argc = params.size();

        // C
        std::string signature = isStatic ? std::string() : std::string("cy_object self");
        std::string args;
        for (const auto& [m, pname] : params) {
            signature += (signature.empty() ? "" : ", ") + m->ctype + " " + pname;
            args += (args.empty() ? "" : ", ") + cToValue(*m, pname);
        }
        c_ += "static inline " + ret->ctype + " " + id + "_" + member + "(" + (signature.empty() ? "void" : signature) +
              ") {\n    static cy_ref cy_r_;\n    if (cy_r_ == 0) {\n        cy_r_ = cy_method(" + id + "__type(), " + cString(name) +
              ");\n    }\n";
        if (argc != 0) {
            c_ += "    const cy_value cy_args_[" + std::to_string(argc) + "] = {" + args + "};\n";
        }
        const std::string call = "cy_call(cy_r_, " + std::string(isStatic ? "0" : "self") + ", " +
                                 (argc != 0 ? "cy_args_" : "0") + ", " + std::to_string(argc) + "u)";
        if (ret->kind == Kind::Void) {
            c_ += "    (void)" + call + ";\n}\n";
        } else {
            c_ += "    cy_value cy_v_ = " + call + ";\n    return " + cFromValue(*ret, "cy_v_") + ";\n}\n";
        }

        // Rust
        std::string rsig = isStatic ? std::string() : std::string("this: cybryd::Object");
        std::string rargs;
        for (const auto& [m, pname] : params) {
            rsig += (rsig.empty() ? "" : ", ") + pname + ": " + m->rtype;
            rargs += (rargs.empty() ? "" : ", ") + rToValue(*m, pname);
        }
        const std::string cache = "METHOD_" + member;
        rust_ += "    static " + cache + ": cybryd::LazyRef = cybryd::LazyRef::new();\n";
        rust_ += "    pub fn " + *rname + "(" + rsig + ")" + (ret->kind == Kind::Void ? "" : " -> " + ret->rtype) +
                 " {\n        let cy_m = " + cache + ".get(|| cybryd::method(type_ref(), " + cString(name) + "));\n";
        const std::string rcall = "cybryd::call(cy_m, " + std::string(isStatic ? "0" : "this") + ", &[" + rargs + "])";
        if (ret->kind == Kind::Void) {
            rust_ += "        " + rcall + ";\n    }\n";
        } else {
            rust_ += "        let cy_v = " + rcall + ";\n        " + rFromValue(*ret, "cy_v") + "\n    }\n";
        }
    }

    void signal(const ExposedType& t, const std::string& id, const ExposedSignal& s) {
        const std::string member = identifier(s.scriptName);
        if (member.empty() || t.isNamespace) {
            skipMember(t, s.scriptName, "the signal has no typed wrapper");
            return;
        }
        const std::string name(s.scriptName);
        c_ += "static inline cy_ref " + id + "__signal_" + member + "(void) {\n    static cy_ref r;\n    if (r == 0) {\n"
              "        r = cy_signal(" + id + "__type(), " + cString(name) + ");\n    }\n    return r;\n}\n";
        c_ += "/* The listener reads the signal's arguments with cy_get_arg. */\n";
        c_ += "static inline uint64_t " + id + "_connect_" + member + "(cy_object self, cy_callback fn, void* ctx) {\n"
              "    return cy_connect(" + id + "__signal_" + member + "(), self, (uint32_t)(uintptr_t)fn, "
              "(uint32_t)(uintptr_t)ctx);\n}\n";
        c_ += "static inline void " + id + "_disconnect_" + member + "(cy_object self, uint64_t connection) {\n"
              "    cy_disconnect(" + id + "__signal_" + member + "(), self, connection);\n}\n";
        const std::string rref = "SIGNAL_" + member + ".get(|| cybryd::signal(type_ref(), " + cString(name) + "))";
        rust_ += "    static SIGNAL_" + member + ": cybryd::LazyRef = cybryd::LazyRef::new();\n";
        rust_ += "    /// The listener reads the signal's arguments with `cybryd::arg`.\n";
        rust_ += "    pub fn connect_" + member + "(this: cybryd::Object, f: cybryd::Callback, ctx: *mut "
                 "core::ffi::c_void) -> u64 {\n        cybryd::connect(" + rref + ", this, f, ctx)\n    }\n";
        rust_ += "    pub fn disconnect_" + member + "(this: cybryd::Object, connection: u64) {\n        "
                 "cybryd::disconnect(" + rref + ", this, connection);\n    }\n";
    }

    void skipMember(const ExposedType& t, std::string_view member, std::string_view why) {
        const std::string what = std::string(t.scriptName) + "." + std::string(member);
        skip(what, why);
    }

    void skip(std::string_view what, std::string_view why) {
        const std::string line = "skipped " + std::string(what) + ": " + std::string(why);
        c_ += "/* " + line + " (use the generic ABI) */\n";
        rust_ += "// " + line + " (use the generic ABI)\n";
        notes_.push_back(line);
    }

    const ApiSurface& surface_;
    const CodegenOptions& options_;
    std::unordered_map<u64, Mapped> types_;
    std::string c_;
    std::string rust_;
    std::vector<std::string> notes_;
};

class GuestTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return kGuestTarget; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "Typed Wasm guest bindings of a profile: <name>.h (C/C++) and <name>.rs (Rust)";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        try {
            return Writer(surface, options).run();
        } catch (const std::bad_alloc&) {
            return Status(ErrorCode::OutOfMemory, "Out of memory while generating Wasm guest bindings");
        }
    }
};

} // namespace

const ICodegenTarget& guestBindingsTarget() {
    static const GuestTarget target;
    return target;
}

} // namespace cybryd::wasm
