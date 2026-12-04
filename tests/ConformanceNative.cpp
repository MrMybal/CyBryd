// CyBryd - tests/ConformanceNative.cpp
// Runs the conformance suite against the reference runtime: every case it has a program for must pass.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/NativeRuntime.h"

#include <cstdio>

int main() {
    using namespace cybryd;
    cysigyr::TypeRegistry registry;
    BrydHost host;
    if (Status st = host.initialize(registry); st.failed()) {
        std::fprintf(stderr, "initialize: %s\n", st.message());
        return 1;
    }
    if (Status st = host.registerRuntime(conformance::createNativeRuntime()); st.failed()) {
        std::fprintf(stderr, "registerRuntime: %s\n", st.message());
        return 1;
    }

    const conformance::NativeConformanceLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(host, language);
    std::printf("%s", report.toString().c_str());

    // The reference runtime implements every case but context_limits (no instruction quotas).
    const bool expectedSkips = report.count(conformance::CaseOutcome::Skipped) == 1;
    const bool clean = host.objects().liveCount() == 0 && host.objects().pendingDestroyCount() == 0;
    if (!clean) {
        std::fprintf(stderr, "objects left in the table after the suite\n");
    }
    host.shutdown();
    return report.allPassed() && expectedSkips && clean ? 0 : 1;
}
