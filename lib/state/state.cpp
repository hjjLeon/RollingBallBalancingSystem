#include "state.h"
#include "config.h"

volatile SystemState g_state = SystemState::INIT;

const char* state_name(SystemState s) {
    switch (s) {
        case SystemState::INIT: return "INIT";
        case SystemState::CALIBRATE: return "CALIBRATE";
        case SystemState::BALANCE: return "BALANCE";
        case SystemState::FAULT: return "FAULT";
        case SystemState::NO_BALL: return "NO_BALL";
    }
    return "?";
}

SystemState state_transition(SystemState current, const StateInput& in) {
    switch (current) {
        case SystemState::INIT:
            return in.ball_found ? SystemState::CALIBRATE : SystemState::INIT;
        case SystemState::CALIBRATE:
            return in.ball_found ? SystemState::BALANCE : SystemState::CALIBRATE;
        case SystemState::BALANCE:
            if (!in.ball_found && in.no_ball_frames >= STATE_FRAMES_NO_BALL) {
                return SystemState::NO_BALL;
            }
            if (!in.ball_in_bounds && in.out_of_bounds_frames >= STATE_FRAMES_OUT_OF_BOUNDS) {
                return SystemState::FAULT;
            }
            return SystemState::BALANCE;
        case SystemState::FAULT:
        case SystemState::NO_BALL:
            return in.ball_found && in.ball_in_bounds ? SystemState::BALANCE : current;
    }
    return current;
}
