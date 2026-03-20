#ifndef ZEN_TEST_H
#define ZEN_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int g_tests_run;
extern int g_tests_passed;

#define TEST_ASSERT(cond, msg)                                          \
    do {                                                                \
        g_tests_run++;                                                  \
        if (!(cond)) {                                                  \
            fprintf(stderr, "  FAIL: %s:%d: %s\n",                     \
                    __FILE__, __LINE__, (msg));                          \
        } else {                                                        \
            g_tests_passed++;                                           \
        }                                                               \
    } while (0)

#define TEST_ASSERT_EQ(a, b, msg)      TEST_ASSERT((a) == (b), (msg))
#define TEST_ASSERT_NE(a, b, msg)      TEST_ASSERT((a) != (b), (msg))
#define TEST_ASSERT_NULL(p, msg)       TEST_ASSERT((p) == NULL, (msg))
#define TEST_ASSERT_NOT_NULL(p, msg)   TEST_ASSERT((p) != NULL, (msg))

#define TEST_SUITE(name)                                                \
    do { fprintf(stderr, "[SUITE] %s\n", (name)); } while (0)

#define TEST_SUMMARY()                                                  \
    do {                                                                \
        fprintf(stderr, "\n%d/%d tests passed.\n",                      \
                g_tests_passed, g_tests_run);                           \
        if (g_tests_passed != g_tests_run) exit(1);                     \
    } while (0)

#endif /* ZEN_TEST_H */
