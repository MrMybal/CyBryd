// CyBryd - ApiProfile.h
// API profiles: what a script context may see (versioned libraries), its limits and its rights.
//
// Every profile owns one cysigyr::ScriptContextId, and may get more (addContext): a context of its own per mod, with
// the profile's libraries, limits and rights, so that runtimes give each mod VMs of its own. Context 0 is the implicit "default" profile: every scriptable
// type and member whatever its library (types without a library included), with the ScriptHost's global
// limits. A named profile only sees the libraries it lists; types without a library are not part of it.
//
// The host assigns profiles. A mod may request one in its manifest but never grants itself one.
// Thread-safe.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiLibrary.h"
#include "cybryd/core/ApiVersion.h"
#include "cybryd/core/Config.h"

#include "cysokl/types/BitFlags.h"

#include <atomic>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd {

enum class ProfileRights : u32 {
    None = 0,
    EditorApi = 1u << 0,    ///< Methods flagged MethodFlags::EditorCallable are visible.
    LiveEditing = 1u << 1,  ///< Scripts and graphs of this context may be edited while running.
    Interop = 1u << 2,      ///< May call exports of other runtimes (CyBryd::Interop).
    AllLibraries = 1u << 3, ///< Sees every library and types without one (the default profile).
};
CY_ENABLE_BITFLAGS(ProfileRights);

struct LibraryRequirement {
    std::string name;
    ApiVersionRange versions = ApiVersionRange::any();
};

struct ApiProfileDesc {
    std::string name;
    std::vector<LibraryRequirement> libraries;
    cysigyr::ScriptLimits limits = cysigyr::ScriptLimits::sandboxed();
    ProfileRights rights = ProfileRights::None;
};

struct ApiProfile {
    ScriptContextId context = kDefaultContext;
    ApiProfileDesc desc;

    [[nodiscard]] bool has(ProfileRights right) const noexcept { return cysokl::hasAny(desc.rights, right); }
    /// Whether members of `library` ("" = no library) are visible in this profile.
    [[nodiscard]] CYBRYD_CORE_API bool allowsLibrary(std::string_view library) const noexcept;
};

inline constexpr std::string_view kDefaultProfileName = "default";

class ApiProfileRegistry {
public:
    CYBRYD_CORE_API ApiProfileRegistry();
    ApiProfileRegistry(const ApiProfileRegistry&) = delete;
    ApiProfileRegistry& operator=(const ApiProfileRegistry&) = delete;

    /// Defines a profile and returns its new context. Checks every requirement against `libraries`:
    /// NotFound (library not declared), VersionMismatch (declared version outside the range), InvalidArgument
    /// (empty name or duplicate library), AlreadyExists (name taken, "default" included).
    [[nodiscard]] CYBRYD_CORE_API Result<ScriptContextId> define(ApiProfileDesc desc, const ApiLibraryRegistry& libraries);
    /// Removes a named profile (never the default one). Its context id is never reused; contexts added to it with
    /// addContext no longer resolve.
    CYBRYD_CORE_API bool remove(std::string_view name);

    /// A further context of the profile `name`: find(context) gives the profile with that context. NotFound for an
    /// unknown profile, Overflow when no context id is left. Does not change revision().
    [[nodiscard]] CYBRYD_CORE_API Result<ScriptContextId> addContext(std::string_view name);
    /// Removes a context added with addContext (false when `context` is not one). Its id is never reused.
    CYBRYD_CORE_API bool removeContext(ScriptContextId context);
    /// Whether `context` was added with addContext and not removed.
    [[nodiscard]] CYBRYD_CORE_API bool isAddedContext(ScriptContextId context) const;

    [[nodiscard]] CYBRYD_CORE_API std::optional<ApiProfile> find(std::string_view name) const;
    [[nodiscard]] CYBRYD_CORE_API std::optional<ApiProfile> find(ScriptContextId context) const;
    /// Default profile first, then by context.
    [[nodiscard]] CYBRYD_CORE_API std::vector<ApiProfile> all() const;

    /// Re-checks every profile against `libraries` (after a library version change); names the first failure.
    [[nodiscard]] CYBRYD_CORE_API Status validate(const ApiLibraryRegistry& libraries, std::string* failedProfile = nullptr) const;

    [[nodiscard]] u64 revision() const noexcept { return revision_.load(std::memory_order_acquire); }

private:
    mutable std::shared_mutex mutex_;
    std::vector<ApiProfile> profiles_; ///< [0] is the default profile
    struct AddedContext {
        ScriptContextId context = kDefaultContext;
        std::string profile;
    };
    std::vector<AddedContext> added_;
    ScriptContextId nextContext_ = 1;
    std::atomic<u64> revision_{1};
};

} // namespace cybryd
