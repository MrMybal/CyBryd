// CyBryd - tests/PluginTests.cpp
// Language plugins: a compatible plugin is loaded and runs; each incompatible one is refused cleanly, before any of
// its C++ code runs, with a message naming both sides (P5 acceptance). In shared builds, the runtime plugins
// (cybryd_luau_plugin, ...) are loaded dynamically and pass the conformance suite.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/core/Plugin.h"

#if defined(CYBRYD_TEST_RUNTIME_PLUGIN_DIR)
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

#ifndef CYBRYD_TEST_DYNAMIC_PLUGINS
#error "CYBRYD_TEST_DYNAMIC_PLUGINS must be 0 or 1 (CYBRYD_PLUGINS)"
#endif
#ifndef CYBRYD_TEST_PLUGIN_DIR
#error "CYBRYD_TEST_PLUGIN_DIR must name the folder of the test plugins"
#endif

using namespace cybryd;

namespace {

std::string testPlugin(std::string_view variant) {
    return std::string(CYBRYD_TEST_PLUGIN_DIR) + "/cybryd_test_plugin_" + std::string(variant) +
           CYBRYD_TEST_PLUGIN_SUFFIX;
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

struct Host {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;
    Host() { ok = host.initialize(reg).ok(); }
    ~Host() { host.shutdown(); }

    Result<Variant> echo(std::string_view source) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = "a.echo";
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        CY_TRY_ASSIGN(const cysigyr::HostScriptHandle h, host.loadScript(kDefaultProfileName, r, "echo"));
        auto v = host.scriptHost().invokeExport(h, "main");
        (void)host.scriptHost().unloadScript(h);
        return v;
    }
};

[[maybe_unused]] i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        return -1;
    }
    const auto v = r.value().extract<i64>();
    return v.ok() ? v.value() : -2;
}

/// A runtime linked into the test (static plugin).
class NullRuntime final : public IBrydRuntime {
public:
    void attach(BrydHost&) noexcept override {}
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return "null"; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return ".null"; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        return cysigyr::ScriptRuntimeCapabilities::ExecutionContexts;
    }
    [[nodiscard]] Status initialize(cysigyr::TypeRegistry&) override { return Status::success(); }
    void shutdown() noexcept override {}
    [[nodiscard]] Result<cysigyr::ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest&) override {
        return cysigyr::ScriptModuleHandle(1);
    }
    [[nodiscard]] Status hotReloadScript(cysigyr::ScriptModuleHandle, const cysigyr::ScriptLoadRequest&) override {
        return Status::success();
    }
    [[nodiscard]] Status unloadScript(cysigyr::ScriptModuleHandle) override { return Status::success(); }
    void tick(f32) override {}
    [[nodiscard]] Result<Variant> invokeExport(cysigyr::ScriptModuleHandle, std::string_view,
                                               cysokl::Span<const Variant>) override {
        return Variant(i64{7});
    }
    void setLimits(const cysigyr::ScriptLimits&) noexcept override {}
    void setDebugHook(cysigyr::IScriptDebugHook*) noexcept override {}
    void onModuleUnregistered(ModuleId) noexcept override {}
    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override { return {}; }
};

std::unique_ptr<IBrydRuntime> makeNull(const cybryd_host_api_t*) { return std::make_unique<NullRuntime>(); }

} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN_DESC(null_plugin, "null", "0.0.1", "MIT", CYBRYD_PLUGIN_CAP_RUNTIME, makeNull, ".null");

CYBRYD_TEST(Plugin_Fingerprints) {
    CYBRYD_CHECK(contains(plugin::kToolchain, ";cybryd-"));
    CYBRYD_CHECK(contains(plugin::kCySigyrAbiConfig, "epoch="));
    CYBRYD_CHECK(plugin::kToolchainHash == plugin::fingerprint(plugin::kToolchain));
    CYBRYD_CHECK(plugin::fingerprint("a") != plugin::fingerprint("b"));
    std::string detail;
    CYBRYD_CHECK(checkPlugin(nullptr, &detail).code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(!detail.empty());
    CYBRYD_CHECK(checkPlugin(&null_plugin).ok());
    // A plugin of the 0.2.0 that was released has the same version, but another IBrydRuntime.
    cybryd_plugin_desc_t old = null_plugin;
    old.cybryd_abi_version = 1;
    CYBRYD_CHECK(checkPlugin(&old).code() == ErrorCode::VersionMismatch);
    std::printf("  toolchain: %.*s\n", static_cast<int>(plugin::kToolchain.size()), plugin::kToolchain.data());
}

#if CYBRYD_TEST_DYNAMIC_PLUGINS

CYBRYD_TEST(Plugin_LoadsCompatiblePlugin) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    std::string detail;
    const auto info = loadPlugin(f.host, testPlugin("good"), &detail);
    if (info.failed()) {
        std::printf("  refused: %s\n", detail.c_str());
    }
    CYBRYD_REQUIRE(info.ok());
    CYBRYD_CHECK(info.value().name == "echo");
    CYBRYD_CHECK(info.value().version == "1.0.0");
    CYBRYD_CHECK(info.value().license == "MIT");
    CYBRYD_CHECK(info.value().extensions.size() == 1 && info.value().extensions[0] == ".echo");
    CYBRYD_CHECK(info.value().capabilities == CYBRYD_PLUGIN_CAP_RUNTIME);
    CYBRYD_CHECK(f.host.findRuntime("echo") != nullptr);
    CYBRYD_CHECK(asInt(f.echo("hello")) == 5);

    // Twice: refused, the first one keeps running.
    const auto again = loadPlugin(f.host, testPlugin("good"), &detail);
    CYBRYD_CHECK(again.failed() && again.status().code() == ErrorCode::AlreadyExists);
    CYBRYD_CHECK(contains(detail, "already registered"));
    CYBRYD_CHECK(asInt(f.echo("hey")) == 3);

    // Unregistered (the library is released), then loaded again.
    CYBRYD_CHECK(f.host.unregisterRuntime("echo").ok());
    CYBRYD_CHECK(f.host.findRuntime("echo") == nullptr);
    CYBRYD_CHECK(loadPlugin(f.host, testPlugin("good")).ok());
    CYBRYD_CHECK(asInt(f.echo("abcdefg")) == 7);

    const auto probed = probePlugin(testPlugin("good"));
    CYBRYD_CHECK(probed.ok() && probed.value().name == "echo");
}

