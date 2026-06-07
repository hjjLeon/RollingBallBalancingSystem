#include <unity.h>
#include "runtime_config.h"
#include "config.h"

extern config_t baked_in_from_macros();  // 暴露供测试

void test_baked_in_matches_macros() {
    config_t d = baked_in_from_macros();
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, d.geom.r_plate_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_ARM,   d.geom.r_arm_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_L_LINK,  d.geom.l_link_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_THETA0,  d.geom.theta0_deg);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X,    d.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KI_X,    d.ctrl.ki_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KD_X,    d.ctrl.kd_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_OUT_MIN_RAD, d.ctrl.out_min_rad);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_DERIV_LPF_ALPHA, d.ctrl.deriv_lpf_alpha);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_OUT_OF_BOUNDS, d.state.frames_out_of_bounds);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_NO_BALL, d.state.frames_no_ball);
    TEST_ASSERT_EQUAL_DOUBLE(STATE_DECAY_PER_FRAME, d.state.decay_per_frame);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_baked_in_matches_macros);
    return UNITY_END();
}
