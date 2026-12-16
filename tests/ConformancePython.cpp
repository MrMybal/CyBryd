// CyBryd - tests/ConformancePython.cpp
// The conformance suite against the Python runtime (scripts in tests/conformance/python), then Python-specific
// tests: .pyc, diagnostics, keyword arguments, isolation between scripts, object identity, enums, C++ functions,
// the standard library, the editor profile, the API outside calls (Python threads), the stubs, the mod refusal.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Conformance.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/python/PythonRuntime.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifndef CYBRYD_PYTHON_CONFORMANCE_DIR
#error "CYBRYD_PYTHON_CONFORMANCE_DIR must name tests/conformance/python"
#endif

using namespace cybryd;
using conformance::Counter;

namespace {

constexpr std::string_view kEditorProfile = "py.editor";

class FileLanguage final : public conformance::IConformanceLanguage {
public:
    explicit FileLanguage(std::string dir) : dir_(std::move(dir)) {}
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return python::kRuntimeName; }
    [[nodiscard]] std::string_view extension() const noexcept override { return python::kExtension; }
    [[nodiscard]] std::optional<std::string> source(std::string_view caseId) const override {
        std::ifstream file(dir_ + "/" + std::string(caseId) + std::string(python::kExtension), std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

private:
    std::string dir_;
};

class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        ++diagnostics;
        if (d.severity == cysigyr::ScriptDiagnosticSeverity::Warning) {
            ++warnings;
        }
        lastLine = d.line;
        lastCode = d.code;
        lastMessage = d.message;
        if (verbose) {
            std::printf("  [diag] %s:%u: %s (%s)\n", d.virtualPath.c_str(), d.line, d.message.c_str(), d.code.c_str());
        }
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}

    bool verbose = true;
    int diagnostics = 0;
    int warnings = 0;
    u32 lastLine = 0;
    std::string lastCode;
    std::string lastMessage;
};

struct PythonHost {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    bool ok = false;

    PythonHost() {
        ok = host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(python::createPythonRuntime()).ok() &&
             host.defineProfile(python::editorProfile(std::string(kEditorProfile))).ok();
        host.scriptHost().setDebugHook(&hook);
    }
    ~PythonHost() {
        host.scriptHost().setDebugHook(nullptr);
        host.shutdown();
    }

    Result<cysigyr::HostScriptHandle> load(std::string_view profile, std::string_view path, const std::string& source,
                                           cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
        cysigyr::ScriptLoadRequest r{};
        r.virtualPath = path;
        r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
        r.kind = kind;
        return host.loadScript(profile, r, python::kRuntimeName);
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

std::string asText(const Result<Variant>& r) {
    return r.ok() ? std::string(r.value().asStringView().value_or("<not a string>")) : std::string("<failed>");
}

CompileInput input(std::string_view path, const std::string& source) {
    CompileInput in{};
    in.virtualPath = path;
    in.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    return in;
}

} // namespace

CYBRYD_TEST(Python_Conformance) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const FileLanguage language(CYBRYD_PYTHON_CONFORMANCE_DIR);
    const conformance::ConformanceReport report = conformance::runConformance(f.host, language);
    std::printf("%s", report.toString().c_str());
    CYBRYD_CHECK(report.allPassed());
    // context_limits only: Python enforces no quota.
    CYBRYD_CHECK(report.count(conformance::CaseOutcome::Skipped) == 1);
    f.host.tick(0.0f);
    CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    CYBRYD_CHECK(f.host.objects().pendingDestroyCount() == 0);
}

CYBRYD_TEST(Python_Version) {
    const std::string version = python::pythonVersion();
    std::printf("  CPython %s\n", version.c_str());
    CYBRYD_CHECK(version.starts_with("3."));
}

