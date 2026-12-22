// CyBryd - tests/ModTests.cpp
// Mods: the manifest, paths and globs, ModLoader's checks and refusals, load order, isolation (a context, a Luau VM
// and a memory quota of its own per mod; a Wasm instance of its own), unloading, mods on disk and
// `cybrydc mod check` (P5 acceptance: a Luau mod and a Wasm mod, isolated).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/core/Mod.h"
#include "cybryd/cybrydc/Cybrydc.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#ifndef CYBRYD_TEST_MODS_DIR
#error "CYBRYD_TEST_MODS_DIR must name tests/mods"
#endif

using namespace cybryd;

namespace {

constexpr usize kModMemory = 4u << 20;

/// Library cy.test 1.2.0; profiles "Mod" (cy.test, 4 MiB per context), "Bare" (no library), "Admin".
Status configureHost(BrydHost& host) {
    CY_TRY(host.declareLibrary({"cy.test", {1, 2, 0}, "Test library"}));
    ApiProfileDesc mod{};
    mod.name = "Mod";
    mod.libraries = {{"cy.test", *ApiVersionRange::parse("^1.0")}};
    mod.limits = cysigyr::ScriptLimits::sandboxed();
    mod.limits.maxMemoryBytes = kModMemory;
    mod.limits.maxExecutionTimeUs = 0;
    CY_TRY(host.defineProfile(std::move(mod)));
    ApiProfileDesc bare{};
    bare.name = "Bare";
    bare.limits.maxExecutionTimeUs = 0;
    CY_TRY(host.defineProfile(std::move(bare)));
    ApiProfileDesc admin{};
    admin.name = "Admin";
    admin.libraries = {{"cy.test", *ApiVersionRange::parse("^1.0")}};
    admin.limits.maxExecutionTimeUs = 0;
    CY_TRY(host.defineProfile(std::move(admin)));
    return registerEnabledRuntimes(host);
}

struct Host {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;
    Host() { ok = host.initialize(reg).ok() && configureHost(host).ok(); }
    ~Host() { host.shutdown(); }
};

using Files = std::vector<std::pair<std::string, std::string>>;

std::string manifest(std::string_view id, std::string_view extra, std::string_view entry = "main.luau",
                     std::string_view exportName = "onLoad") {
    std::string m = "{ \"id\": \"" + std::string(id) + "\", \"version\": \"1.0.0\", \"runtimes\": [\"luau\"], " +
                    "\"entryPoints\": [ { \"file\": \"" + std::string(entry) + "\"";
    if (!exportName.empty()) {
        m += ", \"export\": \"" + std::string(exportName) + "\"";
    }
    m += " } ]";
    if (!extra.empty()) {
        m += ", " + std::string(extra);
    }
    m += " }";
    return m;
}

constexpr std::string_view kOkScript = "function onLoad() return 1 end\n";

std::shared_ptr<IModFiles> luauMod(std::string_view id, std::string_view extra = {},
                                   std::string_view script = kOkScript) {
    return modMemory("builtin:" + std::string(id),
                     Files{{"mod.cybryd.json", manifest(id, extra)}, {"main.luau", std::string(script)}});
}

const ModRecord& record(const ModLoader& loader, std::string_view id) {
    static const ModRecord none{};
    const ModRecord* r = loader.find(id);
    return r != nullptr ? *r : none;
}

bool refusedWith(const ModLoader& loader, std::string_view id, ErrorCode code, std::string_view part = {}) {
    const ModRecord& r = record(loader, id);
    const bool ok = r.state == ModState::Refused && r.status.code() == code &&
                    (part.empty() || (!r.issues.empty() && r.issues.front().message.find(part) != std::string::npos));
    if (!ok) {
        std::printf("  %.*s: state %.*s, %s (%s)%s%s\n", static_cast<int>(id.size()), id.data(),
                    static_cast<int>(toString(r.state).size()), toString(r.state).data(),
                    r.status.message() != nullptr ? r.status.message() : "", cysokl::toString(r.status.code()),
                    r.issues.empty() ? "" : ": ", r.issues.empty() ? "" : r.issues.front().message.c_str());
    }
    return ok;
}

i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        return -1;
    }
    const auto v = r.value().extract<i64>();
    return v.ok() ? v.value() : -2;
}

/// A script keeping 2.5 MiB alive (160000 numbers of 16 bytes, no garbage): under the 4 MiB quota alone, over it
/// with a second one in the same VM.
constexpr std::string_view kHogScript = R"(
local keep = table.create(160000, 1)
function onLoad()
    return #keep
end
)";

} // namespace

// --- Manifest -----------------------------------------------------------------------------------------------------

