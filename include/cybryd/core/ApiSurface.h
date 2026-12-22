// CyBryd - ApiSurface.h
// What one profile exposes to scripts: the reflected types, fields, methods, signals and enums it may see, under
// their script names. Built from the TypeRegistry, the API libraries and the profile; immutable afterwards.
//
// Rules:
//   type    TypeFlags::Scriptable or ::Namespace, not ::Hidden, no `script.hidden`, its library allowed
//   field   FieldFlags::ScriptReadOnly / ::ScriptReadWrite; writable = ScriptReadWrite, not ReadOnly, not const
//   method  MethodFlags::ScriptCallable, or ::EditorCallable when the profile has ProfileRights::EditorApi
//   signal  SignalFlags::ScriptBindable
//   member  not ::Hidden, no `script.hidden`; its own `script.library`, when set, replaces the type's library
//   name    `script.name` when set, else the C++ name (canonical name for types and enums)
// Members of a base class are found through the base only when the base itself is exposed.
//
// Static bindings (StaticBinding.h): when the surface is built with a StaticBindingRegistry, each method and field
// whose binding matches the live metadata carries it (`fast`, `fastGet`, `fastSet`); runtimes may then call it
// directly. Bindings that no longer match are listed in staticMismatches() and stay unused.
//
// A surface holds shared references to the metadata it lists: its pointers stay valid as long as the surface
// lives, even if the module is unregistered meanwhile. isCurrent() tells whether it still matches the registry.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiLibrary.h"
#include "cybryd/core/ApiProfile.h"
#include "cybryd/core/Config.h"
#include "cybryd/core/StaticBinding.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd {

inline constexpr u32 kNoExposedType = ~0u;

struct ExposedField {
    const cysigyr::FieldMeta* meta = nullptr;
    std::string_view scriptName;
    bool writable = false;
    const StaticBinding* fastGet = nullptr; ///< Static getter, when one matches.
    const StaticBinding* fastSet = nullptr; ///< Static setter, when one matches and the field is writable.
    u32 owner = kNoExposedType;             ///< The type that declares it: its index in ApiSurface::types().
};

struct ExposedMethod {
    const cysigyr::MethodMeta* meta = nullptr;
    std::string_view scriptName;
    bool isStatic = false;
    bool editorOnly = false; ///< Visible only through ProfileRights::EditorApi.
    const StaticBinding* fast = nullptr; ///< Static binding, when one matches.
    u32 owner = kNoExposedType;          ///< The type that declares it: its index in ApiSurface::types().
};

struct ExposedSignal {
    const cysigyr::SignalMeta* meta = nullptr;
    std::string_view scriptName;
    u32 owner = kNoExposedType; ///< The type that declares it: its index in ApiSurface::types().
};

struct ExposedType {
    std::shared_ptr<const cysigyr::TypeMeta> meta;
    std::string_view scriptName;
    std::string library;
    bool isNamespace = false;      ///< Only static members; never instantiated.
    bool isConstructible = false;  ///< Has a factory and is not a namespace.
    std::vector<ExposedField> fields;
    std::vector<ExposedMethod> methods;
    std::vector<ExposedSignal> signals;
    std::vector<u32> bases;        ///< Indices of exposed base types in ApiSurface::types().

    [[nodiscard]] TypeId typeId() const noexcept { return meta->id; }
};

struct ExposedEnum {
    std::shared_ptr<const cysigyr::EnumMeta> meta;
    std::string_view scriptName;
    std::string library;
};

class ApiSurface {
public:
    [[nodiscard]] CYBRYD_CORE_API static ApiSurface build(const cysigyr::TypeRegistry& registry,
                                                          const ApiLibraryRegistry& libraries,
                                                          const ApiProfile& profile,
                                                          const StaticBindingRegistry* staticBindings = nullptr);

    [[nodiscard]] ScriptContextId context() const noexcept { return context_; }
    [[nodiscard]] const ApiProfile& profile() const noexcept { return profile_; }
    [[nodiscard]] std::span<const ExposedType> types() const noexcept { return types_; }
    [[nodiscard]] std::span<const ExposedEnum> enums() const noexcept { return enums_; }

