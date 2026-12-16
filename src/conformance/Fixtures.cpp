// CyBryd - conformance/Fixtures.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/conformance/Fixtures.h"

namespace cybryd::conformance {
namespace {

using cysigyr::FieldFlags;
using cysigyr::MethodFlags;
using cysigyr::SignalFlags;
using cysigyr::TypeFlags;
namespace attr = cysigyr::script_attr;

template <typename T>
void reflectCounterMembers(T& type) {
    type.template field<&Counter::value>("value", 1).flags(FieldFlags::ScriptReadWrite);
    type.template field<&Counter::id>("id", 2).flags(FieldFlags::ScriptReadOnly);
    type.template field<&Counter::secret>("secret", 3).flags(FieldFlags::EditAnywhere);
    type.template method<&Counter::add>("add", {"amount", "times"})
        .paramDefault(1, Variant(i32{1}))
        .flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::reset>("reset").flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::adminReset>("adminReset").flags(MethodFlags::EditorCallable);
    type.template method<&Counter::hiddenMethod>("hiddenMethod")
        .flags(MethodFlags::ScriptCallable)
        .scriptAttribute(attr::kHidden);
    type.template method<&Counter::apply>("apply", {"fn"}).flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::store>("store", {"fn"}).flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::fire>("fire").flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::take>("take", {"amount"}).flags(MethodFlags::ScriptCallable);
    type.template method<&Counter::check>("check", {"minimum"}).flags(MethodFlags::ScriptCallable);
    type.template signal<&Counter::changed>("changed", {"value"}).flags(SignalFlags::ScriptBindable);
}

} // namespace

Status registerFixtureTypes(cysigyr::TypeRegistry& registry) {
    if (fixtureTypesRegistered(registry)) {
        return Status(ErrorCode::AlreadyExists, "Conformance fixture types are already registered");
    }
    cysigyr::ModuleRegistrationScope scope(registry, fixtureModule(), /*autoUnregisterOnDestroy=*/false);
    CY_TRY(scope.reflect<Counter>("cybryd.conformance.Counter", [](auto& type) {
        type.flags(TypeFlags::Scriptable)
            .scriptAttribute(attr::kName, "Counter")
            .scriptAttribute(attr::kLibrary, "conf.core");
        reflectCounterMembers(type);
    }));
    CY_TRY(scope.reflect<DerivedCounter>("cybryd.conformance.DerivedCounter", [](auto& type) {
        type.flags(TypeFlags::Scriptable)
            .scriptAttribute(attr::kName, "DerivedCounter")
            .scriptAttribute(attr::kLibrary, "conf.core");
        type.template base<Counter>();
        type.template method<&DerivedCounter::doubleValue>("doubleValue").flags(MethodFlags::ScriptCallable);
    }));
    CY_TRY(scope.reflect<MathFns>("cybryd.conformance.Math", [](auto& type) {
        type.flags(TypeFlags::Namespace)
            .scriptAttribute(attr::kName, "Math")
            .scriptAttribute(attr::kLibrary, "conf.core");
        type.template method<&MathFns::add>("add", {"a", "b"}).flags(MethodFlags::ScriptCallable);
        type.template method<&MathFns::lerp>("lerp", {"a", "b", "t"}).flags(MethodFlags::ScriptCallable);
    }));
    CY_TRY(scope.reflect<Extra>("cybryd.conformance.Extra", [](auto& type) {
        type.flags(TypeFlags::Namespace)
            .scriptAttribute(attr::kName, "Extra")
            .scriptAttribute(attr::kLibrary, "conf.extra");
        type.template method<&Extra::ping>("ping").flags(MethodFlags::ScriptCallable);
    }));
    CY_TRY(scope.reflect<Untagged>("cybryd.conformance.Untagged", [](auto& type) {
        type.flags(TypeFlags::Scriptable).scriptAttribute(attr::kName, "Untagged");
        type.template field<&Untagged::x>("x", 1).flags(FieldFlags::ScriptReadWrite);
    }));
    CY_TRY(scope.reflectEnum<Mode>("cybryd.conformance.Mode", [](auto& e) {
        e.scriptAttribute(attr::kName, "Mode").scriptAttribute(attr::kLibrary, "conf.core");
        e.value("Idle", Mode::Idle).value("Walk", Mode::Walk).value("Run", Mode::Run);
    }));
    CY_TRY(scope.reflect<Body>("cybryd.conformance.Body", [](auto& type) {
        type.flags(TypeFlags::Scriptable)
            .scriptAttribute(attr::kName, "Body")
            .scriptAttribute(attr::kLibrary, "conf.core");
        type.template field<&Body::position>("position", 1).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::size>("size", 2).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::color>("color", 3).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::rotation>("rotation", 4).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::world>("world", 5).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::mode>("mode", 6).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Body::tag>("tag", 7).flags(FieldFlags::ScriptReadWrite);
        type.template method<&Body::offset>("offset", {"by"}).flags(MethodFlags::ScriptCallable);
        type.template method<&Body::cycle>("cycle").flags(MethodFlags::ScriptCallable);
    }));
    return Status::success();
}

void unregisterFixtureTypes(cysigyr::TypeRegistry& registry) { (void)registry.unregisterModule(fixtureModule()); }

bool fixtureTypesRegistered(const cysigyr::TypeRegistry& registry) {
    return registry.findType(cysigyr::TypeId::of<Counter>()) != nullptr;
}

Status installFixtures(BrydHost& host) {
    if (!fixtureTypesRegistered(host.registry())) {
        CY_TRY(registerFixtureTypes(host.registry()));
    }
    ApiLibraryRegistry& libs = host.libraries();
    if (!libs.contains("conf.core")) {
        CY_TRY(host.declareLibrary({"conf.core", {1, 2, 0}, "Conformance fixtures"}));
    }
    if (!libs.contains("conf.extra")) {
        CY_TRY(host.declareLibrary({"conf.extra", {1, 0, 0}, "Conformance extras"}));
    }
    if (!host.profiles().find(kFullProfile)) {
        ApiProfileDesc full{};
        full.name = std::string(kFullProfile);
        full.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}, {"conf.extra", *ApiVersionRange::parse("^1.0")}};
        full.limits = cysigyr::ScriptLimits::trustedGameplay();
        full.rights = ProfileRights::EditorApi;
        CY_TRY(host.defineProfile(std::move(full)));
    }
    if (!host.profiles().find(kSandboxProfile)) {
        ApiProfileDesc sandbox{};
        sandbox.name = std::string(kSandboxProfile);
        sandbox.libraries = {{"conf.core", *ApiVersionRange::parse("^1.1")}};
        sandbox.limits = cysigyr::ScriptLimits::sandboxed();
        CY_TRY(host.defineProfile(std::move(sandbox)));
    }
    return Status::success();
}

NativeBindingMap fixtureNativeMap() {
    NativeBindingMap map;
    map.includes.emplace_back("cybryd/conformance/Fixtures.h");
    map.addType("cybryd.conformance.Counter", "cybryd::conformance::Counter");
    map.addType("cybryd.conformance.DerivedCounter", "cybryd::conformance::DerivedCounter");
    map.addType("cybryd.conformance.Math", "cybryd::conformance::MathFns");
    map.addType("cybryd.conformance.Extra", "cybryd::conformance::Extra");
    map.addType("cybryd.conformance.Untagged", "cybryd::conformance::Untagged");
    map.addType("cybryd.conformance.Body", "cybryd::conformance::Body");
    return map;
}

} // namespace cybryd::conformance
