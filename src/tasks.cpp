#include "tasks.h"
#include <Arduino.h>
#include "camera.h"
#include "vision.h"
#include "control.h"
#include "servo_driver.h"
#include "state.h"
#include "debug.h"
#include "web_stream.h"
#include "config.h"
#include "runtime_config.h"
#include "log.h"

SemaphoreHandle_t sem_frame_ready = nullptr;
TaskHandle_t camera_task_handle = nullptr;

void task_camera_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000 / CTRL_PERIOD_HZ);
    TickType_t last = xTaskGetTickCount();
    while (true) {
        int slot;
        camera_capture(&slot);
        xSemaphoreGive(sem_frame_ready);
        vTaskDelayUntil(&last, period);
    }
}

void task_control_entry(void* arg) {
    (void)arg;
    config_t cfg = rc_get_snapshot();
    PID pid_x(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x,
              cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad, cfg.ctrl.deriv_lpf_alpha);
    PID pid_y(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y,
              cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad, cfg.ctrl.deriv_lpf_alpha);
    const double dt = 1.0 / CTRL_PERIOD_HZ;

    SystemState state = SystemState::INIT;
    unsigned long no_ball_frames = 0;
    unsigned long out_of_bounds_frames = 0;
    BallPos last_pos = {0, 0, 0};
    int decay_frames = 0;

    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) != pdTRUE) continue;

        // 每帧从 runtime_config 拉快照（PID 增益/限幅/IK 几何/状态机阈值都可热更）
        cfg = rc_get_snapshot();

        // 热更 PID
        pid_x.set_gains(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x);
        pid_y.set_gains(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y);
        pid_x.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);
        pid_y.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);

        int w, h;
        const uint16_t* buf = camera_get_latest(&w, &h);
        BallPos pos;
        bool found = vision_find_ball(buf, w, h, &pos);

        BallPos pos_use = pos;
        if (!found) {
            no_ball_frames++;
            if (decay_frames < cfg.state.decay_cap_frames) {
                pos_use = last_pos;
                last_pos.x_norm *= cfg.state.decay_per_frame;
                last_pos.y_norm *= cfg.state.decay_per_frame;
                decay_frames++;
            }
        } else {
            no_ball_frames = 0;
            decay_frames = 0;
            last_pos = pos;
        }

        bool in_bounds = (pos_use.x_norm*pos_use.x_norm + pos_use.y_norm*pos_use.y_norm)
                          < cfg.state.fault_radius_norm * cfg.state.fault_radius_norm;
        if (in_bounds) out_of_bounds_frames = 0;
        else out_of_bounds_frames++;

        StateInput input = {found, in_bounds, no_ball_frames, out_of_bounds_frames};
        state = state_transition(state, input);

        double ax = 0, ay = 0;
        if (state == SystemState::BALANCE) {
            ax = pid_x.update(0.0, pos_use.x_norm, dt);
            ay = pid_y.update(0.0, pos_use.y_norm, dt);
        } else {
            pid_x.reset();
            pid_y.reset();
        }

        double angles[3];
        if (state == SystemState::BALANCE) {
            control_inverse_kinematics(ax, ay, cfg, angles);
        } else {
            angles[0] = angles[1] = angles[2] = cfg.geom.theta0_deg;
        }
        servo_driver_set_angles(angles);

        StateSnapshot snap = {};
        snap.state = state;
        snap.x_norm = pos_use.x_norm;
        snap.y_norm = pos_use.y_norm;
        snap.alpha_x = ax;
        snap.alpha_y = ay;
        for (int i = 0; i < 3; i++) snap.angles_deg[i] = angles[i];
        snap.timestamp_ms = millis();
        snapshot_set(snap);
    }
}

void task_web_entry(void* arg) {
    (void)arg;
    web_stream_start();
    while (true) {
        web_stream_loop();
        delay(50);
    }
}

void task_debug_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(200);  // 5Hz
    TickType_t last = xTaskGetTickCount();
    while (true) {
        StateSnapshot s = snapshot_get();
        Serial.printf("%lu %s x=%.3f y=%.3f ax=%.3f ay=%.3f a=[%.1f,%.1f,%.1f]\n",
                      s.timestamp_ms, state_name(s.state),
                      s.x_norm, s.y_norm, s.alpha_x, s.alpha_y,
                      s.angles_deg[0], s.angles_deg[1], s.angles_deg[2]);
        vTaskDelayUntil(&last, period);
    }
}
