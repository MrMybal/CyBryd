// CyBryd - tests/ConformanceLuaJIT.cpp
// The conformance suite against the LuaJIT runtime (scripts in tests/conformance/luajit), then LuaJIT-specific
// tests: bytecode, quotas (memory, time, instructions, call depth), the sandbox, FFI tied to the profile, isolation
// between scripts, values, math values, the JIT on for unbudgeted contexts, and Luau beside LuaJIT in one binary.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/luajit/LuaJitRuntime.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifndef CYBRYD_LUAJIT_CONFORMANCE_DIR
#error "CYBRYD_LUAJIT_CONFORMANCE_DIR must name tests/conformance/luajit"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

constexpr std::string_view kNativeProfile = "lj.native"; ///< unlimited: no budget (JIT on), FFI and io allowed
constexpr std::string_view kMemoryOnlyProfile = "lj.memory"; ///< only a memory quota: JIT on, no FFI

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

/// Prints what the runtime reports (useful when a case fails).
class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        ++diagnostics;
        lastLine = d.line;
        lastCode = d.code;
        lastMessage = d.message;
        if (verbose) {
            std::printf("  [diag] %s:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.message.c_str(), d.code.c_str());
        }
    }
    void onLimitExceeded(std::string_view, std::string_view reason) noexcept override {
        ++limits;
        if (verbose) {
            std::printf("  [limit] %.*s\n", static_cast<int>(reason.size()), reason.data());
        }
    }

    bool verbose = true;
    int diagnostics = 0;
    int limits = 0;
    u32 lastLine = 0;
    std::string lastCode;
    std::string lastMessage;
};

struct LuaJitHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    bool ok = false;

    explicit LuaJitHost(const luajit::LuaJitRuntimeOptions& options = {}) {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(luajit::createLuaJitRuntime(options)).ok() && defineProfiles();
        host.scriptHost().setDebugHook(&hook);
    }
    ~LuaJitHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    bool defineProfiles() {
        ApiProfileDesc native{};
        native.name = std::string(kNativeProfile);
        native.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
        native.limits = cysigyr::ScriptLimits::unlimited();
        ApiProfileDesc memory{};
        memory.name = std::string(kMemoryOnlyProfile);
        memory.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
        memory.limits = cysigyr::ScriptLimits::unlimited();
        memory.limits.maxMemoryBytes = 16 * 1024 * 1024;
        memory.limits.allowNativeFfi = false;
        memory.limits.allowFileIo = false;
        return host.defineProfile(std::move(native)).ok() && host.defineProfile(std::move(memory)).ok();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view path, const std::string& source,
                                           cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = kind;
        return host.loadScript(profile, r, luajit::kRuntimeName);
    }

    Result<Variant> invoke(cysigyr::HostScriptHandle h, std::string_view name, std::initializer_list<Variant> args = {}) {
        return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
    }
};

i64 asInt(const Result<Variant>& r) {
    if (r.failed()) {
        return -999999;
    }
    if (auto v = r.value().extract<i64>(); v.ok()) {
        return v.value();
    }
    return -999998;
}

bool asBool(const Result<Variant>& r) {
    if (r.failed()) {
        return false;
    }
    const auto b = r.value().extract<bool>();
    return b.ok() && b.value();
}

} // namespace

CYBRYD_TEST(LuaJit_Conformance) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    const FileLanguage language(luajit::kRuntimeName, luajit::kExtension, CYBRYD_LUAJIT_CONFORMANCE_DIR);
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 0);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

CYBRYD_TEST(LuaJit_Version) {
    CYBRYD_CHECK(luajit::luaJitVersion().starts_with("LuaJIT 2.1."));
}

