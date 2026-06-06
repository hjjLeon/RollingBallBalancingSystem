#include <unity.h>
#include "state.h"
#include "config.h"

void setUp(void) {}
void tearDown(void) {}

void test_init_to_calibrate_on_ball_found(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::CALIBRATE, state_transition(SystemState::INIT, in));
}

void test_calibrate_to_balance_on_ball(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::CALIBRATE, in));
}

void test_balance_to_fault_after_out_of_bounds(void) {
    StateInput in = {true, false, 0, STATE_FRAMES_OUT_OF_BOUNDS};
    TEST_ASSERT_EQUAL(SystemState::FAULT, state_transition(SystemState::BALANCE, in));
}

void test_balance_to_no_ball_after_threshold(void) {
    StateInput in = {false, false, STATE_FRAMES_NO_BALL, 0};
    TEST_ASSERT_EQUAL(SystemState::NO_BALL, state_transition(SystemState::BALANCE, in));
}

void test_no_ball_to_balance_on_recovery(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::NO_BALL, in));
}

void test_fault_to_balance_on_recovery(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::FAULT, in));
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_init_to_calibrate_on_ball_found);
    RUN_TEST(test_calibrate_to_balance_on_ball);
    RUN_TEST(test_balance_to_fault_after_out_of_bounds);
    RUN_TEST(test_balance_to_no_ball_after_threshold);
    RUN_TEST(test_no_ball_to_balance_on_recovery);
    RUN_TEST(test_fault_to_balance_on_recovery);
    return UNITY_END();
}
