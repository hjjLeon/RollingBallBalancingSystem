#include <unity.h>
#include "log.h"
#include "log_native.h"

void setUp(void) {
    log_native_reset_all();
}
void tearDown(void) {}

void test_format(void) {
    log_native_set_millis(1234);
    LOG_INFO("camera", "frame %d captured", 42);
    log_native_flush_now();

    const char* content = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(content, "[t=1234ms]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[INFO]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[camera]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "frame 42 captured"));
    TEST_ASSERT_NOT_NULL(strchr(content, '\n'));  // 行尾有换行
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_format);
    return UNITY_END();
}
