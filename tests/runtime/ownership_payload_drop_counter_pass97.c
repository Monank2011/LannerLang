/* Pass 97 test-only counter: observes payload destruction on a selected BodyGuard exit. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint64_t payload_drop_count;

void __lanner_test_payload_destroyed(void) {
    ++payload_drop_count;
}

static void verify_expected_payload_drops(void) {
    const char *text = getenv("LANNER_EXPECT_PAYLOAD_DROPS");
    if (!text || !*text) return;

    errno = 0;
    char *end = NULL;
    const unsigned long long parsed = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        (void)fprintf(stderr, "invalid LANNER_EXPECT_PAYLOAD_DROPS: %s\n", text);
        (void)fflush(stderr);
        _Exit(94);
    }
    if (payload_drop_count != (uint64_t)parsed) {
        (void)fprintf(stderr,
            "LANNER_TEST_PAYLOAD_DROP_MISMATCH expected=%llu observed=%llu\n",
            parsed, (unsigned long long)payload_drop_count);
        (void)fflush(stderr);
        _Exit(93);
    }
    (void)fprintf(stderr, "LANNER_TEST_PAYLOAD_DROP_TOTAL=%llu\n",
        (unsigned long long)payload_drop_count);
    (void)fflush(stderr);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
#endif
static void install_payload_drop_verifier(void) {
    if (atexit(verify_expected_payload_drops) != 0) {
        (void)fputs("failed to register payload-drop verifier\n", stderr);
        _Exit(95);
    }
}
