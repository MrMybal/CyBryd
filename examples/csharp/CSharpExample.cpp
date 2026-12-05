// CyBryd - examples/csharp/CSharpExample.cpp
// A C++ program running a C# script: the host defines its API (here the conformance fixtures: a Counter type),
// registers the C# runtime, loads the script and calls its exports.
//
//   cybryd_example_csharp [script]     script: a .cs source (desktop, with the .NET SDK) or a compiled .dll
//
// Without an argument it runs the script built with it (CYBRYD_EXAMPLE_CSHARP_SCRIPT): hello.dll, compiled from
// examples/csharp/hello.cs by cybrydc at build time. On Android it runs on Mono (see scripts/build_android.py).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/csharp/CSharpRuntime.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        std::printf("[%s] %s\n", d.code.c_str(), d.message.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}
};

} // namespace

int main(int argc, char** argv) {
    using namespace cybryd;
    const std::string path = argc > 1 ? argv[1] : CYBRYD_EXAMPLE_CSHARP_SCRIPT;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::printf("cannot read %s\n", path.c_str());
        return 1;
    }
    std::ostringstream bytes;
    bytes << file.rdbuf();
    const std::string script = bytes.str();

    cysigyr::TypeRegistry registry;
    BrydHost host;
    PrintingHook hook;
    if (host.initialize(registry).failed() || conformance::installFixtures(host).failed() ||
        host.registerRuntime(csharp::createCSharpRuntime()).failed()) {
        std::printf("host setup failed\n");
        return 1;
    }
    host.scriptHost().setDebugHook(&hook);
    // The example's profile: the fixtures' API, without a time budget per call. A first call into C# includes the
    // JIT compilation of its code, which a short budget (conf.full: 50 ms) may not cover on a slow or busy machine.
    ApiProfileDesc profile{};
    profile.name = "example";
    profile.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}};
    profile.limits = cysigyr::ScriptLimits::trustedGameplay();
    profile.limits.maxExecutionTimeUs = 0;
    if (host.defineProfile(std::move(profile)).failed()) {
        std::printf("profile setup failed\n");
        return 1;
    }

    cysigyr::ScriptLoadRequest request{};
    request.virtualPath = path;
    request.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(script.data()), script.size());
    request.kind = cysigyr::ScriptSourceKind::TextSource; // a compiled assembly is recognized as such
    const auto loaded = host.loadScript("example", request, csharp::kRuntimeName);
    if (loaded.failed()) {
        std::printf("load failed: %s\n", loaded.status().message());
        return 1;
    }
    conformance::Counter counter{};
    const Variant args[] = {Variant::fromPtr(&counter), Variant::fromOwnedString("CyBryd")};
    const auto result = host.scriptHost().invokeExport(loaded.value(), "run", cysokl::Span<const Variant>(args, 2));
    const auto changes = host.scriptHost().invokeExport(loaded.value(), "changes", {});
    const i64 value = result.ok() ? result.value().asI64().value_or(-1) : -1;
    const i64 seen = changes.ok() ? changes.value().asI64().value_or(-1) : -1;
    std::printf("run() = %lld, counter.value = %d, changed signals seen by C#: %lld\n", static_cast<long long>(value),
                counter.value, static_cast<long long>(seen));
    (void)host.scriptHost().unloadScript(loaded.value());
    host.scriptHost().setDebugHook(nullptr);
    host.shutdown();
    const bool ok = value == 55 && counter.value == 55 && seen == 10;
    std::printf("%s\n", ok ? "C# example: ok" : "C# example: FAILED");
    return ok ? 0 : 1;
}
