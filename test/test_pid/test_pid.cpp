#include <unity.h>
#include "control.h"

void setUp(void) {}
void tearDown(void) {}

void test_pid_proportional(void) {
    PID pid(1.0, 0.0, 0.0, -10, 10, 0.2);
    double out = pid.update(1.0, 0.0, 0.1);  // error=1, Kp=1
    TEST_ASSERT_FLOAT_WITHIN(0.01, 1.0, out);
}

void test_pid_zero_error(void) {
    PID pid(1.0, 0.0, 0.0, -10, 10, 0.2);
    double out = pid.update(1.0, 1.0, 0.1);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.0, out);
}

void test_pid_integral(void) {
    PID pid(0.0, 1.0, 0.0, -10, 10, 0.2);
    double out1 = pid.update(1.0, 0.0, 0.1);  // integral = 0.1
    double out2 = pid.update(1.0, 0.0, 0.1);  // integral = 0.2
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.2, out2);
}

void test_pid_saturation(void) {
    PID pid(1.0, 0.0, 0.0, -0.5, 0.5, 0.2);
    double out = pid.update(1.0, 0.0, 0.1);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.5, out);  // 饱和到 0.5
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_pid_proportional);
    RUN_TEST(test_pid_zero_error);
    RUN_TEST(test_pid_integral);
    RUN_TEST(test_pid_saturation);
    return UNITY_END();
}
