#include "TestHarness.hpp"

#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    std::string filter;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--suite") == 0) {
            filter = argv[i + 1];
            ++i;
        }
    }

    int totalRun = 0;
    for (const auto& tc : ::vrr::test::Registry()) {
        if (!filter.empty() && tc.suite != filter) continue;
        std::printf("[TEST] %s.%s\n", tc.suite.c_str(), tc.name.c_str());
        const int beforeFails = ::vrr::test::FailCounter();
        tc.fn();
        ++totalRun;
        if (::vrr::test::FailCounter() == beforeFails) {
            std::printf("  [PASS]\n");
        }
    }

    std::printf("\nSuite '%s': %d test(s) run, %d failure(s), %d skipped\n",
                filter.empty() ? "<all>" : filter.c_str(), totalRun, ::vrr::test::FailCounter(),
                ::vrr::test::SkipCounter());
    if (totalRun == 0) {
        std::printf("No tests matched.\n");
        return 2;
    }
    return ::vrr::test::FailCounter() == 0 ? 0 : 1;
}