CYBRYD_TEST(Mod_ManifestParses) {
    const std::string json = R"({
      "id": "com.example.mymod", "version": "1.3.0", "name": "My mod", "description": "d",
      "cybryd": "^0.1", "dependencies": { "com.example.base": "^2.0" }, "runtimes": ["luau", "wasm"],
      "libraries": { "cy.math": "^1.2" }, "requestedProfile": "Mod",
      "entryPoints": [ { "file": "scripts/main.luau", "export": "onLoad" }, { "file": "wasm/a.wasm" } ],
      "files": ["scripts/**", "wasm/*.wasm"] })";
    std::string detail;
    const auto m = ModManifest::parse(json, &detail);
    if (m.failed()) {
        std::printf("  %s\n", detail.c_str());
    }
    CYBRYD_REQUIRE(m.ok());
    CYBRYD_CHECK(m.value().id == "com.example.mymod");
    CYBRYD_CHECK(m.value().version == (ApiVersion{1, 3, 0}));
    CYBRYD_CHECK(m.value().name == "My mod");
    CYBRYD_CHECK(m.value().cybryd.contains({0, 1, 5}) && !m.value().cybryd.contains({0, 2, 0}));
    CYBRYD_CHECK(m.value().dependencies.size() == 1 && m.value().dependencies[0].id == "com.example.base");
    CYBRYD_CHECK(m.value().dependencies[0].versions.contains({2, 4, 0}));
    CYBRYD_CHECK(m.value().runtimes.size() == 2);
    CYBRYD_CHECK(m.value().libraries.size() == 1 && m.value().libraries[0].name == "cy.math");
    CYBRYD_CHECK(m.value().requestedProfile == "Mod");
    CYBRYD_CHECK(m.value().entryPoints.size() == 2 && m.value().entryPoints[0].exportName == "onLoad");
    CYBRYD_CHECK(m.value().entryPoints[1].exportName.empty());
    CYBRYD_CHECK(m.value().files.size() == 2);

    // The minimum.
    const auto minimal = ModManifest::parse(R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}]})");
    CYBRYD_CHECK(minimal.ok() && minimal.value().cybryd.unbounded && minimal.value().files.empty());
}

CYBRYD_TEST(Mod_ManifestRefusals) {
    struct Case {
        const char* json;
        const char* detail;
    };
    const Case cases[] = {
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],})", "malformed JSON"},
        {R"({"id":"a","id":"b","version":"1","entryPoints":[{"file":"x.luau"}]})", "duplicate member"},
        {R"(["a"])", "not a JSON object"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"extra":1})", "unknown member 'extra'"},
        {R"({"id":"A b","version":"1","entryPoints":[{"file":"x.luau"}]})", "'id' must be"},
        {R"({"version":"1","entryPoints":[{"file":"x.luau"}]})", "'id' is missing"},
        {R"({"id":"a","version":"one","entryPoints":[{"file":"x.luau"}]})", "'version' is not a version"},
        {R"({"id":"a","version":1,"entryPoints":[{"file":"x.luau"}]})", "'version' must be a string"},
        {R"({"id":"a","version":"1"})", "'entryPoints' must be a non-empty array"},
        {R"({"id":"a","version":"1","entryPoints":[]})", "'entryPoints' must be a non-empty array"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"../x.luau"}]})", "not a safe relative path"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"C:/x.luau"}]})", "not a safe relative path"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"/x.luau"}]})", "not a safe relative path"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau","run":1}]})", "unknown member 'run'"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"},{"file":"x.luau"}]})", "listed twice"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"dependencies":{"a":"^1"}})",
         "cannot depend on itself"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"dependencies":{"b":"latest"}})",
         "not a version range"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"runtimes":["luau","luau"]})", "twice"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"files":["a\\b"]})", "not a safe relative path"},
        {R"({"id":"a","version":"1","entryPoints":[{"file":"x.luau"}],"cybryd":"^x"})", "'cybryd' is not a version"},
    };
    for (const Case& c : cases) {
        std::string detail;
        const auto m = ModManifest::parse(c.json, &detail);
        const bool ok = m.failed() && m.status().code() == ErrorCode::InvalidData &&
                        detail.find(c.detail) != std::string::npos;
        if (!ok) {
            std::printf("  %s -> %s\n", c.json, m.ok() ? "accepted" : detail.c_str());
        }
        CYBRYD_CHECK(ok);
    }
}

CYBRYD_TEST(Mod_PathsAndGlobs) {
    CYBRYD_CHECK(isSafeModPath("scripts/main.luau"));
    CYBRYD_CHECK(isSafeModPath("a"));
    CYBRYD_CHECK(!isSafeModPath(""));
    CYBRYD_CHECK(!isSafeModPath("/etc/passwd"));
    CYBRYD_CHECK(!isSafeModPath("../x"));
    CYBRYD_CHECK(!isSafeModPath("a/../b"));
    CYBRYD_CHECK(!isSafeModPath("a/./b"));
    CYBRYD_CHECK(!isSafeModPath("a//b"));
    CYBRYD_CHECK(!isSafeModPath("a\\b"));
    CYBRYD_CHECK(!isSafeModPath("C:x"));
    CYBRYD_CHECK(!isSafeModPath("a/b/"));
    CYBRYD_CHECK(!isSafeModPath(std::string_view("a\0b", 3)));

    CYBRYD_CHECK(matchModGlob("scripts/**", "scripts/main.luau"));
    CYBRYD_CHECK(matchModGlob("scripts/**", "scripts/a/b/c.luau"));
    CYBRYD_CHECK(!matchModGlob("scripts/**", "other/main.luau"));
    CYBRYD_CHECK(matchModGlob("**", "x/y/z"));
    CYBRYD_CHECK(matchModGlob("**/*.wasm", "a.wasm"));
    CYBRYD_CHECK(matchModGlob("**/*.wasm", "a/b/c.wasm"));
    CYBRYD_CHECK(matchModGlob("wasm/*.wasm", "wasm/a.wasm"));
    CYBRYD_CHECK(!matchModGlob("wasm/*.wasm", "wasm/sub/a.wasm"));
    CYBRYD_CHECK(matchModGlob("m?in.luau", "main.luau"));
    CYBRYD_CHECK(!matchModGlob("m?in.luau", "maain.luau"));
    CYBRYD_CHECK(matchModGlob("*.luau", "main.luau"));
    CYBRYD_CHECK(!matchModGlob("*.luau", "s/main.luau"));
}