CYBRYD_TEST(Python_Pyc) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const std::string source = "import cyngine\n\ndef main():\n    return cyngine.Math.add(1, 2)\n\n"
                               "def fail():\n    raise ValueError('boom')\n";
    const auto compiled = f.host.compile(python::kRuntimeName, input("tests/pyc.py", source));
    CYBRYD_REQUIRE(compiled.ok());
    CYBRYD_REQUIRE(!compiled.value().hasErrors());
    const std::string pyc(reinterpret_cast<const char*>(compiled.value().artifact.data()),
                          compiled.value().artifact.size());
    CYBRYD_CHECK(pyc.size() > 16 && pyc[2] == '\r' && pyc[3] == '\n'); // CPython's magic number
    const auto h = f.load(conformance::kFullProfile, "tests/pyc.py", pyc, cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "main")) == 3);
    CYBRYD_CHECK(f.invoke(h.value(), "fail").failed());
    CYBRYD_CHECK(f.hook.lastLine == 7); // line numbers survive in the .pyc
    // Another CPython's magic number: refused with a diagnostic.
    std::string other = pyc;
    other[0] = static_cast<char>(other[0] ^ 0x5a);
    const auto refused = f.load(conformance::kFullProfile, "tests/other.py", other,
                                cysigyr::ScriptSourceKind::PrecompiledBytecode);
    CYBRYD_CHECK(refused.status().code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(f.hook.lastCode == "python:bytecode");

    const auto broken = f.host.compile(python::kRuntimeName, input("tests/broken.py", "x = 1\ny = = 2\n"));
    CYBRYD_REQUIRE(broken.ok());
    CYBRYD_REQUIRE(broken.value().hasErrors());
    CYBRYD_CHECK(broken.value().diagnostics[0].line == 2);
    CYBRYD_CHECK(broken.value().diagnostics[0].virtualPath == "tests/broken.py");
    CYBRYD_CHECK(broken.value().diagnostics[0].code == "python:syntax");
}

CYBRYD_TEST(Python_RuntimeErrors) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kFullProfile, "tests/errors.py",
                          "import sys\n"
                          "import cyngine\n"
                          "\n"
                          "def helper():\n"
                          "    return 1 / 0\n"
                          "\n"
                          "def divide():\n"
                          "    return helper()\n"
                          "\n"
                          "def leave():\n"
                          "    sys.exit(3)\n"
                          "\n"
                          "def hidden(c):\n"
                          "    return c.secret\n"
                          "\n"
                          "def caught(c):\n"
                          "    try:\n"
                          "        return c.secret\n"
                          "    except cyngine.AccessError as e:\n"
                          "        return e.code\n"
                          "\n"
                          "def bad_result():\n"
                          "    return [1, 2]\n");
    CYBRYD_REQUIRE(h.ok());
    const auto divided = f.invoke(h.value(), "divide");
    CYBRYD_CHECK(divided.status().code() == ErrorCode::Internal);
    CYBRYD_CHECK(f.hook.lastLine == 5 && f.hook.lastCode == "python:runtime");
    CYBRYD_CHECK(f.hook.lastMessage.starts_with("ZeroDivisionError"));
    CYBRYD_CHECK(f.hook.lastMessage.find("Traceback") != std::string::npos);
    // sys.exit in a script is an error of the call, never the end of the process.
    CYBRYD_CHECK(f.invoke(h.value(), "leave").failed());
    CYBRYD_CHECK(f.hook.lastMessage.starts_with("SystemExit"));
    Counter c{};
    // The C++ status behind a script error reaches the host.
    CYBRYD_CHECK(f.invoke(h.value(), "hidden", {Variant::fromPtr(&c)}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(asText(f.invoke(h.value(), "caught", {Variant::fromPtr(&c)})) == "permission_denied");
    CYBRYD_CHECK(f.invoke(h.value(), "bad_result").failed());
    CYBRYD_CHECK(f.invoke(h.value(), "missing").status().code() == ErrorCode::NotFound);
    CYBRYD_CHECK(f.load(conformance::kFullProfile, "tests/raises.py", "raise RuntimeError('at load')\n").failed());
    CYBRYD_CHECK(f.hook.lastLine == 1);
}

CYBRYD_TEST(Python_KeywordArguments) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kFullProfile, "tests/kwargs.py",
                          "import cyngine\n"
                          "\n"
                          "def named(c):\n"
                          "    c.add(2, times=3)\n"
                          "    return c.add(amount=1)\n"
                          "\n"
                          "def statics():\n"
                          "    return cyngine.Math.add(b=2, a=40)\n"
                          "\n"
                          "def wrong(c):\n"
                          "    return c.add(2, count=3)\n"
                          "\n"
                          "def twice(c):\n"
                          "    return c.add(2, amount=3)\n"
                          "\n"
                          "def through_type(c):\n"
                          "    return cyngine.Counter.add(c, 4)\n");
    CYBRYD_REQUIRE(h.ok());
    Counter c{};
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "named", {Variant::fromPtr(&c)})) == 7);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "statics")) == 42);
    CYBRYD_CHECK(f.invoke(h.value(), "wrong", {Variant::fromPtr(&c)}).failed());
    CYBRYD_CHECK(f.hook.lastMessage.find("unexpected keyword argument 'count'") != std::string::npos);
    CYBRYD_CHECK(f.invoke(h.value(), "twice", {Variant::fromPtr(&c)}).failed());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "through_type", {Variant::fromPtr(&c)})) == 11);
}