CYBRYD_TEST(Plugin_RefusesIncompatiblePlugins) {
    struct Case {
        const char* variant;
        ErrorCode code;
        const char* detail;
    };
    const Case cases[] = {
        {"bad_abi", ErrorCode::VersionMismatch, "plugin ABI version: plugin 99, host 2"},
        {"bad_cybryd", ErrorCode::VersionMismatch, "CyBryd version: plugin 9.9.0, host " CYBRYD_VERSION_STRING},
        {"bad_cysigyr", ErrorCode::VersionMismatch, "CySigyr ABI configuration: plugin epoch=0"},
        {"bad_toolchain", ErrorCode::VersionMismatch, "toolchain: plugin other-compiler;other-stl, host "},
        {"small_desc", ErrorCode::VersionMismatch, "descriptor of 16 bytes"},
        {"no_name", ErrorCode::InvalidData, "no runtime name"},
        {"null_desc", ErrorCode::InvalidData, "returned no descriptor"},
        {"no_query", ErrorCode::InvalidData, "does not export cybryd_plugin_query"},
        {"name_mismatch", ErrorCode::InvalidData, "the descriptor 'echo2'"},
        {"create_fails", ErrorCode::Internal, "returned nothing"},
    };
    for (const Case& c : cases) {
        Host f;
        CYBRYD_REQUIRE(f.ok);
        std::string detail;
        const auto r = loadPlugin(f.host, testPlugin(c.variant), &detail);
        const bool ok = r.failed() && r.status().code() == c.code && contains(detail, c.detail);
        if (!ok) {
            std::printf("  %s: %s (%s), detail: %s\n", c.variant, r.ok() ? "loaded" : r.status().message(),
                        r.ok() ? "" : cysokl::toString(r.status().code()), detail.c_str());
        }
        CYBRYD_CHECK(ok);
        CYBRYD_CHECK(f.host.findRuntime("echo") == nullptr);
        CYBRYD_CHECK(f.host.findRuntime("echo2") == nullptr);
        CYBRYD_CHECK(f.host.runtimeNames().empty());
        // The same verdict without a host, except what needs one (creating the runtime).
        if (c.code != ErrorCode::Internal && std::string_view(c.variant) != "name_mismatch") {
            const auto probed = probePlugin(testPlugin(c.variant));
            CYBRYD_CHECK(probed.failed() && probed.status().code() == c.code);
        }
    }

    Host f;
    CYBRYD_REQUIRE(f.ok);
    std::string detail;
    const auto missing = loadPlugin(f.host, testPlugin("does_not_exist"), &detail);
    CYBRYD_CHECK(missing.failed() && missing.status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(contains(detail, "no such file"));
    const auto notLibrary = loadPlugin(f.host, CYBRYD_TEST_NOT_A_LIBRARY, &detail);
    CYBRYD_CHECK(notLibrary.failed() && notLibrary.status().code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(contains(detail, "failed"));
    CYBRYD_CHECK(f.host.runtimeNames().empty());
}

#if defined(_WIN32)
// In the error mode a program starts with, Windows shows a dialog box for a file it cannot load and the thread waits
// for someone to close it: nobody does on a server, or here (the test would time out).
CYBRYD_TEST(Plugin_RefusedWithoutADialogBox) {
    const UINT process = SetErrorMode(0);
    DWORD thread = 0;
    CYBRYD_REQUIRE(SetThreadErrorMode(0, &thread) != 0);
    std::string detail;
    CYBRYD_CHECK(probePlugin(CYBRYD_TEST_NOT_A_LIBRARY, &detail).status().code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(contains(detail, "failed"));
    CYBRYD_CHECK(GetThreadErrorMode() == 0); // the host's own choice is given back
    (void)SetThreadErrorMode(thread, nullptr);
    (void)SetErrorMode(process);
}
#endif

#else // CYBRYD_PLUGINS=OFF: no dynamic loading, static plugins still work.

CYBRYD_TEST(Plugin_DynamicLoadingDisabled) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    std::string detail;
    const auto r = loadPlugin(f.host, testPlugin("good"), &detail);
    CYBRYD_CHECK(r.failed() && r.status().code() == ErrorCode::NotSupported);
    CYBRYD_CHECK(contains(detail, "CYBRYD_PLUGINS=OFF"));
    CYBRYD_CHECK(probePlugin(testPlugin("good")).status().code() == ErrorCode::NotSupported);
}

#endif // CYBRYD_TEST_DYNAMIC_PLUGINS

CYBRYD_TEST(Plugin_StaticPlugin) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    const auto info = registerStaticPlugin(f.host, &null_plugin);
    CYBRYD_REQUIRE(info.ok());
    CYBRYD_CHECK(info.value().path.empty());
    CYBRYD_CHECK(f.host.findRuntime("null") != nullptr);
    CYBRYD_CHECK(f.host.unregisterRuntime("null").ok());

    // A static plugin goes through the same checks.
    cybryd_plugin_desc_t other = null_plugin;
    other.toolchain_hash ^= 0xFFu;
    std::string detail;
    const auto refused = registerStaticPlugin(f.host, &other, &detail);
    CYBRYD_CHECK(refused.failed() && refused.status().code() == ErrorCode::VersionMismatch);
    CYBRYD_CHECK(contains(detail, "toolchain"));
    CYBRYD_CHECK(f.host.findRuntime("null") == nullptr);
}

#if defined(CYBRYD_TEST_RUNTIME_PLUGIN_DIR) && CYBRYD_TEST_DYNAMIC_PLUGINS

namespace {

class DirLanguage final : public conformance::IConformanceLanguage {
public:
    DirLanguage(std::string_view runtime, std::string_view extension, std::string dir)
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

void runtimePluginConformance(std::string_view runtime, std::string_view extension, const char* scripts,
                               std::size_t expectedSkips = 0) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(conformance::installFixtures(f.host).ok());
    std::string detail;
    const std::string path = std::string(CYBRYD_TEST_RUNTIME_PLUGIN_DIR) + "/cybryd_" + std::string(runtime) +
                             "_plugin" + CYBRYD_TEST_PLUGIN_SUFFIX;
    const auto info = loadPlugin(f.host, path, &detail);
    if (info.failed()) {
        std::printf("  %s: %s\n", path.c_str(), detail.c_str());
    }
    CYBRYD_REQUIRE(info.ok());
    CYBRYD_CHECK(info.value().name == runtime);
    const DirLanguage language(runtime, extension, scripts);
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == expectedSkips);
}

} // namespace

