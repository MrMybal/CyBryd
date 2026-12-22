// CyBryd - tests/ObjectTableTests.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/conformance/Fixtures.h"
#include "cybryd/core/ObjectTable.h"

using namespace cybryd;
using conformance::Counter;

namespace {

struct Fixture {
    cysigyr::TypeRegistry reg;
    ObjectTable table;
    bool ok = false;

    Fixture() {
        ok = conformance::registerFixtureTypes(reg).ok();
        table.attach(&reg);
    }
    ~Fixture() { table.clear(); }
};

const TypeId kCounter = TypeId::of<Counter>();

} // namespace

CYBRYD_TEST(ObjectHandle_BitsRoundTrip) {
    const ObjectHandle h{12, 34};
    CYBRYD_CHECK(ObjectHandle::fromBits(h.bits()) == h);
    CYBRYD_CHECK(!ObjectHandle{}.isValid());
}

CYBRYD_TEST(ObjectTable_EngineObjectsAreShared) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    Counter c{};
    const auto a = f.table.acquire(&c, kCounter, Ownership::Engine);
    const auto b = f.table.acquire(&c, kCounter, Ownership::Engine);
    CYBRYD_REQUIRE(a.ok() && b.ok());
    CYBRYD_CHECK(a.value() == b.value());
    CYBRYD_CHECK(f.table.liveCount() == 1);

    const auto view = f.table.resolve(a.value());
    CYBRYD_REQUIRE(view.ok());
    CYBRYD_CHECK(view.value().rawPtr() == &c);
    const auto info = f.table.info(a.value());
    CYBRYD_REQUIRE(info.ok());
    CYBRYD_CHECK(info.value().scriptRefs == 2);
    CYBRYD_CHECK(info.value().ownership == Ownership::Engine);
    CYBRYD_CHECK(info.value().module == conformance::fixtureModule());

    CYBRYD_CHECK(f.table.release(a.value()).ok());
    CYBRYD_CHECK(f.table.isAlive(a.value()));
    CYBRYD_CHECK(f.table.release(a.value()).ok());
    CYBRYD_CHECK(!f.table.isAlive(a.value())); // forgotten, never destroyed (the engine owns it)
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
    CYBRYD_CHECK(f.table.resolve(a.value()).status().code() == ErrorCode::InvalidState);
    CYBRYD_CHECK(f.table.release(a.value()).code() == ErrorCode::InvalidState);
}

CYBRYD_TEST(ObjectTable_RejectsBadInput) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_CHECK(f.table.acquire(nullptr, kCounter, Ownership::Engine).status().code() == ErrorCode::InvalidArgument);
    int unknown = 0;
    CYBRYD_CHECK(f.table.acquire(&unknown, TypeId::fromName("no.such.Type"), Ownership::Engine).status().code() ==
                 ErrorCode::NotFound);
    CYBRYD_CHECK(f.table.create(TypeId::fromName("no.such.Type")).status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.table.resolve(ObjectHandle{}).failed());
    CYBRYD_CHECK(f.table.resolve(ObjectHandle{999, 1}).failed());
}

CYBRYD_TEST(ObjectTable_ScriptObjectsDieAtCollect) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.table.create(kCounter);
    CYBRYD_REQUIRE(h.ok());
    const auto info = f.table.info(h.value());
    CYBRYD_REQUIRE(info.ok());
    CYBRYD_CHECK(info.value().ownership == Ownership::Script);
    CYBRYD_CHECK(f.table.retain(h.value()).ok());
    CYBRYD_CHECK(f.table.release(h.value()).ok());
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
    CYBRYD_CHECK(f.table.release(h.value()).ok());
    CYBRYD_CHECK(!f.table.isAlive(h.value()));
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 1);
    CYBRYD_CHECK(f.table.collect() == 1);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
    CYBRYD_CHECK(f.table.liveCount() == 0);
}

