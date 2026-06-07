#pragma once
// === 真理之源：所有调参改这里 ===

// === 硬件：GPIO 引脚 ===
#define PIN_SERVO_0  14  // LEDC channel 0 (避 GPIO 12 flash 冲突)
#define PIN_SERVO_1  13  // LEDC channel 1
#define PIN_SERVO_2  15  // LEDC channel 2
#define PIN_STATUS_LED 33  // 板载红色 LED，反相
#define PIN_FLASH_LED  4   // 相机补光灯，默认关闭

// === 硬件：PWM ===
#define SERVO_PWM_FREQ_HZ  50     // 50Hz 舵机标准
#define SERVO_PWM_RES_BITS 16     // LEDC 分辨率
#define SERVO_PWM_MIN_US   1000   // 1ms = 0°
#define SERVO_PWM_MAX_US   2000   // 2ms = 180°
#define SERVO_PWM_NEUTRAL_US 1500  // 1.5ms = 90° 中位

// === 硬件：相机 ===
#define CAMERA_FRAME_WIDTH  320
#define CAMERA_FRAME_HEIGHT 240
#define CAMERA_PIXEL_FORMAT RGB565

// === 任务优先级 ===
#define TASK_PRIO_CAMERA 2
#define TASK_PRIO_CONTROL 3  // 最高
#define TASK_PRIO_WEB     1
#define TASK_PRIO_DEBUG   1

// === 任务栈大小（字节）===
#define TASK_STACK_CAMERA  4096
#define TASK_STACK_CONTROL 8192
#define TASK_STACK_WEB     8192
#define TASK_STACK_DEBUG   2048

// === 几何参数（装配默认值，实测校准） ===
// 见 spec §9
#define GEOM_R_PLATE  50.0  // 舵机支撑点到板中心距离 (mm) = 板半径
#define GEOM_R_ARM    10.0  // 舵机臂长 (mm)
#define GEOM_L_LINK   30.0  // 连杆长度 (mm)
#define GEOM_THETA0   90.0  // 舵机中位角 (度) = 1500us PWM

// === 控制参数 ===
#define CTRL_PERIOD_HZ 30
#define CTRL_KP_X  8.0
#define CTRL_KI_X  0.5
#define CTRL_KD_X  1.5
#define CTRL_KP_Y  8.0
#define CTRL_KI_Y  0.5
#define CTRL_KD_Y  1.5
#define CTRL_OUT_MIN_RAD -0.15
#define CTRL_OUT_MAX_RAD  0.15
#define CTRL_DERIV_LPF_ALPHA 0.2

// === 状态机阈值 ===
#define STATE_FRAMES_OUT_OF_BOUNDS  15  // 球出界 N 帧 → FAULT
#define STATE_FRAMES_NO_BALL        25  // 找不到球 N 帧 → NO_BALL
#define STATE_DECAY_PER_FRAME       0.85
#define STATE_DECAY_CAP_FRAMES      5
#define STATE_FAULT_RADIUS_NORM     1.3  // 出界阈值（归一化坐标）
#define STATE_FRAMES_RECOVER        5    // FAULT/NO_BALL 后球回 N 帧 → BALANCE

// === 视觉（占位 — M3 改） ===
// v1 实验定。先放占位值。
#define VISION_HSV_H_MIN  30
#define VISION_HSV_H_MAX  90
#define VISION_HSV_S_MIN  100
#define VISION_HSV_S_MAX  255
#define VISION_HSV_V_MIN  50
#define VISION_HSV_V_MAX  255
#define VISION_MIN_PIXELS  20

// === 文件系统 ===
#define FS_MAX_FILENAME_LEN 64
#define FS_MAX_FILE_SIZE    (512 * 1024)  // 512KB 单文件上限

// === OTA ===
#define OTA_MAX_FW_SIZE     (1500 * 1024) // 1.5MB 固件上限
#define OTA_REBOOT_DELAY_MS 1000          // 确认后重启延时

// === 文件管理 API ===
#define API_PATH_MAX 128

// === 固件版本 ===
#define FW_VERSION "1.1.0"  // 每次发布手动递增

// === 打包 OTA 格式（由 lib/bundle_format 定义） ===
#include "bundle_format.h"

// === 日志组件 ===
#define LOG_FILE_PATH        "/log.txt"
#define LOG_FILE_NAME        "log.txt"
#define LOG_FILE_MAX_SIZE    (64 * 1024)
#define LOG_BUFFER_SIZE      (4 * 1024)
#define LOG_LINE_MAX         256
#define LOG_FLUSH_MS         2000
#define LOG_TASK_STACK       2048
#define LOG_TASK_PRIO        1
#define LOG_LEVEL_DEFAULT    LOG_INFO
#define LOG_NVS_NAMESPACE    "log"
#define LOG_NVS_KEY_LEVEL    "level"
