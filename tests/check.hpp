#pragma once
#include <cstdio>
#include <cstdlib>

inline int failures = 0;
#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            ++failures;                                                         \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                       \
    } while (false)
inline int finish_tests(const char* name) {
    std::printf("%s: %s\n", name, failures == 0 ? "all passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
