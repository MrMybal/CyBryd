// CyBryd - ApiSurface.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/ApiSurface.h"

#include <atomic>
#include <functional>

namespace cybryd {
namespace {

using cysigyr::FieldFlags;
using cysigyr::MethodFlags;
using cysigyr::SignalFlags;
using cysigyr::TypeFlags;
using cysokl::hasAny;

std::string_view memberLibrary(const cysigyr::ScriptAttributeSet& attrs, std::string_view typeLibrary) noexcept {
    const std::string_view own = attrs.get(cysigyr::script_attr::kLibrary);
    return own.empty() ? typeLibrary : own;
}

bool memberVisible(const cysigyr::ScriptAttributeSet& attrs, std::string_view typeLibrary,
                   const ApiProfile& profile) noexcept {
    return !attrs.isHidden() && profile.allowsLibrary(memberLibrary(attrs, typeLibrary));
}

void collectMembers(ExposedType& out, const ApiProfile& profile) {
    const cysigyr::TypeMeta& meta = *out.meta;
    for (const cysigyr::FieldMeta& f : meta.fields) {
        if (!hasAny(f.flags, FieldFlags::ScriptReadOnly | FieldFlags::ScriptReadWrite) ||
            hasAny(f.flags, FieldFlags::Hidden) || !memberVisible(f.scriptAttributes, out.library, profile)) {
            continue;
        }
        ExposedField ef{};
        ef.meta = &f;
        ef.scriptName = f.scriptAttributes.scriptName(f.name);
        ef.writable = hasAny(f.flags, FieldFlags::ScriptReadWrite) && !hasAny(f.flags, FieldFlags::ReadOnly) &&
                      !f.isConstMember && f.setter != nullptr;
        out.fields.push_back(ef);
    }
    for (const cysigyr::MethodMeta& m : meta.methods) {
        const bool scriptCallable = hasAny(m.flags, MethodFlags::ScriptCallable);
        const bool editorCallable = hasAny(m.flags, MethodFlags::EditorCallable) && profile.has(ProfileRights::EditorApi);
        if ((!scriptCallable && !editorCallable) || !memberVisible(m.scriptAttributes, out.library, profile)) {
            continue;
        }
        ExposedMethod em{};
        em.meta = &m;
        em.scriptName = m.scriptAttributes.scriptName(m.name);
        em.isStatic = m.isStatic();
        em.editorOnly = !scriptCallable;
        out.methods.push_back(em);
    }
    for (const cysigyr::SignalMeta& s : meta.signals) {
        if (!hasAny(s.flags, SignalFlags::ScriptBindable) || !memberVisible(s.scriptAttributes, out.library, profile)) {
            continue;
        }
        ExposedSignal es{};
        es.meta = &s;
        es.scriptName = s.scriptAttributes.scriptName(s.name);
        out.signals.push_back(es);
    }
}

template <typename Member, typename Getter>
const Member* findMemberRecursive(const ApiSurface& surface, const ExposedType& type, std::string_view name,
                                  Getter getMembers, u32 depth) noexcept {
    for (const Member& m : getMembers(type)) {
        if (m.scriptName == name) {
            return &m;
        }
    }
    if (depth > 64) { // malformed hierarchy guard
        return nullptr;
    }
    for (u32 baseIndex : type.bases) {
        if (const Member* found = findMemberRecursive<Member>(surface, surface.types()[baseIndex], name, getMembers,
                                                              depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

/// The binding of a member when it matches the live metadata; a mismatch is recorded.
const StaticBinding* matchBinding(const StaticBindingRegistry& statics, const cysigyr::TypeRegistry& registry,
                                  TypeId owner, std::string_view member, StaticMember kind,
                                  const std::optional<std::string>& signatureText, std::vector<std::string>& mismatches) {
    const cysigyr::TypeMeta* ownerMeta = registry.findType(owner);
    if (ownerMeta == nullptr) {
        return nullptr;
    }
    const StaticBinding* b = statics.find(ownerMeta->canonicalName, member, kind);
    if (b == nullptr) {
        return nullptr;
    }
    if (!signatureText || staticSignature(*signatureText) != b->signature) {
        std::string what = ownerMeta->canonicalName + "." + std::string(member);
        what += kind == StaticMember::Get ? " (get)" : kind == StaticMember::Set ? " (set)" : "";
        mismatches.push_back(std::move(what));
        return nullptr;
    }
    return b;
}

void attachStaticBindings(std::vector<ExposedType>& types, const StaticBindingRegistry& statics,
                          const cysigyr::TypeRegistry& registry, std::vector<std::string>& mismatches, usize& count) {
    for (ExposedType& t : types) {
        for (ExposedMethod& m : t.methods) {
            m.fast = matchBinding(statics, registry, m.meta->ownerTypeId, m.meta->name, StaticMember::Method,
                                  staticSignatureText(registry, *m.meta), mismatches);
            count += m.fast != nullptr ? 1 : 0;
        }
        for (ExposedField& f : t.fields) {
            f.fastGet = matchBinding(statics, registry, f.meta->ownerTypeId, f.meta->name, StaticMember::Get,
                                     staticSignatureText(registry, *f.meta, StaticMember::Get), mismatches);
            if (f.writable) {
                f.fastSet = matchBinding(statics, registry, f.meta->ownerTypeId, f.meta->name, StaticMember::Set,
                                         staticSignatureText(registry, *f.meta, StaticMember::Set), mismatches);
            }
            count += (f.fastGet != nullptr ? 1u : 0u) + (f.fastSet != nullptr ? 1u : 0u);
        }
    }
}

} // namespace

u64 ApiSurface::Serial::next() noexcept {
    static std::atomic<u64> last{0};
    return last.fetch_add(1, std::memory_order_relaxed) + 1;
}

ApiSurface ApiSurface::build(const cysigyr::TypeRegistry& registry, const ApiLibraryRegistry& libraries,
                             const ApiProfile& profile, const StaticBindingRegistry* staticBindings) {
    ApiSurface s;
    // Revisions first: a change during the build makes the surface stale instead of silently partial.
    s.registryGeneration_ = registry.generation();
    s.librariesRevision_ = libraries.revision();
    s.staticRevision_ = staticBindings != nullptr ? staticBindings->revision() : 0;
    s.context_ = profile.context;
    s.profile_ = profile;

    for (std::shared_ptr<const cysigyr::TypeMeta>& meta : registry.typesSnapshotSorted()) {
        const bool scriptable = hasAny(meta->flags, TypeFlags::Scriptable | TypeFlags::Namespace);
        if (!scriptable || hasAny(meta->flags, TypeFlags::Hidden) || meta->scriptAttributes.isHidden()) {
            continue;
        }
        std::string library = libraries.libraryOf(*meta);
        // A type whose own library is not allowed may still contribute members tagged with an allowed library.
        ExposedType et{};
        et.meta = std::move(meta);
        et.library = std::move(library);
        et.scriptName = et.meta->scriptAttributes.scriptName(et.meta->canonicalName);
        et.isNamespace = hasAny(et.meta->flags, TypeFlags::Namespace);
        et.isConstructible = !et.isNamespace && !et.meta->isAbstract && et.meta->factory.create != nullptr &&
                             et.meta->factory.destroy != nullptr;
        collectMembers(et, profile);
        const bool typeAllowed = profile.allowsLibrary(et.library);
        if (!typeAllowed && et.fields.empty() && et.methods.empty() && et.signals.empty()) {
            continue;
        }
        if (!typeAllowed) {
            et.isConstructible = false; // only the members of an allowed library are reachable
        }
        if (s.typesByName_.contains(et.scriptName)) {
            s.conflicts_.push_back(std::string(et.scriptName));
            continue;
        }
        const u32 index = static_cast<u32>(s.types_.size());
        s.types_.push_back(std::move(et));
        s.typesByName_.emplace(s.types_.back().scriptName, index);
        s.typesById_.emplace(s.types_.back().meta->id.value(), index);
    }
    // Bases and declaring types are linked once every exposed type is known (a base may sort after its derived type).
    const auto indexOf = [&s](TypeId id) {
        const auto it = s.typesById_.find(id.value());
        return it != s.typesById_.end() ? it->second : kNoExposedType;
    };
    for (ExposedType& et : s.types_) {
        for (ExposedField& f : et.fields) {
            f.owner = indexOf(f.meta->ownerTypeId);
        }
        for (ExposedMethod& m : et.methods) {
            m.owner = indexOf(m.meta->ownerTypeId);
        }
        for (ExposedSignal& sig : et.signals) {
            sig.owner = indexOf(sig.meta->ownerTypeId);
        }
        for (const cysigyr::BaseClassMeta& b : et.meta->bases) {
            const auto it = s.typesById_.find(b.baseTypeId.value());
            if (it != s.typesById_.end()) {
                et.bases.push_back(it->second);
            }
        }
    }

    for (std::shared_ptr<const cysigyr::EnumMeta>& meta : registry.enumsSnapshotSorted()) {
        if (hasAny(meta->flags, TypeFlags::Hidden) || meta->scriptAttributes.isHidden()) {
            continue;
        }
        std::string library = libraries.libraryOf(*meta);
        if (!profile.allowsLibrary(library)) {
            continue;
        }
        ExposedEnum ee{};
        ee.meta = std::move(meta);
        ee.library = std::move(library);
        ee.scriptName = ee.meta->scriptAttributes.scriptName(ee.meta->canonicalName);
        if (s.enumsByName_.contains(ee.scriptName) || s.typesByName_.contains(ee.scriptName)) {
            s.conflicts_.push_back(std::string(ee.scriptName));
            continue;
        }
        const u32 index = static_cast<u32>(s.enums_.size());
        s.enums_.push_back(std::move(ee));
        s.enumsByName_.emplace(s.enums_.back().scriptName, index);
    }
    if (staticBindings != nullptr) {
        attachStaticBindings(s.types_, *staticBindings, registry, s.staticMismatches_, s.staticCount_);
    }
    return s;
}

const ExposedType* ApiSurface::findType(std::string_view scriptName) const noexcept {
    const auto it = typesByName_.find(scriptName);
    return it == typesByName_.end() ? nullptr : &types_[it->second];
}

const ExposedType* ApiSurface::findType(TypeId id) const noexcept {
    const auto it = typesById_.find(id.value());
    return it == typesById_.end() ? nullptr : &types_[it->second];
}

const ExposedEnum* ApiSurface::findEnum(std::string_view scriptName) const noexcept {
    const auto it = enumsByName_.find(scriptName);
    return it == enumsByName_.end() ? nullptr : &enums_[it->second];
}

const ExposedType* ApiSurface::findTypeOrBase(TypeId id, const cysigyr::TypeRegistry& registry) const {
    std::function<const ExposedType*(TypeId, u32)> walk = [&](TypeId current, u32 depth) -> const ExposedType* {
        if (const ExposedType* exposed = findType(current)) {
            return exposed;
        }
        if (depth > 64) {
            return nullptr;
        }
        const auto meta = registry.findTypeShared(current);
        if (!meta) {
            return nullptr;
        }
        for (const cysigyr::BaseClassMeta& b : meta->bases) {
            if (const ExposedType* found = walk(b.baseTypeId, depth + 1)) {
                return found;
            }
        }
        return nullptr;
    };
    return walk(id, 0);
}

const ExposedField* ApiSurface::findField(const ExposedType& type, std::string_view name) const noexcept {
    return findMemberRecursive<ExposedField>(
        *this, type, name, [](const ExposedType& t) -> const std::vector<ExposedField>& { return t.fields; }, 0);
}

const ExposedMethod* ApiSurface::findMethod(const ExposedType& type, std::string_view name) const noexcept {
    return findMemberRecursive<ExposedMethod>(
        *this, type, name, [](const ExposedType& t) -> const std::vector<ExposedMethod>& { return t.methods; }, 0);
}

const ExposedSignal* ApiSurface::findSignal(const ExposedType& type, std::string_view name) const noexcept {
    return findMemberRecursive<ExposedSignal>(
        *this, type, name, [](const ExposedType& t) -> const std::vector<ExposedSignal>& { return t.signals; }, 0);
}

} // namespace cybryd
