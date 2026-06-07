#include <unity.h>
#include "log.h"
#include "log_native.h"

void setUp(void) {
    log_native_reset_all();
}
void tearDown(void) {}

// 临时占位,所有真正的 test_* 在后续 task 中追加
void test_placeholder(void) {
    TEST_ASSERT_EQUAL(0, 0);
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_placeholder);
    return UNITY_END();
}
