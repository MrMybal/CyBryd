// CyBryd - tests/ConformanceMulti.cpp
// Luau and AngelScript in one binary and one host: both engines link side by side (no symbol clash), both runtimes
// pass the conformance suite against the same fixtures, and one C++ object is seen by scripts of both languages.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace cybryd;

namespace {

class FileLanguage final : public conformance::IConformanceLanguage {
public:
    FileLanguage(std::string_view runtime, std::string_view extension, std::string dir)
        : runtime_(runtime), extension_(extension), dir_(std::move(dir)) {}
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return runtime_; }
    [[nodiscard]] std::string_view extension() const noexcept override { return extension_; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        std::ifstream file(dir_ + "/" + std::string(caseId) + std::string(extension_), std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

private:
    std::string_view runtime_;
    std::string_view extension_;
    std::string dir_;
};

Result<cysigyr::HostScriptHandle> load(BrydHost& host, std::string_view runtime, std::string_view path,
                                       const std::string& source) {
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = path;
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    return host.loadScript(conformance::kFullProfile, r, runtime);
}

} // namespace

CYBRYD_TEST(Multi_BothRuntimesConform) {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    CYBRYD_REQUIRE(host.initialize(reg).ok());
    CYBRYD_REQUIRE(conformance::installFixtures(host).ok());
    CYBRYD_REQUIRE(host.registerRuntime(luau::createLuauRuntime()).ok());
    CYBRYD_REQUIRE(host.registerRuntime(angelscript::createAngelScriptRuntime()).ok());

    const FileLanguage luauLang(luau::kRuntimeName, luau::kExtension, CYBRYD_LUAU_CONFORMANCE_DIR);
    const FileLanguage asLang(angelscript::kRuntimeName, angelscript::kExtension, CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR);
    const auto luauReport = conformance::runConformance(host, luauLang);
    const auto asReport = conformance::runConformance(host, asLang);
    std::printf("%s%s", luauReport.toString().c_str(), asReport.toString().c_str());
    CYBRYD_CHECK(luauReport.allPassed());
    CYBRYD_CHECK(asReport.allPassed());

    // One object, scripts of both languages.
    conformance::Counter c{};
    const auto l = load(host, luau::kRuntimeName, "multi/bump.luau", "function bump(c) return c:add(1) end");
    const auto a = load(host, angelscript::kRuntimeName, "multi/bump.as", "int bump(Counter@ c) { return c.add(10); }");
    CYBRYD_REQUIRE(l.ok() && a.ok());
    const Variant arg = Variant::fromPtr(&c);
    CYBRYD_CHECK(host.scriptHost().invokeExport(l.value(), "bump", cysokl::Span<const Variant>(&arg, 1)).ok());
    CYBRYD_CHECK(host.scriptHost().invokeExport(a.value(), "bump", cysokl::Span<const Variant>(&arg, 1)).ok());
    CYBRYD_CHECK(c.value == 11);
    CYBRYD_CHECK(host.scriptHost().unloadScript(l.value()).ok());
    CYBRYD_CHECK(host.scriptHost().unloadScript(a.value()).ok());
    host.tick(0.0f);
    CYBRYD_CHECK(host.objects().liveCount() == 0);
    host.shutdown();
}

int main() { return cybryd::test::runAll("cybryd_conformance_multi"); }
