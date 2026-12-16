// CyBryd - conformance/Conformance.h
// The behaviour every language runtime must share, as one test suite. A language supplies a script per case
// (IConformanceLanguage::source); runConformance loads each one through the BrydHost, calls its exports and checks
// the results and the host state (object table, callables, signals). A runtime is conformant when no case fails.
//
// Cases and the exports each script must define (c = a Counter passed by the host as an engine object):
//
//   load_and_invoke            main() -> 42
//   static_call                main() -> Math.add(40, 2);  lerp() -> Math.lerp(0, 10, 0.5)
//   method_call_defaults       main() -> new Counter; add(5); return add(2, 3)            (11)
//   engine_object              main(c) -> c.value = c.value + 1; c.add(10); return c.id   (7)
//   visibility                 writeId(c): c.id = 1        readSecret(c): c.secret        callHidden(c): c.hiddenMethod()
//                              callAdmin(c): c.adminReset()  useExtra(): Extra.ping()      useUntagged(): new Untagged; .x
//                              Each export only attempts the access: the host expects success or failure per profile.
//                              Loaded under the default profile, conf.full and conf.sandbox.
//                              A statically typed language, where an access outside the profile does not compile,
//                              supplies one script per probe instead ("visibility.writeId", ...): the probe is
//                              refused when its script fails to load with InvalidData (a compile error) or when
//                              the call fails, and allowed when it loads and the call succeeds.
//   dead_object                keep(c): remember c;  poke(): read the remembered c's value (must fail cleanly)
//   script_owned_object        make(): new Counter kept by the script; it dies once the script is unloaded
//   inheritance                main() -> new DerivedCounter; add(4); return doubleValue()  (8)
//   callable_roundtrip         main(c) -> c.apply(function(x) return x + 1)                (42 when c.value = 41)
//   callable_invalidated       arm(c): c.store(function(x) return x * 2)
//   hot_reload                 version() -> 1, and "hot_reload.v2": version() -> 2
//   signal_bind                bind(c): connect c.changed to a function remembering its value; last() -> that value
//   math_values                b = a Body. write(b): position = (1, 2, 3), size = (5, 6), color = (0.25, 0.5, 0.75, 1),
//                              rotation = (0, 0, 0.6, 0.8), world = (4e12 + 0.5, -2, 3), mode = Mode.Run, tag = "hero"
//                              world(b) -> b.world.x (f64, exact)   size(b) -> b.size.x + b.size.y
//                              rotation(b) -> b.rotation.w          mode(b) -> b.mode (number)
//                              cycle(b) -> b:cycle()                offset(b) -> b:offset((1, 1, 1)) (a Vec3f)
//                              tag(b) -> b.tag (a string)
//   method_refusal             take(c, n) -> c.take(n)      check(c, n) -> c.check(n); return 1
//                              Counter.take and Counter.check refuse (they return a failed Result<i32> / Status):
//                              the call fails with the method's message, c is unchanged, the script keeps working.
//   load_error                 a script that does not load: loadScript fails and a diagnostic reaches the debug hook
//   context_limits             spin(): never returns on its own; must fail under conf.sandbox (needs InstructionQuotas)
//   unknown_profile            (host only) loading under an undefined profile fails with NotFound
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/conformance/Fixtures.h"
#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Config.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::conformance {

/// What a language supplies to the suite.
class IConformanceLanguage {
public:
    virtual ~IConformanceLanguage() = default;
    /// Name of the runtime registered in the BrydHost.
    [[nodiscard]] virtual std::string_view runtimeName() const noexcept = 0;
    /// Extension of the virtual paths the scripts are loaded under (".luau").
    [[nodiscard]] virtual std::string_view extension() const noexcept = 0;
    /// Script for a case id (see above; "hot_reload.v2" for the reloaded version). nullopt skips the case.
    [[nodiscard]] virtual std::optional<std::string> source(std::string_view caseId) const = 0;
};

enum class CaseOutcome : u8 {
    Passed,
    Failed,
    Skipped,
};

struct CaseResult {
    std::string id;
    CaseOutcome outcome = CaseOutcome::Passed;
    std::string detail; ///< Why it failed or was skipped.
};

struct ConformanceReport {
    std::string runtimeName;
    std::vector<CaseResult> cases;

    [[nodiscard]] usize count(CaseOutcome outcome) const noexcept {
        usize n = 0;
        for (const CaseResult& c : cases) {
            n += c.outcome == outcome ? 1u : 0u;
        }
        return n;
    }
    [[nodiscard]] bool allPassed() const noexcept { return count(CaseOutcome::Failed) == 0; }
    /// One line per case, then a total.
    [[nodiscard]] CYBRYD_CONFORMANCE_API std::string toString() const;
};

/// Every case id, in the order runConformance runs them.
[[nodiscard]] CYBRYD_CONFORMANCE_API std::span<const std::string_view> caseIds() noexcept;

/// Runs the suite against the runtime `language.runtimeName()`, already registered in `host` (initialized).
/// Installs the fixtures if needed (installFixtures). Uses the ScriptHost debug hook during the load_error and
/// method_refusal cases and leaves it unset afterwards.
[[nodiscard]] CYBRYD_CONFORMANCE_API ConformanceReport runConformance(BrydHost& host, const IConformanceLanguage& language);

} // namespace cybryd::conformance
