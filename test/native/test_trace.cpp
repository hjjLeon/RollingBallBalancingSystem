#include <unity.h>
#include "trace.h"

void setUp() { trace_init(); }
void tearDown() {}

trace_sample_t mk(uint32_t t, float x) {
    return {t, 0, x, 0, 0, 0, 0, 0, 0};
}

void test_push_then_dump_returns_chronological() {
    for (uint32_t i = 0; i < 5; i++) trace_push(mk(i*100, i));
    trace_sample_t out[5];
    size_t n = trace_dump_recent(5, out);
    TEST_ASSERT_EQUAL_UINT(5, n);
    TEST_ASSERT_EQUAL_UINT32(0, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(400, out[4].t_ms);
}

void test_wraps_at_capacity() {
    // push 1000 个（cap=900），最近 900 应是 t=100..999
    for (uint32_t i = 0; i < 1000; i++) trace_push(mk(i, i));
    trace_sample_t out[900];
    size_t n = trace_dump_recent(900, out);
    TEST_ASSERT_EQUAL_UINT(900, n);
    TEST_ASSERT_EQUAL_UINT32(100, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(999, out[899].t_ms);
}

void test_dump_n_clamps_to_total() {
    trace_push(mk(5, 1));
    trace_push(mk(10, 2));
    trace_sample_t out[100];
    size_t n = trace_dump_recent(100, out);
    TEST_ASSERT_EQUAL_UINT(2, n);
    TEST_ASSERT_EQUAL_UINT32(5, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(10, out[1].t_ms);
}

void test_dump_zero_returns_zero() {
    trace_sample_t out[1];
    TEST_ASSERT_EQUAL_UINT(0, trace_dump_recent(5, out));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_push_then_dump_returns_chronological);
    RUN_TEST(test_wraps_at_capacity);
    RUN_TEST(test_dump_n_clamps_to_total);
    RUN_TEST(test_dump_zero_returns_zero);
    return UNITY_END();
}
