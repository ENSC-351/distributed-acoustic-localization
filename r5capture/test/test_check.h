/**
 * @file test_check.h
 * @brief Minimal test helpers shared by the r5capture unit tests
 * @details CHECK keeps going after a failure so one run shows every problem.
 */
#ifndef TEST_CHECK_H
#define TEST_CHECK_H

#include <stdio.h>

static int failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                    \
        }                                                                  \
    } while (0)

/**
 * @brief Prints the summary line
 * @param name Test program name, for the summary
 * @return Process exit code: 0 if every check passed, 1 otherwise
 */
static inline int TEST_finish(const char *name)
{
    if (failures == 0) {
        printf("%s: all checks passed\n", name);
        return 0;
    }
    printf("%s: %d check(s) failed\n", name, failures);
    return 1;
}

#endif
