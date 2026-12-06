// Minimal assertion harness: host tests compile with clang, no ESP-IDF, no framework.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int test_failures;
static int test_checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        test_checks++;                                                           \
        if (!(cond)) {                                                           \
            test_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                        \
    } while (0)

#define CHECK_EQ_INT(actual, expected)                                           \
    do {                                                                         \
        test_checks++;                                                           \
        long a_ = (long)(actual);                                                \
        long e_ = (long)(expected);                                              \
        if (a_ != e_) {                                                          \
            test_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s == %ld, expected %ld\n", __FILE__,   \
                    __LINE__, #actual, a_, e_);                                  \
        }                                                                        \
    } while (0)

#define CHECK_STR(actual, expected)                                              \
    do {                                                                         \
        test_checks++;                                                           \
        const char *a_ = (actual);                                               \
        const char *e_ = (expected);                                             \
        if (a_ == NULL || e_ == NULL || strcmp(a_, e_) != 0) {                   \
            test_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s == \"%s\", expected \"%s\"\n",       \
                    __FILE__, __LINE__, #actual, a_ != NULL ? a_ : "(null)",     \
                    e_ != NULL ? e_ : "(null)");                                 \
        }                                                                        \
    } while (0)

#define CHECK_CONTAINS(haystack, needle)                                         \
    do {                                                                         \
        test_checks++;                                                           \
        if (strstr((haystack), (needle)) == NULL) {                              \
            test_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: \"%s\" does not contain \"%s\"\n",      \
                    __FILE__, __LINE__, (haystack), (needle));                   \
        }                                                                        \
    } while (0)

#define CHECK_NOT_CONTAINS(haystack, needle)                                     \
    do {                                                                         \
        test_checks++;                                                           \
        if (strstr((haystack), (needle)) != NULL) {                              \
            test_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: \"%s\" unexpectedly contains \"%s\"\n", \
                    __FILE__, __LINE__, (haystack), (needle));                   \
        }                                                                        \
    } while (0)

#define TEST_SUMMARY()                                                           \
    do {                                                                         \
        printf("%s: %d checks, %d failures\n", __FILE__, test_checks,            \
               test_failures);                                                   \
        return test_failures == 0 ? 0 : 1;                                       \
    } while (0)
