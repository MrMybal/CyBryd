// CyBryd - tests/InteropTests.cpp
// CyBryd::Interop (P11): calls between scripts across runtimes. The acceptance test is Luau calling C# with object
// handles; then the refusals (rights, library, publication, callers, exports, functions, depth), the lifetime of
// the functions handed out, and the other runtimes as callers (LuaJIT, Python) or targets (AngelScript).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/interop/Interop.h"

#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace cybryd;
using conformance::Counter;
using interop::Interop;
using interop::PublishOptions;

namespace {

class RecordingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        diagnostics.push_back(d);
        std::printf("  [diag] %s:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.message.c_str(), d.code.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}

    /// Whether a diagnostic since the last clear() mentions `text`.
    [[nodiscard]] bool mentions(std::string_view text) const {
        for (const cysigyr::ScriptDiagnostic& d : diagnostics) {
            if (d.message.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
    void clear() { diagnostics.clear(); }

    std::vector<cysigyr::ScriptDiagnostic> diagnostics;
};

constexpr std::string_view kNotAllowed = "does not allow interop calls";
constexpr std::string_view kNotPublished = "No such published script or export";
constexpr std::string_view kFunctions = "Functions do not cross interop calls";

/// Every runtime of the build, the fixtures, and these profiles (all with conf.core):
///   game   cy.interop + ProfileRights::Interop     (the callers)
///   other  cy.interop + ProfileRights::Interop     (not among the callers of "inventory")
///   noright cy.interop, no right
///   nolib  ProfileRights::Interop, without cy.interop
struct InteropHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    RecordingHook hook;
    std::unique_ptr<Interop> interop;
    bool ok = false;

    InteropHost() {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() && registerEnabledRuntimes(host).ok();
        if (!ok) {
            return;
        }
        Result<std::unique_ptr<Interop>> created = Interop::create(host, interop::InteropOptions{4});
        ok = created.ok();
        if (!ok) {
            return;
        }
        interop = std::move(created).value();
        ok = define("game", true, true) && define("other", true, true) && define("noright", true, false) &&
             define("nolib", false, true);
        host.scriptHost().setDebugHook(&hook);
    }
    ~InteropHost() {
        host.scriptHost().setDebugHook(nullptr);
        interop.reset(); // before the host
        host.shutdown();
    }

    bool define(std::string name, bool withLibrary, bool withRight) {
        ApiProfileDesc desc;
        desc.name = std::move(name);
        desc.libraries.push_back({"conf.core"});
        if (withLibrary) {
            desc.libraries.push_back({std::string(interop::kLibraryName)});
        }
        desc.limits = cysigyr::ScriptLimits::unlimited();
        desc.rights = withRight ? ProfileRights::Interop : ProfileRights::None;
        return host.defineProfile(std::move(desc)).ok();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view runtime, const std::string& path,
                                           const std::string& source) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        return host.loadScript(profile, r, runtime);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }
};

i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        std::printf("  call failed: %s\n", r.status().message());
        return -1;
    }
    if (auto v = r.value().tryGet<i64>()) {
        return *v;
    }
    if (auto v = r.value().tryGet<i32>()) {
        return *v;
    }
    if (auto v = r.value().tryGet<f64>()) {
        return static_cast<i64>(*v);
    }
    return -1;
}

[[maybe_unused]] std::optional<std::string> readFile(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

std::string asString(const Result<Variant>& r) {
    return r.ok() ? std::string(r.value().asStringView().value_or("")) : std::string("<failed>");
}

/// A Luau script published as "counterlib": the target of most tests below.
constexpr const char* kCounterLib = R"(
function add(c, n) return c:add(n) end
function name() return "counterlib" end
function makeFn() return function() return 1 end end
function secret() return 42 end

local self_ = nil
function bounce(n)
    if self_ == nil then self_ = Interop.find("counterlib", "bounce") end
    if n <= 0 then return 0 end
    return 1 + self_(n - 1)
end
)";

Result<cysigyr::HostScriptHandle> publishCounterLib(InteropHost& f) {
    CY_TRY_ASSIGN(const cysigyr::HostScriptHandle lib, f.load("game", "luau", "interop/counterlib.luau", kCounterLib));
    CY_TRY(f.interop->publish("counterlib", lib, PublishOptions{{"add", "name", "makeFn", "bounce"}, {"game"}}));
    return lib;
}

} // namespace

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU

