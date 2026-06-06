#include "debug.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>

// 共享状态：control 任务写、debug 任务读
static StateSnapshot snapshot = {};
static portMUX_TYPE snapshot_mux = portMUX_INITIALIZER_UNLOCKED;

StateSnapshot snapshot_get() {
    StateSnapshot s;
    taskENTER_CRITICAL(&snapshot_mux);
    s = snapshot;
    taskEXIT_CRITICAL(&snapshot_mux);
    return s;
}

void snapshot_set(const StateSnapshot& s) {
    taskENTER_CRITICAL(&snapshot_mux);
    snapshot = s;
    taskEXIT_CRITICAL(&snapshot_mux);
}
