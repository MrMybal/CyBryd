// CyBryd - tests/CodegenTests.cpp
// Code generation targets (registry, runtimes' targets, cpp.static output and notes), static binding signatures and
// the registry's checks, and cybrydc driven in process (info, codegen, compile, check, usage errors).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/codegen/Codegen.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/cybrydc/Cybrydc.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace cybryd;

namespace {

struct CodegenHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;

    CodegenHost() {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() && registerEnabledRuntimes(host).ok() &&
             host.registerCodegenTarget(codegen::createCppStaticTarget()).ok();
    }
    ~CodegenHost() { host.shutdown(); }
};

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

const std::string* fileContent(const CodegenOutput& out, std::string_view name) {
    for (const GeneratedFile& f : out.files) {
        if (f.path == name) {
            return &f.content;
        }
    }
    return nullptr;
}

bool anyNote(const CodegenOutput& out, std::string_view part) {
    for (const std::string& n : out.notes) {
        if (contains(n, part)) {
            return true;
        }
    }
    return false;
}

std::filesystem::path scratchDir(std::string_view name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cybryd_codegen_tests" / std::string(name);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

int runTool(std::vector<std::string_view> args, std::string* out = nullptr, std::string* err = nullptr) {
    std::ostringstream o;
    std::ostringstream e;
    const int code = cybrydc::run(args,
                                  [](BrydHost& host, NativeBindingMap& native) {
                                      CY_TRY(conformance::installFixtures(host));
                                      CY_TRY(registerEnabledRuntimes(host));
                                      native = conformance::fixtureNativeMap();
                                      return Status::success();
                                  },
                                  o, e);
    if (out != nullptr) {
        *out = o.str();
    }
    if (err != nullptr) {
        *err = e.str();
    }
    if (code != 0) {
        std::printf("  cybrydc exit %d\n%s%s", code, o.str().c_str(), e.str().c_str());
    }
    return code;
}

} // namespace