CYBRYD_TEST(Interop_PublishAndCreate) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_CHECK(Interop::create(f.host).status().code() == ErrorCode::AlreadyExists);
    CYBRYD_CHECK(f.host.libraries().contains("cy.interop"));
    const auto lib = publishCounterLib(f);
    CYBRYD_REQUIRE(lib.ok());
    CYBRYD_CHECK(f.interop->publish("counterlib", lib.value()).code() == ErrorCode::AlreadyExists);
    CYBRYD_CHECK(f.interop->publish("", lib.value()).code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(f.interop->publish("x", cysigyr::HostScriptHandle{}).code() == ErrorCode::InvalidArgument);
    CYBRYD_CHECK(f.interop->published() == std::vector<std::string>{"counterlib"});

    // From C++, as a script of a profile would.
    Counter c;
    const Variant args[] = {Variant::fromPtr(&c), Variant::fromValue<i64>(5)};
    CYBRYD_CHECK(asInt(f.interop->call("game", "counterlib", "add", args)) == 5);
    CYBRYD_CHECK(c.value == 5);
    CYBRYD_CHECK(f.interop->call("noright", "counterlib", "add", args).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.interop->call("other", "counterlib", "add", args).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.interop->call("nobody", "counterlib", "add", args).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.interop->call("game", "counterlib", "secret", {}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.interop->call("game", "ghost", "add", args).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.interop->stats().calls == 1 && f.interop->stats().refused == 5);

    CYBRYD_CHECK(f.interop->unpublish("counterlib"));
    CYBRYD_CHECK(!f.interop->unpublish("counterlib"));
    CYBRYD_CHECK(f.interop->call("game", "counterlib", "add", args).status().code() == ErrorCode::PermissionDenied);
}

CYBRYD_TEST(Interop_LuauCallsLuau) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const auto caller = f.load("game", "luau", "interop/caller.luau", R"(
local add = Interop.find("counterlib", "add")
function run(c) return add(c, 5) end
function owned()
    local c = Counter.new()
    add(c, 3)
    add(c, 4)
    return c.value
end
function name() return Interop.find("counterlib", "name")() end
function has()
    return Interop.has("counterlib", "add") and not Interop.has("counterlib", "secret")
        and not Interop.has("ghost", "add")
end
)");
    CYBRYD_REQUIRE(caller.ok());
    Counter c;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 5);
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 10);
    CYBRYD_CHECK(c.value == 10); // the same C++ object on both sides
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "owned")) == 7);
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "name")) == "counterlib");
    const auto has = f.invoke(caller.value(), "has");
    CYBRYD_CHECK(has.ok() && has.value().tryGet<bool>().value_or(false));
}

CYBRYD_TEST(Interop_RefusedOutsideTheProfile) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const std::string script = R"(
function run() return Interop.find("counterlib", "name")() end
function export(e) return Interop.find("counterlib", e)() end
)";
    // No ProfileRights::Interop.
    const auto noright = f.load("noright", "luau", "interop/noright.luau", script);
    CYBRYD_REQUIRE(noright.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(noright.value(), "run").failed());
    CYBRYD_CHECK(f.hook.mentions(kNotAllowed));

    // The default profile sees every library, cy.interop included, but has no right either.
    const auto byDefault = f.load("default", "luau", "interop/default.luau", script);
    CYBRYD_REQUIRE(byDefault.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(byDefault.value(), "run").failed());
    CYBRYD_CHECK(f.hook.mentions(kNotAllowed));

    // Without the library, Interop does not exist.
    const auto nolib = f.load("nolib", "luau", "interop/nolib.luau", script);
    CYBRYD_REQUIRE(nolib.ok());
    CYBRYD_CHECK(f.invoke(nolib.value(), "run").failed());

    // A profile with the right, but not among the callers of counterlib.
    const auto other = f.load("other", "luau", "interop/other.luau", script);
    CYBRYD_REQUIRE(other.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(other.value(), "run").failed());
    CYBRYD_CHECK(f.hook.mentions(kNotPublished));

    // An export that is not published, and one that does not exist: the same error.
    const auto game = f.load("game", "luau", "interop/game.luau", script);
    CYBRYD_REQUIRE(game.ok());
    CYBRYD_CHECK(asString(f.invoke(game.value(), "export", {Variant::fromOwnedString("name")})) == "counterlib");
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(game.value(), "export", {Variant::fromOwnedString("secret")}).failed());
    CYBRYD_CHECK(f.invoke(game.value(), "export", {Variant::fromOwnedString("nothing")}).failed());
    CYBRYD_CHECK(f.hook.mentions(kNotPublished));
}

