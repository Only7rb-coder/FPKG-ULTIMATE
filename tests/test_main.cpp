#include "test_harness.hpp"

#include <cstdio>
#include <exception>

int main() {
    const auto& tests = pkgi_test::registry();
    int passed = 0;
    int failed = 0;

    std::printf("Running %zu PKGi+ Ultimate automated tests...\n", tests.size());
    for (const auto& t : tests) {
        try {
            t.fn();
            std::printf("  [PASS] %s\n", t.name.c_str());
            ++passed;
        } catch (const std::exception& ex) {
            std::printf("  [FAIL] %s -> %s\n", t.name.c_str(), ex.what());
            ++failed;
        } catch (...) {
            std::printf("  [FAIL] %s -> unknown exception\n", t.name.c_str());
            ++failed;
        }
    }
    std::printf("\nSummary: %d passed, %d failed (total %zu)\n", passed, failed, tests.size());
    return failed == 0 ? 0 : 1;
}