CYBRYD_TEST(Python_ScriptsAreIsolated) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto a = f.load(conformance::kFullProfile, "tests/a.py", "shared = 1\n\ndef get():\n    return shared\n");
    const auto b = f.load(conformance::kFullProfile, "tests/b.py",
                          "shared = 2\n\ndef get():\n    return shared\n\ndef name():\n    return __name__\n");
    CYBRYD_REQUIRE(a.ok() && b.ok());
    CYBRYD_CHECK(asInt(f.invoke(a.value(), "get")) == 1);
    CYBRYD_CHECK(asInt(f.invoke(b.value(), "get")) == 2);
    CYBRYD_CHECK(asText(f.invoke(b.value(), "name")) == "b");
}

CYBRYD_TEST(Python_ObjectsAndEnums) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/objects.py",
                          "import copy\n"
                          "import cyngine\n"
                          "\n"
                          "def same(a, b):\n"
                          "    return a is b and copy.deepcopy([a])[0] is a\n"
                          "\n"
                          "def describe(c):\n"
                          "    return repr(c)\n"
                          "\n"
                          "def members(c):\n"
                          "    return ','.join(dir(c))\n"
                          "\n"
                          "def mode_name(b):\n"
                          "    return b.mode.name\n"
                          "\n"
                          "def names():\n"
                          "    return ','.join(n for n in dir(cyngine) if n in ('Counter', 'Mode', 'Vec3'))\n"
                          "\n"
                          "def has_secret(c):\n"
                          "    return hasattr(c, 'secret')\n"
                          "\n"
                          "def math():\n"
                          "    v = cyngine.Vec3(1, 2, 2)\n"
                          "    q = cyngine.Quat.from_axis_angle(cyngine.Vec3(0, 0, 1), 3.141592653589793 / 2)\n"
                          "    r = q * cyngine.Vec3(1, 0, 0)\n"
                          "    return v.length() + (v * 2).x + round(r.y, 6) + cyngine.DVec3(1, 2, 3).to_vector().z\n");
    CYBRYD_REQUIRE(h.ok());
    Counter c{};
    const Variant arg = Variant::fromPtr(&c);
    CYBRYD_CHECK(f.invoke(h.value(), "same", {arg, arg}).value().asBool().value_or(false));
    CYBRYD_CHECK(asText(f.invoke(h.value(), "describe", {arg})).starts_with("<Counter #"));
    CYBRYD_CHECK(asText(f.invoke(h.value(), "members", {arg})) ==
                 "add,adminReset,apply,changed,check,fire,id,reset,store,take,value");
    conformance::Body b{};
    b.mode = conformance::Mode::Walk;
    CYBRYD_CHECK(asText(f.invoke(h.value(), "mode_name", {Variant::fromPtr(&b)})) == "Walk");
    CYBRYD_CHECK(asText(f.invoke(h.value(), "names")) == "Counter,Mode,Vec3");
    CYBRYD_CHECK(!f.invoke(h.value(), "has_secret", {arg}).value().asBool().value_or(true));
    const auto m = f.invoke(h.value(), "math");
    CYBRYD_CHECK(m.ok() && m.value().asF64().value_or(0.0) == 3.0 + 2.0 + 1.0 + 3.0);
}