CYBRYD_TEST(Interop_FunctionsDoNotCross) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const auto caller = f.load("game", "luau", "interop/functions.luau", R"(
function giveFunction(c) return Interop.find("counterlib", "add")(function() end, 1) end
function takeFunction() return Interop.find("counterlib", "makeFn")() end
)");
    CYBRYD_REQUIRE(caller.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(caller.value(), "giveFunction").failed());
    CYBRYD_CHECK(f.hook.mentions(kFunctions));
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(caller.value(), "takeFunction").failed());
    CYBRYD_CHECK(f.hook.mentions(kFunctions));
}

CYBRYD_TEST(Interop_NestedCallsAndDepth) {
    InteropHost f; // maxDepth = 4
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const Variant three[] = {Variant::fromValue<i64>(3)};
    CYBRYD_CHECK(asInt(f.interop->call("game", "counterlib", "bounce", three)) == 3); // a script calling itself
    f.hook.clear();
    const Variant ten[] = {Variant::fromValue<i64>(10)};
    CYBRYD_CHECK(f.interop->call("game", "counterlib", "bounce", ten).failed());
    CYBRYD_CHECK(f.hook.mentions("nested too deeply"));
    CYBRYD_CHECK(asInt(f.interop->call("game", "counterlib", "bounce", three)) == 3); // the depth came back to 0
}

CYBRYD_TEST(Interop_FunctionsFollowThePublication) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto lib = publishCounterLib(f);
    CYBRYD_REQUIRE(lib.ok());
    const auto caller = f.load("game", "luau", "interop/kept.luau", R"(
local name = Interop.find("counterlib", "name")
function call() return name() end
)");
    CYBRYD_REQUIRE(caller.ok());
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "call")) == "counterlib");
    CYBRYD_CHECK(f.interop->unpublish("counterlib"));
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(caller.value(), "call").failed()); // the function found before stops working
    CYBRYD_CHECK(f.hook.mentions(kNotPublished));
    CYBRYD_CHECK(f.interop->publish("counterlib", lib.value(), PublishOptions{{"name"}, {}}).ok());
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "call")) == "counterlib"); // and works again once republished

    f.interop.reset(); // the Interop goes away: its functions fail cleanly
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(caller.value(), "call").failed());
    CYBRYD_CHECK(f.hook.mentions("Interop was destroyed"));
}

#if defined(CYBRYD_WITH_CSHARP) && CYBRYD_WITH_CSHARP

// The P11 acceptance test: Luau calls C# with object handles, and is refused outside its profile.
CYBRYD_TEST(Interop_LuauCallsCSharp) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    // The assembly cybrydc compiled when there is one (Android loads assemblies only), else the source.
    std::optional<std::string> image;
#if defined(CYBRYD_INTEROP_CSHARP_ASSEMBLY)
    image = readFile(CYBRYD_INTEROP_CSHARP_ASSEMBLY);
#endif
    if (!image.has_value()) {
        image = readFile(CYBRYD_INTEROP_CSHARP_SOURCE);
    }
    CYBRYD_REQUIRE(image.has_value());
    const auto inventory = f.load("game", "csharp", "interop/Inventory.cs", *image);
    CYBRYD_REQUIRE(inventory.ok());
    CYBRYD_REQUIRE(f.interop->publish("inventory", inventory.value(),
                                      PublishOptions{{"addItem", "greet", "keep", "useKept"}, {"game"}}).ok());
    const std::string luau = R"(
local addItem = Interop.find("inventory", "addItem")
function run(c) return addItem(c, 5) end
function hello() return Interop.find("inventory", "greet")("Luau") end
function owned()
    local c = Counter.new()
    addItem(c, 3)
    return addItem(c, 4) + c.value