// --- Loading and isolation ----------------------------------------------------------------------------------------

// A pattern comes from the manifest of a mod, before any limit applies: it cannot keep the host busy, whatever it is.
CYBRYD_TEST(Mod_GlobsCannotHoldTheHost) {
    std::string pattern;
    std::string path;
    for (int i = 0; i < 200; ++i) {
        pattern += "**/a/";
        path += "a/";
    }
    const auto start = std::chrono::steady_clock::now();
    CYBRYD_CHECK(!matchModGlob("**/a/**/a/**/a/**/a/**/a/**/a/**/a/**/a/**/a/**/a/b", // ten of them took a quarter of a second
                               "a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a"));
    CYBRYD_CHECK(matchModGlob(pattern + "b", path + "b"));
    CYBRYD_CHECK(!matchModGlob(pattern + "b", path + path + "c"));
    CYBRYD_CHECK(!matchModGlob("**/**/**/**/**/**/**/**/**/**/**/**/x", path + "c"));
    CYBRYD_CHECK(!matchModGlob("*a*a*a*a*a*a*a*a*a*a*a*a*b", std::string(4000, 'a')));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    std::printf("  %lld ms\n", static_cast<long long>(ms));
    CYBRYD_CHECK(ms < 1000);

    // What it says is what trying every split says.
    using Segments = std::vector<std::string>;
    const std::function<bool(const Segments&, usize, const Segments&, usize)> every =
        [&](const Segments& p, usize i, const Segments& t, usize j) {
            if (i == p.size()) {
                return j == t.size();
            }
            if (p[i] == "**") {
                for (usize k = j; k <= t.size(); ++k) {
                    if (every(p, i + 1, t, k)) {
                        return true;
                    }
                }
                return false;
            }
            return j < t.size() && (p[i] == t[j] || p[i] == "*" || (p[i] == "a*" && t[j][0] == 'a')) && every(p, i + 1, t, j + 1);
        };
    const auto join = [](const Segments& s) {
        std::string out;
        for (const std::string& one : s) {
            out += (out.empty() ? "" : "/") + one;
        }
        return out;
    };
    u32 seed = 7;
    const auto pick = [&](std::initializer_list<const char*> of, usize most) {
        Segments out;
        do {
            seed = seed * 1664525u + 1013904223u;
            out.emplace_back(of.begin()[(seed >> 9) % of.size()]);
        } while (out.size() < most && (seed >> 20) % 6 != 0);
        return out;
    };
    int wrong = 0;
    int matches = 0;
    for (int i = 0; i < 20000; ++i) {
        const Segments p = pick({"**", "a", "b", "*", "a*", "**"}, 7);
        const Segments t = pick({"a", "b", "ab", "a"}, 7);
        const bool expected = every(p, 0, t, 0);
        matches += expected ? 1 : 0;
        if (matchModGlob(join(p), join(t)) != expected && wrong++ < 5) {
            std::printf("  %s on %s: not %d\n", join(p).c_str(), join(t).c_str(), expected);
        }
    }
    CYBRYD_CHECK(wrong == 0 && matches > 1000 && matches < 19000);
}

CYBRYD_TEST(Mod_LoadsInDependencyOrder_EachInItsOwnContext) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    {
        ModLoader loader(f.host);
        // "com.a.addon" sorts first but depends on "com.z.base".
        CYBRYD_CHECK(loader.add(luauMod("com.a.addon", R"("dependencies": {"com.z.base": "^1.0"})")).ok());
        CYBRYD_CHECK(loader.add(luauMod("com.z.base", R"("libraries": {"cy.test": "^1.1"})")).ok());
        const Status s = loader.loadAll();
        CYBRYD_CHECK(s.ok());
        const std::vector<std::string> order = loader.loaded();
        CYBRYD_REQUIRE(order.size() == 2);
        CYBRYD_CHECK(order[0] == "com.z.base" && order[1] == "com.a.addon");

        const ModRecord& base = record(loader, "com.z.base");
        const ModRecord& addon = record(loader, "com.a.addon");
        CYBRYD_CHECK(base.state == ModState::Loaded && addon.state == ModState::Loaded);
        CYBRYD_CHECK(base.grantedProfile == "Mod" && addon.grantedProfile == "Mod");
        // Each mod has a context of its own, which resolves to the granted profile.
        const ScriptContextId modContext = f.host.contextOf("Mod").value();
        CYBRYD_CHECK(base.context != kDefaultContext && addon.context != kDefaultContext);
        CYBRYD_CHECK(base.context != addon.context && base.context != modContext && addon.context != modContext);
        const auto profile = f.host.profiles().find(base.context);
        CYBRYD_CHECK(profile && profile->desc.name == "Mod" && profile->context == base.context);
        CYBRYD_CHECK(f.host.profiles().isAddedContext(base.context));
        CYBRYD_CHECK(base.scripts.size() == 1);
        CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(base.scripts[0], "onLoad")) == 1);

        // Unloading the base unloads its dependent first; the contexts are given back.
        const ScriptContextId baseContext = base.context;
        const ScriptContextId addonContext = addon.context;
        CYBRYD_CHECK(loader.unload("com.z.base").ok());
        CYBRYD_CHECK(loader.loaded().empty());
        CYBRYD_CHECK(record(loader, "com.a.addon").state == ModState::Unloaded);
        CYBRYD_CHECK(!f.host.profiles().isAddedContext(baseContext));
        CYBRYD_CHECK(!f.host.profiles().isAddedContext(addonContext));
        CYBRYD_CHECK(!f.host.profiles().find(baseContext));
        CYBRYD_CHECK(f.host.scriptHost().aggregatedStats().loadedModules == 0);
        CYBRYD_CHECK(loader.unload("com.z.base").code() == ErrorCode::NotFound);

        // And loaded again.
        CYBRYD_CHECK(loader.loadAll().ok());
        CYBRYD_CHECK(loader.loaded().size() == 2);
    } // the loader unloads everything
    CYBRYD_CHECK(f.host.scriptHost().aggregatedStats().loadedModules == 0);
}

