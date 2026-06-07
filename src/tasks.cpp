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
#include "trace.h"
#include "web_api.h"   // for g_last_calib_heartbeat_ms, g_last_calib_hb_value_ms

SemaphoreHandle_t sem_frame_ready = nullptr;
TaskHandle_t camera_task_handle = nullptr;

// === reset_i flag（web_api.cpp 调此函数请求清积分；控制循环在每帧开头处理）===
static volatile bool g_reset_i_pending = false;
void pid_reset_i_request() { g_reset_i_pending = true; }   // 给 web_api.cpp 调（非 static, 外部链接）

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

    // 顶层声明（trace_push 在所有分支都要读这些值）
    unsigned long no_ball_frames = 0;
    unsigned long out_of_bounds_frames = 0;
    BallPos last_pos = {0, 0, 0};
    int decay_frames = 0;
    BallPos pos_use = {0, 0, 0};
    double ax = 0, ay = 0;
    double angles[3] = {cfg.geom.theta0_deg, cfg.geom.theta0_deg, cfg.geom.theta0_deg};

    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) != pdTRUE) continue;

        // 每帧从 runtime_config 拉快照（PID 增益/限幅/IK 几何/状态机阈值都可热更）
        cfg = rc_get_snapshot();

        // 热更 PID
        pid_x.set_gains(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x);
        pid_y.set_gains(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y);
        pid_x.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);
        pid_y.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);

        // === 新增：CALIBRATION 心跳超时检查（spec §4.4: timeout = max(hb*2, 5000)） ===
        SystemState cur = g_state;   // 抓一次（4 字节 atomic on ESP32）
        if (cur == SystemState::CALIBRATION) {
            unsigned long timeout = g_last_calib_hb_value_ms * 2;
            if (timeout < 5000) timeout = 5000;   // spec 硬下限
            if (millis() - g_last_calib_heartbeat_ms > timeout) {
                g_state = SystemState::INIT;
                Serial.printf("[calib] heartbeat timeout (%lu ms), auto-exit\n", timeout);
                cur = SystemState::INIT;
            }
        }

        // === 新增：reset_i flag ===
        if (g_reset_i_pending) {
            pid_x.reset_i_only();
            pid_y.reset_i_only();
            g_reset_i_pending = false;
        }

        int w, h;
        const uint16_t* buf = camera_get_latest(&w, &h);

        BallPos pos;
        bool found = false;

        // === 新增：CALIBRATION 分支 — 不跑 vision/PID/servo（servo 由 /api/servo/test 直接写） ===
        if (cur != SystemState::CALIBRATION) {
            found = vision_find_ball(buf, w, h, &pos);

            BallPos p_use = pos;
            if (!found) {
                no_ball_frames++;
                if (decay_frames < cfg.state.decay_cap_frames) {
                    p_use = last_pos;
                    last_pos.x_norm *= cfg.state.decay_per_frame;
                    last_pos.y_norm *= cfg.state.decay_per_frame;
                    decay_frames++;
                }
            } else {
                no_ball_frames = 0;
                decay_frames = 0;
                last_pos = pos;
            }
            pos_use = p_use;

            bool in_bounds = (pos_use.x_norm*pos_use.x_norm + pos_use.y_norm*pos_use.y_norm)
                              < cfg.state.fault_radius_norm * cfg.state.fault_radius_norm;
            if (in_bounds) out_of_bounds_frames = 0;
            else out_of_bounds_frames++;

            StateInput input = {found, in_bounds, no_ball_frames, out_of_bounds_frames};
            // 重要：state_transition 收到 CALIBRATION 会自循环返回 CALIBRATION
            // 外部 exit 路径直接写 g_state（web_api 或心跳超时）
            SystemState next = state_transition(cur, input);
            if (next != cur) g_state = next;
            cur = next;   // 本帧后续用 cur

            if (cur == SystemState::BALANCE) {
                ax = pid_x.update(0.0, pos_use.x_norm, dt);
                ay = pid_y.update(0.0, pos_use.y_norm, dt);
            } else {
                pid_x.reset();
                pid_y.reset();
                ax = ay = 0;
            }

            if (cur == SystemState::BALANCE) {
                control_inverse_kinematics(ax, ay, cfg, angles);
            } else {
                angles[0] = angles[1] = angles[2] = cfg.geom.theta0_deg;
            }
            servo_driver_set_angles(angles);
        } else {
            // CALIBRATION 分支：servo 由 /api/servo/test 直接写，本帧不动
            // 视 pos_use / ax / ay / angles 保持上次值（顶层声明已有初值）
            // 状态机自循环，cur 不变
        }

        // === 改：snapshot 用 cur 而非 state（不再有局部 state）===
        StateSnapshot snap = {};
        snap.state = cur;
        snap.x_norm = pos_use.x_norm;
        snap.y_norm = pos_use.y_norm;
        snap.alpha_x = ax;
        snap.alpha_y = ay;
        snap.angles_deg[0] = angles[0];
        snap.angles_deg[1] = angles[1];
        snap.angles_deg[2] = angles[2];
        snap.timestamp_ms = millis();
        snapshot_set(snap);

        // === 新增：trace_push ===
        if (cur != SystemState::INIT) {
            trace_sample_t ts = {
                snap.timestamp_ms,
                (uint8_t)snap.state,
                (float)snap.x_norm, (float)snap.y_norm,
                (float)snap.alpha_x, (float)snap.alpha_y,
                (float)snap.angles_deg[0], (float)snap.angles_deg[1], (float)snap.angles_deg[2]
            };
            trace_push(ts);
        }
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
