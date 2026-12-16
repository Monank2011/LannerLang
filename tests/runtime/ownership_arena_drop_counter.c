/* Test-only hook injected into generated LLVM by Pass 50's verifier. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint64_t arena_destroy_count;

void __lanner_test_arena_destroyed(void) {
    ++arena_destroy_count;
    (void)fputs("LANNER_TEST_ARENA_DESTROY_EVENT\n", stderr);
    (void)fflush(stderr);
}

static void verify_expected_arena_destroys(void) {
    const char *text = getenv("LANNER_EXPECT_ARENA_DESTROYS");
    if (!text || !*text) return;

    errno = 0;
    char *end = NULL;
    const unsigned long long parsed = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        (void)fprintf(stderr, "invalid LANNER_EXPECT_ARENA_DESTROYS: %s\n", text);
        fflush(stderr);
        _Exit(94);
    }
    if (arena_destroy_count != (uint64_t)parsed) {
        (void)fprintf(stderr,
            "LANNER_TEST_ARENA_DESTROY_MISMATCH expected=%llu observed=%llu\n",
            parsed, (unsigned long long)arena_destroy_count);
        (void)fflush(stderr);
        _Exit(93);
    }
    (void)fprintf(stderr, "LANNER_TEST_ARENA_DESTROY_TOTAL=%llu\n",
        (unsigned long long)arena_destroy_count);
    (void)fflush(stderr);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
#endif
static void install_arena_destroy_verifier(void) {
    if (atexit(verify_expected_arena_destroys) != 0) {
        (void)fputs("failed to register arena destruction verifier\n", stderr);
        _Exit(95);
    }
}
