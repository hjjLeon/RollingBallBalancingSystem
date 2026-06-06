#pragma once

enum class SystemState {
    INIT,
    CALIBRATE,
    BALANCE,
    FAULT,
    NO_BALL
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
