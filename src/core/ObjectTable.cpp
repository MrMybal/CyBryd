// CyBryd - ObjectTable.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/ObjectTable.h"

#include <limits>
#include <mutex>

namespace cybryd {

ObjectTable::~ObjectTable() { clear(); }

Result<ObjectHandle> ObjectTable::insertLocked(void* object, TypeId type, ModuleId module, DestroyFn destroy,
                                               Ownership ownership) {
    u32 slotIndex = 0;
    if (!freeSlots_.empty()) {
        slotIndex = freeSlots_.back();
        freeSlots_.pop_back();
    } else {
        if (slots_.size() >= std::numeric_limits<u32>::max() - 1) {
            return Status(ErrorCode::OutOfMemory, "Object table full");
        }
        slotIndex = static_cast<u32>(slots_.size());
        slots_.emplace_back();
    }
    Slot& slot = slots_[slotIndex];
    slot.object = object;
    slot.type = type;
    slot.module = module;
    slot.destroy = destroy;
    slot.refs = 1;
    slot.ownership = ownership;
    slot.alive = true;
    byAddress_.emplace(object, slotIndex);
    if (ownership == Ownership::Engine) {
        engineIndex_.emplace(AddressKey{object, type.value()}, slotIndex);
    }
    ++live_;
    return ObjectHandle{slotIndex + 1, slot.generation};
}

const ObjectTable::Slot* ObjectTable::slotLocked(ObjectHandle handle) const noexcept {
    if (!handle.isValid() || handle.index > slots_.size()) {
        return nullptr;
    }
    const Slot& slot = slots_[handle.index - 1];
    if (!slot.alive || slot.generation != handle.generation) {
        return nullptr;
    }
    return &slot;
}

ObjectTable::PendingDestroy ObjectTable::killLocked(u32 slotIndex) noexcept {
    Slot& slot = slots_[slotIndex];
    PendingDestroy out{};
    if (!slot.alive) {
        return out;
    }
    if (slot.ownership == Ownership::Script) {
        out.object = slot.object;
        out.destroy = slot.destroy;
        out.module = slot.module;
    } else {
        engineIndex_.erase(AddressKey{slot.object, slot.type.value()});
    }
    auto range = byAddress_.equal_range(slot.object);
    for (auto it = range.first; it != range.second; ++it) {
        if (it->second == slotIndex) {
            byAddress_.erase(it);
            break;
        }
    }
    slot.alive = false;
    slot.object = nullptr;
    slot.refs = 0;
    slot.destroy = nullptr;
    // Generation 0 is never handed out; wrap around past it.
    slot.generation = slot.generation == std::numeric_limits<u32>::max() ? 1 : slot.generation + 1;
    freeSlots_.push_back(slotIndex);
    --live_;
    return out;
}

Result<ObjectHandle> ObjectTable::acquire(void* object, TypeId type, Ownership ownership) {
    if (object == nullptr) {
        return Status(ErrorCode::InvalidArgument, "Null object");
    }
    if (registry_ == nullptr) {
        return Status(ErrorCode::InvalidState, "ObjectTable is not attached to a TypeRegistry");
    }
    const auto meta = registry_->findTypeShared(type);
    if (!meta) {
        return Status(ErrorCode::NotFound, "Object type is not registered");
    }
    if (ownership == Ownership::Script && meta->factory.destroy == nullptr) {
        return Status(ErrorCode::InvalidArgument, "A script-owned object needs a type with a destroy factory");
    }
    std::unique_lock lock(mutex_);
    if (ownership == Ownership::Engine) {
        const auto it = engineIndex_.find(AddressKey{object, type.value()});
        if (it != engineIndex_.end()) {
            Slot& slot = slots_[it->second];
            ++slot.refs;
            return ObjectHandle{it->second + 1, slot.generation};
        }
    }
    return insertLocked(object, type, meta->moduleId, meta->factory.destroy, ownership);
}

Result<ObjectHandle> ObjectTable::create(TypeId type) {
    if (registry_ == nullptr) {
        return Status(ErrorCode::InvalidState, "ObjectTable is not attached to a TypeRegistry");
    }
    const auto meta = registry_->findTypeShared(type);
    if (!meta) {
        return Status(ErrorCode::NotFound, "Object type is not registered");
    }
    if (meta->factory.create == nullptr || meta->factory.destroy == nullptr || meta->isAbstract) {
        return Status(ErrorCode::NotSupported, "Type cannot be created by scripts (no factory)");
    }
    void* object = meta->factory.create();
    if (object == nullptr) {
        return Status(ErrorCode::OutOfMemory, "Type factory returned null");
    }
    std::unique_lock lock(mutex_);
    auto handle = insertLocked(object, type, meta->moduleId, meta->factory.destroy, Ownership::Script);
    if (!handle.ok()) {
        lock.unlock();
        meta->factory.destroy(object);
    }
    return handle;
}

Result<cysigyr::AnyMutView> ObjectTable::resolve(ObjectHandle handle) const noexcept {
    std::shared_lock lock(mutex_);
    if (!handle.isValid() || handle.index > slots_.size()) {
        return Status(ErrorCode::NotFound, "Invalid object handle");
    }
    const Slot* slot = slotLocked(handle);
    if (slot == nullptr) {
        return Status(ErrorCode::InvalidState, "Object no longer exists");
    }
    return cysigyr::AnyMutView::fromRaw(slot->object, slot->type);
}

Result<ObjectInfo> ObjectTable::info(ObjectHandle handle) const noexcept {
    std::shared_lock lock(mutex_);
    const Slot* slot = slotLocked(handle);
    if (slot == nullptr) {
        return Status(ErrorCode::InvalidState, "Object no longer exists");
    }
    return ObjectInfo{slot->object, slot->type, slot->module, slot->ownership, slot->refs};
}

bool ObjectTable::isAlive(ObjectHandle handle) const noexcept {
    std::shared_lock lock(mutex_);
    return slotLocked(handle) != nullptr;
}

Status ObjectTable::retain(ObjectHandle handle) noexcept {
    std::unique_lock lock(mutex_);
    if (slotLocked(handle) == nullptr) {
        return Status(ErrorCode::InvalidState, "Object no longer exists");
    }
    Slot& slot = slots_[handle.index - 1];
    if (slot.refs == std::numeric_limits<u32>::max()) {
        return Status(ErrorCode::Overflow, "Too many script references");
    }
    ++slot.refs;
    return Status::success();
}

Status ObjectTable::release(ObjectHandle handle) noexcept {
    std::unique_lock lock(mutex_);
    if (slotLocked(handle) == nullptr) {
        return Status(ErrorCode::InvalidState, "Object no longer exists");
    }
    Slot& slot = slots_[handle.index - 1];
    if (--slot.refs == 0) {
        const PendingDestroy pending = killLocked(handle.index - 1);
        if (pending.object != nullptr) {
            pending_.push_back(pending);
        }
    }
    return Status::success();
}

Status ObjectTable::transferToEngine(ObjectHandle handle) noexcept {
    std::unique_lock lock(mutex_);
    if (slotLocked(handle) == nullptr) {
        return Status(ErrorCode::InvalidState, "Object no longer exists");
    }
    Slot& slot = slots_[handle.index - 1];
    if (slot.ownership == Ownership::Engine) {
        return Status::success();
    }
    const AddressKey key{slot.object, slot.type.value()};
    if (engineIndex_.contains(key)) {
        return Status(ErrorCode::AlreadyExists, "The engine already tracks this object under another handle");
    }
    slot.ownership = Ownership::Engine;
    slot.destroy = nullptr;
    engineIndex_.emplace(key, handle.index - 1);
    return Status::success();
}

void ObjectTable::onObjectDestroying(const void* object) noexcept {
    std::unique_lock lock(mutex_);
    std::vector<u32> victims;
    auto range = byAddress_.equal_range(object);
    for (auto it = range.first; it != range.second; ++it) {
        victims.push_back(it->second);
    }
    for (u32 index : victims) {
        // The owner is freeing the memory itself: a script-owned entry at this address must not be destroyed a
        // second time. Forget it without calling the factory.
        (void)killLocked(index);
    }
    std::erase_if(pending_, [object](const PendingDestroy& p) { return p.object == object; });
}

usize ObjectTable::onModuleUnregistered(ModuleId moduleId) noexcept {
    std::vector<PendingDestroy> destroyNow;
    usize count = 0;
    {
        std::unique_lock lock(mutex_);
        for (u32 i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive && slots_[i].module == moduleId) {
                const PendingDestroy p = killLocked(i);
                if (p.object != nullptr) {
                    destroyNow.push_back(p);
                }
                ++count;
            }
        }
        std::erase_if(pending_, [&](const PendingDestroy& p) {
            if (p.module != moduleId) {
                return false;
            }
            destroyNow.push_back(p);
            ++count;
            return true;
        });
    }
    // The module's code is still loaded during the notification: destroy its objects now.
    for (const PendingDestroy& p : destroyNow) {
        if (p.destroy != nullptr) {
            p.destroy(p.object);
        }
    }
    return count;
}

usize ObjectTable::collect() noexcept {
    std::vector<PendingDestroy> work;
    {
        std::unique_lock lock(mutex_);
        work.swap(pending_);
    }
    for (const PendingDestroy& p : work) {
        if (p.destroy != nullptr) {
            p.destroy(p.object);
        }
    }
    return work.size();
}

void ObjectTable::clear() noexcept {
    std::vector<PendingDestroy> work;
    {
        std::unique_lock lock(mutex_);
        for (u32 i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive) {
                const PendingDestroy p = killLocked(i);
                if (p.object != nullptr) {
                    work.push_back(p);
                }
            }
        }
        work.insert(work.end(), pending_.begin(), pending_.end());
        pending_.clear();
    }
    for (const PendingDestroy& p : work) {
        if (p.destroy != nullptr) {
            p.destroy(p.object);
        }
    }
}

usize ObjectTable::liveCount() const noexcept {
    std::shared_lock lock(mutex_);
    return live_;
}

usize ObjectTable::pendingDestroyCount() const noexcept {
    std::shared_lock lock(mutex_);
    return pending_.size();
}

} // namespace cybryd
