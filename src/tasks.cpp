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

SemaphoreHandle_t sem_frame_ready = nullptr;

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
    PID pid_x(CTRL_KP_X, CTRL_KI_X, CTRL_KD_X,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    PID pid_y(CTRL_KP_Y, CTRL_KI_Y, CTRL_KD_Y,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    const double dt = 1.0 / CTRL_PERIOD_HZ;

    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) == pdTRUE) {
            int w, h;
            const uint16_t* buf = camera_get_latest(&w, &h);

            BallPos pos;
            bool found = vision_find_ball(buf, w, h, &pos);

            double ax = 0, ay = 0;
            if (found) {
                ax = pid_x.update(0.0, pos.x_norm, dt);
                ay = pid_y.update(0.0, pos.y_norm, dt);
            } else {
                pid_x.reset();
                pid_y.reset();
            }

            double angles[3];
            control_inverse_kinematics(ax, ay, angles);
            servo_driver_set_angles(angles);

            StateSnapshot snap = {};
            snap.state = found ? SystemState::BALANCE : SystemState::NO_BALL;
            snap.x_norm = pos.x_norm;
            snap.y_norm = pos.y_norm;
            snap.alpha_x = ax;
            snap.alpha_y = ay;
            for (int i = 0; i < 3; i++) snap.angles_deg[i] = angles[i];
            snap.timestamp_ms = millis();
            snapshot_set(snap);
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
