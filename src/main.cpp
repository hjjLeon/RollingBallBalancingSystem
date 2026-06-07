#ifdef PIO_UNIT_TESTING
// Native test mode: provide a stub so the src library compiles
// The actual main() is in each test file
void setup() {}
void loop() {}
#else
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include "servo_driver.h"
#include "camera.h"
#include "tasks.h"
#include "config.h"
#include <esp_task_wdt.h>
#include "fs_manager.h"
#include "log.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M8: filesystem boot");

    if (!fs_mount()) {
        Serial.println("LittleFS mount FAILED (non-fatal)");
    } else {
        Serial.printf("LittleFS OK, used=%u total=%u\n", fs_used(), fs_total());
    }

    log_init();

    servo_driver_init();
    if (camera_init() != 0) {
        Serial.println("CAMERA INIT FAILED");
        while (true) { delay(1000); }
    }

    sem_frame_ready = xSemaphoreCreateBinary();

    xTaskCreate(task_camera_entry,  "cam",  TASK_STACK_CAMERA,  nullptr, TASK_PRIO_CAMERA,  &camera_task_handle);
    xTaskCreate(task_control_entry, "ctl",  TASK_STACK_CONTROL, nullptr, TASK_PRIO_CONTROL, nullptr);
    xTaskCreate(task_web_entry,     "web",  TASK_STACK_WEB,     nullptr, TASK_PRIO_WEB,     nullptr);
    // xTaskCreate(task_debug_entry,   "dbg",  TASK_STACK_DEBUG,   nullptr, TASK_PRIO_DEBUG,   nullptr);

    esp_task_wdt_init(10, true);
    esp_task_wdt_add(nullptr);

    Serial.println("tasks created, control loop running");
}

void loop() {
    esp_task_wdt_reset();
    delay(1000);
}
#endif
