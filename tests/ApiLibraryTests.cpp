// CyBryd - tests/ApiLibraryTests.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/conformance/Fixtures.h"
#include "cybryd/core/ApiLibrary.h"
#include "cybryd/core/ApiProfile.h"

using namespace cybryd;

CYBRYD_TEST(ApiLibrary_DeclareAndVersion) {
    ApiLibraryRegistry libs;
    const u64 r0 = libs.revision();
    CYBRYD_CHECK(libs.declare({"game.core", {1, 0, 0}, "Core"}).ok());
    CYBRYD_CHECK(libs.declare({"game.core", {2, 0, 0}, ""}).code() == ErrorCode::AlreadyExists);
    CYBRYD_CHECK(libs.declare({"", {1, 0, 0}, ""}).code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(libs.revision() > r0);

    CYBRYD_CHECK(libs.setVersion("game.core", {1, 1, 0}).ok());
    CYBRYD_CHECK(libs.setVersion("game.core", {1, 0, 5}).failed()); // versions only move forward
    CYBRYD_CHECK(libs.setVersion("missing", {1, 0, 0}).code() == ErrorCode::NotFound);
    const auto found = libs.find("game.core");
    CYBRYD_REQUIRE(found.has_value());
    CYBRYD_CHECK((found->version == ApiVersion{1, 1, 0}));

    CYBRYD_CHECK(libs.declare({"audio", {0, 1, 0}, ""}).ok());
    const auto all = libs.all();
    CYBRYD_REQUIRE(all.size() == 2);
    CYBRYD_CHECK(all[0].name == "audio" && all[1].name == "game.core");
}

CYBRYD_TEST(ApiLibrary_LibraryOfType) {
    cysigyr::TypeRegistry reg;
    CYBRYD_REQUIRE(conformance::registerFixtureTypes(reg).ok());
    ApiLibraryRegistry libs;
    CYBRYD_REQUIRE(libs.declare({"conf.core", {1, 2, 0}, ""}).ok());
    CYBRYD_REQUIRE(libs.declare({"tools", {1, 0, 0}, ""}).ok());

    const cysigyr::TypeMeta* counter = reg.findType<conformance::Counter>();
    const cysigyr::TypeMeta* untagged = reg.findType<conformance::Untagged>();
    CYBRYD_REQUIRE(counter != nullptr && untagged != nullptr);
    CYBRYD_CHECK(libs.libraryOf(*counter) == "conf.core"); // from `script.library`
    CYBRYD_CHECK(libs.libraryOf(*untagged).empty());

    CYBRYD_CHECK(libs.assignType("tools", "cybryd.conformance.Untagged").ok());
    CYBRYD_CHECK(libs.libraryOf(*untagged) == "tools");
    CYBRYD_CHECK(libs.assignType("tools", "cybryd.conformance.Counter").ok()); // explicit beats the attribute
    CYBRYD_CHECK(libs.libraryOf(*counter) == "tools");
    CYBRYD_CHECK(libs.assignType("undeclared", "cybryd.conformance.Counter").code() == ErrorCode::NotFound);

    CYBRYD_CHECK(libs.unassignType("cybryd.conformance.Counter"));
    CYBRYD_CHECK(libs.libraryOf(*counter) == "conf.core");
    CYBRYD_CHECK(!libs.unassignType("cybryd.conformance.Counter"));
}

CYBRYD_TEST(ApiProfile_DefineChecksLibraries) {
    ApiLibraryRegistry libs;
    CYBRYD_REQUIRE(libs.declare({"conf.core", {1, 2, 0}, ""}).ok());
    ApiProfileRegistry profiles;

    const auto def = profiles.find(kDefaultProfileName);
    CYBRYD_REQUIRE(def.has_value());
    CYBRYD_CHECK(def->context == kDefaultContext);
    CYBRYD_CHECK(def->allowsLibrary("anything"));
    CYBRYD_CHECK(def->allowsLibrary(""));

    ApiProfileDesc ok{};
    ok.name = "gameplay";
    ok.libraries = {{"conf.core", *ApiVersionRange::parse("^1.1")}};
    const auto context = profiles.define(ok, libs);
    CYBRYD_REQUIRE(context.ok());
    CYBRYD_CHECK(context.value() != kDefaultContext);
    const auto found = profiles.find(context.value());
    CYBRYD_REQUIRE(found.has_value());
    CYBRYD_CHECK(found->allowsLibrary("conf.core"));
    CYBRYD_CHECK(!found->allowsLibrary("conf.extra"));
    CYBRYD_CHECK(!found->allowsLibrary(""));

    CYBRYD_CHECK(profiles.define(ok, libs).status().code() == ErrorCode::AlreadyExists);

    ApiProfileDesc missing{};
    missing.name = "missing";
    missing.libraries = {{"nope", ApiVersionRange::any()}};
    CYBRYD_CHECK(profiles.define(missing, libs).status().code() == ErrorCode::NotFound);

    ApiProfileDesc tooNew{};
    tooNew.name = "too-new";
    tooNew.libraries = {{"conf.core", *ApiVersionRange::parse("^2.0")}};
    CYBRYD_CHECK(profiles.define(tooNew, libs).status().code() == ErrorCode::VersionMismatch);

    ApiProfileDesc unnamed{};
    CYBRYD_CHECK(profiles.define(unnamed, libs).status().code() == ErrorCode::InvalidArgument);

    CYBRYD_CHECK(!profiles.remove(kDefaultProfileName)); // the default profile stays
    CYBRYD_CHECK(profiles.remove("gameplay"));
    CYBRYD_CHECK(!profiles.find("gameplay").has_value());
}
