#include "control.h"
#define _USE_MATH_DEFINES
#include <cmath>
#include "config.h"

void control_inverse_kinematics(double alpha_x, double alpha_y,
                                const config_t& cfg, double angles_deg[3]) {
    // 见 spec §9
    const double R = cfg.geom.r_plate_mm;
    const double r = cfg.geom.r_arm_mm;
    const double theta0 = cfg.geom.theta0_deg;

    double dh[3];
    dh[0] =  R * alpha_x;
    dh[1] = -R/2 * alpha_x + (std::sqrt(3.0)/2) * R * alpha_y;
    dh[2] = -R/2 * alpha_x - (std::sqrt(3.0)/2) * R * alpha_y;

    for (int i = 0; i < 3; i++) {
        double arg = dh[i] / r;
        if (arg > 1.0) arg = 1.0;   // 饱和
        if (arg < -1.0) arg = -1.0;
        angles_deg[i] = theta0 + std::asin(arg) * 180.0 / M_PI;
    }
}

void control_forward_kinematics(const double angles_deg[3], double& alpha_x, double& alpha_y) {
    const double R = GEOM_R_PLATE;
    const double r = GEOM_R_ARM;
    const double theta0 = GEOM_THETA0;
    double dh[3];
    for (int i = 0; i < 3; i++) {
        double arg = (angles_deg[i] - theta0) * M_PI / 180.0;
        dh[i] = r * sin(arg);
    }
    alpha_x =  dh[0] / R;
    alpha_y = (dh[1] - dh[2]) / (sqrt(3.0) * R);
}

PID::PID(double kp, double ki, double kd, double out_min, double out_max, double lpf_alpha)
    : kp_(kp), ki_(ki), kd_(kd),
      out_min_(out_min), out_max_(out_max), lpf_alpha_(lpf_alpha),
      integral_(0), last_error_(0), last_deriv_(0),
      first_update_(true) {}

void PID::reset() {
    integral_ = 0;
    last_error_ = 0;
    last_deriv_ = 0;
    first_update_ = true;
}

void PID::reset_i_only() {
    // 部分 reset：只清积分项。
    // 保留 last_error_/last_deriv_/first_update_ 以避免下一帧微分冲击，
    // 用于在保持 D 通道历史的同时（例如模式切换/重置 I 通道）使用。
    integral_ = 0;
}

void PID::set_gains(double kp, double ki, double kd) { kp_=kp; ki_=ki; kd_=kd; }
void PID::set_limits(double mn, double mx) { out_min_=mn; out_max_=mx; }

double PID::update(double setpoint, double measured, double dt) {
    double error = setpoint - measured;
    integral_ += error * dt;
    double deriv;
    if (first_update_) {
        deriv = 0;
        first_update_ = false;
    } else {
        double raw_deriv = (error - last_error_) / dt;
        deriv = lpf_alpha_ * raw_deriv + (1 - lpf_alpha_) * last_deriv_;
        last_deriv_ = deriv;
    }
    last_error_ = error;
    double out = kp_ * error + ki_ * integral_ + kd_ * deriv;
    if (out > out_max_) out = out_max_;
    if (out < out_min_) out = out_min_;
    return out;
}