namespace {
Result<Variant> doubleIt(void*, cysokl::Span<const Variant> args) noexcept {
    return Variant(args.size() == 1 ? args[0].asI64().value_or(0) * 2 : i64{-1});
}
void noDestroy(void*) noexcept {}
std::string_view describeDouble(const void*) noexcept { return "doubleIt"; }
constexpr cysigyr::ScriptCallableOps kDoubleOps{&doubleIt, &noDestroy, &describeDouble};
} // namespace

CYBRYD_TEST(Python_NativeFunctions) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(conformance::kFullProfile, "tests/native.py",
                          "def call(fn):\n"
                          "    return fn(21)\n"
                          "\n"
                          "def back(fn):\n"
                          "    return fn\n");
    CYBRYD_REQUIRE(h.ok());
    auto callable = cysigyr::ScriptCallable::create(kDoubleOps, nullptr);
    CYBRYD_REQUIRE(callable.ok());
    const Variant fn(callable.value());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "call", {fn})) == 42);
    // A C++ function that went through Python comes back as itself.
    const auto back = f.invoke(h.value(), "back", {fn});
    CYBRYD_REQUIRE(back.ok());
    const auto same = back.value().tryGet<cysigyr::ScriptCallable>();
    CYBRYD_CHECK(same && same->describe() == "doubleIt");
}

CYBRYD_TEST(Python_StandardLibrary) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kEditorProfile, "tests/stdlib.py",
                          "import json, re, pathlib, statistics, tempfile\n"
                          "\n"
                          "def run():\n"
                          "    with tempfile.TemporaryDirectory() as d:\n"
                          "        p = pathlib.Path(d) / 'data.json'\n"
                          "        p.write_text(json.dumps({'values': [1, 2, 3, 6]}))\n"
                          "        values = json.loads(p.read_text())['values']\n"
                          "    return int(statistics.mean(values)) + len(re.findall(r'\\d', 'a1b2'))\n");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "run")) == 5);
}

CYBRYD_TEST(Python_EditorProfile) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const std::string source = "import cyngine\n\ndef reset(c):\n    c.adminReset()\n\n"
                               "def profile():\n    return cyngine.profile()\n\n"
                               "def untagged():\n    return cyngine.Untagged().x\n";
    // Editor: every library (types without one too), the EditorCallable methods, no limits (no warning).
    const int warnings = f.hook.warnings;
    const auto editor = f.load(kEditorProfile, "tests/editor.py", source);
    CYBRYD_REQUIRE(editor.ok());
    CYBRYD_CHECK(f.hook.warnings == warnings);
    Counter c{};
    c.value = 9;
    CYBRYD_CHECK(f.invoke(editor.value(), "reset", {Variant::fromPtr(&c)}).ok());
    CYBRYD_CHECK(c.value == 0);
    CYBRYD_CHECK(asText(f.invoke(editor.value(), "profile")) == kEditorProfile);
    CYBRYD_CHECK(asInt(f.invoke(editor.value(), "untagged")) == 3);
    // A gameplay profile: no editor methods, and a warning that its limits are not enforced.
    const auto sandbox = f.load(conformance::kSandboxProfile, "tests/sandbox.py", source);
    CYBRYD_REQUIRE(sandbox.ok());
    CYBRYD_CHECK(f.hook.warnings == warnings + 1 && f.hook.lastCode == "python:limits");
    CYBRYD_CHECK(f.invoke(sandbox.value(), "reset", {Variant::fromPtr(&c)}).status().code() == ErrorCode::PermissionDenied);
    CYBRYD_CHECK(f.invoke(sandbox.value(), "untagged").failed());
}