CYBRYD_TEST(Codegen_TargetsRegistry) {
    CodegenHost h;
    CYBRYD_REQUIRE(h.ok);
    std::vector<std::string_view> names;
    for (const ICodegenTarget* t : h.host.codegenTargets()) {
        names.push_back(t->name());
    }
    CYBRYD_REQUIRE(!names.empty());
    CYBRYD_CHECK(names.front() == codegen::kCppStaticTarget); // registered targets first, then the runtimes'
    CYBRYD_CHECK(h.host.findCodegenTarget("cpp.static") != nullptr);
    CYBRYD_CHECK(h.host.findCodegenTarget("nope") == nullptr);
#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    CYBRYD_CHECK(h.host.findCodegenTarget(luau::kDefinitionsTarget) != nullptr);
    {
        auto out = h.host.generate(luau::kDefinitionsTarget, conformance::kFullProfile);
        CYBRYD_REQUIRE(out.ok());
        const std::string* text = fileContent(out.value(), "conf.full.d.luau");
        CYBRYD_REQUIRE(text != nullptr);
        CYBRYD_CHECK(contains(*text, "declare extern type Counter"));
    }
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
    {
        auto out = h.host.generate(angelscript::kDeclarationsTarget, conformance::kFullProfile);
        CYBRYD_REQUIRE(out.ok());
        const std::string* text = fileContent(out.value(), "as.predefined");
        CYBRYD_REQUIRE(text != nullptr);
        CYBRYD_CHECK(contains(*text, "class Counter {"));
        CodegenOptions named;
        named.name = "game";
        auto renamed = h.host.generate(angelscript::kDeclarationsTarget, conformance::kFullProfile, named);
        CYBRYD_CHECK(renamed.ok() && fileContent(renamed.value(), "game.as.predefined") != nullptr);
    }
#endif
    CYBRYD_CHECK(h.host.generate("nope", conformance::kFullProfile).status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(h.host.generate("cpp.static", "no.such.profile").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(h.host.registerCodegenTarget(codegen::createCppStaticTarget()).code() == ErrorCode::AlreadyExists);
}

CYBRYD_TEST(Codegen_CppStaticOutput) {
    CodegenHost h;
    CYBRYD_REQUIRE(h.ok);
    const NativeBindingMap native = conformance::fixtureNativeMap();
    CodegenOptions options;
    options.name = "conf_bindings";
    options.native = &native;
    auto out = h.host.generate("cpp.static", conformance::kFullProfile, options);
    CYBRYD_REQUIRE(out.ok());
    const std::string* header = fileContent(out.value(), "conf_bindings.h");
    const std::string* source = fileContent(out.value(), "conf_bindings.cpp");
    CYBRYD_REQUIRE(header != nullptr && source != nullptr);
    CYBRYD_CHECK(contains(*header, "cybryd::Status conf_bindings_register(cybryd::BrydHost& host);"));
    CYBRYD_CHECK(contains(*source, "#include \"cybryd/conformance/Fixtures.h\""));
    CYBRYD_CHECK(contains(*source, "{\"cybryd.conformance.Counter\", \"add\", cybryd::StaticMember::Method"));
    CYBRYD_CHECK(contains(*source, "static_cast<cybryd::conformance::Counter*>(self)->add(cybryd::StaticArg(a[0]), "
                                   "cybryd::StaticArg(a[1]))"));
    CYBRYD_CHECK(contains(*source, "cybryd::conformance::MathFns::lerp("));
    CYBRYD_CHECK(contains(*source, "cybryd::StaticValue::ofI64(1LL)")); // add(amount, times = 1)
    CYBRYD_CHECK(contains(*source, "cybryd::staticAssign(static_cast<cybryd::conformance::Body*>(self)->position, a[0]);"));
    CYBRYD_CHECK(!contains(*source, "\"apply\""));        // callable parameter: dynamic
    CYBRYD_CHECK(!contains(*source, "\"hiddenMethod\"")); // not in the profile
    CYBRYD_CHECK(!contains(*source, "\"tag\""));          // cysokl::Name: dynamic
    CYBRYD_CHECK(anyNote(out.value(), "cybryd.conformance.Counter.apply"));
    CYBRYD_CHECK(anyNote(out.value(), "cybryd.conformance.Body.tag"));

    // One library only.
    CodegenOptions extra = options;
    extra.libraries = {"conf.extra"};
    auto only = h.host.generate("cpp.static", conformance::kFullProfile, extra);
    CYBRYD_REQUIRE(only.ok());
    const std::string* onlySource = fileContent(only.value(), "conf_bindings.cpp");
    CYBRYD_REQUIRE(onlySource != nullptr);
    CYBRYD_CHECK(contains(*onlySource, "\"ping\""));
    CYBRYD_CHECK(!contains(*onlySource, "\"add\""));

    // A type without a C++ name, a member left out on purpose.
    NativeBindingMap partial = native;
    partial.types.erase("cybryd.conformance.Body");
    partial.members["cybryd.conformance.Counter.reset"] = "";
    CodegenOptions partialOptions = options;
    partialOptions.native = &partial;
    auto partialOut = h.host.generate("cpp.static", conformance::kFullProfile, partialOptions);
    CYBRYD_REQUIRE(partialOut.ok());
    CYBRYD_CHECK(!contains(*fileContent(partialOut.value(), "conf_bindings.cpp"), "Body"));
    CYBRYD_CHECK(!contains(*fileContent(partialOut.value(), "conf_bindings.cpp"), "\"reset\""));
    CYBRYD_CHECK(anyNote(partialOut.value(), "no C++ name"));
    CYBRYD_CHECK(anyNote(partialOut.value(), "excluded"));

    // No native map.
    CYBRYD_CHECK(h.host.generate("cpp.static", conformance::kFullProfile).status().code() == ErrorCode::InvalidArgument);

    // writeFiles leaves an unchanged file alone.
    const auto dir = scratchDir("write");
    CYBRYD_REQUIRE(codegen::writeFiles(out.value(), dir).ok());
    const auto stamp = std::filesystem::last_write_time(dir / "conf_bindings.cpp");
    CYBRYD_REQUIRE(codegen::writeFiles(out.value(), dir).ok());
    CYBRYD_CHECK(std::filesystem::last_write_time(dir / "conf_bindings.cpp") == stamp);
}

CYBRYD_TEST(Codegen_SignaturesAndRegistry) {
    CodegenHost h;
    CYBRYD_REQUIRE(h.ok);
    const cysigyr::TypeMeta* counter = h.reg.findType("cybryd.conformance.Counter");
    CYBRYD_REQUIRE(counter != nullptr);
    const cysigyr::MethodMeta* add = counter->findMethod("add");
    const cysigyr::MethodMeta* apply = counter->findMethod("apply");
    const cysigyr::FieldMeta* value = counter->findField("value");
    CYBRYD_REQUIRE(add != nullptr && apply != nullptr && value != nullptr);
    const auto addSig = staticSignatureText(h.reg, *add);
    CYBRYD_REQUIRE(addSig.has_value());
    std::printf("  %s\n", addSig->c_str());
    CYBRYD_CHECK(*addSig == "method cybryd.conformance.Counter.add -> i32 (i32, i32 = cybryd::StaticValue::ofI64(1LL))");
    CYBRYD_CHECK(!staticSignatureText(h.reg, *apply).has_value());
    CYBRYD_CHECK(staticSignatureText(h.reg, *value, StaticMember::Get) == "get cybryd.conformance.Counter.value : i32");
    CYBRYD_CHECK(staticKindOf(h.reg, TypeId::of<conformance::Mode>()) == StaticKind::I32);
    CYBRYD_CHECK(!staticKindOf(h.reg, TypeId::of<cysokl::Name>()).has_value());

    // Registry: malformed, duplicates, idempotent add, revision.
    static const StaticFn noop = [](void*, const StaticValue*, StaticValue*) noexcept { return Status::success(); };
    static const StaticBinding good[] = {
        {"cybryd.conformance.Extra", "ping", StaticMember::Method, 1, StaticKind::I32, nullptr, nullptr, 0, 0, noop}};
    static const StaticBinding other[] = {
        {"cybryd.conformance.Extra", "ping", StaticMember::Method, 2, StaticKind::I32, nullptr, nullptr, 0, 0, noop}};
    static const StaticBinding broken[] = {
        {"cybryd.conformance.Extra", "ping", StaticMember::Get, 1, StaticKind::Void, nullptr, nullptr, 0, 0, noop}};
    StaticBindingRegistry registry;
    const u64 r0 = registry.revision();
    CYBRYD_CHECK(registry.add(broken).code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(registry.add(good).ok());
    const u64 r1 = registry.revision();
    CYBRYD_CHECK(r1 != r0);
    CYBRYD_CHECK(registry.add(good).ok() && registry.revision() == r1);
    CYBRYD_CHECK(registry.add(other).code() == ErrorCode::AlreadyExists);
    CYBRYD_CHECK(registry.find("cybryd.conformance.Extra", "ping", StaticMember::Method) == &good[0]);
    registry.remove(good);
    CYBRYD_CHECK(registry.size() == 0 && registry.revision() != r1);

    // A binding whose signature does not match stays unused and is reported.
    CYBRYD_REQUIRE(h.host.staticBindings().add(good).ok());
    auto surface = h.host.surface(*h.host.contextOf(conformance::kFullProfile));
    CYBRYD_REQUIRE(surface.ok());
    const ExposedType* extra = surface.value()->findType("Extra");
    CYBRYD_REQUIRE(extra != nullptr && !extra->methods.empty());
    CYBRYD_CHECK(extra->methods[0].fast == nullptr);
    CYBRYD_REQUIRE(surface.value()->staticMismatches().size() == 1);
    CYBRYD_CHECK(surface.value()->staticMismatches()[0] == "cybryd.conformance.Extra.ping");
}

CYBRYD_TEST(Codegen_Cybrydc) {
    std::string out;
    std::string err;
    CYBRYD_CHECK(runTool({"info"}, &out) == 0);
    CYBRYD_CHECK(contains(out, "cpp.static") && contains(out, "conf.full"));

    const auto dir = scratchDir("cybrydc");
    const std::string dirText = dir.generic_string();
    CYBRYD_CHECK(runTool({"codegen", "cpp.static", "--profile", "conf.full", "--out", dirText, "--name", "gen"}, &out,
                         &err) == 0);
    CYBRYD_CHECK(std::filesystem::exists(dir / "gen.h") && std::filesystem::exists(dir / "gen.cpp"));
    CYBRYD_CHECK(contains(err, "note:"));

    // Usage errors (2) and failures (1).
    CYBRYD_CHECK(runTool({}) == 2);
    CYBRYD_CHECK(runTool({"frobnicate"}) == 2);
    CYBRYD_CHECK(runTool({"codegen", "cpp.static", "--out", dirText}) == 2);
    CYBRYD_CHECK(runTool({"codegen", "cpp.static", "--profile"}) == 2);
    CYBRYD_CHECK(runTool({"codegen", "nope", "--profile", "conf.full", "--out", dirText}) == 1);
    CYBRYD_CHECK(runTool({"codegen", "cpp.static", "--profile", "nope", "--out", dirText}) == 1);

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
    {
        const std::string good = (dir / "good.luau").generic_string();
        const std::string bad = (dir / "bad.luau").generic_string();
        const std::string artifact = (dir / "out" / "good.luauc").generic_string();
        std::ofstream(good) << "function f() return Math.add(1, 2) end\n";
        std::ofstream(bad) << "function f()\n  return (\nend\n";
        CYBRYD_CHECK(runTool({"compile", "--runtime", "luau", "--profile", "conf.full", "--out", artifact, good}) == 0);
        CYBRYD_CHECK(std::filesystem::exists(artifact) && std::filesystem::file_size(artifact) > 0);
        CYBRYD_CHECK(runTool({"check", "--runtime", "luau", "--profile", "conf.full", good}) == 0);
        CYBRYD_CHECK(runTool({"check", "--runtime", "luau", "--profile", "conf.full", bad}, &out, &err) == 1);
        CYBRYD_CHECK(contains(err, "bad.luau:3") && contains(err, "error"));
        CYBRYD_CHECK(runTool({"compile", "--runtime", "luau", "--profile", "conf.full", good}) == 2); // no --out
        CYBRYD_CHECK(runTool({"check", "--runtime", "nope", "--profile", "conf.full", good}) == 1);
        CYBRYD_CHECK(runTool({"check", "--runtime", "luau", "--profile", "conf.full", "missing.luau"}) == 1);
    }
#endif
#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT
    {
        // AngelScript checks names at compile time: a type outside the profile is an error there.
        const std::string good = (dir / "good.as").generic_string();
        const std::string hidden = (dir / "hidden.as").generic_string();
        std::ofstream(good) << "int f() { return Math::add(1, 2); }\n";
        std::ofstream(hidden) << "int f() {\n  return Extra::ping();\n}\n";
        CYBRYD_CHECK(runTool({"check", "--runtime", "angelscript", "--profile", "conf.full", good}) == 0);
        CYBRYD_CHECK(runTool({"check", "--runtime", "angelscript", "--profile", "conf.sandbox", hidden}, &out, &err) == 1);
        CYBRYD_CHECK(contains(err, "hidden.as:2"));
    }
#endif
}

int main() { return cybryd::test::runAll("cybryd_codegen_tests"); }
