#include "servo_driver.h"

uint32_t angle_to_duty(float angle_deg) {
    // 把 [0, 180] 映射到 [SERVO_PWM_MIN_US, SERVO_PWM_MAX_US]
    float pulse_us = SERVO_PWM_MIN_US
                   + (angle_deg / 180.0f) * (SERVO_PWM_MAX_US - SERVO_PWM_MIN_US);
    // 把脉宽 (us) 转成 LEDC duty count
    constexpr float period_us = 1000000.0f / SERVO_PWM_FREQ_HZ;
    constexpr float duty_max = (float)(1 << SERVO_PWM_RES_BITS);
    return (uint32_t)(pulse_us / period_us * duty_max);
}

#ifndef PIO_UNIT_TESTING
#include <Arduino.h>

// 通道分配
static const int servo_pins[3] = {PIN_SERVO_0, PIN_SERVO_1, PIN_SERVO_2};
static const int ledc_channels[3] = {0, 1, 2};  // 0-7 可用
static bool armed = false;

void servo_driver_init() {
    // 安全顺序：先设置所有通道为 1500us（中性），再 attach pin
    // 避免 GPIO 浮空时舵机跑到 0° 或 180°
    for (int i = 0; i < 3; i++) {
        ledcSetup(ledc_channels[i], SERVO_PWM_FREQ_HZ, SERVO_PWM_RES_BITS);
        ledcWrite(ledc_channels[i], angle_to_duty(GEOM_THETA0));
    }
    // 等待 duty 锁存
    delay(50);
    for (int i = 0; i < 3; i++) {
        ledcAttachPin(servo_pins[i], ledc_channels[i]);
    }
    // 等待舵机归位
    delay(500);
    armed = true;
}

void servo_driver_set_angles(const double angles_deg[3]) {
    if (!armed) return;
    for (int i = 0; i < 3; i++) {
        ledcWrite(ledc_channels[i], angle_to_duty((float)angles_deg[i]));
    }
}

void servo_driver_disarm() {
    for (int i = 0; i < 3; i++) {
        ledcWrite(ledc_channels[i], 0);  // 0 duty = 持续低电平，舵机失去信号
    }
    armed = false;
}
#endif
