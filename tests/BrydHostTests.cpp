// CyBryd - tests/BrydHostTests.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/conformance/NativeRuntime.h"

#include <array>

using namespace cybryd;
using conformance::Counter;

namespace {

struct HostFixture {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;

    HostFixture() { ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok(); }
    ~HostFixture() { host.shutdown(); }

    std::shared_ptr<const ApiSurface> surface(std::string_view profile) {
        const auto context = host.contextOf(profile);
        if (context.failed()) {
            return nullptr;
        }
        auto s = host.surface(context.value());
        return s.ok() ? s.value() : nullptr;
    }
};

bool hasMethod(const ApiSurface& s, std::string_view type, std::string_view method) {
    const ExposedType* t = s.findType(type);
    return t != nullptr && s.findMethod(*t, method) != nullptr;
}

} // namespace

CYBRYD_TEST(BrydHost_FixtureProfiles) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_CHECK(f.host.contextOf(kDefaultProfileName).value() == kDefaultContext);
    CYBRYD_CHECK(f.host.contextOf(conformance::kFullProfile).ok());
    CYBRYD_CHECK(f.host.contextOf("nope").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(conformance::installFixtures(f.host).ok()); // idempotent

    ApiProfileDesc bad{};
    bad.name = "bad";
    bad.libraries = {{"conf.core", *ApiVersionRange::parse("^2")}};
    CYBRYD_CHECK(f.host.defineProfile(bad).status().code() == ErrorCode::VersionMismatch);
}

CYBRYD_TEST(BrydHost_SurfaceFollowsProfiles) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto full = f.surface(conformance::kFullProfile);
    const auto sandbox = f.surface(conformance::kSandboxProfile);
    const auto def = f.surface(kDefaultProfileName);
    CYBRYD_REQUIRE(full && sandbox && def);

    // conf.full: both libraries, editor API.
    CYBRYD_CHECK(full->findType("Counter") != nullptr);
    CYBRYD_CHECK(full->findType("DerivedCounter") != nullptr);
    CYBRYD_CHECK(full->findType("Math") != nullptr);
    CYBRYD_CHECK(full->findType("Extra") != nullptr);
    CYBRYD_CHECK(full->findType("Untagged") == nullptr);
    CYBRYD_CHECK(hasMethod(*full, "Counter", "adminReset"));
    CYBRYD_CHECK(!hasMethod(*full, "Counter", "hiddenMethod"));
    CYBRYD_CHECK(hasMethod(*full, "DerivedCounter", "add")); // through the exposed base

    const ExposedType* counter = full->findType("Counter");
    CYBRYD_REQUIRE(counter != nullptr);
    const ExposedField* value = full->findField(*counter, "value");
    const ExposedField* id = full->findField(*counter, "id");
    CYBRYD_REQUIRE(value != nullptr && id != nullptr);
    CYBRYD_CHECK(value->writable);
    CYBRYD_CHECK(!id->writable);
    CYBRYD_CHECK(full->findField(*counter, "secret") == nullptr);
    CYBRYD_CHECK(full->findSignal(*counter, "changed") != nullptr);
    CYBRYD_CHECK(counter->isConstructible);
    const ExposedType* math = full->findType("Math");
    CYBRYD_REQUIRE(math != nullptr);
    CYBRYD_CHECK(math->isNamespace);

    // conf.sandbox: conf.core only, no editor API.
    CYBRYD_CHECK(sandbox->findType("Counter") != nullptr);
    CYBRYD_CHECK(sandbox->findType("Extra") == nullptr);
    CYBRYD_CHECK(!hasMethod(*sandbox, "Counter", "adminReset"));

    // default: every library, untagged types too, no editor API.
    CYBRYD_CHECK(def->findType("Untagged") != nullptr);
    CYBRYD_CHECK(def->findType("Extra") != nullptr);
    CYBRYD_CHECK(!hasMethod(*def, "Counter", "adminReset"));
}