CYBRYD_TEST(Mod_MemoryQuotaPerMod) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    // Both hogs in the profile's own context share one VM and one 4 MiB quota: the second one fails.
    {
        cysigyr::ScriptLoadRequest r{};
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(kHogScript.data()), kHogScript.size());
        r.virtualPath = "hog1.luau";
        const auto first = f.host.loadScript("Mod", r, "luau");
        r.virtualPath = "hog2.luau";
        const auto second = f.host.loadScript("Mod", r, "luau");
        CYBRYD_CHECK(first.ok());
        CYBRYD_CHECK(second.failed() && second.status().code() == ErrorCode::OutOfMemory);
        if (first.ok()) {
            CYBRYD_CHECK(f.host.scriptHost().unloadScript(first.value()).ok());
        }
    }
    // As two mods, each has its own VM and its own quota: both load.
    ModLoader loader(f.host);
    CYBRYD_CHECK(loader.add(luauMod("com.test.hog1", {}, kHogScript)).ok());
    CYBRYD_CHECK(loader.add(luauMod("com.test.hog2", {}, kHogScript)).ok());
    const Status s = loader.loadAll();
    if (s.failed()) {
        for (const ModRecord& m : loader.mods()) {
            for (const ModIssue& i : m.issues) {
                std::printf("  %s: %s\n", m.id.c_str(), i.message.c_str());
            }
        }
    }
    CYBRYD_CHECK(s.ok());
    CYBRYD_CHECK(loader.loaded().size() == 2);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(record(loader, "com.test.hog2").scripts[0], "onLoad")) == 160000);
}

