// CyBryd - MemberCache.h
// The members scripts use, found again without a search. For a runtime whose language names a member at each access
// (Lua: o.value, o:add(1)) and keeps one copy of each string: (type of the object, address of the name) -> member.
//
// One per VM. An address may be used again for another string once the first one is collected, so the text is compared
// too. The cache empties itself when the surface of the binder is another one.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/sdk/Binder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cybryd {

class MemberCache {
public:
    /// What a name means on objects of one type. A field, a method and a signal may share a name.
    struct Member {
        const ExposedField* field = nullptr;
        const ExposedMethod* method = nullptr;
        const ExposedSignal* signal = nullptr;
        cysokl::isize fieldOffset = 0;  ///< from the object to its part that declares the field
        cysokl::isize methodOffset = 0; ///< the same for the method, when it is not static

        /// The object as Binder::get and set take it.
        [[nodiscard]] cysigyr::AnyMutView fieldSelf(const cysigyr::AnyMutView& object) const noexcept {
            return part(object, fieldOffset, field->meta->ownerTypeId);
        }
        /// The object as Binder::call takes it; empty for a static method.
        [[nodiscard]] cysigyr::AnyMutView methodSelf(const cysigyr::AnyMutView& object) const noexcept {
            return method->isStatic ? cysigyr::AnyMutView{} : part(object, methodOffset, method->meta->ownerTypeId);
        }

    private:
        static cysigyr::AnyMutView part(const cysigyr::AnyMutView& object, cysokl::isize offset, TypeId type) noexcept {
            return cysigyr::AnyMutView::fromRaw(static_cast<std::byte*>(object.rawPtr()) + offset, type);
        }
    };

    /// The member `name` of a live object (Binder::object), or nullptr when the profile has none. Valid until the next
    /// call: what it points to belongs to the surface.
    [[nodiscard]] const Member* find(const Binder& binder, const cysigyr::AnyMutView& object, std::string_view name) {
        if (serial_ == binder.surface().serial()) {
            const Slot& slot = slots_[indexOf(object.typeId(), name)];
            if (slot.type == object.typeId() && slot.address == name.data() && slot.name == name) {
                return &slot.member;
            }
        }
        return search(binder, object, name);
    }

private:
    static constexpr usize kSlots = 256;

    struct Slot {
        TypeId type{};
        const char* address = nullptr; ///< of the VM's string
        std::string_view name;         ///< the same text, in the surface
        Member member{};
    };

    static usize indexOf(TypeId type, std::string_view name) noexcept {
        const u64 mixed = (type.value() ^ (reinterpret_cast<uintptr_t>(name.data()) >> 3u)) * 0x9E3779B97F4A7C15ull;
        return static_cast<usize>(mixed >> 56u); // kSlots = 2^8
    }

    CYBRYD_SDK_API const Member* search(const Binder& binder, const cysigyr::AnyMutView& object, std::string_view name);

    u64 serial_ = 0; ///< of the surface the slots point into
    std::array<Slot, kSlots> slots_{};
};

} // namespace cybryd