CYBRYD_TEST(BrydHost_SurfaceIsCachedAndRebuilt) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto a = f.surface(kDefaultProfileName);
    const auto b = f.surface(kDefaultProfileName);
    CYBRYD_REQUIRE(a && b);
    CYBRYD_CHECK(a == b);

    CYBRYD_CHECK(f.host.declareLibrary({"tools", {1, 0, 0}, ""}).ok());
    const auto c = f.surface(kDefaultProfileName);
    CYBRYD_REQUIRE(c);
    CYBRYD_CHECK(c != a); // library change -> rebuilt
    CYBRYD_CHECK(!a->isCurrent(f.host.registry(), f.host.libraries()));

    // Moving Counter out of conf.core hides it from conf.sandbox.
    CYBRYD_CHECK(f.host.libraries().assignType("tools", "cybryd.conformance.Counter").ok());
    const auto sandbox = f.surface(conformance::kSandboxProfile);
    CYBRYD_REQUIRE(sandbox);
    CYBRYD_CHECK(sandbox->findType("Counter") == nullptr);
}

CYBRYD_TEST(BrydHost_ModuleUnregistration) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    auto binder = Binder::forContext(f.host, kDefaultContext);
    CYBRYD_REQUIRE(binder.ok());
    const auto type = binder.value().type("Counter");
    CYBRYD_REQUIRE(type.ok());
    const auto made = binder.value().construct(*type.value());
    CYBRYD_REQUIRE(made.ok());
    CYBRYD_CHECK(f.host.objects().liveCount() == 1);

    conformance::unregisterFixtureTypes(f.host.registry());
    CYBRYD_CHECK(f.host.objects().liveCount() == 0); // destroyed with its module
    CYBRYD_CHECK(!f.host.objects().isAlive(made.value()));
    const auto s = f.surface(kDefaultProfileName);
    CYBRYD_REQUIRE(s);
    CYBRYD_CHECK(s->findType("Counter") == nullptr);
    // The old surface keeps its metadata alive and is merely stale.
    CYBRYD_CHECK(binder.value().surface().findType("Counter") != nullptr);
    CYBRYD_CHECK(binder.value().refresh().ok());
    CYBRYD_CHECK(binder.value().type("Counter").status().code() == ErrorCode::PermissionDenied);
}

