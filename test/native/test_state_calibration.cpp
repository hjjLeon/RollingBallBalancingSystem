#include <unity.h>
#include "state.h"

void setUp() {}
void tearDown() {}

void test_calibration_is_absorbing_state() {
    // 不管 input 是什么，CALIBRATION → CALIBRATION
    StateInput in_no_ball = {false, true, 100, 0};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_no_ball) == SystemState::CALIBRATION);

    StateInput in_out_of_bounds = {true, false, 0, 100};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_out_of_bounds) == SystemState::CALIBRATION);

    StateInput in_good = {true, true, 0, 0};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_good) == SystemState::CALIBRATION);
}

void test_state_name_includes_calibration() {
    TEST_ASSERT_EQUAL_STRING("CALIBRATION", state_name(SystemState::CALIBRATION));
    TEST_ASSERT_EQUAL_STRING("WARMUP", state_name(SystemState::WARMUP));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_calibration_is_absorbing_state);
    RUN_TEST(test_state_name_includes_calibration);
    return UNITY_END();
}
