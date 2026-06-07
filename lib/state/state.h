#pragma once

enum class SystemState {
    INIT,
    WARMUP,
    BALANCE,
    FAULT,
    NO_BALL,
    CALIBRATION,   // 手动校准模式
};

struct StateSnapshot {
    SystemState state;
    double x_norm;
    double y_norm;
    double alpha_x;
    double alpha_y;
    double angles_deg[3];
    unsigned long timestamp_ms;
};

// 当前状态（无锁，4 字节原子读）
extern volatile SystemState g_state;
const char* state_name(SystemState s);

struct StateInput {
    bool ball_found;
    bool ball_in_bounds;  // sqrt(x^2+y^2) < STATE_FAULT_RADIUS_NORM
    unsigned long no_ball_frames;
    unsigned long out_of_bounds_frames;
};

SystemState state_transition(SystemState current, const StateInput& in);