CYBRYD_TEST(LuaJit_PrecompiledBytecode) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const std::string source = "function main()\n  return Math.add(1, 2)\nend\nfunction fail()\n  error('boom')\nend";
    for (const bool debugInfo : {true, false}) {
        CompileInput input{};
        input.virtualPath = "tests/bytecode.lua";
        input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        input.options.debugInfo = debugInfo;
        const auto compiled = f.host.compile(luajit::kRuntimeName, input);
        CYBRYD_REQUIRE(compiled.ok());
        CYBRYD_REQUIRE(!compiled.value().hasErrors());
        const std::string bytecode(reinterpret_cast<const char*>(compiled.value().artifact.data()),
                                   compiled.value().artifact.size());
        CYBRYD_CHECK(bytecode.starts_with("\x1bLJ"));
        const auto h = f.load(conformance::kFullProfile, "tests/bytecode.lua", bytecode,
                              cysigyr::ScriptSourceKind::PrecompiledBytecode);
        CYBRYD_REQUIRE(h.ok());
        CYBRYD_CHECK(asInt(f.invoke(h.value(), "main")) == 3);
        CYBRYD_CHECK(f.invoke(h.value(), "fail").failed());
        CYBRYD_CHECK(debugInfo ? f.hook.lastLine == 5 : f.hook.lastLine == 0); // stripped: no line information
        // Bytecode is refused where source is expected, and the other way round.
        CYBRYD_CHECK(f.load(conformance::kFullProfile, "tests/bytecode.lua", bytecode).failed());
    }
    CYBRYD_CHECK(f.load(conformance::kFullProfile, "tests/text.lua", source, cysigyr::ScriptSourceKind::PrecompiledBytecode)
                     .failed());

    const std::string broken = "local x = = 1";
    CompileInput input{};
    input.virtualPath = "tests/bytecode.lua";
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(broken.data()), broken.size());
    const auto failed = f.host.compile(luajit::kRuntimeName, input);
    CYBRYD_REQUIRE(failed.ok());
    CYBRYD_REQUIRE(failed.value().hasErrors());
    CYBRYD_CHECK(failed.value().diagnostics[0].line == 1);
    CYBRYD_CHECK(failed.value().diagnostics[0].virtualPath == "tests/bytecode.lua");
    CYBRYD_CHECK(failed.value().diagnostics[0].code == "luajit:syntax");
}

CYBRYD_TEST(LuaJit_BytecodeRefusedWhenDisabled) {
    luajit::LuaJitRuntimeOptions options{};
    options.allowBytecode = false;
    LuaJitHost f(options);
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/raw.lua", std::string("\x1bLJ\x02garbage", 11),
                          cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(h.status().code() == ErrorCode::PermissionDenied);
}

CYBRYD_TEST(LuaJit_MemoryQuota) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    for (const std::string_view profile : {conformance::kSandboxProfile, kMemoryOnlyProfile}) {
        const auto h = f.load(profile, "tests/memory.lua",
                              "function grow() return #string.rep('x', 64 * 1024 * 1024) end\n"
                              "function hoard() local t = {} for i = 1, 1e8 do t[i] = {} end return #t end\n"
                              "function small() return 5 end");
        CYBRYD_REQUIRE(h.ok());
        const int before = f.hook.limits;
        CYBRYD_CHECK(f.invoke(h.value(), "grow").status().code() == ErrorCode::OutOfMemory);
        CYBRYD_CHECK(f.hook.limits == before + 1);
        const auto hoard = f.invoke(h.value(), "hoard").status().code();
        CYBRYD_CHECK(hoard == ErrorCode::OutOfMemory || hoard == ErrorCode::Timeout); // sandbox: whichever comes first
        CYBRYD_CHECK(asInt(f.invoke(h.value(), "small")) == 5); // the VM survives
        CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
    }
    CYBRYD_CHECK(f.host.findRuntime(luajit::kRuntimeName)->stats().allocatedMemoryBytes <= 2 * 16 * 1024 * 1024);
}

CYBRYD_TEST(LuaJit_TimeQuota) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/spin.lua",
                          "function spin() while true do end end\n"
                          "function guarded() local ok = pcall(function() while true do end end) while true do end end\n"
                          "function small() return 7 end");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(f.invoke(h.value(), "spin").status().code() == ErrorCode::Timeout);
    // A script cannot swallow the limit with pcall: the budget stays spent.
    CYBRYD_CHECK(f.invoke(h.value(), "guarded").status().code() == ErrorCode::Timeout);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "small")) == 7);
    const auto stats = f.host.findRuntime(luajit::kRuntimeName)->stats();
    CYBRYD_CHECK(stats.limitViolations >= 2);
}