CYBRYD_TEST(ObjectTable_TransferToEngine) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.table.create(kCounter);
    CYBRYD_REQUIRE(h.ok());
    const auto view = f.table.resolve(h.value());
    CYBRYD_REQUIRE(view.ok());
    void* object = view.value().rawPtr();
    CYBRYD_CHECK(f.table.transferToEngine(h.value()).ok());
    // Acquiring the engine object again finds the same entry.
    const auto again = f.table.acquire(object, kCounter, Ownership::Engine);
    CYBRYD_REQUIRE(again.ok());
    CYBRYD_CHECK(again.value() == h.value());
    CYBRYD_CHECK(f.table.release(h.value()).ok());
    CYBRYD_CHECK(f.table.release(h.value()).ok());
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0); // the engine owns it now
    f.reg.findType(kCounter)->factory.destroy(object);
}

CYBRYD_TEST(ObjectTable_DestroyedObjectInvalidatesHandles) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    auto* c = new Counter();
    const auto h = f.table.acquire(c, kCounter, Ownership::Engine);
    CYBRYD_REQUIRE(h.ok());
    f.table.onObjectDestroying(c);
    delete c;
    CYBRYD_CHECK(!f.table.isAlive(h.value()));
    CYBRYD_CHECK(f.table.resolve(h.value()).status().code() == ErrorCode::InvalidState);
    CYBRYD_CHECK(f.table.liveCount() == 0);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);

    // A new object at a reused slot gets a new generation: the old handle stays dead.
    Counter d{};
    const auto h2 = f.table.acquire(&d, kCounter, Ownership::Engine);
    CYBRYD_REQUIRE(h2.ok());
    CYBRYD_CHECK(h2.value() != h.value());
    CYBRYD_CHECK(!f.table.isAlive(h.value()));
    CYBRYD_CHECK(f.table.release(h2.value()).ok());
}

CYBRYD_TEST(ObjectTable_ModuleUnregisteredDestroysScriptObjects) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    Counter engineOwned{};
    const auto e = f.table.acquire(&engineOwned, kCounter, Ownership::Engine);
    const auto s = f.table.create(kCounter);
    CYBRYD_REQUIRE(e.ok() && s.ok());
    CYBRYD_CHECK(f.table.onModuleUnregistered(conformance::fixtureModule()) >= 1);
    CYBRYD_CHECK(!f.table.isAlive(s.value()));
    CYBRYD_CHECK(!f.table.isAlive(e.value())); // the type is gone: no handle of it may resolve anymore
    CYBRYD_CHECK(f.table.liveCount() == 0);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
}

// Objects released but not destroyed yet (collect() runs on the next tick) are the module's too: afterwards its code
// may be gone.
CYBRYD_TEST(ObjectTable_ModuleUnregisteredDestroysQueuedObjects) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto a = f.table.create(kCounter);
    const auto b = f.table.create(kCounter);
    CYBRYD_REQUIRE(a.ok() && b.ok());
    CYBRYD_CHECK(f.table.release(a.value()).ok());
    CYBRYD_CHECK(f.table.release(b.value()).ok());
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 2);
    CYBRYD_CHECK(f.table.onModuleUnregistered(ModuleId::fromName("some.other.module")) == 0);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 2); // not that module's
    CYBRYD_CHECK(f.table.onModuleUnregistered(conformance::fixtureModule()) == 2);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
    CYBRYD_CHECK(f.table.collect() == 0);
}

// The engine frees an object the scripts had released: it is not destroyed a second time.
CYBRYD_TEST(ObjectTable_DestroyedByTheEngineWhileQueued) {
    Fixture f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.table.create(kCounter);
    CYBRYD_REQUIRE(h.ok());
    void* object = f.table.resolve(h.value()).value().rawPtr();
    CYBRYD_CHECK(f.table.release(h.value()).ok());
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 1);
    f.table.onObjectDestroying(object);
    f.reg.findType(kCounter)->factory.destroy(object);
    CYBRYD_CHECK(f.table.pendingDestroyCount() == 0);
    CYBRYD_CHECK(f.table.collect() == 0);
}
