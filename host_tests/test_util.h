#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                         \
        }                                                                    \
    } while (0)

#define TEST_ASSERT(cond) CHECK(cond)

#define RUN_TEST(fn)                                      \
    do {                                                  \
        printf("  %s\n", #fn);                            \
        fn();                                             \
    } while (0)
