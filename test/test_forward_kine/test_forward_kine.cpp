#include <unity.h>
#include <cmath>
#include "control.h"

void setUp(void) {}
void tearDown(void) {}

void test_roundtrip_zero(void) {
    double angles[3] = {90, 90, 90};
    double ax, ay;
    control_forward_kinematics(angles, ax, ay);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 0.0, ax);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 0.0, ay);
}

void test_roundtrip_inverse_then_forward(void) {
    // FK → IK 往返（小倾角精度好）
    double angles_in[3] = {92, 89, 91};  // ±2° 工作范围
    double ax, ay;
    control_forward_kinematics(angles_in, ax, ay);
    double angles_out[3];
    control_inverse_kinematics(ax, ay, angles_out);
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1.2, angles_in[i], angles_out[i]);
    }
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_roundtrip_zero);
    RUN_TEST(test_roundtrip_inverse_then_forward);
    return UNITY_END();
}
