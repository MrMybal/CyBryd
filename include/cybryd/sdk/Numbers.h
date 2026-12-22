// CyBryd - sdk/Numbers.h
// Numbers between languages: none changes value on the way without an error.
//
// - A number that enters a typed parameter of a script obeys the rule of the parameters of C++ (Variant::extract):
//   OutOfRange when the type cannot hold it, never cut to fit. See numberFor.
// - Lua and graphs have doubles only, which hold every integer up to 2^53. A 64-bit integer beyond, an identifier or a
//   hash more often than a quantity, enters as a value of its own (Int64) that a script can keep, compare and give
//   back. See Integer64.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <cysigyr/core/Variant.h>

#include <charconv>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace cybryd {

/// `v` (a number, a boolean, an enum value) as a T: OutOfRange when a T cannot hold it, InvalidArgument when it is no
/// number. A floating-point number gives its whole part to a signed integer, and must be whole for an unsigned one.
template <class T>
[[nodiscard]] Result<T> numberFor(const Variant& v) {
    if (const auto e = v.tryGet<cysigyr::EnumValue>()) {
        return Variant(e->value).extract<T>();
    }
    if (const auto b = v.tryGet<bool>()) {
        return static_cast<T>(*b ? 1 : 0);
    }
    return v.extract<T>();
}

/// A 64-bit integer, signed or not: from -2^63 to 2^64 - 1.
class Integer64 {
public:
    constexpr explicit Integer64(i64 v) noexcept : bits_(static_cast<u64>(v)), negative_(v < 0) {}
    constexpr explicit Integer64(u64 v) noexcept : bits_(v) {}
    /// The integer in `v`, an integer or an enum value; nullopt for anything else.
    [[nodiscard]] static std::optional<Integer64> of(const Variant& v) noexcept {
        using K = cysigyr::VariantKind;
        switch (v.kind()) {
        case K::I8:
        case K::I16:
        case K::I32:
        case K::I64:
        case K::U8:
        case K::U16:
        case K::U32: return Integer64(v.asI64().value_or(0));
        case K::U64: return Integer64(v.tryGet<u64>().value_or(0));
        case K::Enum: return Integer64(v.tryGet<cysigyr::EnumValue>().value_or(cysigyr::EnumValue{}).value);
        default: return std::nullopt;
        }
    }
    /// The integer that `text` writes in decimal, all of it; nullopt when it is none or is out of range.
    [[nodiscard]] static std::optional<Integer64> parse(std::string_view text) noexcept {
        const char* const end = text.data() + text.size();
        const auto read = [&](auto v) -> std::optional<Integer64> {
            const auto [at, error] = std::from_chars(text.data(), end, v);
            return error == std::errc() && at == end ? std::optional<Integer64>(Integer64(v)) : std::nullopt;
        };
        return text.starts_with('-') ? read(i64{0}) : read(u64{0});
    }

    /// Whether a double holds it for sure: it is at most 2^53 from zero.
    [[nodiscard]] constexpr bool isExact() const noexcept {
        constexpr u64 kLargest = u64{1} << 53;
        return negative_ ? bits_ >= ~kLargest + 1 : bits_ <= kLargest;
    }
    /// The nearest double.
    [[nodiscard]] constexpr f64 number() const noexcept {
        return negative_ ? static_cast<f64>(static_cast<i64>(bits_)) : static_cast<f64>(bits_);
    }
    [[nodiscard]] Variant variant() const noexcept {
        const bool isSigned = negative_ || bits_ <= static_cast<u64>(std::numeric_limits<i64>::max());
        return isSigned ? Variant(static_cast<i64>(bits_)) : Variant(bits_);
    }
    [[nodiscard]] std::string text() const {
        return negative_ ? std::to_string(static_cast<i64>(bits_)) : std::to_string(bits_);
    }
    [[nodiscard]] constexpr u64 bits() const noexcept { return bits_; } ///< two's complement when negative
    [[nodiscard]] constexpr bool isNegative() const noexcept { return negative_; }

    friend constexpr bool operator==(const Integer64&, const Integer64&) noexcept = default;
    friend constexpr bool operator<(const Integer64& a, const Integer64& b) noexcept {
        return a.negative_ != b.negative_ ? a.negative_ : a.bits_ < b.bits_;
    }

private:
    u64 bits_ = 0;
    bool negative_ = false;
};

/// The identifier that a script gives as a double: a whole number from 1 to 2^53; else 0, which identifies nothing.
[[nodiscard]] constexpr u64 identifierOf(f64 v) noexcept {
    if (!(v >= 1.0 && v <= 9007199254740992.0)) { // not a number neither
        return 0;
    }
    const auto id = static_cast<u64>(v);
    return static_cast<f64>(id) == v ? id : 0;
}

} // namespace cybryd
