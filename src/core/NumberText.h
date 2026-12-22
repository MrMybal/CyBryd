// CyBryd - core/NumberText.h (internal)
// Numbers as text, the same whatever the language of the process: printf and strtod follow its decimal point, and an
// editor often sets one that is a comma.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace cybryd {

/// `v` with `digits` significant digits, as "%.*g" writes it: 17 to read the same number back.
[[nodiscard]] inline std::string numberText(f64 v, int digits) {
    char text[64];
    const auto end = std::to_chars(text, text + sizeof(text), v, std::chars_format::general, digits).ptr;
    return {text, end};
}

/// `v` in hexadecimal, exact, as a literal of C++: what "%a" writes on Windows, on every platform.
[[nodiscard]] inline std::string exactText(f64 v) {
    char text[64];
    const auto end = std::to_chars(text, text + sizeof(text), std::abs(v), std::chars_format::hex, 13).ptr;
    return (std::signbit(v) ? "-0x" : "0x") + std::string(text, end);
}

namespace detail {

/// Whether a number too close to zero or too large for a double (std::from_chars does not say which) is the former.
[[nodiscard]] inline bool isNearZero(std::string_view number) {
    constexpr i64 kFar = i64{1} << 40;
    i64 exponent = 0;
    if (const usize e = number.find_first_of("eE"); e != std::string_view::npos) {
        std::string_view digits = number.substr(e + 1);
        const bool isNegative = digits.starts_with('-');
        digits.remove_prefix(digits.starts_with('+') ? 1 : 0);
        if (std::from_chars(digits.data(), digits.data() + digits.size(), exponent).ec != std::errc()) {
            exponent = isNegative ? -kFar : kFar;
        }
        number = number.substr(0, e);
    }
    const usize first = number.find_first_of("123456789"); // there is one: zero is in range
    const usize point = std::min(number.find('.'), number.size());
    const i64 power = first < point ? static_cast<i64>(point - first) - 1 : -static_cast<i64>(first - point);
    return power < -exponent;
}

} // namespace detail

/// The number that `text` writes, all of it (digits, '.', an exponent, '-' before); nullopt when it is none, or is too
/// large.
[[nodiscard]] inline std::optional<f64> readNumber(std::string_view text) {
#if defined(__cpp_lib_to_chars)
    f64 v = 0.0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (end != text.data() + text.size() || error == std::errc::invalid_argument) {
        return std::nullopt;
    }
    if (error == std::errc::result_out_of_range) {
        return detail::isNearZero(text) ? std::optional<f64>(0.0) : std::nullopt;
    }
#else // the C library has no languages there (Android)
    const std::string copy(text);
    char* end = nullptr;
    const f64 v = std::strtod(copy.c_str(), &end);
    if (copy.empty() || end != copy.c_str() + copy.size()) {
        return std::nullopt;
    }
#endif
    return std::isfinite(v) ? std::optional<f64>(v) : std::nullopt;
}

} // namespace cybryd