end
function keep(c) return Interop.find("inventory", "keep")(c) end
function useKept() return Interop.find("inventory", "useKept")() end
function secret() return Interop.find("inventory", "secret")() end
)";
    const auto caller = f.load("game", "luau", "interop/shop.luau", luau);
    CYBRYD_REQUIRE(caller.ok());

    Counter c;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 5);
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 10);
    CYBRYD_CHECK(c.value == 10); // C# changed the C++ object Luau handed it
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "hello")) == "hello Luau from C#");
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "owned")) == 14); // a Luau-owned object, used from C#

    // C# keeps the handle; once the C++ object is gone, its handle is dead, never dangling.
    Counter kept;
    kept.value = 33;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "keep", {Variant::fromPtr(&kept)})) == 1);
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "useKept")) == 33);
    f.host.objects().onObjectDestroying(&kept);
    CYBRYD_CHECK(f.invoke(caller.value(), "useKept").failed());

    // Refused: an export that is not published, and a profile without the right.
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(caller.value(), "secret").failed());
    CYBRYD_CHECK(f.hook.mentions(kNotPublished));
    const auto outsider = f.load("noright", "luau", "interop/outsider.luau",
                                 "function run(c) return Interop.find(\"inventory\", \"addItem\")(c, 1) end");
    CYBRYD_REQUIRE(outsider.ok());
    f.hook.clear();
    CYBRYD_CHECK(f.invoke(outsider.value(), "run", {Variant::fromPtr(&c)}).failed());
    CYBRYD_CHECK(f.hook.mentions(kNotAllowed));
    CYBRYD_CHECK(c.value == 10);
}

#endif // CYBRYD_WITH_CSHARP

#if defined(CYBRYD_WITH_ANGELSCRIPT) && CYBRYD_WITH_ANGELSCRIPT

CYBRYD_TEST(Interop_LuauCallsAngelScript) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto target = f.load("game", "angelscript", "interop/target.as", R"(
int add(Counter@ c, int n) { return c.add(n); }
string greet(const string &in who) { return "hello " + who + " from AngelScript"; }
)");
    CYBRYD_REQUIRE(target.ok());
    CYBRYD_REQUIRE(f.interop->publish("as", target.value()).ok());
    const auto caller = f.load("game", "luau", "interop/as_caller.luau", R"(
function run(c) return Interop.find("as", "add")(c, 6) end
function hello() return Interop.find("as", "greet")("Luau") end
)");
    CYBRYD_REQUIRE(caller.ok());
    Counter c;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 6);
    CYBRYD_CHECK(c.value == 6);
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "hello")) == "hello Luau from AngelScript");
}

#endif // CYBRYD_WITH_ANGELSCRIPT

#if defined(CYBRYD_WITH_LUAJIT) && CYBRYD_WITH_LUAJIT

CYBRYD_TEST(Interop_LuaJitCallsLuau) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const auto caller = f.load("game", "luajit", "interop/caller.lua", R"(
local add = Interop.find("counterlib", "add")
function run(c) return add(c, 8) end
)");
    CYBRYD_REQUIRE(caller.ok());
    Counter c;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 8);
    CYBRYD_CHECK(c.value == 8);
}

#endif // CYBRYD_WITH_LUAJIT

#if defined(CYBRYD_WITH_PYTHON) && CYBRYD_WITH_PYTHON

CYBRYD_TEST(Interop_PythonCallsLuau) {
    InteropHost f;
    CYBRYD_REQUIRE(f.ok);
    CYBRYD_REQUIRE(publishCounterLib(f).ok());
    const auto caller = f.load("game", "python", "interop/caller.py", R"(
import cyngine

add = cyngine.Interop.find("counterlib", "add")

def run(c):
    return add(c, 9)

def refused():
    try:
        cyngine.Interop.find("counterlib", "secret")
    except (cyngine.Error, cyngine.AccessError) as e:
        return str(e)
    return "not refused"
)");
    CYBRYD_REQUIRE(caller.ok());
    Counter c;
    CYBRYD_CHECK(asInt(f.invoke(caller.value(), "run", {Variant::fromPtr(&c)})) == 9);
    CYBRYD_CHECK(c.value == 9);
    CYBRYD_CHECK(asString(f.invoke(caller.value(), "refused")).find(kNotPublished) != std::string::npos);
}

#endif // CYBRYD_WITH_PYTHON

#endif // CYBRYD_WITH_LUAU

int main() { return cybryd::test::runAll("cybryd_interop_tests"); }
