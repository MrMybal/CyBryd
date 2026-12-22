// CyBryd - ObjectTable.h
// Generational handles for the C++ objects scripts hold. No raw pointer ever reaches a script: a script keeps an
// ObjectHandle, and resolve() fails cleanly once the object is gone.
//
// Ownership::Engine  the engine owns the object; scripts hold weak references. The owner must call
//                    onObjectDestroying() before freeing it (see docs/ObjectLifetimeContract.md).
// Ownership::Script  created for a script (create(), or acquire() of an object the script now owns). Destroyed
//                    through the type's factory once its last script reference is released, by collect() on
//                    the owner thread (GC finalizers may release from any thread).
//
// One entry per (address, type) for engine objects: acquiring the same object twice returns the same handle.
// Module unregistration invalidates the module's entries and destroys its script-owned objects at once, while
// the metadata and code are still loaded. Thread-safe.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <compare>
#include <functional>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace cybryd {

struct ObjectHandle {
    u32 index = 0;      ///< 1-based slot index; 0 = invalid handle
    u32 generation = 0;

    [[nodiscard]] constexpr bool isValid() const noexcept { return index != 0; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return isValid(); }
    [[nodiscard]] constexpr u64 bits() const noexcept { return (u64{generation} << 32) | u64{index}; }
    [[nodiscard]] static constexpr ObjectHandle fromBits(u64 bits) noexcept {
        return ObjectHandle{static_cast<u32>(bits & 0xFFFFFFFFu), static_cast<u32>(bits >> 32)};
    }
    friend constexpr bool operator==(ObjectHandle, ObjectHandle) noexcept = default;
};
static_assert(sizeof(ObjectHandle) == 8);

enum class Ownership : u8 {
    Engine = 0,
    Script,
};

struct ObjectInfo {
    void* object = nullptr;
    TypeId type{};
    ModuleId module{};
    Ownership ownership = Ownership::Engine;
    u32 scriptRefs = 0;
};

class ObjectTable {
public:
    ObjectTable() = default;
    CYBRYD_CORE_API ~ObjectTable();
    ObjectTable(const ObjectTable&) = delete;
    ObjectTable& operator=(const ObjectTable&) = delete;

    /// Registry used to find type modules and factories. Must be set before any acquire / create.
    void attach(cysigyr::TypeRegistry* registry) noexcept { registry_ = registry; }

    /// Engine object: returns the existing handle for (object, type) or a new one, and adds one script reference.
    /// Script object: always a new entry (one reference); the type must have a factory (destroy). NotFound when the
    /// type is not registered, InvalidArgument for a null object.
    [[nodiscard]] CYBRYD_CORE_API Result<ObjectHandle> acquire(void* object, TypeId type, Ownership ownership);
    /// Creates an object with the type's factory, owned by the script (one reference).
    [[nodiscard]] CYBRYD_CORE_API Result<ObjectHandle> create(TypeId type);

    /// InvalidState once the object is gone (destroyed, released, module unloaded); NotFound for a bad handle.
    [[nodiscard]] CYBRYD_CORE_API Result<cysigyr::AnyMutView> resolve(ObjectHandle handle) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API Result<ObjectInfo> info(ObjectHandle handle) const noexcept;
    [[nodiscard]] CYBRYD_CORE_API bool isAlive(ObjectHandle handle) const noexcept;

    [[nodiscard]] CYBRYD_CORE_API Status retain(ObjectHandle handle) noexcept;
    /// Drops one script reference. At zero: an engine entry is forgotten (the object lives on), a script object is
    /// queued for destruction by collect(). The handle is invalid from then on.
    [[nodiscard]] CYBRYD_CORE_API Status release(ObjectHandle handle) noexcept;
    /// Script -> engine: the engine takes ownership (no destruction by collect()); references are kept.
    [[nodiscard]] CYBRYD_CORE_API Status transferToEngine(ObjectHandle handle) noexcept;

    /// Called by the owner before it frees `object`: every entry at this address dies (any type), and an object queued
    /// for destruction is forgotten.
    CYBRYD_CORE_API void onObjectDestroying(const void* object) noexcept;
    /// Invalidates entries of types owned by `moduleId`; destroys its script-owned objects now, those already released
    /// and queued for collect() included: the module's code may be gone afterwards. Returns the count.
    CYBRYD_CORE_API usize onModuleUnregistered(ModuleId moduleId) noexcept;

    /// Destroys the script objects whose last reference was released. Call on the owner thread (BrydHost::tick).
    CYBRYD_CORE_API usize collect() noexcept;
    /// Destroys every script object and forgets everything (shutdown).
    CYBRYD_CORE_API void clear() noexcept;

    [[nodiscard]] CYBRYD_CORE_API usize liveCount() const noexcept;
    [[nodiscard]] CYBRYD_CORE_API usize pendingDestroyCount() const noexcept;

private:
    using DestroyFn = cysigyr::TypeFactoryOps::DestroyFn;

    struct Slot {
        void* object = nullptr;
        TypeId type{};
        ModuleId module{};
        DestroyFn destroy = nullptr;
        u32 generation = 1;
        u32 refs = 0;
        Ownership ownership = Ownership::Engine;
        bool alive = false;
    };
    struct PendingDestroy {
        void* object = nullptr;
        DestroyFn destroy = nullptr;
        ModuleId module{};
    };

    struct AddressKey {
        const void* object;
        u64 type;
        friend bool operator==(const AddressKey&, const AddressKey&) noexcept = default;
    };
    struct AddressKeyHash {
        usize operator()(const AddressKey& k) const noexcept {
            return std::hash<const void*>{}(k.object) ^ (static_cast<usize>(k.type) * 0x9E3779B97F4A7C15ull);
        }
    };

    Result<ObjectHandle> insertLocked(void* object, TypeId type, ModuleId module, DestroyFn destroy, Ownership ownership);
    const Slot* slotLocked(ObjectHandle handle) const noexcept;
    /// Kills a live slot; returns the object to destroy when it was script-owned.
    PendingDestroy killLocked(u32 slotIndex) noexcept;

    cysigyr::TypeRegistry* registry_ = nullptr;
    mutable std::shared_mutex mutex_;
    std::vector<Slot> slots_;     ///< slots_[i] is handle index i + 1
    std::vector<u32> freeSlots_;
    std::unordered_map<AddressKey, u32, AddressKeyHash> engineIndex_; ///< (address, type) -> slot index
    std::unordered_multimap<const void*, u32> byAddress_;            ///< every live slot by address
    std::vector<PendingDestroy> pending_; ///< released script objects, destroyed by collect()
    usize live_ = 0;
};

} // namespace cybryd
