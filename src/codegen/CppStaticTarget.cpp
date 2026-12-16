// CyBryd - codegen/CppStaticTarget.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/codegen/Codegen.h"

#include "cybryd/core/ApiSurface.h"
#include "cybryd/core/StaticBinding.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>

namespace cybryd::codegen {
namespace {

std::string identifier(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        out += ok ? c : '_';
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) {
        out.insert(out.begin(), '_');
    }
    return out;
}

std::string cppString(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

std::string kindLiteral(StaticKind k) {
    static constexpr const char* kNames[] = {"Void", "Bool", "I8",  "I16",  "I32",  "I64",  "U8",   "U16",  "U32",
                                             "U64",  "F32",  "F64", "Vec2", "Vec3", "Vec4", "Quat", "DVec3"};
    return std::string("cybryd::StaticKind::") + kNames[static_cast<usize>(k)];
}

std::string hex64(u64 v) {
    char text[32];
    std::snprintf(text, sizeof(text), "0x%016llxULL", static_cast<unsigned long long>(v));
    return text;
}

std::string_view memberLibrary(const cysigyr::ScriptAttributeSet& attrs, std::string_view typeLibrary) {
    const std::string_view own = attrs.get(cysigyr::script_attr::kLibrary);
    return own.empty() ? typeLibrary : own;
}

class Generator {
public:
    Generator(const ApiSurface& surface, const CodegenOptions& options)
        : surface_(surface), options_(options), registry_(*options.registry), native_(*options.native) {}

    CodegenOutput run() {
        for (const ExposedType& t : surface_.types()) {
            for (const ExposedMethod& m : t.methods) {
                addMethod(t, m);
            }
            for (const ExposedField& f : t.fields) {
                addField(t, f, StaticMember::Get);
                if (f.writable) {
                    addField(t, f, StaticMember::Set);
                }
            }
        }
        return finish();
    }

private:
    struct Owner {
        std::string canonical;
        std::string cpp;
    };

    bool wanted(const ExposedType& t, const cysigyr::ScriptAttributeSet& attrs) const {
        if (options_.libraries.empty()) {
            return true;
        }
        const std::string_view lib = memberLibrary(attrs, t.library);
        for (const std::string& l : options_.libraries) {
            if (l == lib) {
                return true;
            }
        }
        return false;
    }

    /// The declaring type of a member and its C++ name; nullopt (with a note) when there is none.
    std::optional<Owner> owner(TypeId ownerId, std::string_view member) {
        const cysigyr::TypeMeta* meta = registry_.findType(ownerId);
        if (meta == nullptr) {
            return std::nullopt;
        }
        const auto it = native_.types.find(meta->canonicalName);
        if (it == native_.types.end()) {
            note(meta->canonicalName + "." + std::string(member) + ": no C++ name for the type (NativeBindingMap::types)");
            return std::nullopt;
        }
        return Owner{meta->canonicalName, it->second};
    }

    /// C++ name of a member; empty when it is excluded.
    std::optional<std::string> cppMember(const std::string& owner, const std::string& member) {
        const auto it = native_.members.find(owner + "." + member);
        if (it == native_.members.end()) {
            return member;
        }
        if (it->second.empty()) {
            note(owner + "." + member + ": excluded (NativeBindingMap::members)");
            return std::nullopt;
        }
        return it->second;
    }

    bool claim(const std::string& owner, const std::string& member, StaticMember kind) {
        return done_.insert(std::to_string(static_cast<int>(kind)) + owner + "." + member).second;
    }

    void note(std::string text) {
        if (notedSet_.insert(text).second) {
            notes_.push_back(std::move(text));
        }
    }

    void addMethod(const ExposedType& t, const ExposedMethod& m) {
        const cysigyr::MethodMeta& meta = *m.meta;
        if (!wanted(t, meta.scriptAttributes)) {
            return;
        }
        const auto o = owner(meta.ownerTypeId, meta.name);
        if (!o || !claim(o->canonical, meta.name, StaticMember::Method)) {
            return;
        }
        const auto signature = staticSignatureText(registry_, meta);
        if (!signature) {
            note(o->canonical + "." + meta.name + ": a parameter or the result has no static form, stays dynamic");
            return;
        }
        const auto cpp = cppMember(o->canonical, meta.name);
        if (!cpp) {
            return;
        }
        const usize index = bindings_.size();
        const std::string fn = "s" + std::to_string(index);
        const StaticKind result = *staticKindOf(registry_, meta.returnTypeId);
        std::string args;
        for (usize i = 0; i < meta.params.size(); ++i) {
            args += (i == 0 ? "" : ", ") + std::string("cybryd::StaticArg(a[") + std::to_string(i) + "])";
        }
        const std::string target = m.isStatic ? o->cpp + "::" + *cpp : "static_cast<" + o->cpp + "*>(self)->" + *cpp;
        const std::string call = target + "(" + args + ")";
        code_ += "// " + *signature + "\n";
        // staticReturn gives back the value, or the failure of a member that returns cysokl::Status / Result<T>.
        code_ += "cybryd::Status " + fn + "(void*" + (m.isStatic ? "" : " self") + ", const cybryd::StaticValue*" +
                 (meta.params.empty() ? "" : " a") + ", cybryd::StaticValue* r) noexcept {\n";
        code_ += "    return cybryd::staticReturn(r, [&]() -> decltype(auto) { return " + call + "; });\n";
        code_ += "}\n\n";

        std::string params = "nullptr";
        std::string defaults = "nullptr";
        if (!meta.params.empty()) {
            params = "kP" + std::to_string(index);
            defaults = "kD" + std::to_string(index);
            std::string kinds;
            std::string values;
            for (usize i = 0; i < meta.params.size(); ++i) {
                const cysigyr::ParamMeta& p = meta.params[i];
                const StaticKind k = *staticKindOf(registry_, p.typeId);
                kinds += (i == 0 ? "" : ", ") + kindLiteral(k);
                values += i == 0 ? "" : ", ";
                values += p.hasDefault ? *staticDefaultLiteral(p.defaultValue, k) : std::string("cybryd::StaticValue{}");
            }
            tables_ += "constexpr cybryd::StaticKind " + params + "[] = {" + kinds + "};\n";
            tables_ += "const cybryd::StaticValue " + defaults + "[] = {" + values + "};\n";
        }
        bindings_.push_back("    {" + cppString(o->canonical) + ", " + cppString(meta.name) + ", cybryd::StaticMember::Method, " +
                            hex64(staticSignature(*signature)) + ", " + kindLiteral(result) + ", " + params + ", " +
                            defaults + ", " + std::to_string(meta.params.size()) + ", " +
                            std::to_string(meta.minArgCount()) + ", &" + fn + "},");
    }

    void addField(const ExposedType& t, const ExposedField& f, StaticMember accessor) {
        const cysigyr::FieldMeta& meta = *f.meta;
        if (!wanted(t, meta.scriptAttributes)) {
            return;
        }
        const auto o = owner(meta.ownerTypeId, meta.name);
        if (!o || !claim(o->canonical, meta.name, accessor)) {
            return;
        }
        const auto signature = staticSignatureText(registry_, meta, accessor);
        if (!signature) {
            if (accessor == StaticMember::Get) {
                note(o->canonical + "." + meta.name + ": the field has no static form, stays dynamic");
            }
            return;
        }
        const auto cpp = cppMember(o->canonical, meta.name);
        if (!cpp) {
            return;
        }
        const usize index = bindings_.size();
        const std::string fn = "s" + std::to_string(index);
        const std::string field = "static_cast<" + o->cpp + "*>(self)->" + *cpp;
        const StaticKind kind = *staticKindOf(registry_, meta.typeId);
        code_ += "// " + *signature + "\n";
        if (accessor == StaticMember::Get) {
            code_ += "cybryd::Status " + fn + "(void* self, const cybryd::StaticValue*, cybryd::StaticValue* r) noexcept {\n";
            code_ += "    r->store(" + field + ");\n    return cybryd::Status::success();\n}\n\n";
        } else {
            code_ += "cybryd::Status " + fn + "(void* self, const cybryd::StaticValue* a, cybryd::StaticValue*) noexcept {\n";
            code_ += "    cybryd::staticAssign(" + field + ", a[0]);\n    return cybryd::Status::success();\n}\n\n";
        }
        std::string params = "nullptr";
        std::string defaults = "nullptr";
        if (accessor == StaticMember::Set) {
            params = "kP" + std::to_string(index);
            defaults = "kD" + std::to_string(index);
            tables_ += "constexpr cybryd::StaticKind " + params + "[] = {" + kindLiteral(kind) + "};\n";
            tables_ += "const cybryd::StaticValue " + defaults + "[] = {cybryd::StaticValue{}};\n";
        }
        const char* member = accessor == StaticMember::Get ? "Get" : "Set";
        bindings_.push_back("    {" + cppString(o->canonical) + ", " + cppString(meta.name) + ", cybryd::StaticMember::" + member +
                            ", " + hex64(staticSignature(*signature)) + ", " +
                            kindLiteral(accessor == StaticMember::Get ? kind : StaticKind::Void) + ", " + params + ", " +
                            defaults + ", " + (accessor == StaticMember::Get ? "0, 0" : "1, 1") + ", &" + fn + "},");
    }

    CodegenOutput finish() {
        const std::string base = options_.name.empty() ? std::string("cybryd_static_bindings") : options_.name;
        const std::string sym = identifier(base);
        const std::string profile = surface_.profile().desc.name;
        std::string libs;
        for (const std::string& l : options_.libraries) {
            libs += (libs.empty() ? "" : ", ") + l;
        }
        const std::string banner = "// Static bindings generated by CyBryd (cpp.static) for the profile \"" + profile + "\"" +
                                   (libs.empty() ? std::string() : ", libraries " + libs) +
                                   ".\n// Do not edit: regenerate with cybrydc.\n";

        CodegenOutput out;
        std::string h = banner + "#pragma once\n\n#include \"cybryd/core/BrydHost.h\"\n#include \"cybryd/core/StaticBinding.h\"\n\n#include <span>\n\n";
        h += "/// The bindings (static storage).\n";
        h += "[[nodiscard]] std::span<const cybryd::StaticBinding> " + sym + "_bindings() noexcept;\n";
        h += "/// Adds the bindings to the host: surfaces built afterwards use them for the members they match.\n";
        h += "[[nodiscard]] cybryd::Status " + sym + "_register(cybryd::BrydHost& host);\n";
        h += "void " + sym + "_unregister(cybryd::BrydHost& host);\n";
        out.files.push_back({base + ".h", std::move(h)});

        std::string c = banner + "#include \"" + base + ".h\"\n\n";
        for (const std::string& inc : native_.includes) {
            const bool delimited = !inc.empty() && (inc.front() == '<' || inc.front() == '"');
            c += "#include " + (delimited ? inc : cppString(inc)) + "\n";
        }
        c += "\nnamespace {\n\n" + code_ + tables_ + (tables_.empty() ? "" : "\n");
        if (bindings_.empty()) {
            c += "} // namespace\n\n";
            c += "std::span<const cybryd::StaticBinding> " + sym + "_bindings() noexcept { return {}; }\n";
        } else {
            c += "const cybryd::StaticBinding kBindings[] = {\n";
            for (const std::string& b : bindings_) {
                c += b + "\n";
            }
            c += "};\n\n} // namespace\n\n";
            c += "std::span<const cybryd::StaticBinding> " + sym + "_bindings() noexcept { return kBindings; }\n";
        }
        c += "cybryd::Status " + sym + "_register(cybryd::BrydHost& host) { return host.staticBindings().add(" + sym +
             "_bindings()); }\n";
        c += "void " + sym + "_unregister(cybryd::BrydHost& host) { host.staticBindings().remove(" + sym + "_bindings()); }\n";
        out.files.push_back({base + ".cpp", std::move(c)});
        out.notes = std::move(notes_);
        return out;
    }

    const ApiSurface& surface_;
    const CodegenOptions& options_;
    const cysigyr::TypeRegistry& registry_;
    const NativeBindingMap& native_;
    std::set<std::string> done_;
    std::set<std::string> notedSet_;
    std::vector<std::string> notes_;
    std::string code_;
    std::string tables_;
    std::vector<std::string> bindings_;
};

class CppStaticTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return kCppStaticTarget; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "C++ static bindings (direct calls, no Variant) for the members of a profile";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        if (options.registry == nullptr) {
            return Status(ErrorCode::InvalidArgument, "cpp.static needs the type registry (run it through BrydHost::generate)");
        }
        if (options.native == nullptr) {
            return Status(ErrorCode::InvalidArgument, "cpp.static needs a NativeBindingMap (C++ names of the types)");
        }
        try {
            return Generator(surface, options).run();
        } catch (const std::bad_alloc&) {
            return Status(ErrorCode::OutOfMemory, "Out of memory while generating static bindings");
        }
    }
};

} // namespace

std::unique_ptr<ICodegenTarget> createCppStaticTarget() { return std::make_unique<CppStaticTarget>(); }

Status writeFiles(const CodegenOutput& output, const std::filesystem::path& directory) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        return Status(ErrorCode::IoError, "Cannot create the output directory");
    }
    for (const GeneratedFile& file : output.files) {
        const std::filesystem::path path = directory / file.path;
        {
            std::ifstream existing(path, std::ios::binary);
            if (existing) {
                const std::string current((std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
                if (current == file.content) {
                    continue;
                }
            }
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(file.content.data(), static_cast<std::streamsize>(file.content.size()));
        if (!out) {
            return Status(ErrorCode::IoError, "Cannot write a generated file");
        }
    }
    return Status::success();
}

} // namespace cybryd::codegen