CYBRYD_TEST(Binder_MembersAndPolicy) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto context = f.host.contextOf(conformance::kFullProfile);
    CYBRYD_REQUIRE(context.ok());
    auto binder = Binder::forContext(f.host, context.value());
    CYBRYD_REQUIRE(binder.ok());
    Binder& b = binder.value();

    Counter c{};
    const auto h = b.wrap(Variant::fromPtr(&c));
    CYBRYD_REQUIRE(h.ok());
    const auto type = b.typeOf(h.value());
    CYBRYD_REQUIRE(type.ok());
    const ExposedType& t = *type.value();

    const std::array<Variant, 1> five{Variant(i32{5})};
    const auto added = b.call(t, "add", h.value(), five); // `times` defaults to 1
    CYBRYD_REQUIRE(added.ok());
    CYBRYD_CHECK(added.value().extract<i32>().value() == 5);
    CYBRYD_CHECK(c.value == 5);

    CYBRYD_CHECK(b.set(t, "value", h.value(), Variant(i32{9})).ok());
    CYBRYD_CHECK(c.value == 9);
    CYBRYD_CHECK(b.get(t, "id", h.value()).value().extract<i32>().value() == 7);
    CYBRYD_CHECK(b.set(t, "id", h.value(), Variant(i32{1})).code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(b.get(t, "secret", h.value()).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(b.call(t, "hiddenMethod", h.value(), {}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(b.call(t, "add", ObjectHandle{}, five).status().code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(c.id == 7);

    const auto math = b.type("Math");
    CYBRYD_REQUIRE(math.ok());
    const std::array<Variant, 2> args{Variant(i32{40}), Variant(i32{2})};
    const auto sum = b.call(*math.value(), "add", ObjectHandle{}, args);
    CYBRYD_REQUIRE(sum.ok());
    CYBRYD_CHECK(sum.value().extract<i32>().value() == 42);
    CYBRYD_CHECK(b.construct(*math.value()).status().code() == ErrorCode::NotSupported);

    // A derived object used through a base member.
    conformance::DerivedCounter d{};
    const auto dh = b.wrap(Variant::fromPtr(&d));
    CYBRYD_REQUIRE(dh.ok());
    const auto counterType = b.type("Counter");
    CYBRYD_REQUIRE(counterType.ok());
    CYBRYD_CHECK(b.call(*counterType.value(), "add", dh.value(), five).ok());
    CYBRYD_CHECK(d.value == 5);

    // A Counter is not a DerivedCounter.
    const auto derivedType = b.type("DerivedCounter");
    CYBRYD_REQUIRE(derivedType.ok());
    CYBRYD_CHECK(b.call(*derivedType.value(), "doubleValue", h.value(), {}).status().code() == ErrorCode::InvalidArgument);

    CYBRYD_CHECK(f.host.objects().release(h.value()).ok());
    CYBRYD_CHECK(f.host.objects().release(dh.value()).ok());
}

namespace sides {

struct Left {
    i32 a = 1;
};
struct Right {
    i32 b = 2;
    i32 twice() const { return b * 2; }
};
struct Both : Left, Right {
    i32 c = 3;
};

} // namespace sides

CYSIGYR_DECLARE_TYPE_NAME(sides::Left, "cybryd.tests.Left");
CYSIGYR_DECLARE_TYPE_NAME(sides::Right, "cybryd.tests.Right");
CYSIGYR_DECLARE_TYPE_NAME(sides::Both, "cybryd.tests.Both");

namespace {

using sides::Both;
using sides::Left;
using sides::Right;

Status registerSides(cysigyr::TypeRegistry& registry) {
    using namespace cysigyr;
    ModuleRegistrationScope scope(registry, ModuleId::fromName("cybryd.tests.sides"), /*autoUnregisterOnDestroy=*/false);
    CY_TRY(scope.reflect<Left>("cybryd.tests.Left", [](auto& type) {
        type.flags(TypeFlags::Scriptable).scriptAttribute(cysigyr::script_attr::kName, "Left");
        type.template field<&Left::a>("a", 1).flags(FieldFlags::ScriptReadWrite);
    }));
    CY_TRY(scope.reflect<Right>("cybryd.tests.Right", [](auto& type) {
        type.flags(TypeFlags::Scriptable).scriptAttribute(cysigyr::script_attr::kName, "Right");
        type.template field<&Right::b>("b", 1).flags(FieldFlags::ScriptReadWrite);
        type.template method<&Right::twice>("twice").flags(MethodFlags::ScriptCallable);
    }));
    CY_TRY(scope.reflect<Both>("cybryd.tests.Both", [](auto& type) {
        type.flags(TypeFlags::Scriptable).scriptAttribute(cysigyr::script_attr::kName, "Both");
        type.template base<Left>();
        type.template base<Right>();
        type.template field<&Both::c>("c", 1).flags(FieldFlags::ScriptReadWrite);
    }));
    return Status::success();
}

} // namespace

CYBRYD_TEST(MemberCache_FindsWhatTheSurfaceHas) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(registerSides(f.reg).ok());
    auto made = Binder::forContext(f.host, kDefaultContext);
    CYBRYD_REQUIRE(made.ok());
    Binder& b = made.value();
    MemberCache cache;

    Both both{};
    Right right{};
    Counter counter{};
    const auto bh = b.wrap(Variant::fromPtr(&both));
    const auto rh = b.wrap(Variant::fromPtr(&right));
    const auto ch = b.wrap(Variant::fromPtr(&counter));
    CYBRYD_REQUIRE(bh.ok() && rh.ok() && ch.ok());

    // Every name on every object, several times over, as the surface answers it.
    const std::array<std::string_view, 9> names{"a", "b", "c", "twice", "value", "add", "changed", "secret", "nope"};
    for (int pass = 0; pass < 3; ++pass) {
        for (const ObjectHandle h : {bh.value(), rh.value(), ch.value()}) {
            const auto object = b.object(h);
            const auto type = b.typeOf(h);
            CYBRYD_REQUIRE(object.ok() && type.ok());
            for (const std::string_view name : names) {
                const MemberCache::Member* m = cache.find(b, object.value(), name);
                const ExposedField* field = b.surface().findField(*type.value(), name);
                const ExposedMethod* method = b.surface().findMethod(*type.value(), name);
                const ExposedSignal* signal = b.surface().findSignal(*type.value(), name);
                CYBRYD_CHECK((m != nullptr) == (field != nullptr || method != nullptr || signal != nullptr));
                if (m != nullptr) {
                    CYBRYD_CHECK(m->field == field && m->method == method && m->signal == signal);
                }
            }
        }
    }

    // A member of the second base is reached at its place in the object.
    const auto object = b.object(bh.value());
    CYBRYD_REQUIRE(object.ok());
    const MemberCache::Member* m = cache.find(b, object.value(), "b");
    CYBRYD_REQUIRE(m != nullptr && m->field != nullptr);
    CYBRYD_CHECK(m->fieldSelf(object.value()).rawPtr() == static_cast<Right*>(&both));
    CYBRYD_CHECK(b.set(*m->field, m->fieldSelf(object.value()), Variant(i32{21})).ok());
    CYBRYD_CHECK(both.a == 1 && both.b == 21 && both.c == 3);
    m = cache.find(b, object.value(), "twice");
    CYBRYD_REQUIRE(m != nullptr && m->method != nullptr);
    CYBRYD_CHECK(b.call(*m->method, m->methodSelf(object.value()), {}).value().extract<i32>().value() == 42);

    // The address of a name may be the one of another name later on.
    std::array<char, 2> reused{'a', '\0'};
    const std::string_view name(reused.data(), 1);
    m = cache.find(b, object.value(), name);
    CYBRYD_CHECK(m != nullptr && m->field != nullptr && m->field->scriptName == "a");
    reused[0] = 'c';
    m = cache.find(b, object.value(), name);
    CYBRYD_CHECK(m != nullptr && m->field != nullptr && m->field->scriptName == "c");
    reused[0] = 'z';
    CYBRYD_CHECK(cache.find(b, object.value(), name) == nullptr);

    // Another surface: nothing of the old one is used, even at the same address.
    const u64 before = b.surface().serial();
    const ApiSurface copy = b.surface();
    CYBRYD_CHECK(copy.serial() != before);
    CYBRYD_CHECK(f.host.declareLibrary({"tools", {1, 0, 0}, ""}).ok());
    CYBRYD_CHECK(b.refresh().ok());
    CYBRYD_CHECK(b.surface().serial() != before);
    m = cache.find(b, object.value(), "a");
    CYBRYD_REQUIRE(m != nullptr);
    CYBRYD_CHECK(m->field == b.surface().findField(*b.typeOf(bh.value()).value(), "a"));

    // A destroyed object has no view to look a member up with.
    CYBRYD_CHECK(f.host.objects().release(bh.value()).ok());
    CYBRYD_CHECK(b.object(bh.value()).failed());
    CYBRYD_CHECK(b.object(ObjectHandle{}).failed());
    CYBRYD_CHECK(f.host.objects().release(rh.value()).ok());
    CYBRYD_CHECK(f.host.objects().release(ch.value()).ok());
}

CYBRYD_TEST(BrydHost_Runtimes) {
    HostFixture f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_CHECK(f.host.registerRuntime(conformance::createNativeRuntime()).ok());
    CYBRYD_CHECK(f.host.findRuntime(conformance::kNativeRuntimeName) != nullptr);
    CYBRYD_CHECK(f.host.registerRuntime(conformance::createNativeRuntime()).failed());
    CYBRYD_CHECK(f.host.registerRuntime(nullptr).code() == ErrorCode::InvalidArgument);

    CompileInput input{};
    input.virtualPath = "a.native";
    CYBRYD_CHECK(f.host.compile(conformance::kNativeRuntimeName, input).status().code() == ErrorCode::NotSupported);
    CYBRYD_CHECK(f.host.compile("nope", input).status().code() == ErrorCode::NotFound);

    CYBRYD_CHECK(f.host.unregisterRuntime(conformance::kNativeRuntimeName).ok());
    CYBRYD_CHECK(f.host.findRuntime(conformance::kNativeRuntimeName) == nullptr);
}