CYBRYD_TEST(Mod_Refusals) {
    Host f;
    CYBRYD_REQUIRE(f.ok);

    // Luau bytecode, compiled for real: refused, a mod ships source.
    std::string bytecode;
    {
        CompileInput in{};
        in.virtualPath = "b.luau";
        in.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(kOkScript.data()), kOkScript.size());
        const auto out = f.host.compile("luau", in);
        CYBRYD_REQUIRE(out.ok() && !out.value().hasErrors());
        bytecode.assign(reinterpret_cast<const char*>(out.value().artifact.data()), out.value().artifact.size());
        CYBRYD_REQUIRE(bytecode.find('\0') != std::string::npos);
    }

    ModPolicy policy{};
    policy.grantableProfiles = {"Bare"};
    ModLoader loader(f.host, policy);
    (void)loader.add(modMemory("builtin:m.runtime2", Files{{"mod.cybryd.json",
        R"({"id":"m.runtime2","version":"1","runtimes":["luau","ruby"],"entryPoints":[{"file":"main.luau"}]})"},
        {"main.luau", std::string(kOkScript)}}));
    (void)loader.add(luauMod("m.nolib", R"("libraries": {"cy.nope": "^1.0"})"));
    (void)loader.add(luauMod("m.libversion", R"("libraries": {"cy.test": "^2.0"})"));
    (void)loader.add(luauMod("m.admin", R"("requestedProfile": "Admin")"));
    (void)loader.add(luauMod("m.bare", R"("requestedProfile": "Bare", "libraries": {"cy.test": "^1.0"})"));
    (void)loader.add(luauMod("m.bareok", R"("requestedProfile": "Bare")"));
    (void)loader.add(luauMod("m.nodep", R"("dependencies": {"m.ghost": "^1.0"})"));
    (void)loader.add(luauMod("m.depversion", R"("dependencies": {"m.bareok": "^2.0"})"));
    (void)loader.add(luauMod("m.cycle1", R"("dependencies": {"m.cycle2": "*"})"));
    (void)loader.add(luauMod("m.cycle2", R"("dependencies": {"m.cycle1": "*"})"));
    (void)loader.add(luauMod("m.oncycle", R"("dependencies": {"m.cycle1": "*"})"));
    (void)loader.add(luauMod("m.cybryd", R"("cybryd": "^9.0")"));
    (void)loader.add(luauMod("m.files", R"("files": ["scripts/**"])"));
    (void)loader.add(modMemory("builtin:m.missing", Files{{"mod.cybryd.json", manifest("m.missing", {})}}));
    (void)loader.add(modMemory("builtin:m.bytecode", Files{{"mod.cybryd.json", manifest("m.bytecode", {})},
                                                            {"main.luau", bytecode}}));
    (void)loader.add(modMemory("builtin:m.native", Files{{"mod.cybryd.json", manifest("m.native", {}, "lib/mod.dll")},
                                                          {"lib/mod.dll", "MZ"}}));
    (void)loader.add(modMemory("builtin:m.nativert", Files{{"mod.cybryd.json",
        R"({"id":"m.nativert","version":"1","runtimes":["native"],"entryPoints":[{"file":"main.luau"}]})"},
        {"main.luau", std::string(kOkScript)}}));
    (void)loader.add(modMemory("builtin:m.unlisted", Files{{"mod.cybryd.json",
        R"({"id":"m.unlisted","version":"1","entryPoints":[{"file":"main.luau"}]})"},
        {"main.luau", std::string(kOkScript)}}));
    (void)loader.add(modMemory("builtin:m.unknownext", Files{{"mod.cybryd.json", manifest("m.unknownext", {}, "a.rb")},
                                                              {"a.rb", "puts 1"}}));
    (void)loader.add(luauMod("m.syntax", {}, "function onLoad( return 1 end"));
    const Status dup = loader.add(luauMod("m.bareok"));
    CYBRYD_CHECK(dup.code() == ErrorCode::AlreadyExists);
    const Status noManifest = loader.add(modMemory("builtin:empty", Files{{"main.luau", std::string(kOkScript)}}));
    CYBRYD_CHECK(noManifest.code() == ErrorCode::NotFound);

    const std::vector<std::string> order = loader.check(/*compile=*/true);
    CYBRYD_CHECK(order.size() == 1 && order[0] == "m.bareok");
    CYBRYD_CHECK(record(loader, "m.bareok").state == ModState::Ready);
    CYBRYD_CHECK(record(loader, "m.bareok").grantedProfile == "Bare");
    CYBRYD_CHECK(refusedWith(loader, "m.runtime2", ErrorCode::NotFound, "runtime 'ruby'"));
    CYBRYD_CHECK(refusedWith(loader, "m.nolib", ErrorCode::NotFound, "'cy.nope' is not declared"));
    CYBRYD_CHECK(refusedWith(loader, "m.libversion", ErrorCode::VersionMismatch, "1.2.0"));
    CYBRYD_CHECK(refusedWith(loader, "m.admin", ErrorCode::PermissionDenied, "'Admin' is not granted"));
    CYBRYD_CHECK(refusedWith(loader, "m.bare", ErrorCode::PermissionDenied, "does not give API library 'cy.test'"));
    CYBRYD_CHECK(refusedWith(loader, "m.nodep", ErrorCode::NotFound, "'m.ghost'"));
    CYBRYD_CHECK(refusedWith(loader, "m.depversion", ErrorCode::VersionMismatch, "'m.bareok' is 1.0.0"));
    CYBRYD_CHECK(refusedWith(loader, "m.cycle1", ErrorCode::InvalidData, "cycle"));
    CYBRYD_CHECK(refusedWith(loader, "m.cycle2", ErrorCode::InvalidData, "cycle"));
    CYBRYD_CHECK(refusedWith(loader, "m.oncycle", ErrorCode::InvalidData, "cycle"));
    CYBRYD_CHECK(refusedWith(loader, "m.cybryd", ErrorCode::VersionMismatch, "CyBryd version"));
    CYBRYD_CHECK(refusedWith(loader, "m.files", ErrorCode::PermissionDenied, "'files'"));
    CYBRYD_CHECK(refusedWith(loader, "m.missing", ErrorCode::NotFound, "no such file"));
    CYBRYD_CHECK(refusedWith(loader, "m.bytecode", ErrorCode::PermissionDenied, "never bytecode"));
    CYBRYD_CHECK(refusedWith(loader, "m.native", ErrorCode::PermissionDenied, "native code"));
    CYBRYD_CHECK(refusedWith(loader, "m.nativert", ErrorCode::PermissionDenied, "native code"));
    CYBRYD_CHECK(refusedWith(loader, "m.unlisted", ErrorCode::InvalidData, "not listed in 'runtimes'"));
    CYBRYD_CHECK(refusedWith(loader, "m.unknownext", ErrorCode::NotSupported));
    CYBRYD_CHECK(refusedWith(loader, "m.syntax", ErrorCode::InvalidData));
    CYBRYD_CHECK(record(loader, "m.syntax").issues.size() == 1 &&
                 record(loader, "m.syntax").issues[0].file == "main.luau");
    CYBRYD_CHECK(refusedWith(loader, "builtin:empty", ErrorCode::NotFound, "mod.cybryd.json"));
    // The second "m.bareok" is the duplicate; find() gives the first.
    usize bareok = 0;
    for (const ModRecord& m : loader.mods()) {
        if (m.id == "m.bareok") {
            ++bareok;
            if (bareok == 2) {
                CYBRYD_CHECK(m.state == ModState::Refused && m.status.code() == ErrorCode::AlreadyExists);
            }
        }
    }
    CYBRYD_CHECK(bareok == 2);

    // loadAll loads what passed and reports the first refusal.
    const Status s = loader.loadAll();
    CYBRYD_CHECK(s.failed());
    CYBRYD_CHECK(loader.loaded().size() == 1 && loader.loaded()[0] == "m.bareok");
}

