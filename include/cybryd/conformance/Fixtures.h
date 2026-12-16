// CyBryd - conformance/Fixtures.h
// Reflected C++ types, API libraries and profiles the conformance suite runs against. Every language runtime
// sees the same fixtures under the same script names:
//
//   Counter        (library conf.core)   value: rw field, id: read-only field, secret: not scriptable
//                                        add(amount, times = 1) -> value, reset(), apply(fn) -> fn(value),
//                                        store(fn), fire() -> stored(value) or -1, signal changed(value),
//                                        take(amount) -> Result<i32>: value - amount, refused (OutOfRange) above
//                                        value; check(minimum) -> Status: refused (InvalidArgument) below it,
//                                        adminReset() editor-only, hiddenMethod() hidden (`script.hidden`)
//   DerivedCounter (library conf.core)   Counter + doubleValue() -> value * 2
//   Math           (library conf.core)   namespace: add(a, b), lerp(a, b, t)
//   Extra          (library conf.extra)  namespace: ping() -> 7
//   Untagged       (no library)          visible in the default profile only
//   Body           (library conf.core)   math values: position Vec3f, size Vec2f, color Vec4f, rotation Quatf,
//                                        world DVec3 (f64), mode Mode, tag Name;
//                                        offset(Vec3f) -> position + by, cycle() -> next Mode
//   Mode           (library conf.core)   enum: Idle = 0, Walk = 1, Run = 2
//
//   Libraries  conf.core 1.2.0, conf.extra 1.0.0
//   Profiles   conf.full    = conf.core ^1.0 + conf.extra ^1.0, EditorApi, trustedGameplay limits
//              conf.sandbox = conf.core ^1.1, sandboxed limits
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <string_view>

namespace cybryd::conformance {

struct Counter {
    i32 value = 0;
    i32 id = 7;
    i32 secret = 99;
    cysigyr::Signal<i32> changed;
    cysigyr::ScriptFunction<i32(i32)> stored;

    i32 add(i32 amount, i32 times = 1) {
        value += amount * times;
        changed.emit(value);
        return value;
    }
    void reset() { value = 0; }
    void adminReset() { value = 0; }
    i32 hiddenMethod() { return -1; }
    i32 apply(cysigyr::ScriptFunction<i32(i32)> fn) { return fn(value).valueOr(-1); }
    void store(cysigyr::ScriptFunction<i32(i32)> fn) { stored = std::move(fn); }
    i32 fire() { return stored ? stored(value).valueOr(-1) : -1; }
    /// A method that refuses (Result<T>): what is left, or OutOfRange when the counter does not hold `amount`.
    cysokl::Result<i32> take(i32 amount) {
        if (amount > value) {
            return Status(ErrorCode::OutOfRange, kTakeRefusal);
        }
        value -= amount;
        return value;
    }
    /// A method that refuses (Status): nothing, or InvalidArgument when the value is below `minimum`.
    Status check(i32 minimum) const {
        if (value < minimum) {
            return Status(ErrorCode::InvalidArgument, kCheckRefusal);
        }
        return Status::success();
    }

    static constexpr const char* kTakeRefusal = "the counter does not hold that much";
    static constexpr const char* kCheckRefusal = "the counter is below the minimum";
};

struct DerivedCounter : Counter {
    [[nodiscard]] i32 doubleValue() const { return value * 2; }
};

struct MathFns {
    static i32 add(i32 a, i32 b) { return a + b; }
    static f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
};

struct Extra {
    static i32 ping() { return 7; }
};

struct Untagged {
    i32 x = 3;
};

enum class Mode : i32 {
    Idle = 0,
    Walk = 1,
    Run = 2,
};

struct Body {
    cysigyr::Vec3f position{};
    cysigyr::Vec2f size{1.0f, 1.0f};
    cysigyr::Vec4f color{1.0f, 1.0f, 1.0f, 1.0f};
    cysigyr::Quatf rotation{};
    cysigyr::DVec3 world{};
    Mode mode = Mode::Idle;
    cysokl::Name tag{};

    [[nodiscard]] cysigyr::Vec3f offset(cysigyr::Vec3f by) const {
        return {position.x + by.x, position.y + by.y, position.z + by.z};
    }
    Mode cycle() {
        mode = static_cast<Mode>((static_cast<i32>(mode) + 1) % 3);
        return mode;
    }
};

inline constexpr std::string_view kFixtureModuleName = "cybryd.conformance";
inline constexpr std::string_view kFullProfile = "conf.full";
inline constexpr std::string_view kSandboxProfile = "conf.sandbox";

[[nodiscard]] inline ModuleId fixtureModule() noexcept { return ModuleId::fromName(kFixtureModuleName); }

/// Registers the fixture types in `registry` under the fixture module. AlreadyExists when already there.
[[nodiscard]] CYBRYD_CONFORMANCE_API Status registerFixtureTypes(cysigyr::TypeRegistry& registry);
/// Unregisters the fixture module (types die, listeners are notified).
CYBRYD_CONFORMANCE_API void unregisterFixtureTypes(cysigyr::TypeRegistry& registry);
[[nodiscard]] CYBRYD_CONFORMANCE_API bool fixtureTypesRegistered(const cysigyr::TypeRegistry& registry);

/// Registers the fixture types if needed and declares the fixture libraries and profiles if needed.
[[nodiscard]] CYBRYD_CONFORMANCE_API Status installFixtures(BrydHost& host);

/// C++ names of the fixture types, for the cpp.static codegen target.
[[nodiscard]] CYBRYD_CONFORMANCE_API NativeBindingMap fixtureNativeMap();

} // namespace cybryd::conformance

CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Counter, "cybryd.conformance.Counter");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::DerivedCounter, "cybryd.conformance.DerivedCounter");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::MathFns, "cybryd.conformance.Math");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Extra, "cybryd.conformance.Extra");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Untagged, "cybryd.conformance.Untagged");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Mode, "cybryd.conformance.Mode");
CYSIGYR_DECLARE_TYPE_NAME(cybryd::conformance::Body, "cybryd.conformance.Body");
