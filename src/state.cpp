#include "state.h"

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
