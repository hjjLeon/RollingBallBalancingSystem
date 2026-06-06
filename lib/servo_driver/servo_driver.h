#pragma once
#include <stdint.h>
#include "config.h"

void servo_driver_init();
void servo_driver_set_angles(const double angles_deg[3]);
void servo_driver_disarm();

// 把舵机角度（度）转成 LEDC duty（16-bit 数值）
uint32_t angle_to_duty(float angle_deg);
