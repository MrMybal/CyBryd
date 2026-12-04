// CyBryd - core/Json.h (internal)
// A small strict JSON reader for mod manifests and graphs (CyBryd::Graph uses it too, hence the export): RFC 8259 values, no comments or trailing commas, duplicate keys and
// control characters refused, depth and size bounded (a manifest is untrusted input).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cybryd::json {

struct Value {
    enum class Kind : u8 { Null, Bool, Number, String, Array, Object };

    Kind kind = Kind::Null;
    bool boolean = false;
    f64 number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object; ///< in document order

    // Declared here, defaulted below the class: implicit ones would instantiate the (constexpr, C++20) members of
    // std::vector<std::pair<std::string, Value>> while Value is still incomplete (Clang with libstdc++ refuses it).
    Value();
    ~Value();
    Value(const Value&);
    Value(Value&&) noexcept;
    Value& operator=(const Value&);
    Value& operator=(Value&&) noexcept;

    [[nodiscard]] bool isObject() const noexcept { return kind == Kind::Object; }
    [[nodiscard]] bool isArray() const noexcept { return kind == Kind::Array; }
    [[nodiscard]] bool isString() const noexcept { return kind == Kind::String; }
    /// The member `key` of an object, or nullptr.
    [[nodiscard]] const Value* find(std::string_view key) const noexcept {
        for (const auto& [k, v] : object) {
            if (k == key) {
                return &v;
            }
        }
        return nullptr;
    }
};

inline Value::Value() = default;
inline Value::~Value() = default;
inline Value::Value(const Value&) = default;
inline Value::Value(Value&&) noexcept = default;
inline Value& Value::operator=(const Value&) = default;
inline Value& Value::operator=(Value&&) noexcept = default;

struct Limits {
    usize maxBytes = 1u << 20;
    u32 maxDepth = 32;
};

/// InvalidData on malformed input or a limit hit; `error` gets "line:column: message".
[[nodiscard]] CYBRYD_CORE_API Result<Value> parse(std::string_view text, std::string* error = nullptr, Limits limits = {});

} // namespace cybryd::json