CYBRYD_TEST(Mod_ProfileFallback) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    ModPolicy policy{};
    policy.onDeniedProfile = ModProfileFallback::DefaultProfile;
    ModLoader loader(f.host, policy);
    CYBRYD_CHECK(loader.add(luauMod("m.admin", R"("requestedProfile": "Admin")")).ok());
    CYBRYD_CHECK(loader.loadAll().ok());
    CYBRYD_CHECK(record(loader, "m.admin").state == ModState::Loaded);
    CYBRYD_CHECK(record(loader, "m.admin").grantedProfile == "Mod"); // the reduced profile, not Admin

    // A profile the host does not define.
    ModPolicy missing{};
    missing.defaultProfile = "Nope";
    ModLoader other(f.host, missing);
    CYBRYD_CHECK(other.add(luauMod("m.x")).ok());
    CYBRYD_CHECK(other.loadAll().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(refusedWith(other, "m.x", ErrorCode::NotFound, "'Nope' is not defined"));
}

CYBRYD_TEST(Mod_NoNativeAccessInModProfiles) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    // A host profile that lets scripts out of the sandbox (LuaJIT's ffi and io): grantable by the policy, refused.
    for (const char* name : {"Ffi", "Files", "Network"}) {
        ApiProfileDesc open{};
        open.name = name;
        open.libraries = {{"cy.test", *ApiVersionRange::parse("^1.0")}};
        open.limits.allowNativeFfi = std::string_view(name) == "Ffi";
        open.limits.allowFileIo = std::string_view(name) == "Files";
        open.limits.allowNetwork = std::string_view(name) == "Network";
        CYBRYD_REQUIRE(f.host.defineProfile(std::move(open)).ok());
    }
    ModPolicy policy{};
    policy.grantableProfiles = {"Ffi", "Files", "Network"};
    ModLoader loader(f.host, policy);
    (void)loader.add(luauMod("m.ffi", R"("requestedProfile": "Ffi")"));
    (void)loader.add(luauMod("m.files", R"("requestedProfile": "Files")"));
    (void)loader.add(luauMod("m.network", R"("requestedProfile": "Network")"));
    (void)loader.check(/*compile=*/false);
    CYBRYD_CHECK(refusedWith(loader, "m.ffi", ErrorCode::PermissionDenied, "never granted to mods"));
    CYBRYD_CHECK(refusedWith(loader, "m.files", ErrorCode::PermissionDenied, "never granted to mods"));
    CYBRYD_CHECK(refusedWith(loader, "m.network", ErrorCode::PermissionDenied, "never granted to mods"));
}

CYBRYD_TEST(Mod_NeverRunsPython) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    // Refused whether the host has the Python runtime or not, and allows it or not: CPython has no sandbox.
    ModPolicy policy{};
    policy.allowedRuntimes.emplace_back("python");
    ModLoader loader(f.host, policy);
    CYBRYD_CHECK(loader.add(modMemory("builtin:m.py", Files{
        {"mod.cybryd.json", R"({"id":"m.py","version":"1","runtimes":["python"],
                               "entryPoints":[{"file":"main.py","export":"onLoad"}]})"},
        {"main.py", "def onLoad():\n    return 3\n"}})).ok());
    (void)loader.check(/*compile=*/false);
    CYBRYD_CHECK(refusedWith(loader, "m.py", ErrorCode::PermissionDenied, "never mods"));
}

// The languages of mods are those of ModPolicy::allowedRuntimes: by default none without a sandbox of its own.
CYBRYD_TEST(Mod_OnlyAllowedLanguages) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_CHECK(ModPolicy{}.allowedRuntimes == std::vector<std::string>({"luau", "angelscript", "nodal", "wasm"}));
    {
        ModPolicy policy{};
        policy.allowedRuntimes = {"wasm"};
        ModLoader loader(f.host, policy);
        CYBRYD_CHECK(loader.add(luauMod("m.luau")).ok());
        CYBRYD_CHECK(loader.loadAll().failed());
        CYBRYD_CHECK(refusedWith(loader, "m.luau", ErrorCode::PermissionDenied, "'luau' is not allowed"));
    }
#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT
    {
        ModLoader loader(f.host);
        CYBRYD_CHECK(loader.add(modMemory("builtin:m.lua", Files{
            {"mod.cybryd.json", R"({"id":"m.lua","version":"1","runtimes":["luajit"],
                                   "entryPoints":[{"file":"main.lua","export":"onLoad"}]})"},
            {"main.lua", std::string(kOkScript)}})).ok());
        CYBRYD_CHECK(loader.loadAll().failed());
        CYBRYD_CHECK(refusedWith(loader, "m.lua", ErrorCode::PermissionDenied, "'luajit' is not allowed"));
    }
