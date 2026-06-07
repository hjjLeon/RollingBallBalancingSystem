#include <unity.h>
#include <cmath>
#include "control.h"
#include "runtime_config.h"
#include "config.h"

void setUp(void) {}
void tearDown(void) {}

static config_t default_cfg() {
    config_t cfg = {};
    cfg.geom.r_plate_mm = GEOM_R_PLATE;
    cfg.geom.r_arm_mm = GEOM_R_ARM;
    cfg.geom.theta0_deg = GEOM_THETA0;
    return cfg;
}

void test_ik_zero(void) {
    double angles[3];
    control_inverse_kinematics(0.0, 0.0, default_cfg(), angles);
    // 三个舵机都到中位 90°
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[2]);
}

void test_ik_pure_alpha_x(void) {
    double angles[3];
    control_inverse_kinematics(0.1, 0.0, default_cfg(), angles);
    // 预期：servo 0 = 90 + asin(5/10)·180/π ≈ 120°
    //       servo 1 = 90 + asin(-2.5/10)·180/π ≈ 75.5°
    //       servo 2 = 90 + asin(-2.5/10)·180/π ≈ 75.5°
    TEST_ASSERT_FLOAT_WITHIN(0.5, 120.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 75.5, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 75.5, angles[2]);
}

void test_ik_pure_alpha_y(void) {
    double angles[3];
    control_inverse_kinematics(0.0, 0.1, default_cfg(), angles);
    // 预期：servo 0 = 90 (alpha_y 对 servo 0 无影响)
    //       servo 1 = 90 + asin(√3·50/2·0.1/10)·180/π
    //               = 90 + asin(√3/4)·180/π ≈ 90 + 25.7 ≈ 115.7°
    //       servo 2 = 90 - 25.7 ≈ 64.3°
    TEST_ASSERT_FLOAT_WITHIN(0.5, 90.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 115.7, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 64.3, angles[2]);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_ik_zero);
    RUN_TEST(test_ik_pure_alpha_x);
    RUN_TEST(test_ik_pure_alpha_y);
    return UNITY_END();
}
