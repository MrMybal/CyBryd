// CyBryd - NumberTextTests.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "../src/core/NumberText.h"

#include <bit>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <random>

using namespace cybryd;

// Numbers as text: what printf and strtod do when the language of the process writes 1.5, bit for bit.
CYBRYD_TEST(Numbers_AsTextLikePrintf) {
    CYBRYD_REQUIRE(std::localeconv()->decimal_point[0] == '.');
    for (const char* text : {"0", "-0", "0.0", "0e9", "0.000e-999", "1", "-1", "1.5", "-2.5e-1", "1E3", "1e+3",
                             "123456789012345678901234567890", "4.9e-324", "2.2250738585072011e-308",
                             "1.7976931348623157e308", "1e-400", "-1e-400", "0.0001e-330", "1000000e-340",
                             "1e-99999999999999999999", "1.8e308", "-1e400", "1e99999999999999999999", "1000e306",
                             "0.001e311"}) {
        const f64 expected = std::strtod(text, nullptr);
        const std::optional<f64> read = readNumber(text);
        CYBRYD_CHECK(read.has_value() == std::isfinite(expected));
        CYBRYD_CHECK(!read || *read == expected);
        if (read.has_value() != std::isfinite(expected) || (read && *read != expected)) {
            std::printf("  %s\n", text);
        }
    }
    for (const char* text : {"", "-", "1,5", "1.5x", " 1", "1 ", "inf", "nan", "0x10", "e5"}) {
        CYBRYD_CHECK(!readNumber(text));
    }
    std::mt19937_64 random(20);
    int wrong = 0;
    for (int i = 0; i < 20000; ++i) {
        const f64 v = i % 2 == 0 ? std::bit_cast<f64>(random())
                                 : static_cast<f64>(static_cast<i64>(random() % 2000001) - 1000000) / 1000.0;
        if (!std::isfinite(v)) {
            continue;
        }
        for (const int digits : {9, 14, 17}) {
            char text[64];
            std::snprintf(text, sizeof(text), "%.*g", digits, v);
            wrong += numberText(v, digits) != text;
        }
        wrong += readNumber(numberText(v, 17)) != v;
        wrong += std::strtod(exactText(v).c_str(), nullptr) != v;
    }
    CYBRYD_CHECK(wrong == 0);
}
