#pragma once
// Minimal check macro shared by the plain (framework-free) unit tests.
#include <iostream>

inline int g_failures = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " #cond << '\n'; \
            ++g_failures;                                                              \
        }                                                                              \
    } while (0)

inline int test_result() {
    if (g_failures > 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "PASS\n";
    return 0;
}