#endif
#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP && !defined(__ANDROID__)
    // C# reaches the whole of .NET: files, processes, network.
    const Files cs{{"mod.cybryd.json", R"({"id":"m.cs","version":"1","runtimes":["luau","csharp"],
                                          "entryPoints":[{"file":"main.cs","export":"onLoad"}]})"},
                   {"main.cs", "public static class Mod\n{\n    public static int onLoad() => "
                               "System.Environment.ProcessId != 0 ? 3 : 0;\n}\n"}};
    {
        ModLoader loader(f.host);
        CYBRYD_CHECK(loader.add(modMemory("builtin:m.cs", cs)).ok());
        CYBRYD_CHECK(loader.loadAll().failed());
        CYBRYD_CHECK(refusedWith(loader, "m.cs", ErrorCode::PermissionDenied, "'csharp' is not allowed"));
        CYBRYD_CHECK(f.host.scriptHost().aggregatedStats().loadedModules == 0);
    }
    {
        ModPolicy policy{};
        policy.allowedRuntimes.emplace_back("csharp"); // a host that trusts its mods
        ModLoader loader(f.host, policy);
        CYBRYD_CHECK(loader.add(modMemory("builtin:m.cs", cs)).ok());
        CYBRYD_CHECK(loader.loadAll().ok());
        CYBRYD_CHECK(record(loader, "m.cs").state == ModState::Loaded);
    }
#endif
}

CYBRYD_TEST(Mod_FailedLoadRefusesDependents) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    ModLoader loader(f.host);
    CYBRYD_CHECK(loader.add(luauMod("m.base", {}, "function onLoad() error('boom') end")).ok());
    CYBRYD_CHECK(loader.add(luauMod("m.dependent", R"("dependencies": {"m.base": "*"})")).ok());
    CYBRYD_CHECK(loader.add(luauMod("m.alone")).ok());
    const Status s = loader.loadAll();
    CYBRYD_CHECK(s.failed());
    const ModRecord& base = record(loader, "m.base");
    CYBRYD_CHECK(base.state == ModState::Failed);
    CYBRYD_CHECK(!base.issues.empty() && base.issues[0].message.find("'onLoad'") != std::string::npos);
    CYBRYD_CHECK(base.scripts.empty() && base.context == kDefaultContext); // unloaded, context given back
    CYBRYD_CHECK(record(loader, "m.dependent").state == ModState::Failed);
    CYBRYD_CHECK(record(loader, "m.dependent").status.code() == ErrorCode::Unavailable);
    CYBRYD_CHECK(record(loader, "m.alone").state == ModState::Loaded);
    CYBRYD_CHECK(loader.loaded().size() == 1);
    CYBRYD_CHECK(f.host.scriptHost().aggregatedStats().loadedModules == 1);
}

#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
CYBRYD_TEST(Mod_AngelScriptMod) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    ModLoader loader(f.host);
    CYBRYD_CHECK(loader.add(modMemory("builtin:m.as", Files{
        {"mod.cybryd.json", R"({"id":"m.as","version":"1","runtimes":["angelscript"],
                               "entryPoints":[{"file":"main.as","export":"onLoad"}]})"},
        {"main.as", "int onLoad() { return 3; }\n"}})).ok());
    CYBRYD_CHECK(loader.check(true).size() == 1);
    CYBRYD_CHECK(loader.loadAll().ok());
    const ModRecord& m = record(loader, "m.as");
    CYBRYD_CHECK(m.state == ModState::Loaded && m.context != kDefaultContext);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(m.scripts[0], "onLoad")) == 3);
}
#endif

#if defined(CYBRYD_TEST_MOD_WASM_ENTRY)
CYBRYD_TEST(Mod_WasmModsAreIsolated) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    std::ifstream file(CYBRYD_TEST_MOD_WASM_ENTRY, std::ios::binary);
    CYBRYD_REQUIRE(file.good());
    std::ostringstream bytes;
    bytes << file.rdbuf();
    const std::string wasmBytes = bytes.str();
    const auto wasmMod = [&](std::string_view id) {
        return modMemory("builtin:" + std::string(id),
                         Files{{"mod.cybryd.json", "{\"id\":\"" + std::string(id) +
                                                       "\",\"version\":\"1\",\"runtimes\":[\"wasm\"],"
                                                       "\"entryPoints\":[{\"file\":\"wasm/entry.wasm\",\"export\":\"onLoad\"}],"
                                                       "\"files\":[\"wasm/*.wasm\"]}"},
                               {"wasm/entry.wasm", wasmBytes}});
    };
    ModLoader loader(f.host);
    CYBRYD_CHECK(loader.add(wasmMod("m.wasm1")).ok());
    CYBRYD_CHECK(loader.add(wasmMod("m.wasm2")).ok());
    CYBRYD_CHECK(loader.add(luauMod("m.luau")).ok());
    const Status s = loader.loadAll();
    if (s.failed()) {
        for (const ModRecord& m : loader.mods()) {
            for (const ModIssue& i : m.issues) {
                std::printf("  %s: %s\n", m.id.c_str(), i.message.c_str());
            }
        }
    }
    CYBRYD_CHECK(s.ok());
    const ModRecord& w1 = record(loader, "m.wasm1");
    const ModRecord& w2 = record(loader, "m.wasm2");
    const ModRecord& l = record(loader, "m.luau");
    CYBRYD_REQUIRE(w1.state == ModState::Loaded && w2.state == ModState::Loaded && l.state == ModState::Loaded);
    // Three contexts; each Wasm mod has its own instance: each counter saw exactly its own onLoad.
    CYBRYD_CHECK(w1.context != w2.context && w1.context != l.context && w2.context != l.context);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(w1.scripts[0], "count")) == 1);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(w2.scripts[0], "count")) == 1);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(w1.scripts[0], "onLoad")) == 2);
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(w2.scripts[0], "count")) == 1);
    CYBRYD_CHECK(loader.unload("m.wasm1").ok());
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(w2.scripts[0], "count")) == 1);

    // A Wasm entry point that is not a valid module is refused by check(compile = true).
    ModLoader bad(f.host);
    CYBRYD_CHECK(bad.add(modMemory("builtin:m.badwasm",
                                   Files{{"mod.cybryd.json", R"({"id":"m.badwasm","version":"1","runtimes":["wasm"],
                                          "entryPoints":[{"file":"a.wasm"}]})"},
                                         {"a.wasm", std::string("\0asm\x01\0\0\0\x05", 9)}}))
                     .ok());
    CYBRYD_CHECK(bad.check(true).empty());
    CYBRYD_CHECK(refusedWith(bad, "m.badwasm", ErrorCode::InvalidData));
}
#endif