#if defined(CYBRYD_TEST_LUAU_SCRIPTS)
CYBRYD_TEST(Plugin_LuauPluginConformance) { runtimePluginConformance("luau", ".luau", CYBRYD_TEST_LUAU_SCRIPTS); }
#endif
#if defined(CYBRYD_TEST_LUAJIT_SCRIPTS)
CYBRYD_TEST(Plugin_LuaJitPluginConformance) { runtimePluginConformance("luajit", ".lua", CYBRYD_TEST_LUAJIT_SCRIPTS); }
#endif
#if defined(CYBRYD_TEST_PYTHON_SCRIPTS)
// context_limits is skipped: Python enforces no quotas (editor only).
CYBRYD_TEST(Plugin_PythonPluginConformance) { runtimePluginConformance("python", ".py", CYBRYD_TEST_PYTHON_SCRIPTS, 1); }
#endif
#if defined(CYBRYD_TEST_ANGELSCRIPT_SCRIPTS)
CYBRYD_TEST(Plugin_AngelScriptPluginConformance) {
    runtimePluginConformance("angelscript", ".as", CYBRYD_TEST_ANGELSCRIPT_SCRIPTS);
}
#endif
#if defined(CYBRYD_TEST_HAVE_WASM_PLUGIN)
CYBRYD_TEST(Plugin_WasmPlugin) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    std::string detail;
    const auto info = loadPlugin(f.host, std::string(CYBRYD_TEST_RUNTIME_PLUGIN_DIR) + "/cybryd_wasm_plugin" +
                                             CYBRYD_TEST_PLUGIN_SUFFIX,
                                 &detail);
    if (info.failed()) {
        std::printf("  wasm plugin: %s\n", detail.c_str());
    }
    CYBRYD_REQUIRE(info.ok());
    IBrydRuntime* runtime = f.host.findRuntime("wasm");
    CYBRYD_REQUIRE(runtime != nullptr);
    CYBRYD_CHECK(runtime->compiler() != nullptr);
    CYBRYD_CHECK(runtime->codegen() != nullptr);
}
#endif

#endif // CYBRYD_TEST_RUNTIME_PLUGIN_DIR

int main() { return cybryd::test::runAll("cybryd_plugin_tests"); }