    [[nodiscard]] CYBRYD_CORE_API const ExposedType* findType(std::string_view scriptName) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API const ExposedType* findType(TypeId id) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API const ExposedEnum* findEnum(std::string_view scriptName) const noexcept;
    /// Exposed type of an object: its own type when exposed, else its nearest exposed base (depth-first).
    [[nodiscard]] CYBRYD_CORE_API const ExposedType* findTypeOrBase(TypeId id,
                                                                    const cysigyr::TypeRegistry& registry) const;

    /// The type that declares a member (an ExposedField, ExposedMethod or ExposedSignal of this surface).
    template <typename Member>
    [[nodiscard]] const ExposedType* declaring(const Member& member) const noexcept {
        return member.owner < types_.size() ? &types_[member.owner] : nullptr;
    }

    /// Member lookups by script name, own members first, then exposed bases depth-first.
    [[nodiscard]] CYBRYD_CORE_API const ExposedField* findField(const ExposedType& type, std::string_view name) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API const ExposedMethod* findMethod(const ExposedType& type, std::string_view name) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API const ExposedSignal* findSignal(const ExposedType& type, std::string_view name) const noexcept;

    /// Script names claimed by two types or enums; the first one (by canonical name) wins.
    [[nodiscard]] const std::vector<std::string>& nameConflicts() const noexcept { return conflicts_; }

    /// Members whose static binding does not match the metadata ("Type.member"), left on the dynamic path.
    [[nodiscard]] const std::vector<std::string>& staticMismatches() const noexcept { return staticMismatches_; }
    /// Number of methods and field accessors that use a static binding.
    [[nodiscard]] usize staticBindingCount() const noexcept { return staticCount_; }

    /// Another number for each surface of the process: what a runtime found in one (types, members) is of use as long as
    /// the number is the same. An address says nothing, a new surface may get the one of an old one.
    [[nodiscard]] u64 serial() const noexcept { return serial_.value; }

    /// Revisions the surface was built from.
    [[nodiscard]] u64 registryGeneration() const noexcept { return registryGeneration_; }
    [[nodiscard]] u64 librariesRevision() const noexcept { return librariesRevision_; }
    [[nodiscard]] u64 profilesRevision() const noexcept { return profilesRevision_; }
    [[nodiscard]] u64 staticBindingsRevision() const noexcept { return staticRevision_; }
    void setProfilesRevision(u64 revision) noexcept { profilesRevision_ = revision; }

    [[nodiscard]] bool isCurrent(const cysigyr::TypeRegistry& registry, const ApiLibraryRegistry& libraries) const noexcept {
        return registry.generation() == registryGeneration_ && libraries.revision() == librariesRevision_;
    }

private:
    struct Serial {
        u64 value = next();
        Serial() = default;
        ~Serial() = default;
        Serial(const Serial&) noexcept {} // a copy is another surface: its members are elsewhere
        Serial(Serial&&) noexcept = default;
        Serial& operator=(const Serial&) noexcept {
            value = next();
            return *this;
        }
        Serial& operator=(Serial&&) noexcept = default;
        CYBRYD_CORE_API static u64 next() noexcept;
    };

    Serial serial_;
    ScriptContextId context_ = kDefaultContext;
    ApiProfile profile_{};
    std::vector<ExposedType> types_;
    std::vector<ExposedEnum> enums_;
    std::unordered_map<std::string_view, u32> typesByName_;
    std::unordered_map<u64, u32> typesById_;
    std::unordered_map<std::string_view, u32> enumsByName_;
    std::vector<std::string> conflicts_;
    std::vector<std::string> staticMismatches_;
    usize staticCount_ = 0;
    u64 staticRevision_ = 0;
    u64 registryGeneration_ = 0;
    u64 librariesRevision_ = 0;
    u64 profilesRevision_ = 0;
};

} // namespace cybryd
