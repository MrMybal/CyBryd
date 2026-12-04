// CyBryd - tests/ApiVersionTests.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/core/ApiVersion.h"

using cybryd::ApiVersion;
using cybryd::ApiVersionRange;

CYBRYD_TEST(ApiVersion_ParseAndPrint) {
    const auto v = ApiVersion::parse("1.2.3");
    CYBRYD_REQUIRE(v.has_value());
    CYBRYD_CHECK(v->major == 1 && v->minor == 2 && v->patch == 3);
    CYBRYD_CHECK(v->toString() == "1.2.3");
    CYBRYD_CHECK(!ApiVersion::parse("").has_value());
    CYBRYD_CHECK(!ApiVersion::parse("1.x.3").has_value());
    CYBRYD_CHECK(!ApiVersion::parse("99999.0.0").has_value());
}

CYBRYD_TEST(ApiVersion_Ordering) {
    CYBRYD_CHECK((ApiVersion{1, 2, 3} < ApiVersion{1, 10, 0}));
    CYBRYD_CHECK((ApiVersion{2, 0, 0} > ApiVersion{1, 99, 99}));
    CYBRYD_CHECK((ApiVersion{1, 2, 3} == ApiVersion{1, 2, 3}));
}

CYBRYD_TEST(ApiVersionRange_Caret) {
    const auto r = ApiVersionRange::parse("^1.2");
    CYBRYD_REQUIRE(r.has_value());
    CYBRYD_CHECK(r->contains({1, 2, 0}));
    CYBRYD_CHECK(r->contains({1, 9, 9}));
    CYBRYD_CHECK(!r->contains({1, 1, 9}));
    CYBRYD_CHECK(!r->contains({2, 0, 0}));

    const auto zero = ApiVersionRange::parse("^0.3");
    CYBRYD_REQUIRE(zero.has_value());
    CYBRYD_CHECK(zero->contains({0, 3, 7}));
    CYBRYD_CHECK(!zero->contains({0, 4, 0}));
}

CYBRYD_TEST(ApiVersionRange_TildeExactAtLeastAny) {
    const auto tilde = ApiVersionRange::parse("~1.2");
    CYBRYD_REQUIRE(tilde.has_value());
    CYBRYD_CHECK(tilde->contains({1, 2, 9}));
    CYBRYD_CHECK(!tilde->contains({1, 3, 0}));

    const auto exact = ApiVersionRange::parse("1.2.3");
    CYBRYD_REQUIRE(exact.has_value());
    CYBRYD_CHECK(exact->contains({1, 2, 3}));
    CYBRYD_CHECK(!exact->contains({1, 2, 4}));

    const auto atLeast = ApiVersionRange::parse(">=1.2");
    CYBRYD_REQUIRE(atLeast.has_value());
    CYBRYD_CHECK(atLeast->contains({1, 2, 0}));
    CYBRYD_CHECK(atLeast->contains({40, 0, 0}));
    CYBRYD_CHECK(!atLeast->contains({1, 1, 0}));

    const auto any = ApiVersionRange::parse("*");
    CYBRYD_REQUIRE(any.has_value());
    CYBRYD_CHECK(any->contains({0, 0, 0}));
    CYBRYD_CHECK(any->contains({65535, 0, 0}));

    CYBRYD_CHECK(!ApiVersionRange::parse("^").has_value());
    CYBRYD_CHECK(!ApiVersionRange::parse(">=x").has_value());
}
