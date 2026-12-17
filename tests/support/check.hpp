#pragma once
// Minimal test harness: HT_CHECK records a failure and continues; HT_TEST_MAIN returns non-zero if any check failed.

#include <cstdio>

namespace ht_test {
inline int& failures() {
    static int count = 0;
    return count;
}
}  // namespace ht_test

#define HT_CHECK(cond)                                                                      \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            ++ht_test::failures();                                                          \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                                   \
    } while (false)

#define HT_TEST_MAIN(body)                                                                  \
    int main() {                                                                            \
        body();                                                                             \
        if (ht_test::failures() != 0) {                                                     \
            std::fprintf(stderr, "%d check(s) failed\n", ht_test::failures());              \
            return 1;                                                                       \
        }                                                                                   \
        std::puts("ok");                                                                    \
        return 0;                                                                           \
    }
