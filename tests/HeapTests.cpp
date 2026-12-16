// CyBryd - HeapTests.cpp
// What CyBryd leaves in the heap once everything it made is gone. An application that counts what is left allocated
// when it stops (Cyngine does, and stops in error on a single byte) must find nothing of CyBryd there: no table built
// at its first use and kept, no text of a failure kept for the life of the process, no string of a thread.
//
// This executable replaces the global operator new and delete and counts the live blocks. A block made at the first
// use of something lives as long as the process, so each case runs in a process of its own: CMake adds one ctest
// test per case, with CYBRYD_TEST_FILTER naming it. A case first warms up what is not under test (a host with the
// conformance fixtures), then counts around the scenario: everything made, used and destroyed, then the release
// functions an application calls at its end (trace::releaseCaches). The count must come back where it was.
//
// Static builds without sanitizers only: a shared CyBryd allocates with the operator new of its own modules, and the
// sanitizers replace the operator new themselves. Memory a script engine takes from malloc or maps itself (Luau,
// LuaJIT, AngelScript, WAMR, CoreCLR) is not counted here; CyBryd's own C++ objects are.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License

#include "TestFramework.h"

#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"

#if CYBRYD_TEST_WITH_GRAPH
#include "cybryd/graph/NodalRuntime.h"
#include "cybryd/graph/Palette.h"
#endif
#if CYBRYD_TEST_WITH_ANGELSCRIPT
#include "cybryd/angelscript/AngelScriptRuntime.h"
#endif
#if CYBRYD_TEST_WITH_WASM
#include "cybryd/wasm/WasmRuntime.h"
#endif
#if CYBRYD_TEST_WITH_CSHARP
#include "cybryd/csharp/CSharpRuntime.h"
#endif
#if CYBRYD_TEST_WITH_LUAU
#include "cybryd/luau/LuauRuntime.h"
#endif
#include "cybryd/sdk/Trace.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <malloc.h>
#endif

// --- The counting heap ---------------------------------------------------------------------------------------------

namespace {

std::atomic<long long> gLiveBlocks{0};

void* allocate(std::size_t size) noexcept {
    void* block = std::malloc(size != 0 ? size : 1);
    if (block != nullptr) {
        gLiveBlocks.fetch_add(1, std::memory_order_relaxed);
    }
    return block;
}

void* allocateAligned(std::size_t size, std::align_val_t alignment) noexcept {
    const auto align = static_cast<std::size_t>(alignment);
    void* block = nullptr;
#if defined(_WIN32)
    block = _aligned_malloc(size != 0 ? size : 1, align);
#else
    if (posix_memalign(&block, align < sizeof(void*) ? sizeof(void*) : align, size != 0 ? size : 1) != 0) {
        block = nullptr;
    }
#endif
    if (block != nullptr) {
        gLiveBlocks.fetch_add(1, std::memory_order_relaxed);
    }
    return block;
}

void release(void* block) noexcept {
    if (block != nullptr) {
        gLiveBlocks.fetch_sub(1, std::memory_order_relaxed);
        std::free(block);
    }
}

void releaseAligned(void* block) noexcept {
    if (block != nullptr) {
        gLiveBlocks.fetch_sub(1, std::memory_order_relaxed);
#if defined(_WIN32)
        _aligned_free(block);
#else
        std::free(block);
#endif
    }
}

void* orThrow(void* block) {
    if (block == nullptr) {
        throw std::bad_alloc();
    }
    return block;
}

} // namespace