CYBRYD_TEST(LuaJit_WallClockQuota) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    ApiProfileDesc timed{};
    timed.name = "lj.timed";
    timed.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
    timed.limits = cysigyr::ScriptLimits::unlimited();
    timed.limits.maxExecutionTimeUs = 20'000; // time only: the hook still runs, the JIT is off
    CYBRYD_REQUIRE(f.host.defineProfile(std::move(timed)).ok());
    const auto h = f.load("lj.timed", "tests/clock.lua", "function spin() while true do end end");
    CYBRYD_REQUIRE(h.ok());
    const auto start = std::chrono::steady_clock::now();
    CYBRYD_CHECK(f.invoke(h.value(), "spin").status().code() == ErrorCode::Timeout);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CYBRYD_CHECK(elapsed >= std::chrono::milliseconds(20));
    CYBRYD_CHECK(elapsed < std::chrono::seconds(5));
}

CYBRYD_TEST(LuaJit_CallDepth) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kSandboxProfile, "tests/depth.lua",
                          "local function down(n) if n == 0 then return 0 end return 1 + down(n - 1) end\n"
                          "function shallow() return down(20) end\n"
                          "function deep() return down(1000) end\n"
                          "function guarded() local ok = pcall(down, 1000) return ok end");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20);
    CYBRYD_CHECK(f.invoke(h.value(), "deep").status().code() == ErrorCode::Overflow);
    const auto guarded = f.invoke(h.value(), "guarded");
    CYBRYD_REQUIRE(guarded.ok());
    CYBRYD_CHECK(!guarded.value().extract<bool>().value()); // caught by the script, unlike the time budget
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "shallow")) == 20); // the next call starts afresh
}

CYBRYD_TEST(LuaJit_Sandbox) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const std::string probe =
        "return {\n"
        "  hidden = function()\n"
        "    for _, name in ipairs({'load', 'loadstring', 'loadfile', 'dofile', 'require', 'module', 'package',\n"
        "                           'getfenv', 'setfenv', 'newproxy', 'debug', 'jit', 'gcinfo'}) do\n"
        "      if _G[name] ~= nil then return name end\n"
        "    end\n"
        "    if string.dump ~= nil then return 'string.dump' end\n"
        "    if getmetatable('') ~= 'locked' then return 'string metatable' end\n"
        "    if os.execute ~= nil or os.exit ~= nil or os.getenv ~= nil or os.remove ~= nil then return 'os' end\n"
        "    if pcall(collectgarbage) or pcall(collectgarbage, 'stop') then return 'collectgarbage' end\n"
        "    return ''\n"
        "  end,\n"
        "  libs = function()\n"
        "    assert(string.format('%d', 42) == '42' and ('abc'):upper() == 'ABC')\n"
        "    assert(table.concat({1, 2}, ',') == '1,2' and math.floor(2.5) == 2 and bit.band(6, 3) == 2)\n"
        "    assert(type(os.clock()) == 'number' and type(os.time()) == 'number')\n"
        "    assert(collectgarbage('count') > 0)\n"
        "    local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)\n"
        "    assert(co(1) == 2 and co(5) == 10)\n"
        "    return true\n"
        "  end,\n"
        "  ffi = function() return ffi ~= nil end,\n"
        "  io = function() return io ~= nil end,\n"
        "}\n";
    const auto sandboxed = f.load(conformance::kSandboxProfile, "tests/sandbox.lua", probe);
    CYBRYD_REQUIRE(sandboxed.ok());
    const auto hidden = f.invoke(sandboxed.value(), "hidden");
    CYBRYD_REQUIRE(hidden.ok());
    CYBRYD_CHECK(hidden.value().asStringView().value_or("?") == "");
    if (!hidden.value().asStringView().value_or("?").empty()) {
        std::printf("  visible: %s\n", std::string(hidden.value().asStringView().value_or("?")).c_str());
    }
    CYBRYD_CHECK(asBool(f.invoke(sandboxed.value(), "libs")));
    CYBRYD_CHECK(!asBool(f.invoke(sandboxed.value(), "ffi")));
    CYBRYD_CHECK(!asBool(f.invoke(sandboxed.value(), "io")));

    // A profile whose limits allow native FFI and file I/O gets both libraries.
    const auto native = f.load(kNativeProfile, "tests/native.lua", probe);
    CYBRYD_REQUIRE(native.ok());
    CYBRYD_CHECK(asBool(f.invoke(native.value(), "ffi")));
    CYBRYD_CHECK(asBool(f.invoke(native.value(), "io")));
    CYBRYD_CHECK(asBool(f.invoke(native.value(), "libs")));
}

