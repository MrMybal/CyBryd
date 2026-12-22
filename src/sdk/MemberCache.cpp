// CyBryd - MemberCache.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/MemberCache.h"

namespace cybryd {

const MemberCache::Member* MemberCache::search(const Binder& binder, const cysigyr::AnyMutView& object,
                                               std::string_view name) {
    const ApiSurface& surface = binder.surface();
    if (serial_ != surface.serial()) {
        slots_.fill(Slot{});
        serial_ = surface.serial();
    }
    const cysigyr::TypeRegistry& registry = binder.host().registry();
    const ExposedType* type = surface.findTypeOrBase(object.typeId(), registry);
    if (type == nullptr) {
        return nullptr;
    }
    Slot found{};
    found.type = object.typeId();
    found.address = name.data();
    Member& m = found.member;
    m.field = surface.findField(*type, name);
    m.method = surface.findMethod(*type, name);
    m.signal = surface.findSignal(*type, name);
    if (m.field != nullptr) {
        found.name = m.field->scriptName;
        if (!registry.computeBaseOffset(object.typeId(), m.field->meta->ownerTypeId, m.fieldOffset)) {
            return nullptr;
        }
    }
    if (m.method != nullptr) {
        found.name = m.method->scriptName;
        if (!m.method->isStatic && !registry.computeBaseOffset(object.typeId(), m.method->meta->ownerTypeId, m.methodOffset)) {
            return nullptr;
        }
    }
    if (m.signal != nullptr) {
        found.name = m.signal->scriptName;
    }
    if (found.name.data() == nullptr) {
        return nullptr;
    }
    Slot& slot = slots_[indexOf(object.typeId(), name)];
    slot = found;
    return &slot.member;
}

} // namespace cybryd
