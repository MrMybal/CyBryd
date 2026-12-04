// CyBryd - conformance/NativeRuntime.h
// The reference runtime: "scripts" are C++ programs compiled into CyBryd, picked by their source text
// ("native:<case id>"). It has no language of its own, so it exercises exactly the shared layer every language
// runtime builds on (Binder, ObjectTable, CallableTracker, profiles) and pins down the behaviour the conformance
// suite expects. It is also the smallest complete example of an IBrydRuntime.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/conformance/Conformance.h"
#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string_view>

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd::conformance {

inline constexpr std::string_view kNativeRuntimeName = "native";
inline constexpr std::string_view kNativeExtension = ".native";

/// A new reference runtime, to register with BrydHost::registerRuntime.
[[nodiscard]] CYBRYD_CONFORMANCE_API std::unique_ptr<IBrydRuntime> createNativeRuntime();

/// The conformance sources of the reference runtime.
/// Exported whole: its vtable lives in the library (hidden by -fvisibility=hidden otherwise).
class CYBRYD_CONFORMANCE_API NativeConformanceLanguage final : public IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return kNativeRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return kNativeExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override;
};

} // namespace cybryd::conformance
CYBRYD_DLL_CLASSES_END