/// The C library's own argument checks end the process on Windows ("invalid parameter"): what a script gives to
/// strftime, fopen, popen and setvbuf is checked first, in the sandbox and out of it.
CYBRYD_TEST(LuaJit_InvalidCrtArguments) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const std::string script =
        "return {\n"
        "  bad = function()\n"
        "    for _, format in ipairs({'%Q', '%', '100%', '%-d', '%5Y', '%\\0', 'ok %Y %!', '!%Q', '%Ec', '%#c'}) do\n"
        "      if pcall(os.date, format) then return format end\n"
        "      if pcall(os.date, format, 0) then return format end\n"
        "    end\n"
        "    return ''\n"
        "  end,\n"
        "  uncaught = function() return os.date('%Q') end,\n"
        "  good = function()\n"
        "    assert(os.date('!%Y-%m-%d %H:%M:%S', 0) == '1970-01-01 00:00:00')\n"
        "    assert(os.date('!100%% %j|%y', 86400) == '100% 002|70')\n"
        "    assert(os.date('') == '' and #os.date() > 0 and #os.date('%c') > 0)\n"
        "    for c in ('aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ'):gmatch('.') do\n"
        "      assert(type(os.date('[%' .. c .. ']')) == 'string')\n"
        "    end\n"
        "    local t = os.date('!*t', 3600)\n"
        "    assert(t.year == 1970 and t.hour == 1 and t.isdst == false and os.date('*t').year >= 2026)\n"
        "    for _, time in ipairs({-1, -1e18, 1e18, 1e300, -1e300, 0/0, 1/0}) do os.date('!%c', time) end\n"
        "    return true\n"
        "  end,\n"
        "  files = function(name)\n"
        "    for _, mode in ipairs({'', 'Q', 'rw', 'r+x', 'br', 'r,ccs=bogus'}) do\n"
        "      if pcall(io.open, name, mode) then return 'open ' .. mode end\n"
        "    end\n"
        "    for _, mode in ipairs({'', 'Q', 'rw', 'x'}) do\n"
        "      if pcall(io.popen, 'echo hi', mode) then return 'popen ' .. mode end\n"
        "    end\n"
        "    local file = assert(io.open(name, 'w+b'))\n"
        "    for _, size in ipairs({0, 1, -5, 1e18}) do\n"
        "      if pcall(file.setvbuf, file, 'full', size) then return 'setvbuf ' .. size end\n"
        "    end\n"
        "    assert(file:setvbuf('no') and file:setvbuf('full', 4096) and file:setvbuf('line'))\n"
        "    assert(file:write('hello') and file:seek('set', 0) and file:read('*a') == 'hello' and file:close())\n"
        "    assert(io.open(name .. '.missing') == nil and io.open(name, 'rb'):close() and os.remove(name))\n"
        "    return ''\n"
        "  end,\n"
        "}\n";
    for (const std::string_view profile : {conformance::kSandboxProfile, kNativeProfile}) {
        const auto h = f.load(profile, "tests/crt.lua", script);
        CYBRYD_REQUIRE(h.ok());
        const auto bad = f.invoke(h.value(), "bad");
        CYBRYD_REQUIRE(bad.ok());
        CYBRYD_CHECK(bad.value().asStringView().value_or("?") == "");
        CYBRYD_CHECK(f.invoke(h.value(), "uncaught").failed());
        CYBRYD_CHECK(f.hook.lastMessage.find("'%Q'") != std::string::npos);
        CYBRYD_CHECK(asBool(f.invoke(h.value(), "good")));
        if (profile == kNativeProfile) {
            const std::string name =
                (std::filesystem::temp_directory_path() / "cybryd_luajit_crt_arguments.txt").generic_string();
            const auto files = f.invoke(h.value(), "files", {Variant(std::string_view(name))});
            CYBRYD_CHECK(files.ok() && files.value().asStringView().value_or("?") == "");
            if (files.failed() || files.value().asStringView().value_or("?") != "") {
                std::printf("  files: %s\n", files.ok() ? std::string(files.value().asStringView().value_or("?")).c_str()
                                                        : f.hook.lastMessage.c_str());
            }
        }
    }
}

