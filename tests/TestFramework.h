// CyBryd - TestFramework.h
// Minimal zero-dependency test harness for CyBryd test binaries.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace cybryd::test {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline int& failureCount() {
    static int count = 0;
    return count;
}

struct AutoRegister {
    AutoRegister(const char* name, void (*fn)()) { registry().push_back(TestCase{name, fn}); }
};

inline void recordFailure(const char* file, int line, const char* expr) {
    ++failureCount();
    std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, expr);
}

/// The environment variable CYBRYD_TEST_FILTER (empty when unset).
inline std::string testFilter() {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, "CYBRYD_TEST_FILTER") != 0 || value == nullptr) {
        return {};
    }
    std::string filter(value);
    std::free(value);
    return filter;
#else
    const char* value = std::getenv("CYBRYD_TEST_FILTER"); // NOLINT(concurrency-mt-unsafe): before any thread
    return value != nullptr ? std::string(value) : std::string();
#endif
}

/// Runs every registered test, or with CYBRYD_TEST_FILTER set, those whose name contains it. Output is unbuffered so
/// a crash still shows which test was running.
inline int runAll(const char* suiteName) {
    int passed = 0;
    int failed = 0;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string filter = testFilter();
    std::printf("[suite] %s (%zu tests)\n", suiteName, registry().size());
    for (const TestCase& tc : registry()) {
        if (!filter.empty() && std::strstr(tc.name, filter.c_str()) == nullptr) {
            continue;
        }
        std::printf("  [run] %s\n", tc.name);
        const int before = failureCount();
        tc.fn();
        if (failureCount() == before) {
            ++passed;
        } else {
            ++failed;
            std::fprintf(stderr, "  [FAILED] %s\n", tc.name);
        }
    }
    std::printf("[suite] %s: %d passed, %d failed\n", suiteName, passed, failed);
    return failed == 0 ? 0 : 1;
}

} // namespace cybryd::test

#define CYBRYD_TEST(Name)                                                                          \
    static void cybryd_test_fn_##Name();                                                           \
    static const ::cybryd::test::AutoRegister cybryd_test_reg_##Name(#Name, &cybryd_test_fn_##Name); \
    static void cybryd_test_fn_##Name()

#define CYBRYD_CHECK(expr)                                                                         \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ::cybryd::test::recordFailure(__FILE__, __LINE__, #expr);                              \
        }                                                                                          \
    } while (false)

#define CYBRYD_REQUIRE(expr)                                                                       \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ::cybryd::test::recordFailure(__FILE__, __LINE__, #expr);                              \
            return;                                                                                \
        }                                                                                          \
    } while (false)
