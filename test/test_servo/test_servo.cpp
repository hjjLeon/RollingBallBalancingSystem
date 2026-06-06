#include <unity.h>
#include "servo_driver.h"

void setUp(void) {}
void tearDown(void) {}

void test_angle_to_duty_neutral(void) {
    // 90° → 1500us → duty 中点
    uint32_t duty = angle_to_duty(90.0f);
    // 50Hz 周期 20000us，duty_max = 65536
    // 1500us / 20000us * 65536 = 4915.2 → 4915 (truncated)
    TEST_ASSERT_EQUAL_UINT32(4915, duty);
}

void test_angle_to_duty_min(void) {
    // 0° → 1000us
    uint32_t duty = angle_to_duty(0.0f);
    // 1000us / 20000us * 65536 = 3276.8 → 3276
    TEST_ASSERT_EQUAL_UINT32(3276, duty);
}

void test_angle_to_duty_max(void) {
    // 180° → 2000us
    uint32_t duty = angle_to_duty(180.0f);
    // 2000us / 20000us * 65536 = 6553.6 → 6553
    TEST_ASSERT_EQUAL_UINT32(6553, duty);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_angle_to_duty_neutral);
    RUN_TEST(test_angle_to_duty_min);
    RUN_TEST(test_angle_to_duty_max);
    return UNITY_END();
}
