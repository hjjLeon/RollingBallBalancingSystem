#include "tasks.h"
#include "camera.h"
#include "vision.h"
#include "control.h"
#include "servo_driver.h"
#include "config.h"

SemaphoreHandle_t sem_frame_ready = nullptr;

void task_camera_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000 / CTRL_PERIOD_HZ);
    TickType_t last = xTaskGetTickCount();
    while (true) {
        int slot;
        if (camera_capture(&slot) == 0) {
            xSemaphoreGive(sem_frame_ready);
        }
        vTaskDelayUntil(&last, period);
    }
}

void task_control_entry(void* arg) {
    (void)arg;
    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) == pdTRUE) {
            // 占位 — M3 末尾接 vision/control
            int w, h;
            const uint16_t* buf = camera_get_latest(&w, &h);
            (void)buf; (void)w; (void)h;
        }
    }
}

void task_web_entry(void* arg) {
    (void)arg;
    // 占位 — M6 实现
    vTaskSuspend(nullptr);
}

void task_debug_entry(void* arg) {
    (void)arg;
    vTaskSuspend(nullptr);
}
