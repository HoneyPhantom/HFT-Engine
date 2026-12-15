#pragma once

#include <cstdio>
#include <vector>

namespace hft::test {

struct TestCase {
    const char* name;
    void (*fn)(int& failures);
};

inline std::vector<TestCase>& registry() noexcept {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, void (*fn)(int&)) noexcept {
        registry().push_back(TestCase{name, fn});
    }
};

inline int run_all_tests() noexcept {
    int total_failures = 0;
    const auto& tests = registry();
    for (const auto& tc : tests) {
        int failures = 0;
        tc.fn(failures);
        if (failures == 0) {
            std::printf("[PASS] %s\n", tc.name);
        } else {
            std::printf("[FAIL] %s (%d failures)\n", tc.name, failures);
            total_failures += failures;
        }
    }
    std::printf("Ran %zu test(s): %s\n", tests.size(),
                total_failures == 0 ? "ALL PASSED" : "FAILED");
    return total_failures == 0 ? 0 : 1;
}

}  // namespace hft::test

#define HFT_CONCAT_IMPL(a, b) a##b
#define HFT_CONCAT(a, b) HFT_CONCAT_IMPL(a, b)

#define HFT_TEST(name)                                                           \
    static void HFT_CONCAT(hft_test_fn_, __LINE__)(int& hft_test_failures);      \
    static ::hft::test::Registrar HFT_CONCAT(hft_test_reg_, __LINE__)(           \
        name, &HFT_CONCAT(hft_test_fn_, __LINE__));                              \
    static void HFT_CONCAT(hft_test_fn_, __LINE__)(int& hft_test_failures)

#define HFT_CHECK(expr)                                                          \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::fprintf(stderr, "  CHECK failed at %s:%d: %s\n", __FILE__,      \
                         __LINE__, #expr);                                       \
            ++hft_test_failures;                                                 \
        }                                                                        \
    } while (false)

#define HFT_REQUIRE(expr)                                                        \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::fprintf(stderr, "  REQUIRE failed at %s:%d: %s\n", __FILE__,    \
                         __LINE__, #expr);                                       \
            ++hft_test_failures;                                                 \
            return;                                                              \
        }                                                                        \
    } while (false)

#define HFT_TEST_MAIN()                                                          \
    int main() { return ::hft::test::run_all_tests(); }
