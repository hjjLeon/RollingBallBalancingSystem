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