CYBRYD_TEST(LuaJit_FfiFollowsProfile) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const std::string script =
        "function sum()\n"
        "  local arr = ffi.new('int[4]', 1, 2, 3, 4)\n"
        "  local s = 0\n"
        "  for i = 0, 3 do s = s + arr[i] end\n"
        "  return s\n"
        "end\n";
    const auto native = f.load(kNativeProfile, "tests/ffi.lua", script);
    CYBRYD_REQUIRE(native.ok());
    CYBRYD_CHECK(asInt(f.invoke(native.value(), "sum")) == 10);
    for (const std::string_view profile : {conformance::kSandboxProfile, conformance::kFullProfile, kMemoryOnlyProfile}) {
        const auto h = f.load(profile, "tests/ffi.lua", script);
        CYBRYD_REQUIRE(h.ok());
        CYBRYD_CHECK(f.invoke(h.value(), "sum").failed()); // `ffi` is nil there
    }
}

CYBRYD_TEST(LuaJit_ScriptsAreIsolated) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto a = f.load(conformance::kFullProfile, "tests/a.lua",
                          "shared = 1\nfunction get() return shared end\nfunction floor() return math.floor(2.5) end");
    const auto b = f.load(conformance::kFullProfile, "tests/b.lua",
                          "function get() return shared end\n"
                          "function patch() math.floor = nil string.upper = nil end\n"
                          "function patchType() Counter.new = nil end\n"
                          "function patchString() getmetatable('').__index = nil end");
    CYBRYD_REQUIRE(a.ok() && b.ok());
    CYBRYD_CHECK(asInt(f.invoke(a.value(), "get")) == 1);
    const auto fromB = f.invoke(b.value(), "get");
    CYBRYD_REQUIRE(fromB.ok());
    CYBRYD_CHECK(fromB.value().kind() == cysigyr::VariantKind::Void);
    // A script may change its own copy of a library; the others keep theirs.
    CYBRYD_CHECK(f.invoke(b.value(), "patch").ok());
    CYBRYD_CHECK(asInt(f.invoke(a.value(), "floor")) == 2);
    CYBRYD_CHECK(f.invoke(b.value(), "patchType").failed());   // the API types are read-only
    CYBRYD_CHECK(f.invoke(b.value(), "patchString").failed()); // the string metatable is locked
}

