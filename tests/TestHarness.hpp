#pragma once

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace vrr::test {

struct TestCase {
    std::string suite;
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const char* suite, const char* name, std::function<void()> fn) {
        Registry().push_back(TestCase{suite, name, std::move(fn)});
    }
};

inline int& FailCounter() {
    static int c = 0;
    return c;
}
inline int& SkipCounter() {
    static int c = 0;
    return c;
}

inline void ReportFail(const char* file, int line, const std::string& msg) {
    ++FailCounter();
    std::printf("  [FAIL] %s:%d: %s\n", file, line, msg.c_str());
}

inline void ReportSkip(const std::string& msg) {
    ++SkipCounter();
    std::printf("  [SKIP] %s\n", msg.c_str());
}

} // namespace vrr::test

#define VRR_TEST(suiteName, testName)                                                            \
    static void testName();                                                                       \
    static ::vrr::test::Registrar vrr_reg_##suiteName##_##testName(#suiteName, #testName, testName); \
    static void testName()

#define VRR_CHECK(cond)                                                                           \
    do {                                                                                          \
        if (!(cond)) ::vrr::test::ReportFail(__FILE__, __LINE__, "CHECK failed: " #cond);          \
    } while (0)

#define VRR_CHECK_NEAR(a, b, tol)                                                                 \
    do {                                                                                          \
        const double _va = static_cast<double>(a);                                                \
        const double _vb = static_cast<double>(b);                                                \
        const double _tol = static_cast<double>(tol);                                             \
        if (!(std::abs(_va - _vb) <= _tol)) {                                                     \
            char _buf[256];                                                                       \
            std::snprintf(_buf, sizeof(_buf), "CHECK_NEAR failed: %s (%.9g) vs %s (%.9g), tol %.3g", \
                          #a, _va, #b, _vb, _tol);                                                \
            ::vrr::test::ReportFail(__FILE__, __LINE__, _buf);                                    \
        }                                                                                         \
    } while (0)

#define VRR_SKIP(msg)                                                                             \
    do {                                                                                          \
        ::vrr::test::ReportSkip(msg);                                                             \
        return;                                                                                   \
    } while (0)
