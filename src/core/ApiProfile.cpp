// CyBryd - ApiProfile.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/ApiProfile.h"

#include <algorithm>
#include <mutex>

namespace cybryd {
namespace {

Status checkRequirements(const ApiProfileDesc& desc, const ApiLibraryRegistry& libraries) {
    for (usize i = 0; i < desc.libraries.size(); ++i) {
        const LibraryRequirement& req = desc.libraries[i];
        for (usize j = 0; j < i; ++j) {
            if (desc.libraries[j].name == req.name) {
                return Status(ErrorCode::InvalidArgument, "A profile lists the same API library twice");
            }
        }
        const auto lib = libraries.find(req.name);
        if (!lib) {
            return Status(ErrorCode::NotFound, "A profile requires an API library that is not declared");
        }
        if (!req.versions.contains(lib->version)) {
            return Status(ErrorCode::VersionMismatch,
                          "A profile requires an API library version that the declared library does not satisfy");
        }
    }
    return Status::success();
}

} // namespace

bool ApiProfile::allowsLibrary(std::string_view library) const noexcept {
    if (has(ProfileRights::AllLibraries)) {
        return true;
    }
    if (library.empty()) {
        return false;
    }
    return std::any_of(desc.libraries.begin(), desc.libraries.end(),
                       [&](const LibraryRequirement& r) { return r.name == library; });
}

ApiProfileRegistry::ApiProfileRegistry() {
    ApiProfile def{};
    def.context = kDefaultContext;
    def.desc.name = std::string(kDefaultProfileName);
    def.desc.limits = cysigyr::ScriptLimits::sandboxed();
    def.desc.rights = ProfileRights::AllLibraries;
    profiles_.push_back(std::move(def));
}

Result<ScriptContextId> ApiProfileRegistry::define(ApiProfileDesc desc, const ApiLibraryRegistry& libraries) {
    if (desc.name.empty()) {
        return Status(ErrorCode::InvalidArgument, "Empty profile name");
    }
    CY_TRY(checkRequirements(desc, libraries));
    std::unique_lock lock(mutex_);
    for (const ApiProfile& p : profiles_) {
        if (p.desc.name == desc.name) {
            return Status(ErrorCode::AlreadyExists, "Profile name already defined");
        }
    }
    if (nextContext_ == 0) {
        return Status(ErrorCode::Overflow, "No script context id left");
    }
    ApiProfile profile{};
    profile.context = nextContext_++;
    profile.desc = std::move(desc);
    const ScriptContextId context = profile.context;
    profiles_.push_back(std::move(profile));
    revision_.fetch_add(1, std::memory_order_acq_rel);
    return context;
}

bool ApiProfileRegistry::remove(std::string_view name) {
    std::unique_lock lock(mutex_);
    for (usize i = 1; i < profiles_.size(); ++i) {
        if (profiles_[i].desc.name == name) {
            profiles_.erase(profiles_.begin() + static_cast<std::ptrdiff_t>(i));
            revision_.fetch_add(1, std::memory_order_acq_rel);
            return true;
        }
    }
    return false;
}

std::optional<ApiProfile> ApiProfileRegistry::find(std::string_view name) const {
    std::shared_lock lock(mutex_);
    for (const ApiProfile& p : profiles_) {
        if (p.desc.name == name) {
            return p;
        }
    }
    return std::nullopt;
}

std::optional<ApiProfile> ApiProfileRegistry::find(ScriptContextId context) const {
    std::shared_lock lock(mutex_);
    for (const ApiProfile& p : profiles_) {
        if (p.context == context) {
            return p;
        }
    }
    for (const AddedContext& a : added_) {
        if (a.context != context) {
            continue;
        }
        for (const ApiProfile& p : profiles_) {
            if (p.desc.name == a.profile) {
                ApiProfile copy = p;
                copy.context = context;
                return copy;
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

Result<ScriptContextId> ApiProfileRegistry::addContext(std::string_view name) {
    std::unique_lock lock(mutex_);
    const bool known = std::any_of(profiles_.begin(), profiles_.end(),
                                   [&](const ApiProfile& p) { return p.desc.name == name; });
    if (!known) {
        return Status(ErrorCode::NotFound, "Unknown API profile");
    }
    if (nextContext_ == 0) {
        return Status(ErrorCode::Overflow, "No script context id left");
    }
    const ScriptContextId context = nextContext_++;
    added_.push_back(AddedContext{context, std::string(name)});
    return context;
}

bool ApiProfileRegistry::removeContext(ScriptContextId context) {
    std::unique_lock lock(mutex_);
    const auto it = std::find_if(added_.begin(), added_.end(),
                                 [&](const AddedContext& a) { return a.context == context; });
    if (it == added_.end()) {
        return false;
    }
    added_.erase(it);
    return true;
}

bool ApiProfileRegistry::isAddedContext(ScriptContextId context) const {
    std::shared_lock lock(mutex_);
    return std::any_of(added_.begin(), added_.end(), [&](const AddedContext& a) { return a.context == context; });
}

std::vector<ApiProfile> ApiProfileRegistry::all() const {
    std::shared_lock lock(mutex_);
    return profiles_;
}

Status ApiProfileRegistry::validate(const ApiLibraryRegistry& libraries, std::string* failedProfile) const {
    std::shared_lock lock(mutex_);
    for (const ApiProfile& p : profiles_) {
        const Status s = checkRequirements(p.desc, libraries);
        if (!s.ok()) {
            if (failedProfile != nullptr) {
                *failedProfile = p.desc.name;
            }
            return s;
        }
    }
    return Status::success();
}

} // namespace cybryd
