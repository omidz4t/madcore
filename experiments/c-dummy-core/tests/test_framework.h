/**
 * @file test_framework.h
 * @brief Minimal zero-dependency ISO C11 unit & integration test macros.
 */
#ifndef DCP_TEST_FRAMEWORK_H
#define DCP_TEST_FRAMEWORK_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int g_tests_run;
extern int g_tests_failed;

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _va = (long long)(a); \
    long long _vb = (long long)(b); \
    if (_va != _vb) { \
        fprintf(stderr, "  FAIL %s:%d: %s (%lld) != %s (%lld)\n", __FILE__, __LINE__, #a, _va, #b, _vb); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define ASSERT_EQ_U32(a, b) do { \
    unsigned long _va = (unsigned long)(a); \
    unsigned long _vb = (unsigned long)(b); \
    if (_va != _vb) { \
        fprintf(stderr, "  FAIL %s:%d: %s (0x%lx) != %s (0x%lx)\n", __FILE__, __LINE__, #a, _va, #b, _vb); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

static inline const char *dcp_test_nonnull(const char *s) {
    return s ? s : "(null)";
}

#define ASSERT_EQ_STR(a, b) do { \
    const char *_sa = dcp_test_nonnull(a); \
    const char *_sb = dcp_test_nonnull(b); \
    if (strcmp(_sa, _sb) != 0) { \
        fprintf(stderr, "  FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, _sa, _sb); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define ASSERT_NEAR(a, b, eps) do { \
    double _da = (double)(a); \
    double _db = (double)(b); \
    if (fabs(_da - _db) > (double)(eps)) { \
        fprintf(stderr, "  FAIL %s:%d: %.6f != %.6f (eps=%.6f)\n", __FILE__, __LINE__, _da, _db, (double)(eps)); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    int _before = g_tests_failed; \
    g_tests_run++; \
    fn(); \
    if (g_tests_failed == _before) { \
        printf("  PASS %s\n", #fn); \
    } \
} while (0)

void suite_foundation(void);
void suite_imf_sec(void);
void suite_transport(void);
void suite_messaging(void);
void suite_acct_ext(void);
void suite_e2e(void);

#endif /* DCP_TEST_FRAMEWORK_H */
