// CyBryd - CallableTracker.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/CallableTracker.h"

#include "cysokl/hash/Hash.h"

#include <algorithm>

namespace cybryd {

CallableTracker::~CallableTracker() { (void)invalidateAll(); }

Result<cysigyr::ScriptCallable> CallableTracker::make(cysigyr::ScriptModuleHandle module,
                                                     const cysigyr::ScriptCallableOps& ops, void* target) {
    CY_TRY_ASSIGN(cysigyr::ScriptCallable callable, cysigyr::ScriptCallable::create(ops, target));
    std::lock_guard lock(mutex_);
    byModule_[module.value()].push_back(callable);
    return callable;
}

usize CallableTracker::invalidateModule(cysigyr::ScriptModuleHandle module) noexcept {
    std::vector<cysigyr::ScriptCallable> dropped;
    {
        std::lock_guard lock(mutex_);
        const auto it = byModule_.find(module.value());
        if (it == byModule_.end()) {
            return 0;
        }
        dropped.swap(it->second);
        byModule_.erase(it);
    }
    for (const cysigyr::ScriptCallable& c : dropped) {
        c.invalidate();
    }
    return dropped.size(); // released outside the lock: a target's destroy may re-enter the runtime
}

usize CallableTracker::invalidateAll() noexcept {
    std::unordered_map<u64, std::vector<cysigyr::ScriptCallable>> dropped;
    {
        std::lock_guard lock(mutex_);
        dropped.swap(byModule_);
    }
    usize count = 0;
    for (auto& [module, callables] : dropped) {
        for (const cysigyr::ScriptCallable& c : callables) {
            c.invalidate();
            ++count;
        }
    }
    return count;
}

usize CallableTracker::prune() noexcept {
    std::vector<cysigyr::ScriptCallable> dropped;
    {
        std::lock_guard lock(mutex_);
        for (auto it = byModule_.begin(); it != byModule_.end();) {
            auto& list = it->second;
            const auto firstUnused = std::stable_partition(
                list.begin(), list.end(), [](const cysigyr::ScriptCallable& c) { return c.useCount() > 1; });
            for (auto unused = firstUnused; unused != list.end(); ++unused) {
                dropped.push_back(std::move(*unused));
            }
            list.erase(firstUnused, list.end());
            it = list.empty() ? byModule_.erase(it) : std::next(it);
        }
    }
    return dropped.size();
}

usize CallableTracker::trackedCount() const noexcept {
    std::lock_guard lock(mutex_);
    usize count = 0;
    for (const auto& [module, callables] : byModule_) {
        count += callables.size();
    }
    return count;
}

ModuleId CallableTracker::ownerOf(std::string_view runtimeName, cysigyr::ScriptModuleHandle module) noexcept {
    // Not a registry module: an owner tag for signal connections, derived from the runtime and the module handle.
    const u64 seed = cysokl::xxh64(runtimeName.data(), runtimeName.size(), 0x43794272796444ull);
    const u64 value = module.value();
    return ModuleId::fromValue(cysokl::xxh64(&value, sizeof(value), seed) | 1u);
}

} // namespace cybryd