// --- Mods on disk and cybrydc mod check ----------------------------------------------------------------------------

CYBRYD_TEST(Mod_OnDisk) {
    Host f;
    CYBRYD_REQUIRE(f.ok);
    ModLoader loader(f.host);
    const auto added = loader.addDirectory(CYBRYD_TEST_MODS_DIR "/good");
    CYBRYD_REQUIRE(added.ok());
    CYBRYD_CHECK(added.value() == 2);
    CYBRYD_CHECK(loader.loadAll().ok());
    const std::vector<std::string> order = loader.loaded();
    CYBRYD_REQUIRE(order.size() == 2);
    CYBRYD_CHECK(order[0] == "com.cyngine.test.base" && order[1] == "com.cyngine.test.addon");
    const ModRecord& base = record(loader, "com.cyngine.test.base");
    CYBRYD_CHECK(base.manifest && base.manifest->name == "Base");
    CYBRYD_CHECK(asInt(f.host.scriptHost().invokeExport(base.scripts[0], "count")) == 1);

    // A single mod directory, and a missing one.
    ModLoader single(f.host);
    CYBRYD_CHECK(single.addDirectory(CYBRYD_TEST_MODS_DIR "/good/base").ok());
    CYBRYD_CHECK(single.mods().size() == 1);
    CYBRYD_CHECK(single.addDirectory(CYBRYD_TEST_MODS_DIR "/nope").status().code() == ErrorCode::NotFound);

    // Files on disk: listed recursively; a path outside the mod cannot be read.
    const auto files = modDirectory(CYBRYD_TEST_MODS_DIR "/good/base");
    const auto list = files->list();
    CYBRYD_REQUIRE(list.ok());
    CYBRYD_CHECK(list.value().size() == 2 && list.value()[0] == "mod.cybryd.json" &&
                 list.value()[1] == "scripts/main.luau");
    CYBRYD_CHECK(files->read("../addon/mod.cybryd.json").failed());

    ModLoader bad(f.host);
    const auto badAdded = bad.addDirectory(CYBRYD_TEST_MODS_DIR "/bad");
    CYBRYD_REQUIRE(badAdded.ok());
    CYBRYD_CHECK(badAdded.value() == 1); // "broken" has a malformed manifest
    CYBRYD_CHECK(bad.mods().size() == 2);
    CYBRYD_CHECK(bad.loadAll().failed());
    CYBRYD_CHECK(bad.loaded().empty());
}

CYBRYD_TEST(Mod_CybrydcModCheck) {
    const cybrydc::Configure configure = [](BrydHost& host, NativeBindingMap&) { return configureHost(host); };
    const auto run = [&](std::initializer_list<std::string_view> args, std::string& out, std::string& err) {
        std::ostringstream o;
        std::ostringstream e;
        const std::vector<std::string_view> v(args);
        const int code = cybrydc::run(v, configure, o, e);
        out = o.str();
        err = e.str();
        return code;
    };
    std::string out;
    std::string err;
    CYBRYD_CHECK(run({"mod", "check", CYBRYD_TEST_MODS_DIR "/good"}, out, err) == 0);
    CYBRYD_CHECK(out.find("com.cyngine.test.base 1.2.0  ok  profile Mod") != std::string::npos);
    CYBRYD_CHECK(out.find("load order: com.cyngine.test.base com.cyngine.test.addon") != std::string::npos);

    CYBRYD_CHECK(run({"mod", "check", CYBRYD_TEST_MODS_DIR "/bad"}, out, err) == 1);
    CYBRYD_CHECK(out.find("refused") != std::string::npos);
    CYBRYD_CHECK(err.find("malformed JSON") != std::string::npos);
    CYBRYD_CHECK(err.find("'cy.unknown' is not declared") != std::string::npos);

    // Profiles: requesting Admin is refused unless granted.
    CYBRYD_CHECK(run({"mod", "check", "--default-profile", "Admin", CYBRYD_TEST_MODS_DIR "/good/base"}, out, err) == 0);
    CYBRYD_CHECK(out.find("profile Admin") != std::string::npos);

    CYBRYD_CHECK(run({"mod", "check"}, out, err) == 2);
    CYBRYD_CHECK(run({"mod", "check", CYBRYD_TEST_MODS_DIR "/nope"}, out, err) == 1);
    CYBRYD_CHECK(run({"plugin", "check", CYBRYD_TEST_MODS_DIR "/good/base/mod.cybryd.json"}, out, err) == 1);
    CYBRYD_CHECK(err.find("refused") != std::string::npos);
}

int main() { return cybryd::test::runAll("cybryd_mod_tests"); }
