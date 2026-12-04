// CyBryd - ApiVersion.h
// Semantic versions of API libraries and the version ranges profiles and mods ask for.
//
// Range syntax (subset of npm / Cargo):
//   "1.2.3"   exactly 1.2.3          "^1.2"   >= 1.2.0, < 2.0.0   (^0.3 -> < 0.4.0, ^0.0.3 -> < 0.0.4)
//   "~1.2"    >= 1.2.0, < 1.3.0      ">=1.2"  >= 1.2.0            "*"      any version
// Missing minor / patch numbers are 0.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace cybryd {

struct ApiVersion {
    u16 major = 0;
    u16 minor = 0;
    u16 patch = 0;

    /// "1", "1.2" or "1.2.3"; nullopt on anything else (sign, suffix, number over 65535).
    [[nodiscard]] CYBRYD_CORE_API static std::optional<ApiVersion> parse(std::string_view text) noexcept;
    [[nodiscard]] CYBRYD_CORE_API std::string toString() const;

    friend constexpr auto operator<=>(const ApiVersion&, const ApiVersion&) noexcept = default;
    friend constexpr bool operator==(const ApiVersion&, const ApiVersion&) noexcept = default;
};

/// Half-open range [min, max). `unbounded` means no upper bound.
struct ApiVersionRange {
    ApiVersion min{};
    ApiVersion max{};
    bool unbounded = false;

    [[nodiscard]] CYBRYD_CORE_API static std::optional<ApiVersionRange> parse(std::string_view text) noexcept;
    [[nodiscard]] static constexpr ApiVersionRange any() noexcept { return ApiVersionRange{{}, {}, true}; }
    [[nodiscard]] CYBRYD_CORE_API static ApiVersionRange exactly(ApiVersion version) noexcept;
    [[nodiscard]] CYBRYD_CORE_API static ApiVersionRange compatibleWith(ApiVersion version) noexcept; ///< caret

    [[nodiscard]] constexpr bool contains(ApiVersion v) const noexcept {
        return v >= min && (unbounded || v < max);
    }
};

} // namespace cybryd
