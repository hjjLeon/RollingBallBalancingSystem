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
#include <ArduinoOTA.h>
#include "fs_manager.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M8: filesystem + OTA boot");

    if (!fs_mount()) {
        Serial.println("LittleFS mount FAILED (non-fatal)");
    } else {
        Serial.printf("LittleFS OK, used=%u total=%u\n", fs_used(), fs_total());
    }

    servo_driver_init();
    if (camera_init() != 0) {
        Serial.println("CAMERA INIT FAILED");
        while (true) { delay(1000); }
    }

    sem_frame_ready = xSemaphoreCreateBinary();

    xTaskCreate(task_camera_entry,  "cam",  TASK_STACK_CAMERA,  nullptr, TASK_PRIO_CAMERA,  nullptr);
    xTaskCreate(task_control_entry, "ctl",  TASK_STACK_CONTROL, nullptr, TASK_PRIO_CONTROL, nullptr);
    // M6: web task 暂禁用，WiFi 启动电流过大触发 brownout
    // 用外部 5V/3A 适配器供电后可恢复
    xTaskCreate(task_web_entry,     "web",  TASK_STACK_WEB,     nullptr, TASK_PRIO_WEB,     nullptr);
    xTaskCreate(task_debug_entry,   "dbg",  TASK_STACK_DEBUG,   nullptr, TASK_PRIO_DEBUG,   nullptr);

    esp_task_wdt_init(10, true);  // 10s timeout, panic on trigger
    esp_task_wdt_add(nullptr);    // 当前 loop task

    // ArduinoOTA 开发用无线烧录
    ArduinoOTA.begin();
    Serial.println("ArduinoOTA ready");

    Serial.println("tasks created, control loop running");
}

void loop() {
    esp_task_wdt_reset();
    ArduinoOTA.handle();
    delay(10);
}
#endif
