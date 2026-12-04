// CyBryd - ApiVersion.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/ApiVersion.h"

#include <limits>

namespace cybryd {
namespace {

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

std::optional<u16> parseNumber(std::string_view s) noexcept {
    if (s.empty() || s.size() > 5) {
        return std::nullopt;
    }
    u32 value = 0;
    for (char c : s) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10u + static_cast<u32>(c - '0');
    }
    if (value > std::numeric_limits<u16>::max()) {
        return std::nullopt;
    }
    return static_cast<u16>(value);
}

/// Parses a version and reports how many components were written (1 to 3).
std::optional<ApiVersion> parseCounted(std::string_view text, int& components) noexcept {
    text = trim(text);
    ApiVersion v{};
    u16* parts[3] = {&v.major, &v.minor, &v.patch};
    components = 0;
    while (true) {
        if (components == 3) {
            return std::nullopt;
        }
        const usize dot = text.find('.');
        const std::string_view piece = dot == std::string_view::npos ? text : text.substr(0, dot);
        const auto number = parseNumber(piece);
        if (!number) {
            return std::nullopt;
        }
        *parts[components++] = *number;
        if (dot == std::string_view::npos) {
            break;
        }
        text.remove_prefix(dot + 1);
    }
    return v;
}

bool bump(ApiVersion& v, int component) noexcept {
    u16* parts[3] = {&v.major, &v.minor, &v.patch};
    if (*parts[component] == std::numeric_limits<u16>::max()) {
        return false;
    }
    ++*parts[component];
    for (int i = component + 1; i < 3; ++i) {
        *parts[i] = 0;
    }
    return true;
}

} // namespace

std::optional<ApiVersion> ApiVersion::parse(std::string_view text) noexcept {
    int components = 0;
    return parseCounted(text, components);
}

std::string ApiVersion::toString() const {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

ApiVersionRange ApiVersionRange::exactly(ApiVersion version) noexcept {
    ApiVersionRange r{version, version, false};
    if (!bump(r.max, 2)) {
        r.unbounded = true;
    }
    return r;
}

ApiVersionRange ApiVersionRange::compatibleWith(ApiVersion version) noexcept {
    ApiVersionRange r{version, version, false};
    // First non-zero component is the compatibility boundary (^0.3 -> < 0.4, ^0.0.3 -> < 0.0.4).
    const int component = version.major != 0 ? 0 : (version.minor != 0 ? 1 : 2);
    if (!bump(r.max, component)) {
        r.unbounded = true;
    }
    return r;
}

std::optional<ApiVersionRange> ApiVersionRange::parse(std::string_view text) noexcept {
    text = trim(text);
    if (text == "*") {
        return any();
    }
    int components = 0;
    if (text.starts_with(">=")) {
        const auto v = parseCounted(text.substr(2), components);
        if (!v) {
            return std::nullopt;
        }
        return ApiVersionRange{*v, {}, true};
    }
    if (text.starts_with('^')) {
        const auto v = parseCounted(text.substr(1), components);
        if (!v) {
            return std::nullopt;
        }
        return compatibleWith(*v);
    }
    if (text.starts_with('~')) {
        const auto v = parseCounted(text.substr(1), components);
        if (!v) {
            return std::nullopt;
        }
        ApiVersionRange r{*v, *v, false};
        // ~1 -> < 2.0.0, ~1.2 / ~1.2.3 -> < 1.3.0
        if (!bump(r.max, components == 1 ? 0 : 1)) {
            r.unbounded = true;
        }
        return r;
    }
    const auto v = parseCounted(text, components);
    if (!v) {
        return std::nullopt;
    }
    return exactly(*v);
}

} // namespace cybryd
