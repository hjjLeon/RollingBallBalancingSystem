#pragma once

#include "runtime_config.h"

// 逆运动学：板倾角 (alpha_x, alpha_y) [rad] → 3 个舵机角度 [度]
void control_inverse_kinematics(double alpha_x, double alpha_y,
                                const config_t& cfg, double angles_deg[3]);

// 正运动学：3 个舵机角度 [度] → 板倾角 (alpha_x, alpha_y) [rad]
void control_forward_kinematics(const double angles_deg[3], double& alpha_x, double& alpha_y);

class PID {
public:
    PID(double kp, double ki, double kd, double out_min, double out_max, double lpf_alpha);
    double update(double setpoint, double measured, double dt);
    void reset();
    void reset_i_only();   // 清零积分，保留 last_error_/last_deriv_/first_update_
    void set_gains(double kp, double ki, double kd);
    void set_limits(double out_min, double out_max);
private:
    double kp_, ki_, kd_;
    double out_min_, out_max_;
    double lpf_alpha_;
    double integral_;
    double last_error_;
    double last_deriv_;
    bool first_update_;
};
