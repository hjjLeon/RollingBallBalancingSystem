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

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M3: 4-task framework boot");

    servo_driver_init();
    if (camera_init() != 0) {
        Serial.println("CAMERA INIT FAILED");
        while (true) { delay(1000); }
    }

    sem_frame_ready = xSemaphoreCreateBinary();

    xTaskCreate(task_camera_entry,  "cam",  TASK_STACK_CAMERA,  nullptr, TASK_PRIO_CAMERA,  nullptr);
    xTaskCreate(task_control_entry, "ctl",  TASK_STACK_CONTROL, nullptr, TASK_PRIO_CONTROL, nullptr);
    xTaskCreate(task_web_entry,     "web",  TASK_STACK_WEB,     nullptr, TASK_PRIO_WEB,     nullptr);
    xTaskCreate(task_debug_entry,   "dbg",  TASK_STACK_DEBUG,   nullptr, TASK_PRIO_DEBUG,   nullptr);

    Serial.println("tasks created, control loop running");
}

void loop() {
    // 所有实际工作在 FreeRTOS 任务中
    // loop 留空做 idle（M7 加看门狗喂狗）
    delay(1000);
}
#endif