void* operator new(std::size_t size) { return orThrow(allocate(size)); }
void* operator new[](std::size_t size) { return orThrow(allocate(size)); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new(std::size_t size, std::align_val_t alignment) { return orThrow(allocateAligned(size, alignment)); }
void* operator new[](std::size_t size, std::align_val_t alignment) { return orThrow(allocateAligned(size, alignment)); }
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
    return allocateAligned(size, alignment);
}
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
    return allocateAligned(size, alignment);
}
void operator delete(void* block) noexcept { release(block); }
void operator delete[](void* block) noexcept { release(block); }
void operator delete(void* block, std::size_t) noexcept { release(block); }
void operator delete[](void* block, std::size_t) noexcept { release(block); }
void operator delete(void* block, const std::nothrow_t&) noexcept { release(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { release(block); }
void operator delete(void* block, std::align_val_t) noexcept { releaseAligned(block); }
void operator delete[](void* block, std::align_val_t) noexcept { releaseAligned(block); }
void operator delete(void* block, std::size_t, std::align_val_t) noexcept { releaseAligned(block); }
void operator delete[](void* block, std::size_t, std::align_val_t) noexcept { releaseAligned(block); }
void operator delete(void* block, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(block); }
void operator delete[](void* block, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(block); }

// --- Cases ---------------------------------------------------------------------------------------------------------

using namespace cybryd;
using conformance::Counter;

namespace {

long long liveBlocks() noexcept { return gLiveBlocks.load(std::memory_order_relaxed); }

/// What is not under test, made and destroyed once: CySigyr's and CyBryd's own first uses of a host.
void warmUp() {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    if (host.initialize(reg).ok()) {
        (void)conformance::installFixtures(host);
    }
    host.shutdown();
}

/// Blocks left by `scenario`, after the warm-up.
template <typename Scenario>
long long leftBy(Scenario&& scenario) {
    warmUp();
    const long long before = liveBlocks();
    scenario();
    trace::releaseCaches(); // what an application calls when scripting shuts down
    const long long left = liveBlocks() - before;
    std::printf("  %lld block(s) left\n", left);
    return left;
}

Result<cysigyr::HostScriptHandle> load(BrydHost& host, std::string_view runtime, std::string_view path,
                                       std::string_view bytes,
                                       cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::TextSource) {
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = path;
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    r.kind = kind;
    return host.loadScript(conformance::kFullProfile, r, runtime);
}

Result<Variant> invoke(BrydHost& host, cysigyr::HostScriptHandle h, std::string_view name,
                       std::initializer_list<Variant> args = {}) {
    return host.scriptHost().invokeExport(h, name, cysokl::Span<const Variant>(args.begin(), args.size()));
}

/// A host with the conformance fixtures and one runtime.
struct Host {
    cysigyr::TypeRegistry reg;
    BrydHost host;
    bool ok = false;

    explicit Host(std::unique_ptr<IBrydRuntime> runtime) {
        ok = runtime != nullptr && host.initialize(reg).ok() && conformance::installFixtures(host).ok() &&
             host.registerRuntime(std::move(runtime)).ok();
    }
    ~Host() { host.shutdown(); }
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
};

} // namespace

// SiteCache::clear gives back the memory of the cache, and a site asked for again is the same site.
CYBRYD_TEST(Heap_SiteCacheClear) {
    trace::SiteCache cache("heap.sites");
    const void* first = cache.site("a site whose name does not fit a short string", "heap/sites.luau", 1);
    cache.clear();
    const long long before = liveBlocks();
    for (u32 line = 1; line <= 64; ++line) {
        (void)cache.site("a site whose name does not fit a short string", "heap/sites.luau", line);
    }
    CYBRYD_CHECK(cache.site("a site whose name does not fit a short string", "heap/sites.luau", 1) == first);
    cache.clear();
    const long long left = liveBlocks() - before;
    std::printf("  %lld block(s) left\n", left);
    CYBRYD_CHECK(left == 0);
}

#if CYBRYD_TEST_WITH_GRAPH
// The graph compiler's and the palette's type tables were function-local std::unordered_maps.
CYBRYD_TEST(Heap_Graph) {
    const long long left = leftBy([] {
        Host h(graph::createNodalRuntime());
        CYBRYD_REQUIRE(h.ok);
        const auto loaded = load(h.host, graph::kRuntimeName, "heap/graph.cygraph", R"({
  "format": "cybryd.graph", "version": 1,
  "functions": [{
    "name": "main",
    "nodes": [
      {"id": "start", "kind": "entry"},
      {"id": "make", "kind": "new", "type": "Counter"},
      {"id": "add", "kind": "call", "type": "Counter", "method": "add", "inputs": {"amount": 5}},
      {"id": "ret", "kind": "return"}
    ],
    "links": [
      {"from": "start.then", "to": "make.exec"},
      {"from": "make.then", "to": "add.exec"},
      {"from": "add.then", "to": "ret.exec"},
      {"from": "make.result", "to": "add.self"},
      {"from": "add.result", "to": "ret.value"}
    ]
  }]
})");
        CYBRYD_REQUIRE(loaded.ok());
        CYBRYD_CHECK(invoke(h.host, loaded.value(), "main").ok());
        auto surface = h.host.surface(*h.host.contextOf(conformance::kFullProfile));
        CYBRYD_REQUIRE(surface.ok());
        CYBRYD_CHECK(!graph::buildPalette(*surface.value()).nodes.empty());
    });
    CYBRYD_CHECK(left == 0);
}
#endif

#if CYBRYD_TEST_WITH_ANGELSCRIPT
// The string factory of the std::string add-on lived until the process ended; it goes with the last engine.
CYBRYD_TEST(Heap_AngelScript) {
    const long long left = leftBy([] {
        Host h(angelscript::createAngelScriptRuntime());
        CYBRYD_REQUIRE(h.ok);
        const auto loaded = load(h.host, angelscript::kRuntimeName, "heap/strings.as",
                                 "int main() { string s = \"a string constant of the script\"; return int(s.length()); }");
        CYBRYD_REQUIRE(loaded.ok());
        CYBRYD_CHECK(invoke(h.host, loaded.value(), "main").ok());
    });
    CYBRYD_CHECK(left == 0);
}
#endif

#if CYBRYD_TEST_WITH_WASM
// The tables of the "cybryd" import module (function-local statics) and those WAMR's adapter kept after its last
// engine. The module imports cybryd.log, exports memory and main() -> 42.
CYBRYD_TEST(Heap_WasmWamr) {
    const long long left = leftBy([] {
        auto runtime = wasm::createWasmRuntime({std::string(wasm::kEngineWamr)});
        if (runtime.failed()) {
            std::printf("  skipped: WAMR is not in this build\n");
            return;
        }
        Host h(std::move(runtime).value());
        CYBRYD_REQUIRE(h.ok);
        static constexpr unsigned char kModule[] = {
            0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,                                     // header
            0x01, 0x0a, 0x02, 0x60, 0x02, 0x7f, 0x7f, 0x00, 0x60, 0x00, 0x01, 0x7f,             // types
            0x02, 0x0e, 0x01, 0x06, 'c', 'y', 'b', 'r', 'y', 'd', 0x03, 'l', 'o', 'g', 0x00, 0x00, // cybryd.log
            0x03, 0x02, 0x01, 0x01,                                                             // main: type 1
            0x05, 0x03, 0x01, 0x00, 0x01,                                                       // one page
            0x07, 0x11, 0x02, 0x04, 'm', 'a', 'i', 'n', 0x00, 0x01,                             // exports
            0x06, 'm', 'e', 'm', 'o', 'r', 'y', 0x02, 0x00,                                     //
            0x0a, 0x06, 0x01, 0x04, 0x00, 0x41, 0x2a, 0x0b,                                     // i32.const 42
        };
        const auto loaded = load(h.host, wasm::kRuntimeName, "heap/main.wasm",
                                 std::string_view(reinterpret_cast<const char*>(kModule), sizeof(kModule)),
                                 cysigyr::ScriptSourceKind::PrecompiledBytecode);
        CYBRYD_REQUIRE(loaded.ok());
        const auto r = invoke(h.host, loaded.value(), "main");
        CYBRYD_CHECK(r.ok() && r.value().extract<i64>().valueOr(0) == 42);
    });
    CYBRYD_CHECK(left == 0);
}
#endif

#if CYBRYD_TEST_WITH_CSHARP
// The text of the last refusal of a C++ call was a std::string of the thread (the main thread's ends with the
// process). Counter.take refuses with a message longer than any short-string buffer.
CYBRYD_TEST(Heap_CSharpRefusal) {
    const long long left = leftBy([] {
        Host h(csharp::createCSharpRuntime());
        CYBRYD_REQUIRE(h.ok);
        const auto loaded = load(h.host, csharp::kRuntimeName, "heap/refusal.cs",
                                 "using CyBryd;\n"
                                 "public static class Script {\n"
                                 "    public static long take(CyObject c, long n) =>\n"
                                 "        Cy.Call(Cy.Method(Cy.Type(\"Counter\"), \"take\"), c, n).AsLong();\n"
                                 "}\n");
        CYBRYD_REQUIRE(loaded.ok());
        Counter c{};
        c.value = 1;
        CYBRYD_CHECK(invoke(h.host, loaded.value(), "take", {Variant::fromPtr(&c), Variant(i32{10})}).failed());
    });
    CYBRYD_CHECK(left == 0);
}

// Why .NET did not start was kept for the life of the process (with what hostfxr wrote).
CYBRYD_TEST(Heap_CSharpFailedStart) {
    const long long left = leftBy([] {
        csharp::CSharpRuntimeOptions options;
        options.dotnetRoot = "cybryd-heap-tests/no .NET here";
        Host h(csharp::createCSharpRuntime(options));
        CYBRYD_REQUIRE(h.ok);
        const auto loaded = load(h.host, csharp::kRuntimeName, "heap/never.cs",
                                 "public static class Script { public static int main() => 1; }");
        CYBRYD_CHECK(loaded.failed());
    });
    CYBRYD_CHECK(left == 0);
}
#endif

#if CYBRYD_TEST_WITH_LUAU
namespace {

/// Everything the trace records: the scripts' own scopes, counters, values and logs, a diagnostic, statistics.
void traceScenario() {
    Host h(luau::createLuauRuntime());
    CYBRYD_REQUIRE(h.ok);
    CYBRYD_REQUIRE(trace::installInsightLibrary(h.host).ok());
    ApiProfileDesc profile{};
    profile.name = "heap.trace";
    profile.libraries = {{"conf.core", *ApiVersionRange::parse("^1.0")}, {"cy.insight", *ApiVersionRange::parse("^1.0")}};
    CYBRYD_REQUIRE(h.host.defineProfile(std::move(profile)).ok());
    const std::string source = "function main()\n"
                               "    Insight.beginScope('a scope of the script')\n"
                               "    Insight.counter('a counter of the script', 1)\n"
                               "    Insight.value('a value of the script', 2)\n"
                               "    Insight.log('a log line of the script')\n"
                               "    return 1\n"
                               "end\n";
    cysigyr::ScriptLoadRequest r{};
    r.virtualPath = "heap/trace.luau";
    r.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source.data()), source.size());
    r.kind = cysigyr::ScriptSourceKind::TextSource;
    const auto loaded = h.host.loadScript("heap.trace", r, luau::kRuntimeName);
    CYBRYD_REQUIRE(loaded.ok());
    CYBRYD_CHECK(invoke(h.host, loaded.value(), "main").ok());
    cysigyr::ScriptDiagnostic d{};
    d.runtimeName = "a runtime of the diagnostics";
    d.message = "a diagnostic";
    trace::logDiagnostic(d);
    trace::publishStats("a runtime of the statistics", cysigyr::ScriptRuntimeStats{});
}

} // namespace

// The three caches of the trace (scripts' own sites, diagnostics, statistics) lived until the process ended;
// trace::releaseCaches() gives them back. Without CYBRYD_TRACE the trace keeps nothing at all.
CYBRYD_TEST(Heap_TraceCaches) {
    const long long left = leftBy([] {
        traceScenario(); // leftBy calls trace::releaseCaches()
    });
    CYBRYD_CHECK(left == 0);
}
#endif

int main() { return cybryd::test::runAll("cybryd_heap_tests"); }
