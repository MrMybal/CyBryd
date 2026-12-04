// CyBryd - core/Json.cpp (internal)
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "Json.h"

#include <cmath>
#include <cstdlib>

namespace cybryd::json {
namespace {

class Parser {
public:
    Parser(std::string_view text, Limits limits) noexcept : text_(text), limits_(limits) {}

    Result<Value> run(std::string* error) {
        if (text_.size() > limits_.maxBytes) {
            return fail(error, "the document is larger than allowed");
        }
        // An optional UTF-8 byte order mark.
        if (text_.substr(0, 3) == "\xEF\xBB\xBF") {
            pos_ = 3;
        }
        Value root;
        if (!value(root, 0)) {
            return fail(error, message_);
        }
        skipSpace();
        if (pos_ != text_.size()) {
            return fail(error, "unexpected text after the document");
        }
        return root;
    }

private:
    Status fail(std::string* error, std::string_view message) const {
        if (error != nullptr) {
            usize line = 1;
            usize column = 1;
            for (usize i = 0; i < pos_ && i < text_.size(); ++i) {
                if (text_[i] == '\n') {
                    ++line;
                    column = 1;
                } else {
                    ++column;
                }
            }
            *error = std::to_string(line) + ":" + std::to_string(column) + ": " + std::string(message);
        }
        return Status(ErrorCode::InvalidData, "Malformed JSON");
    }

    bool error(const char* message) {
        if (message_.empty()) {
            message_ = message;
        }
        return false;
    }

    void skipSpace() noexcept {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                break;
            }
            ++pos_;
        }
    }

    bool literal(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word) {
            return error("invalid literal");
        }
        pos_ += word.size();
        return true;
    }

    bool value(Value& out, u32 depth) {
        if (depth > limits_.maxDepth) {
            return error("the document is nested too deeply");
        }
        skipSpace();
        if (pos_ >= text_.size()) {
            return error("unexpected end of the document");
        }
        switch (text_[pos_]) {
        case '{':
            return object(out, depth);
        case '[':
            return array(out, depth);
        case '"':
            out.kind = Value::Kind::String;
            return string(out.string);
        case 't':
            out.kind = Value::Kind::Bool;
            out.boolean = true;
            return literal("true");
        case 'f':
            out.kind = Value::Kind::Bool;
            out.boolean = false;
            return literal("false");
        case 'n':
            out.kind = Value::Kind::Null;
            return literal("null");
        default:
            return number(out);
        }
    }

    bool object(Value& out, u32 depth) {
        out.kind = Value::Kind::Object;
        ++pos_; // {
        skipSpace();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                return error("expected a member name");
            }
            std::string key;
            if (!string(key)) {
                return false;
            }
            if (out.find(key) != nullptr) {
                return error("duplicate member name");
            }
            skipSpace();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                return error("expected ':'");
            }
            ++pos_;
            Value member;
            if (!value(member, depth + 1)) {
                return false;
            }
            out.object.emplace_back(std::move(key), std::move(member));
            skipSpace();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return error("expected ',' or '}'");
        }
    }

    bool array(Value& out, u32 depth) {
        out.kind = Value::Kind::Array;
        ++pos_; // [
        skipSpace();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            Value element;
            if (!value(element, depth + 1)) {
                return false;
            }
            out.array.push_back(std::move(element));
            skipSpace();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return error("expected ',' or ']'");
        }
    }

    bool hex4(u32& out) {
        if (pos_ + 4 > text_.size()) {
            return error("truncated \\u escape");
        }
        out = 0;
        for (usize i = 0; i < 4; ++i) {
            const char c = text_[pos_ + i];
            u32 digit = 0;
            if (c >= '0' && c <= '9') {
                digit = static_cast<u32>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = static_cast<u32>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                digit = static_cast<u32>(c - 'A' + 10);
            } else {
                return error("invalid \\u escape");
            }
            out = out * 16 + digit;
        }
        pos_ += 4;
        return true;
    }

    static void appendUtf8(std::string& s, u32 cp) {
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    /// One UTF-8 sequence starting at pos_, checked (no overlong form, no surrogate, at most U+10FFFF).
    bool utf8(std::string& out) {
        const auto b0 = static_cast<unsigned char>(text_[pos_]);
        usize n = 0;
        u32 cp = 0;
        if (b0 >= 0xC2 && b0 <= 0xDF) {
            n = 1;
            cp = b0 & 0x1Fu;
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            n = 2;
            cp = b0 & 0x0Fu;
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            n = 3;
            cp = b0 & 0x07u;
        } else {
            return error("invalid UTF-8");
        }
        if (pos_ + n >= text_.size()) {
            return error("truncated UTF-8");
        }
        for (usize i = 1; i <= n; ++i) {
            const auto b = static_cast<unsigned char>(text_[pos_ + i]);
            if ((b & 0xC0u) != 0x80u) {
                return error("invalid UTF-8");
            }
            cp = (cp << 6) | (b & 0x3Fu);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return error("invalid UTF-8");
        }
        out.append(text_.substr(pos_, n + 1));
        pos_ += n + 1;
        return true;
    }

    bool string(std::string& out) {
        ++pos_; // "
        for (;;) {
            if (pos_ >= text_.size()) {
                return error("unterminated string");
            }
            const char c = text_[pos_];
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return error("control character in a string");
            }
            if (static_cast<unsigned char>(c) >= 0x80) {
                if (!utf8(out)) {
                    return false;
                }
                continue;
            }
            if (c != '\\') {
                out += c;
                ++pos_;
                continue;
            }
            ++pos_;
            if (pos_ >= text_.size()) {
                return error("unterminated escape");
            }
            const char e = text_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                u32 cp = 0;
                if (!hex4(cp)) {
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (text_.substr(pos_, 2) != "\\u") {
                        return error("unpaired surrogate");
                    }
                    pos_ += 2;
                    u32 low = 0;
                    if (!hex4(low)) {
                        return false;
                    }
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return error("unpaired surrogate");
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return error("unpaired surrogate");
                }
                if (cp == 0) {
                    return error("NUL character in a string");
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                return error("invalid escape");
            }
        }
    }

    bool number(Value& out) {
        const usize start = pos_;
        auto digits = [&] {
            const usize from = pos_;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
            return pos_ - from;
        };
        if (pos_ < text_.size() && text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ < text_.size() && text_[pos_] == '0') {
            ++pos_;
        } else if (digits() == 0) {
            pos_ = start;
            return error("unexpected character");
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (digits() == 0) {
                return error("invalid number");
            }
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
                ++pos_;
            }
            if (digits() == 0) {
                return error("invalid number");
            }
        }
        const std::string literalText(text_.substr(start, pos_ - start));
        char* end = nullptr;
        const double v = std::strtod(literalText.c_str(), &end);
        if (end != literalText.c_str() + literalText.size() || !std::isfinite(v)) {
            return error("invalid number");
        }
        out.kind = Value::Kind::Number;
        out.number = v;
        return true;
    }

    std::string_view text_;
    Limits limits_;
    usize pos_ = 0;
    std::string message_;
};

} // namespace

Result<Value> parse(std::string_view text, std::string* error, Limits limits) {
    return Parser(text, limits).run(error);
}

} // namespace cybryd::json