CYBRYD_TEST(Python_ApiOnlyDuringCalls) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    // A Python thread is not a call from CyBryd: it may run, but not reach the C++ API.
    const auto h = f.load(kEditorProfile, "tests/threads.py",
                          "import threading\n"
                          "import cyngine\n"
                          "\n"
                          "def run():\n"
                          "    out = []\n"
                          "    def worker():\n"
                          "        try:\n"
                          "            out.append(cyngine.profile())\n"
                          "        except cyngine.Error as e:\n"
                          "            out.append(e.code)\n"
                          "    t = threading.Thread(target=worker)\n"
                          "    t.start()\n"
                          "    t.join()\n"
                          "    return out[0] + '/' + cyngine.profile()\n");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asText(f.invoke(h.value(), "run")) == "invalid_state/" + std::string(kEditorProfile));
}

CYBRYD_TEST(Python_HotReloadKeepsOldVersionOnError) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    f.hook.verbose = false;
    const auto h = f.load(conformance::kFullProfile, "tests/reload.py", "def version():\n    return 1\n");
    CYBRYD_REQUIRE(h.ok());
    const std::string broken = "def version(:\n    return 2\n";
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = "tests/reload.py";
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(broken.data()), broken.size());
    r.context = f.host.contextOf(conformance::kFullProfile).value();
    CYBRYD_CHECK(f.host.scriptHost().hotReloadScript(h.value(), r).code() == ErrorCode::InvalidData);
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "version")) == 1);
}

CYBRYD_TEST(Python_Stubs) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto out = f.host.generate("python.stubs", conformance::kFullProfile);
    CYBRYD_REQUIRE(out.ok());
    CYBRYD_REQUIRE(out.value().files.size() == 1);
    const std::string& stub = out.value().files[0].content;
    CYBRYD_CHECK(out.value().files[0].path == "cyngine.pyi");
    for (const char* expected : {"class Mode(IntEnum):\n    Idle = 0\n    Walk = 1\n    Run = 2\n",
                                 "class Counter(Object):\n    def __init__(self) -> None: ...\n",
                                 "    value: int\n", "    @property\n    def id(self) -> int: ...\n",
                                 "    def add(self, amount: int, times: int = ...) -> int: ...\n",
                                 "    def apply(self, fn: Callable[..., Any]) -> int: ...\n", "    changed: Signal\n",
                                 "    def adminReset(self) -> None: ...\n", "class DerivedCounter(Counter):\n",
                                 "class Math:\n    @staticmethod\n    def add(a: int, b: int) -> int: ...\n",
                                 "    position: Vec3\n", "    world: DVec3\n", "    mode: Mode\n", "    tag: str\n"}) {
        if (stub.find(expected) == std::string::npos) {
            std::printf("  missing from cyngine.pyi:\n%s\n", expected);
            CYBRYD_CHECK(false);
        }
    }
    CYBRYD_CHECK(stub.find("hiddenMethod") == std::string::npos && stub.find("secret") == std::string::npos);
    // A stub is Python: it compiles.
    const auto compiled = f.host.compile(python::kRuntimeName, input("cyngine.pyi", stub));
    CYBRYD_REQUIRE(compiled.ok());
    CYBRYD_CHECK(!compiled.value().hasErrors());
}

