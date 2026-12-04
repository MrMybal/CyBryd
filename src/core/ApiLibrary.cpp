// CyBryd - ApiLibrary.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/ApiLibrary.h"

#include <algorithm>
#include <mutex>

namespace cybryd {
namespace {

bool validName(std::string_view name) noexcept {
    if (name.empty()) {
        return false;
    }
    return std::none_of(name.begin(), name.end(), [](char c) { return c == ' ' || c == '\t' || c == '\n'; });
}

} // namespace

Status ApiLibraryRegistry::declare(ApiLibraryDesc desc) {
    if (!validName(desc.name)) {
        return Status(ErrorCode::InvalidArgument, "API library name must be non-empty and without spaces");
    }
    std::unique_lock lock(mutex_);
    if (libraries_.contains(desc.name)) {
        return Status(ErrorCode::AlreadyExists, "API library already declared");
    }
    std::string key = desc.name;
    libraries_.emplace(std::move(key), std::move(desc));
    revision_.fetch_add(1, std::memory_order_acq_rel);
    return Status::success();
}

Status ApiLibraryRegistry::setVersion(std::string_view name, ApiVersion version) {
    std::unique_lock lock(mutex_);
    const auto it = libraries_.find(std::string(name));
    if (it == libraries_.end()) {
        return Status(ErrorCode::NotFound, "API library not declared");
    }
    if (version < it->second.version) {
        return Status(ErrorCode::InvalidArgument, "An API library version can only move forward");
    }
    it->second.version = version;
    revision_.fetch_add(1, std::memory_order_acq_rel);
    return Status::success();
}

Status ApiLibraryRegistry::assignType(std::string_view library, std::string_view canonicalTypeName) {
    if (canonicalTypeName.empty()) {
        return Status(ErrorCode::InvalidArgument, "Empty type name");
    }
    std::unique_lock lock(mutex_);
    if (!libraries_.contains(std::string(library))) {
        return Status(ErrorCode::NotFound, "API library not declared");
    }
    assignments_[std::string(canonicalTypeName)] = std::string(library);
    revision_.fetch_add(1, std::memory_order_acq_rel);
    return Status::success();
}

bool ApiLibraryRegistry::unassignType(std::string_view canonicalTypeName) {
    std::unique_lock lock(mutex_);
    const bool removed = assignments_.erase(std::string(canonicalTypeName)) != 0;
    if (removed) {
        revision_.fetch_add(1, std::memory_order_acq_rel);
    }
    return removed;
}

std::optional<ApiLibraryDesc> ApiLibraryRegistry::find(std::string_view name) const {
    std::shared_lock lock(mutex_);
    const auto it = libraries_.find(std::string(name));
    if (it == libraries_.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool ApiLibraryRegistry::contains(std::string_view name) const {
    std::shared_lock lock(mutex_);
    return libraries_.contains(std::string(name));
}

std::vector<ApiLibraryDesc> ApiLibraryRegistry::all() const {
    std::vector<ApiLibraryDesc> out;
    {
        std::shared_lock lock(mutex_);
        out.reserve(libraries_.size());
        for (const auto& [name, desc] : libraries_) {
            out.push_back(desc);
        }
    }
    std::sort(out.begin(), out.end(), [](const ApiLibraryDesc& a, const ApiLibraryDesc& b) { return a.name < b.name; });
    return out;
}

std::string ApiLibraryRegistry::libraryOf(const cysigyr::TypeMeta& type) const {
    {
        std::shared_lock lock(mutex_);
        const auto it = assignments_.find(type.canonicalName);
        if (it != assignments_.end()) {
            return it->second;
        }
    }
    return std::string(type.scriptAttributes.get(cysigyr::script_attr::kLibrary));
}

std::string ApiLibraryRegistry::libraryOf(const cysigyr::EnumMeta& enumMeta) const {
    {
        std::shared_lock lock(mutex_);
        const auto it = assignments_.find(enumMeta.canonicalName);
        if (it != assignments_.end()) {
            return it->second;
        }
    }
    return std::string(enumMeta.scriptAttributes.get(cysigyr::script_attr::kLibrary));
}

} // namespace cybryd
