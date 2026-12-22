// CyBryd - tests/ConformanceCSharpAssemblies.cpp
// The C# conformance suite from assemblies compiled beforehand by `cybrydc compile` (at build time, on the build
// machine): what a device runs, where there is no compiler. CoreCLR on desktop, Mono on Android. The broken script
// of load_error has no assembly: its source is given, and the load must fail with an error diagnostic (a compile
// error on desktop, "no compiler" on a device).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/csharp/CSharpRuntime.h"

#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#if !defined(CYBRYD_CSHARP_ASSEMBLY_DIR) || !defined(CYBRYD_CSHARP_CONFORMANCE_DIR)
#error "CYBRYD_CSHARP_ASSEMBLY_DIR and CYBRYD_CSHARP_CONFORMANCE_DIR must be defined"
#endif

using namespace cybryd;

namespace {

std::optional<std::string> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

class AssemblyLanguage final : public conformance::IConformanceLanguage {
public:
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return csharp::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return csharp::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        if (auto image = readFile(std::string(CYBRYD_CSHARP_ASSEMBLY_DIR) + "/" + std::string(caseId) + ".dll")) {
            return image;
        }
        return readFile(std::string(CYBRYD_CSHARP_CONFORMANCE_DIR) + "/" + std::string(caseId) + ".cs");
    }
};

} // namespace

CYBRYD_TEST(CSharp_AssemblyConformance) {
    std::string why;
    if (!csharp::managedRuntimeAvailable({}, &why)) {
        std::printf("  .NET is not available: %s\n", why.c_str());
    }
    CYBRYD_REQUIRE(why.empty());
    cysigyr::TypeRegistry reg;
    BrydHost host;
    CYBRYD_REQUIRE(host.initialize(reg).ok());
    CYBRYD_REQUIRE(conformance::installFixtures(host).ok());
    CYBRYD_REQUIRE(host.registerRuntime(csharp::createCSharpRuntime()).ok());
    const AssemblyLanguage language;
    const conformance::ConformanceReport report = conformance::runConformance(host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    // The forms of C# with their checkpoints, optimized this time (ConformanceCSharp.cpp loads the source, for debugging).
    const std::string forms = readFile(std::string(CYBRYD_CSHARP_ASSEMBLY_DIR) + "/forms.dll").value_or("");
    cysigyr::ScriptLoadRequest request{};
    request.virtualPath = "tests/forms.dll";
    request.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(forms.data()), forms.size());
    request.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
    const auto h = host.loadScript(conformance::kFullProfile, request, csharp::kRuntimeName);
    CYBRYD_REQUIRE(h.ok());
    const Result<Variant> wrong = host.scriptHost().invokeExport(h.value(), "check", {});
    CYBRYD_CHECK(wrong.ok() && wrong.value().extract<i64>().valueOr(-1) == 0);
    CYBRYD_CHECK(host.scriptHost().unloadScript(h.value()).ok());
    host.tick(0.0f);
    CYBRYD_CHECK(host.objects().liveCount() == 0);
    host.shutdown();
}

int main() { return cybryd::test::runAll("cybryd_csharp_assembly_tests"); }