CYBRYD_TEST(LuaJit_ValuesAndIdentity) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/values.lua",
                          "return {\n"
                          "  vec = function() return Vec3.new(1, 2, 3) end,\n"
                          "  same = function(a, b) return rawequal(a, b) end,\n"
                          "  text = function(s) return s .. '!' end,\n"
                          "  name = function(c) return tostring(c) end,\n"
                          "  big = function() return 2^53 end,\n"
                          "  half = function() return 0.5 end,\n"
                          "  unbind = function(c)\n"
                          "    local id = c.changed:connect(function() end)\n"
                          "    c.changed:disconnect(id)\n"
                          "  end,\n"
                          "  secret = function(c) return c.secret end,\n"
                          "  locked = function(c) return getmetatable(c) end,\n"
                          "}\n");
    CYBRYD_REQUIRE(h.ok());
    const auto v = f.invoke(h.value(), "vec");
    CYBRYD_REQUIRE(v.ok());
    const auto vec = v.value().tryGet<cysigyr::Vec3f>();
    CYBRYD_REQUIRE(vec.has_value());
    CYBRYD_CHECK(vec->x == 1.0f && vec->y == 2.0f && vec->z == 3.0f);

    Counter c{};
    const Variant arg = Variant::fromPtr(&c);
    CYBRYD_CHECK(asBool(f.invoke(h.value(), "same", {arg, arg}))); // one object, one userdata

    const auto text = f.invoke(h.value(), "text", {Variant(std::string_view("hi"))});
    CYBRYD_REQUIRE(text.ok());
    CYBRYD_CHECK(text.value().asStringView().value_or("") == "hi!");

    const auto name = f.invoke(h.value(), "name", {arg});
    CYBRYD_REQUIRE(name.ok());
    CYBRYD_CHECK(name.value().asStringView().value_or("").starts_with("Counter#"));

    CYBRYD_CHECK(asInt(f.invoke(h.value(), "big")) == (i64{1} << 53));
    const auto half = f.invoke(h.value(), "half");
    CYBRYD_REQUIRE(half.ok());
    CYBRYD_CHECK(half.value().asF64().value_or(0.0) == 0.5);

    CYBRYD_CHECK(f.invoke(h.value(), "unbind", {arg}).ok());
    CYBRYD_CHECK(c.changed.listenerCount() == 0);

    const auto locked = f.invoke(h.value(), "locked", {arg});
    CYBRYD_REQUIRE(locked.ok());
    CYBRYD_CHECK(locked.value().asStringView().value_or("") == "locked");

    f.hook.verbose = false;
    CYBRYD_CHECK(f.invoke(h.value(), "secret", {arg}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.invoke(h.value(), "missing").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
}

CYBRYD_TEST(LuaJit_RuntimeErrorHasLine) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kFullProfile, "tests/error.lua",
                          "function main()\n  error('boom')\nend\n"
                          "function bad(c)\n\n  local r = c:add('x') -- not a tail call: its frame keeps the line\n  return r\nend");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(f.invoke(h.value(), "main").failed());
    CYBRYD_CHECK(f.hook.lastLine == 2);
    CYBRYD_CHECK(f.hook.lastCode == "luajit:runtime");
    CYBRYD_CHECK(f.hook.lastMessage == "boom");
    // An error raised by C++ carries the script's position too.
    Counter c{};
    CYBRYD_CHECK(f.invoke(h.value(), "bad", {Variant::fromPtr(&c)}).failed());
    CYBRYD_CHECK(f.hook.lastLine == 6);
}

CYBRYD_TEST(LuaJit_MathApi) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/math.lua",
                          "local function near(a, b) return math.abs(a - b) < 1e-5 end\n"
                          "return {\n"
                          "  check = function()\n"
                          "    local a, b = Vec2.new(1, 2), Vec2.new(3, 5)\n"
                          "    local s = a + b\n"
                          "    assert(s.x == 4 and s.y == 7)\n"
                          "    assert((b - a) == Vec2.new(2, 3))\n"
                          "    assert((a * 2) == Vec2.new(2, 4) and (2 * a) == Vec2.new(2, 4))\n"
                          "    assert((b / 2).y == 2.5 and (-a).x == -1)\n"
                          "    assert(Vec2.new(3, 4):length() == 5 and a:dot(b) == 13)\n"
                          "    assert(near(Vec2.new(3, 4):normalized().x, 0.6))\n"
                          "    assert(tostring(a) == 'Vec2(1, 2)')\n"
                          "    assert(not pcall(function() a.x = 3 end))\n"
                          "    assert(not pcall(function() return a.z end))\n"
                          "    assert(Vec4.new(1, 2, 3, 4).w == 4 and Vec4.new() == Vec4.new(0, 0, 0, 0))\n"
                          "    local v = Vec3.new(1, 2, 2)\n"
                          "    assert(v:length() == 3 and (v * Vec3.new(2, 2, 2)).z == 4)\n"
                          "    local q = Quat.fromAxisAngle(Vec3.new(0, 0, 1), math.pi / 2)\n"
                          "    local r = q * Vec3.new(1, 0, 0)\n"
                          "    assert(near(r.x, 0) and near(r.y, 1) and near(r.z, 0))\n"
                          "    local qq = q * q:conjugate()\n"
                          "    assert(near(qq.w, 1) and near(qq.z, 0))\n"
                          "    assert(Quat.identity == Quat.new() and near((q * q):rotate(Vec3.new(1, 0, 0)).x, -1))\n"
                          "    local d = DVec3.new(1e15 + 0.5, 0, 0)\n"
                          "    assert(d.x == 1e15 + 0.5 and (d + DVec3.new(0.25, 0, 0)).x == 1e15 + 0.75)\n"
                          "    assert(near(d:toVector().x / 1e15, 1) and DVec3.fromVector(Vec3.new(1, 2, 3)).z == 3)\n"
                          "    assert(Mode.Idle == 0 and Mode.Walk == 1 and Mode.Run == 2)\n"
                          "    assert(not pcall(function() return Mode.Fly end))\n"
                          "    assert(not pcall(function() Mode.Walk = 5 end))\n"
                          "    return true\n"
                          "  end,\n"
                          "  twice = function(v) return v * 2 end,\n"
                          "}\n");
    CYBRYD_REQUIRE(h.ok());
    const auto checked = f.invoke(h.value(), "check");
    CYBRYD_REQUIRE(checked.ok());
    CYBRYD_CHECK(checked.value().extract<bool>().value());

    const auto twice = f.invoke(h.value(), "twice", {Variant(cysigyr::Vec4f{1.0f, 2.0f, 3.0f, 4.0f})});
    CYBRYD_REQUIRE(twice.ok());
    CYBRYD_CHECK((twice.value().tryGet<cysigyr::Vec4f>() == cysigyr::Vec4f{2.0f, 4.0f, 6.0f, 8.0f}));
    const auto far = f.invoke(h.value(), "twice", {Variant(cysigyr::DVec3{1e15 + 0.5, 1.0, 2.0})});
    CYBRYD_REQUIRE(far.ok());
    CYBRYD_CHECK((far.value().tryGet<cysigyr::DVec3>() == cysigyr::DVec3{2e15 + 1.0, 2.0, 4.0}));
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
}

