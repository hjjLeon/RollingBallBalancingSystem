#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

extern SemaphoreHandle_t sem_frame_ready;
extern TaskHandle_t camera_task_handle;

void task_camera_entry(void* arg);
void task_control_entry(void* arg);
void task_web_entry(void* arg);
void task_debug_entry(void* arg);
void task_log_entry(void* arg);
