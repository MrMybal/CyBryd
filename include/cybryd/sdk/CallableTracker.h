// CyBryd - CallableTracker.h
// Script functions handed to C++ as cysigyr::ScriptCallable must die with their script: once a script is unloaded
// or hot-reloaded, C++ code that kept one of its callables gets InvalidState instead of running stale code.
//
// A runtime makes every callable through make(), naming the script module it belongs to, and calls
// invalidateModule() when that module is unloaded or reloaded. prune() forgets callables nobody else holds.
//
// ownerOf() gives a stable ModuleId per (runtime, script module), used as the owner of signal connections so a
// runtime can purge them with SignalMeta::disconnectModule. Thread-safe.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cybryd {

class CallableTracker {
public:
    CallableTracker() = default;
    CYBRYD_SDK_API ~CallableTracker();
    CallableTracker(const CallableTracker&) = delete;
    CallableTracker& operator=(const CallableTracker&) = delete;

    /// Creates a callable owned by `module`. `ops` must have static storage duration. On failure `ops.destroy(target)` has already been called (CySigyr's
    /// ScriptCallable::create contract).
    [[nodiscard]] CYBRYD_SDK_API Result<cysigyr::ScriptCallable> make(cysigyr::ScriptModuleHandle module,
                                                                     const cysigyr::ScriptCallableOps& ops, void* target);
    /// Invalidates every callable made for `module`. Returns how many were still tracked.
    CYBRYD_SDK_API usize invalidateModule(cysigyr::ScriptModuleHandle module) noexcept;
    CYBRYD_SDK_API usize invalidateAll() noexcept;
    /// Forgets callables only the tracker still references (their target is destroyed).
    CYBRYD_SDK_API usize prune() noexcept;
    [[nodiscard]] CYBRYD_SDK_API usize trackedCount() const noexcept;

    /// Owner id of the connections a script module makes: stable for (runtimeName, module).
    [[nodiscard]] CYBRYD_SDK_API static ModuleId ownerOf(std::string_view runtimeName, cysigyr::ScriptModuleHandle module) noexcept;

private:
    mutable std::mutex mutex_;
    std::unordered_map<u64, std::vector<cysigyr::ScriptCallable>> byModule_;
};

} // namespace cybryd