/// A context without budgets runs compiled code: a long numeric loop is several times faster than in a budgeted
/// context (interpreter plus count hook). Times are printed, the check only asks for a clear gap.
CYBRYD_TEST(LuaJit_JitForUnbudgetedContexts) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    ApiProfileDesc budgeted{};
    budgeted.name = "lj.budgeted";
    budgeted.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
    budgeted.limits = cysigyr::ScriptLimits::unlimited();
    budgeted.limits.maxInstructions = 4'000'000'000; // a budget the loop stays under: interpreter + hook
    CYBRYD_REQUIRE(f.host.defineProfile(std::move(budgeted)).ok());
    const std::string script =
        "function run(n)\n"
        "  local x = 0\n"
        "  for i = 1, n do x = x * 0.5 + i end\n"
        "  return math.floor(x)\n"
        "end\n";
    const auto fast = f.load(kNativeProfile, "tests/jit.lua", script);
    const auto slow = f.load("lj.budgeted", "tests/interp.lua", script);
    CYBRYD_REQUIRE(fast.ok() && slow.ok());
    const i64 n = 20'000'000;
    const auto time = [&](cysigyr::HostScriptHandle h, i64& result) {
        const auto start = std::chrono::steady_clock::now();
        result = asInt(f.invoke(h, "run", {Variant(n)}));
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    i64 a = 0;
    i64 b = 0;
    const double jitMs = time(fast.value(), a);
    const double interpMs = time(slow.value(), b);
    std::printf("  %lld iterations: JIT %.1f ms, interpreter + hook %.1f ms\n", static_cast<long long>(n), jitMs,
                interpMs);
    CYBRYD_CHECK(a == b && a >= 0);
    CYBRYD_CHECK(jitMs * 2.0 < interpMs);
}