CYBRYD_TEST(Python_SeveralHostsOneInterpreter) {
    // CPython lives for the process; each host's runtime has its own objects and scripts.
    for (int i = 0; i < 3; ++i) {
        PythonHost f;
        CYBRYD_REQUIRE(f.ok);
        const auto h = f.load(conformance::kFullProfile, "tests/again.py",
                              "import cyngine\n\nkept = []\n\ndef make():\n    kept.append(cyngine.Counter())\n"
                              "    return len(kept)\n");
        CYBRYD_REQUIRE(h.ok());
        CYBRYD_CHECK(asInt(f.invoke(h.value(), "make")) == 1);
        CYBRYD_CHECK(f.host.objects().liveCount() == 1);
        CYBRYD_CHECK(f.host.scriptHost().unloadScript(h.value()).ok());
        f.host.tick(0.0f);
        CYBRYD_CHECK(f.host.objects().liveCount() == 0);
    }
}

// CPython is started with its isolated configuration: it reads no PYTHON* variable and no site-packages of the user.
CYBRYD_TEST(Python_IsolatedConfig) {
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kEditorProfile, "tests/flags.py",
                          "import sys\n\ndef flags():\n"
                          "    return sys.flags.ignore_environment * 10 + sys.flags.no_user_site\n");
    CYBRYD_REQUIRE(h.ok());
    CYBRYD_CHECK(asInt(f.invoke(h.value(), "flags")) == 11);
}

namespace {

/// Cases that start CPython themselves run in a process of their own (CPython starts once per process): their own
/// ctest test, with CYBRYD_TEST_FILTER naming them. Elsewhere they are skipped.
bool ownProcess(std::string_view name) {
    if (cybryd::test::testFilter() == name) {
        return true;
    }
    std::printf("  skipped: runs in a process of its own\n");
    return false;
}

void setEnvironment(const char* name, const std::string& value) {
#if defined(_WIN32)
    (void)_putenv_s(name, value.c_str());
#else
    (void)setenv(name, value.c_str(), 1); // NOLINT(concurrency-mt-unsafe): before CPython and any other thread
#endif
}

} // namespace

// PYTHONPATH of the machine does not reach the embedded interpreter.
CYBRYD_TEST(Python_IgnoresPythonPath) {
    if (!ownProcess("Python_IgnoresPythonPath")) {
        return;
    }
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cybryd_pythonpath_probe";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "cybryd_probe.py") << "VALUE = 1\n";
    setEnvironment("PYTHONPATH", dir.string());
    PythonHost f;
    CYBRYD_REQUIRE(f.ok);
    const auto h = f.load(kEditorProfile, "tests/probe.py",
                          "import importlib.util\n\ndef found():\n"
                          "    return importlib.util.find_spec('cybryd_probe') is not None\n");
    CYBRYD_REQUIRE(h.ok());
    const auto found = f.invoke(h.value(), "found");
    CYBRYD_REQUIRE(found.ok());
    CYBRYD_CHECK(!found.value().asBool().value_or(true));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// CPython that does not start says why in an error diagnostic "python:start" (not on stderr), and the load fails.
CYBRYD_TEST(Python_FailedStart) {
    if (!ownProcess("Python_FailedStart")) {
        return;
    }
    cysigyr::TypeRegistry reg;
    BrydHost host;
    PrintingHook hook;
    python::PythonRuntimeOptions options;
    options.home = (std::filesystem::temp_directory_path() / "cybryd-no-python-here").string();
    CYBRYD_REQUIRE(host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
                   host.registerRuntime(python::createPythonRuntime(options)).ok() &&
                   host.defineProfile(python::editorProfile(std::string(kEditorProfile))).ok());
    host.scriptHost().setDebugHook(&hook);
    const std::string source = "def main():\n    return 1\n";
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = "tests/never.py";
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    CYBRYD_CHECK(host.loadScript(kEditorProfile, r, python::kRuntimeName).failed());
    CYBRYD_CHECK(hook.lastCode == "python:start");
    CYBRYD_CHECK(hook.lastMessage.find("cybryd-no-python-here") != std::string::npos);
    host.scriptHost().setDebugHook(nullptr);
    host.shutdown();
}

int main() { return cybryd::test::runAll("cybryd_conformance_python"); }
