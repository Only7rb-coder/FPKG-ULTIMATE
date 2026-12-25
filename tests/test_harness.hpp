#pragma once

#include <cstdio>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pkgi_test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back({name, std::move(fn)});
    }
};

#define PKGI_TEST(name) \
    static void test_fn_##name(); \
    static ::pkgi_test::Registrar test_reg_##name(#name, test_fn_##name); \
    static void test_fn_##name()

#define PKGI_EXPECT(cond) \
    do { \
        if (!(cond)) { \
            std::ostringstream oss; \
            oss << "Assertion failed at " << __FILE__ << ":" << __LINE__ << " -> " << #cond; \
            throw std::runtime_error(oss.str()); \
        } \
    } while (0)

#define PKGI_EXPECT_EQ(a, b) \
    do { \
        auto _va = (a); \
        auto _vb = (b); \
        if (!(_va == _vb)) { \
            std::ostringstream oss; \
            oss << "Assertion failed at " << __FILE__ << ":" << __LINE__ \
                << " -> " << #a << " == " << #b; \
            throw std::runtime_error(oss.str()); \
        } \
    } while (0)

} // namespace pkgi_test