/// Calls from Lua into C++ (a method through the static binding when one exists, else the dynamic path) and from
/// C++ into Lua, printed per call; checked only for completing.
CYBRYD_TEST(LuaJit_Benchmark) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string script =
        "function calls(c, n)\n"
        "  for i = 1, n do c:add(1) end\n"
        "  return c.value\n"
        "end\n"
        "function noop() return 0 end\n";
    ApiProfileDesc budgeted{};
    budgeted.name = "lj.bench";
    budgeted.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
    budgeted.limits = cysigyr::ScriptLimits::unlimited();
    budgeted.limits.maxInstructions = 4'000'000'000; // interpreter + hook, no time budget (slow builds, sanitizers)
    CYBRYD_REQUIRE(f.host.defineProfile(std::move(budgeted)).ok());
    const auto jit = f.load(kNativeProfile, "tests/bench_jit.lua", script);
    const auto interp = f.load("lj.bench", "tests/bench_interp.lua", script);
    CYBRYD_REQUIRE(jit.ok() && interp.ok());
    const i64 n = 200'000;
    for (const auto& [label, h] : {std::pair{"JIT", jit.value()}, std::pair{"interpreter", interp.value()}}) {
        Counter c{};
        const Variant args[] = {Variant::fromPtr(&c), Variant(n)};
        const auto start = std::chrono::steady_clock::now();
        const auto r = f.host.scriptHost().invokeExport(h, "calls", cysokl::Span<const Variant>(args, 2));
        const double ns =
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / static_cast<double>(n);
        CYBRYD_CHECK(asInt(r) == n);
        std::printf("  Lua to C++ (%s): %.0f ns per call\n", label, ns);
    }
    const int m = 20'000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < m; ++i) {
        (void)f.invoke(jit.value(), "noop");
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / m;
    std::printf("  C++ to Lua: %.0f ns per call\n", ns);
}

CYBRYD_TEST(LuaJit_ContextReleased) {
    LuaJitHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kSandboxProfile, "tests/release.lua",
                          "local kept = Counter.new()\nfunction value() return kept.value end");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "value")) == 0);
    CYBRYD_CHECK(f.host.objects().liveCount() == 1);
    CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0); // collected at unload
}

#if defined(CYBRYD_WITH_LUAU) && CYBRYD_WITH_LUAU
/// Luau and LuaJIT in one binary and one host: both `lua.h` engines link side by side (LuaJIT's C symbols, Luau's
/// C++ ones), both runtimes pass the conformance suite, and one C++ object is seen by scripts of both.
CYBRYD_TEST(LuaJit_CoexistsWithLuau) {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    CYBRYD_REQUIRE(host.initialize(reg).ok());
    CYBRYD_REQUIRE(conformance::installFixtures(host).ok());
    CYBRYD_REQUIRE(registerEnabledRuntimes(host).ok()); // every runtime of this build, LuaJIT and Luau included
    CYBRYD_REQUIRE(host.findRuntime(luau::kRuntimeName) != nullptr);
    CYBRYD_REQUIRE(host.findRuntime(luajit::kRuntimeName) != nullptr);

    const FileLanguage luauLang(luau::kRuntimeName, luau::kExtension, CYBRYD_LUAU_CONFORMANCE_DIR);
    const FileLanguage jitLang(luajit::kRuntimeName, luajit::kExtension, CYBRYD_LUAJIT_CONFORMANCE_DIR);
    const auto luauReport = conformance::runConformance(host, luauLang);
    const auto jitReport = conformance::runConformance(host, jitLang);
    std::printf("%s%s", luauReport.toString().c_str(), jitReport.toString().c_str());
    CYBRYD_CHECK(luauReport.allPassed());
    CYBRYD_CHECK(jitReport.allPassed());

    Counter c{};
    const auto load = [&](std::string_view runtime, std::string_view path, const std::string& source) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        return host.loadScript(conformance::kFullProfile, r, runtime);
    };
    const auto l = load(luau::kRuntimeName, "multi/bump.luau", "function bump(c) return c:add(1) end");
    const auto j = load(luajit::kRuntimeName, "multi/bump.lua", "function bump(c) return c:add(10) end");
    CYBRYD_REQUIRE(l.ok() && j.ok());
    const Variant arg = Variant::fromPtr(&c);
    CYBRYD_CHECK(host.scriptHost().invokeExport(l.value(), "bump", cysokl::Span<const Variant>(&arg, 1)).ok());
    CYBRYD_CHECK(host.scriptHost().invokeExport(j.value(), "bump", cysokl::Span<const Variant>(&arg, 1)).ok());
    CYBRYD_CHECK(c.value == 11);
    CYBRYD_CHECK(host.scriptHost().unloadScript(l.value()).ok());
    CYBRYD_CHECK(host.scriptHost().unloadScript(j.value()).ok());
    host.tick(0.0f);
    CYBRYD_CHECK(host.objects().liveCount() == 0);
    host.shutdown();
}
#endif

int main() { return cybryd::test::runAll("cybryd_conformance_luajit"); }
