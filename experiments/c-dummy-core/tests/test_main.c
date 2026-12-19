/**
 * @file test_main.c
 * @brief Entry point running all DCP-0001..DCP-0030 C11 test suites.
 */
#include "test_framework.h"

int g_tests_run = 0;
int g_tests_failed = 0;

int main(void) {
    printf("=== DCP C11 Dummy Core Test Suite ===\n");
    suite_foundation();
    suite_imf_sec();
    suite_transport();
    suite_messaging();
    suite_acct_ext();
    suite_e2e();
    printf("\nSummary: %d tests run, %d failures.\n", g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
