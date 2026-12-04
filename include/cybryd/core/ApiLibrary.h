// CyBryd - ApiLibrary.h
// API libraries: named, versioned sets of reflected types and members that scripts may see.
//
// Membership comes from the reflection itself: the CySigyr script attribute `script.library`
// (cysigyr::script_attr::kLibrary) on a type, or on a member to move that member to another library. It is
// kept whenever CYSIGYR_WITH_SCRIPT_BINDINGS=1, shipping builds included. A type that cannot be edited (third
// party) is assigned explicitly with assignType(), which takes precedence over its attribute.
//
// The registry only describes libraries; ApiProfile chooses which ones a script context gets.
// Thread-safe.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiVersion.h"
#include "cybryd/core/Config.h"

#include <atomic>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd {

struct ApiLibraryDesc {
    std::string name;        ///< "cy.math", "game.ai", ... (non-empty, no spaces)
    ApiVersion version{};
    std::string description; ///< Shown in generated declarations and the editor.
};

class ApiLibraryRegistry {
public:
    ApiLibraryRegistry() = default;
    ApiLibraryRegistry(const ApiLibraryRegistry&) = delete;
    ApiLibraryRegistry& operator=(const ApiLibraryRegistry&) = delete;

    /// InvalidArgument for an empty name or one with spaces; AlreadyExists when the name is taken.
    [[nodiscard]] CYBRYD_CORE_API Status declare(ApiLibraryDesc desc);
    /// Raises the version of a declared library (a library only moves forward). NotFound / InvalidArgument.
    [[nodiscard]] CYBRYD_CORE_API Status setVersion(std::string_view name, ApiVersion version);

    /// Puts the type `canonicalTypeName` in `library` regardless of its `script.library` attribute.
    /// NotFound when the library is not declared. Reassigning a type moves it.
    [[nodiscard]] CYBRYD_CORE_API Status assignType(std::string_view library, std::string_view canonicalTypeName);
    /// Removes an explicit assignment (the attribute applies again). Returns whether one existed.
    CYBRYD_CORE_API bool unassignType(std::string_view canonicalTypeName);

    [[nodiscard]] CYBRYD_CORE_API std::optional<ApiLibraryDesc> find(std::string_view name) const;
    [[nodiscard]] CYBRYD_CORE_API bool contains(std::string_view name) const;
    /// Sorted by name.
    [[nodiscard]] CYBRYD_CORE_API std::vector<ApiLibraryDesc> all() const;

    /// Library of a type: explicit assignment, else its `script.library` attribute, else "" (no library).
    [[nodiscard]] CYBRYD_CORE_API std::string libraryOf(const cysigyr::TypeMeta& type) const;
    [[nodiscard]] CYBRYD_CORE_API std::string libraryOf(const cysigyr::EnumMeta& enumMeta) const;

    /// Changes on every modification (lets ApiSurface caches know they are stale).
    [[nodiscard]] u64 revision() const noexcept { return revision_.load(std::memory_order_acquire); }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<std::string, ApiLibraryDesc> libraries_;
    std::unordered_map<std::string, std::string> assignments_; ///< canonical type name -> library
    std::atomic<u64> revision_{1};
};

} // namespace cybryd
