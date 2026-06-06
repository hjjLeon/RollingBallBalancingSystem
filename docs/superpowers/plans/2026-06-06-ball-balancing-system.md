# Ball-on-Plate 平衡系统 v1 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 基于 ESP32-CAM (AI-Thinker) + 3× MG90S 舵机 + 100mm 圆板 + 6mm 钢珠实现双轴平衡系统 — v1 目标：球稳定在板中心 ±2cm 持续 30 秒。

**Architecture:** 单板闭环。4 FreeRTOS 任务（camera/control/web/debug）。双 PID + 逆运动学驱动 3 舵机 + 连杆。相机板下仰视 + 自然光下视觉检测（算法 M3 实验定）。

**Tech Stack:**
- PlatformIO Core 6.1.18 + Arduino 框架（基于 FreeRTOS）
- espressif32 平台 6.12.0
- AI-Thinker ESP32-CAM（OV2640）
- PC 端测试：PlatformIO `native` 环境 + Unity 测试框架
- 串口：CH340 on COM5

**参考文档：** `docs/superpowers/specs/2026-06-06-ball-balancing-system-design.md`

---

## 文件结构

```
D:/Project/esp32/RollingBallBalancingSystem/
├── platformio.ini                  # 项目配置（[env:esp32cam] + [env:native]）
├── src/
│   ├── main.cpp                    # setup() + 4 任务创建
│   ├── config.h                    # 所有常量（引脚/HSV 阈值/PID/几何）
│   ├── camera.h / .cpp             # OV2640 + 双缓冲
│   ├── vision.h / .cpp             # find_ball（算法 M3 实验定）
│   ├── control.h / .cpp            # PID 类 + 逆/正运动学
│   ├── servo_driver.h / .cpp       # LEDC PWM
│   ├── web_stream.h / .cpp         # HTTP 状态页（v1 无图）
│   ├── debug.h / .cpp              # 串口状态帧
│   └── state.h / .cpp              # 状态机
├── test/                           # PC 单元测试
│   ├── test_smoke/test_smoke.cpp
│   ├── test_servo/test_servo.cpp
│   ├── test_ik/test_ik.cpp
│   ├── test_forward_kine/test_forward_kine.cpp
│   ├── test_pid/test_pid.cpp
│   ├── test_state/test_state.cpp
│   ├── test_vision_synth/test_vision_synth.cpp
│   └── test_vision_candidates/     # M3 算法评估（保留历史）
└── docs/superpowers/
    ├── specs/2026-06-06-...md      # 已存在
    └── plans/2026-06-06-...md      # 本文件
```

## 用户需自备的硬件

| 项目 | 备注 |
|---|---|
| ESP32-CAM (AI-Thinker) × 1 | 已在手 |
| MG90S 舵机 × 3 | 已在手 |
| 6mm 钢珠 × 1 | 已在手 |
| 100mm 直径透明亚克力圆板 × 1 | 已在手 |
| 5V/3A 适配器 × 1 | 已在手 |
| 连杆机构（自行设计/打印） | 装配时定 |
| 舵机支架 + 底座（自行设计/打印） | 装配时定 |
| 相机固定臂（板下，板下 50mm） | 自行设计/打印 |
| 水平仪（小气泡式，**用户自备**） | Task 4.3 验证板水平用 |
| 跳线 / 杜邦线 | 接线 |
| 烙铁（可选，连接电源和舵机） | 或用接线端子 |

**关键约定（来自 spec）：**
- `config.h` 是唯一调参入口
- `vision` / `control` 模块**不依赖 Arduino 头**（用纯 C++ 数学），方便 PC 单元测试
- 频率 commit；TDD 用于纯函数（PID、IK、视觉算法）
- 硬件相关模块（camera、servo_driver、web_stream）用"编译+烧录+手动验证"流程

---

# Milestone 1：环境验证

> 目标：PlatformIO 项目能编译 + 烧录到 ESP32-CAM + 板载 LED 能闪。Spec §11 M1。

## Task 1.1：创建 PlatformIO 项目结构

**Files:**
- Create: `platformio.ini`
- Create: `src/main.cpp`

- [ ] **Step 1：写 platformio.ini**

`platformio.ini`:
```ini
[env:esp32cam]
platform = espressif32 @ 6.12.0
board = esp32cam
framework = arduino
monitor_speed = 115200
upload_port = COM5
upload_speed = 921600
build_flags = -DCORE_DEBUG_LEVEL=3

[env:native]
platform = native
test_framework = unity
build_flags = -std=c++17
```

- [ ] **Step 2：写最小 src/main.cpp（helloworld：串口打印 + LED 闪）**

`src/main.cpp`:
```cpp
#include <Arduino.h>

#define STATUS_LED 33  // 板载红色 LED

void setup() {
    Serial.begin(115200);
    pinMode(STATUS_LED, OUTPUT);
    delay(1000);
    Serial.println("hello from esp32-cam");
}

void loop() {
    digitalWrite(STATUS_LED, HIGH);
    delay(500);
    digitalWrite(STATUS_LED, LOW);
    delay(500);
    Serial.println("tick");
}
```

- [ ] **Step 3：编译验证**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam`
Expected: 编译成功，无错误。

- [ ] **Step 4：烧录到 ESP32-CAM**

Run: `pio run -e esp32cam -t upload`
Expected: 烧录成功，串口输出 `hello from esp32-cam`，LED 1Hz 闪烁。

> 注：ESP32-CAM 烧录时 GPIO 0 必须接地。`pio` 工具链会通过串口 RTS/DTR 自动控制（如已配置）。如果失败，按住板载 IO0 按钮、按下 RST 按钮、释放 RST、释放 IO0。

- [ ] **Step 5：串口监视验证**

Run: `pio device monitor -p COM5`
Expected: 看到 "hello from esp32-cam" 一次 + "tick" 每秒一次。Ctrl+C 退出。

- [ ] **Step 6：commit**

```bash
git add platformio.ini src/main.cpp
git commit -m "M1: PlatformIO project skeleton + hello world blink on GPIO 33"
```

---

## Task 1.2：搭建 PC 单元测试基础设施

**Files:**
- Create: `test/test_smoke/test_smoke.cpp`

- [ ] **Step 1：写一个冒烟测试**

`test/test_smoke/test_smoke.cpp`:
```cpp
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

void test_unity_works(void) {
    TEST_ASSERT_EQUAL(2, 1 + 1);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_unity_works);
    return UNITY_END();
}
```

- [ ] **Step 2：跑测试**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio test -e native`
Expected: `test_unity_works ... PASS`

- [ ] **Step 3：commit**

```bash
git add test/test_smoke/test_smoke.cpp
git commit -m "M1: add PC unit test infrastructure (Unity framework)"
```

---

# Milestone 2：硬件框架 + 舵机驱动

> 目标：3 路舵机 LEDC PWM 输出 + 安全启动序列 + PC 端舵机角度→PWM 转换的单元测试。Spec §3 Boot 顺序、§4 servo_driver API。

## Task 2.1：写 config.h

**Files:**
- Create: `src/config.h`

- [ ] **Step 1：写 config.h，包含所有常量**

`src/config.h`:
```cpp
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
```

- [ ] **Step 2：验证编译**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam`
Expected: 编译成功（虽然没引用，但 header 单独编译应通过）。

- [ ] **Step 3：commit**

```bash
git add src/config.h
git commit -m "M2: config.h with all constants (GPIO/PWM/geometry/control/state)"
```

---

## Task 2.2：写舵机角度→PWM 转换函数（纯函数 TDD）

**Files:**
- Create: `src/servo_driver.h`（仅声明，无实现）
- Create: `src/servo_driver.cpp`（实现 angle_to_duty）
- Create: `test/test_servo/test_servo.cpp`

- [ ] **Step 1：写 servo_driver.h（仅声明）**

`src/servo_driver.h`:
```cpp
#pragma once
#include <stdint.h>
#include "config.h"

void servo_driver_init();
void servo_driver_set_angles(const double angles_deg[3]);
void servo_driver_disarm();

// 把舵机角度（度）转成 LEDC duty（16-bit 数值）
uint32_t angle_to_duty(float angle_deg);
```

- [ ] **Step 2：写失败的 PC 单元测试**

`test/test_servo/test_servo.cpp`:
```cpp
#include <unity.h>
#include "servo_driver.h"

void setUp(void) {}
void tearDown(void) {}

void test_angle_to_duty_neutral(void) {
    // 90° → 1500us → duty 中点
    uint32_t duty = angle_to_duty(90.0f);
    // 50Hz 周期 20000us，duty_max = 65536
    // 1500us / 20000us * 65536 = 4915.2 → 4915 (truncated)
    TEST_ASSERT_EQUAL_UINT32(4915, duty);
}

void test_angle_to_duty_min(void) {
    // 0° → 1000us
    uint32_t duty = angle_to_duty(0.0f);
    // 1000us / 20000us * 65536 = 3276.8 → 3276
    TEST_ASSERT_EQUAL_UINT32(3276, duty);
}

void test_angle_to_duty_max(void) {
    // 180° → 2000us
    uint32_t duty = angle_to_duty(180.0f);
    // 2000us / 20000us * 65536 = 6553.6 → 6553
    TEST_ASSERT_EQUAL_UINT32(6553, duty);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_angle_to_duty_neutral);
    RUN_TEST(test_angle_to_duty_min);
    RUN_TEST(test_angle_to_duty_max);
    return UNITY_END();
}
```

- [ ] **Step 3：跑测试 — 验证失败（链接错误）**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio test -e native`
Expected: FAIL — `undefined reference to angle_to_duty`

- [ ] **Step 4：写实现**

`src/servo_driver.cpp`:
```cpp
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
```

- [ ] **Step 5：跑测试 — 验证通过**

Run: `pio test -e native`
Expected: 3 个测试全 PASS。

- [ ] **Step 6：commit**

```bash
git add src/servo_driver.h src/servo_driver.cpp test/test_servo/test_servo.cpp
git commit -m "M2: servo angle-to-duty conversion (TDD, red->green)"
```

---

## Task 2.3：写舵机 init / set_angles / disarm（硬件绑定）

**Files:**
- Modify: `src/servo_driver.cpp`（已有 angle_to_duty，加其余函数）

- [ ] **Step 1：扩展 servo_driver.cpp**

编辑 `src/servo_driver.cpp` — 在 angle_to_duty 实现之后加：
```cpp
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
```

- [ ] **Step 2：验证编译**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam`
Expected: 编译成功。

- [ ] **Step 3：commit**

```bash
git add src/servo_driver.cpp
git commit -m "M2: servo_driver init/set_angles/disarm (Arduino-bound, double-precision API)"
```

---

## Task 2.4：硬件联调 — 3 路舵机输出

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1：把 main.cpp 改成调用 servo_driver**

`src/main.cpp`:
```cpp
#include <Arduino.h>
#include "servo_driver.h"
#include "config.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M2: servo driver test");

    servo_driver_init();
    Serial.println("servos initialized to neutral (90 deg)");
}

void loop() {
    // 慢扫三个舵机：90° → 100° → 80° → 90°（每个 1s）
    double angles[3] = {GEOM_THETA0, GEOM_THETA0, GEOM_THETA0};
    servo_driver_set_angles(angles);
    Serial.println("90 90 90");
    delay(1000);

    angles[0] = 100; angles[1] = 100; angles[2] = 100;
    servo_driver_set_angles(angles);
    Serial.println("100 100 100");
    delay(1000);

    angles[0] = 80; angles[1] = 80; angles[2] = 80;
    servo_driver_set_angles(angles);
    Serial.println("80 80 80");
    delay(1000);
}
```

- [ ] **Step 2：编译 + 烧录**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam -t upload`
Expected: 烧录成功。

- [ ] **Step 3：手动验证（**板还没装上舵机也行**）**

接 1 个舵机到 PIN_SERVO_0 (GPIO 14)，看舵机臂：
- 0s：90°（中位）
- 1s：100°（转 +10°）
- 2s：80°（转 -10°）
- 3s：90°（回中位）
- 循环

如果没接舵机，用示波器或 LED + 电阻看 GPIO 14 输出 50Hz PWM。

- [ ] **Step 4：commit**

```bash
git add src/main.cpp
git commit -m "M2: main.cpp drives 3 servos through 90-100-80 sweep"
```

---

# Milestone 3：相机 + 视觉

> 目标：相机抓帧 + 双缓冲 + `find_ball` 占位 + 串口打印位置。**算法在 M3 末尾通过实验确定**。Spec §3、§4、§5、§8、§11 M3。

## Task 3.1：相机初始化（OV2640 配置）

**Files:**
- Create: `src/camera.h`
- Create: `src/camera.cpp`

- [ ] **Step 1：写 camera.h**

`src/camera.h`:
```cpp
#pragma once
#include <esp_camera.h>
#include "config.h"

#ifdef __cplusplus
extern "C" {
#endif

// AI-Thinker ESP32-CAM 引脚映射
#define PWDN_GPIO_NUM  32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  0
#define SIOD_GPIO_NUM  26
#define SIOC_GPIO_NUM  27
#define Y9_GPIO_NUM    35
#define Y8_GPIO_NUM    34
#define Y7_GPIO_NUM    39
#define Y6_GPIO_NUM    36
#define Y5_GPIO_NUM    21
#define Y4_GPIO_NUM    19
#define Y3_GPIO_NUM    18
#define Y2_GPIO_NUM    5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM   23
#define PCLK_GPIO_NUM  22

int camera_init();
// 抓一帧到 PSRAM 缓冲。返回 slot 索引（0 或 1），-1 表示失败
int camera_capture(int* out_slot);
// 获取最新完整帧的 RGB565 缓冲 + 宽高
const uint16_t* camera_get_latest(int* out_w, int* out_h);
// 释放一个 slot（camera_task 用）
void camera_release(int slot);

#ifdef __cplusplus
}
#endif
```

- [ ] **Step 2：写 camera.cpp**

`src/camera.cpp`:
```cpp
#include "camera.h"
#include <esp_system.h>

// 双帧 PSRAM 缓冲（各 320×240×2 = 153600 字节）
static uint8_t* fb_buf[2] = {nullptr, nullptr};
static volatile int latest_slot = 0;  // 0 或 1

int camera_init() {
    // 配置 OV2640
    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_4;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_RGB565;
    config.frame_size = FRAMESIZE_QVGA;  // 320×240
    config.jpeg_quality = 12;
    config.fb_count = 1;  // 我们自己管双缓冲
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return -1;

    // 分配两个 PSRAM 缓冲
    for (int i = 0; i < 2; i++) {
        fb_buf[i] = (uint8_t*)ps_malloc(CAMERA_FRAME_WIDTH * CAMERA_FRAME_HEIGHT * 2);
        if (!fb_buf[i]) return -2;  // PSRAM 分配失败
    }
    return 0;
}

int camera_capture(int* out_slot) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) return -1;
    // 把 fb 数据拷贝到 PSRAM 缓冲
    int slot = latest_slot ^ 1;  // 写入非最新的一边
    size_t bytes = CAMERA_FRAME_WIDTH * CAMERA_FRAME_HEIGHT * 2;
    memcpy(fb_buf[slot], fb->buf, bytes);
    latest_slot = slot;
    esp_camera_fb_return(fb);
    *out_slot = slot;
    return 0;
}

const uint16_t* camera_get_latest(int* out_w, int* out_h) {
    if (out_w) *out_w = CAMERA_FRAME_WIDTH;
    if (out_h) *out_h = CAMERA_FRAME_HEIGHT;
    return (const uint16_t*)fb_buf[latest_slot];
}

void camera_release(int slot) {
    (void)slot;  // PSRAM 缓冲不需要显式释放
}
```

- [ ] **Step 3：验证编译**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam`
Expected: 编译成功。

- [ ] **Step 4：commit**

```bash
git add src/camera.h src/camera.cpp
git commit -m "M3: OV2640 init + double-buffered PSRAM frame storage"
```

---

## Task 3.2：相机抓帧任务（task_camera）

**Files:**
- Create: `src/tasks.h`（共享任务声明）
- Modify: `src/main.cpp`

- [ ] **Step 1：写 tasks.h**

`src/tasks.h`:
```cpp
#pragma once
#include <FreeRTOS.h>
#include <semphr.h>

extern SemaphoreHandle_t sem_frame_ready;

void task_camera_entry(void* arg);
void task_control_entry(void* arg);
void task_web_entry(void* arg);
void task_debug_entry(void* arg);
```

- [ ] **Step 2：写 tasks.cpp**

`src/tasks.cpp`:
```cpp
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
```

- [ ] **Step 3：改 main.cpp 启动 4 任务**

`src/main.cpp`:
```cpp
#include <Arduino.h>
#include <FreeRTOS.h>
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
```

> **注意**：loop() 不要 `vTaskDelete(nullptr)`。M7 会在 loop() 加 `esp_task_wdt_reset()`，需要 loop 一直运行。

- [ ] **Step 4：编译 + 烧录**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio run -e esp32cam -t upload`
Expected: 烧录成功；串口看到 "M3: 4-task framework boot" → "tasks created, control loop running"。

- [ ] **Step 5：commit**

```bash
git add src/tasks.h src/tasks.cpp src/main.cpp
git commit -m "M3: 4 FreeRTOS tasks created, camera task captures frames to PSRAM"
```

---

## Task 3.3：vision 模块占位实现

**Files:**
- Create: `src/vision.h`
- Create: `src/vision.cpp`
- Create: `test/test_vision_synth/test_vision_synth.cpp`

- [ ] **Step 1：写 vision.h**

`src/vision.h`:
```cpp
#pragma once
#include <cstdint>

struct BallPos {
    double x_norm;  // [-1, 1]，板中心 = 0
    double y_norm;  // [-1, 1]
    int area;       // 像素数
};

// 在 RGB565 帧中找球。返回 true 表示找到。
// v1 算法待 M3 末尾实验定，先放占位。
bool vision_find_ball(const uint16_t* rgb565, int w, int h, BallPos* out);
```

- [ ] **Step 2：写 vision.cpp（占位 — 永远返回 false）**

`src/vision.cpp`:
```cpp
#include "vision.h"

bool vision_find_ball(const uint16_t* rgb565, int w, int h, BallPos* out) {
    (void)rgb565; (void)w; (void)h; (void)out;
    return false;  // 占位 — M3 末尾替换
}
```

- [ ] **Step 3：写 PC 单元测试（验证占位行为）**

`test/test_vision_synth/test_vision_synth.cpp`:
```cpp
#include <unity.h>
#include "vision.h"

void setUp(void) {}
void tearDown(void) {}

void test_placeholder_returns_false(void) {
    uint16_t frame[320 * 240] = {0};
    BallPos pos;
    bool found = vision_find_ball(frame, 320, 240, &pos);
    TEST_ASSERT_FALSE(found);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_placeholder_returns_false);
    return UNITY_END();
}
```

- [ ] **Step 4：跑 PC 测试**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio test -e native`
Expected: PASS（占位逻辑正确）。

- [ ] **Step 5：commit**

```bash
git add src/vision.h src/vision.cpp test/test_vision_synth/test_vision_synth.cpp
git commit -m "M3: vision module placeholder (always returns false), test verifies API"
```

---

## Task 3.4：视觉算法选型（PC 端合成帧评估）

> **不写 TDD on 算法选择** — 算法本身没定，先在 PC 上跑 3 个候选看哪个稳。
>
> 3 个候选：亮度阈值、运动检测、反光高光。**注**：不能用 `.ino` sketch（项目 `src/` 目录直接编译到 ESP32，C++ 兼容性问题多；用 `test/` 跑 PC 端评估更简单）。

**Files:**
- Create: `test/test_vision_candidates/test_brightness.cpp`（临时）
- Create: `test/test_vision_candidates/test_motion.cpp`（临时）
- Create: `test/test_vision_candidates/test_specular.cpp`（临时）

- [ ] **Step 1：算法 1 — 亮度阈值 + 连通域质心**

`test/test_vision_candidates/test_brightness.cpp`:
```cpp
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>

// 候选实现 1：暗点（球）在亮板背景上。阈值扫描 + 质心。
static void find_dark_blob(const uint16_t* frame, int w, int h,
                           double& x_norm, double& y_norm, int& area) {
    constexpr int THRESH = 80;  // 0-255 亮度阈值
    long sum_x = 0, sum_y = 0, count = 0;
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            uint16_t p = frame[py * w + px];
            // RGB565 → R,G,B 565
            int r5 = (p >> 11) & 0x1F;
            int g6 = (p >> 5) & 0x3F;
            int b5 = p & 0x1F;
            int lum = (r5 << 3) + (g6 << 2) + (b5 << 3);  // 粗亮度
            if (lum < THRESH * 4) {  // 阈值 ×4 对齐量纲
                sum_x += px; sum_y += py; count++;
            }
        }
    }
    if (count > 0) {
        x_norm = (double(sum_x) / count - w/2.0) / (w/2.0);
        y_norm = (double(sum_y) / count - h/2.0) / (h/2.0);
        area = count;
    } else {
        x_norm = y_norm = 0;
        area = 0;
    }
}

int main() {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    // 模拟"亮板底 + 中心暗点（球）"
    for (int i = 0; i < W*H; i++) frame[i] = 0xC618;  // 灰白
    for (int dy = -3; dy <= 3; dy++)
        for (int dx = -3; dx <= 3; dx++)
            if (dx*dx + dy*dy <= 9)
                frame[(120+dy)*W + (160+dx)] = 0x0000;  // 黑
    double x, y; int area;
    find_dark_blob(frame, W, H, x, y, area);
    printf("brightness: x=%.3f y=%.3f area=%d\n", x, y, area);
    return 0;
}
```

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio test -e native --filter test_brightness`
Expected: 编译 + 跑通，输出 `brightness: x≈0.000 y≈0.000 area≈29`。

- [ ] **Step 2：算法 2 — 帧差法**

`test/test_vision_candidates/test_motion.cpp`:
```cpp
// 候选实现 2：保存上一帧，当前帧减上一帧，二值化，质心。
// （代码结构同 1，省略；需要 prev_frame 状态。优点：背景不变，缺点：板倾斜时背景变）
```

Run: 跳过（板倾斜时背景会变 → 帧差失效）— 在 plan 里记下决策。

- [ ] **Step 3：算法 3 — 反光高光**

`test/test_vision_candidates/test_specular.cpp`:
```cpp
// 候选实现 3：找最亮 N 个像素的质心。前提是顶灯位置稳定。
// （代码结构同 1，但找 max 而非 min。省略具体代码）
```

Run: 仅在用户家里顶灯位置稳定时可行。**默认不选** — 自然光方向变就坏。

- [ ] **Step 4：选 v1 算法 — 亮度阈值（dark blob）**

**决策**：v1 用算法 1（亮度阈值 + 暗点质心）。理由：
- 简单，纯 C，无外部库
- 6mm 钢珠透过透明亚克力看是暗点（球不透光 vs 板透光）
- 顶光存在时稳；侧光下可能反光成亮斑 → 那时切到算法 3
- 失败兜底：v1.1 加 LED 或贴标

- [ ] **Step 5：把算法 1 写进 src/vision.cpp**

```cpp
#include "vision.h"
#include <Arduino.h>

bool vision_find_ball(const uint16_t* rgb565, int w, int h, BallPos* out) {
    // 默认阈值（调到 config.h）
    constexpr int THRESH = 80;  // 0-255
    long sum_x = 0, sum_y = 0, count = 0;
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            uint16_t p = rgb565[py * w + px];
            int r5 = (p >> 11) & 0x1F;
            int g6 = (p >> 5) & 0x3F;
            int b5 = p & 0x1F;
            int lum = (r5 << 3) + (g6 << 2) + (b5 << 3);
            if (lum < THRESH * 4) {
                sum_x += px; sum_y += py; count++;
            }
        }
    }
    if (count < 20) {  // 最少 20 像素，避免噪声
        return false;
    }
    out->x_norm = (double(sum_x) / count - w/2.0) / (w/2.0);
    out->y_norm = (double(sum_y) / count - h/2.0) / (h/2.0);
    out->area = count;
    return true;
}
```

- [ ] **Step 6：commit**

```bash
git add test/test_vision_candidates/ src/vision.cpp
git commit -m "M3: vision algorithm 'dark blob' (brightness threshold + centroid)"
```

---

## Task 3.5：vision 单元测试（用合成帧）

**Files:**
- Modify: `test/test_vision_synth/test_vision_synth.cpp`

- [ ] **Step 1：写合成帧测试**

按选定算法的特性构造合成帧。例（暗点检测）：
```cpp
#include <unity.h>
#include <cstring>
#include <cmath>
#include "vision.h"

void setUp(void) {}
void tearDown(void) {}

// 构造 "亮背景 + 中心暗点" 帧
void make_synth_frame(uint16_t* frame, int w, int h, int cx, int cy, int radius) {
    uint16_t bg = 0xC618;  // 灰白
    for (int i = 0; i < w * h; i++) frame[i] = bg;
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            if (dx*dx + dy*dy <= radius*radius) {
                int x = cx + dx, y = cy + dy;
                if (x >= 0 && x < w && y >= 0 && y < h) {
                    frame[y*w + x] = 0x0000;  // 黑
                }
            }
        }
    }
}

void test_vision_finds_ball_at_center(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    make_synth_frame(frame, W, H, 160, 120, 5);

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.0, pos.x_norm);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.0, pos.y_norm);
}

void test_vision_finds_ball_off_center(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    make_synth_frame(frame, W, H, 200, 150, 5);
    // (200, 150) → (200-160)/160=0.25, (150-120)/120=0.25

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.25, pos.x_norm);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.25, pos.y_norm);
}

void test_vision_empty_frame_returns_false(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    // 纯亮背景，无暗点
    for (int i = 0; i < W * H; i++) frame[i] = 0xC618;

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_FALSE(found);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_vision_finds_ball_at_center);
    RUN_TEST(test_vision_finds_ball_off_center);
    RUN_TEST(test_vision_empty_frame_returns_false);
    return UNITY_END();
}
```

- [ ] **Step 2：跑 PC 测试**

Run: `cd "D:/Project/esp32/RollingBallBalancingSystem" && pio test -e native`
Expected: 全 PASS。

- [ ] **Step 3：commit**

```bash
git add test/test_vision_synth/test_vision_synth.cpp
git commit -m "M3: vision unit tests (synthetic frames for center/off-center/empty)"
```

---

# Milestone 4：开环舵机 + 逆运动学

> 目标：双 PID + IK 在 PC 单元测试通过；on-device 测试时命令 (αx, αy) → 板实际倾斜到预期。Spec §9、§11 M4。

## Task 4.1：逆运动学（TDD）

**Files:**
- Create: `src/control.h`
- Create: `src/control.cpp`
- Create: `test/test_ik/test_ik.cpp`

- [ ] **Step 1：写 control.h**

`src/control.h`:
```cpp
#pragma once

// 逆运动学：板倾角 (alpha_x, alpha_y) [rad] → 3 个舵机角度 [度]
// 见 spec §9 公式
void control_inverse_kinematics(double alpha_x, double alpha_y, double angles_deg[3]);
```

- [ ] **Step 2：写失败的单元测试**

`test/test_ik/test_ik.cpp`:
```cpp
#include <unity.h>
#include <cmath>
#include "control.h"

void setUp(void) {}
void tearDown(void) {}

void test_ik_zero(void) {
    double angles[3];
    control_inverse_kinematics(0.0, 0.0, angles);
    // 三个舵机都到中位 90°
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 90.0, angles[2]);
}

void test_ik_pure_alpha_x(void) {
    double angles[3];
    control_inverse_kinematics(0.1, 0.0, angles);
    // 预期：servo 0 = 90 + asin(5/10)·180/π ≈ 120°
    //       servo 1 = 90 + asin(-2.5/10)·180/π ≈ 75.5°
    //       servo 2 = 90 + asin(-2.5/10)·180/π ≈ 75.5°
    TEST_ASSERT_FLOAT_WITHIN(0.5, 120.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 75.5, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 75.5, angles[2]);
}

void test_ik_pure_alpha_y(void) {
    double angles[3];
    control_inverse_kinematics(0.0, 0.1, angles);
    // 预期：servo 0 = 90 (alpha_y 对 servo 0 无影响)
    //       servo 1 = 90 + asin(√3·50/2·0.1/10)·180/π
    //               = 90 + asin(√3/4)·180/π ≈ 90 + 25.7 ≈ 115.7°
    //       servo 2 = 90 - 25.7 ≈ 64.3°
    TEST_ASSERT_FLOAT_WITHIN(0.5, 90.0, angles[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 115.7, angles[1]);
    TEST_ASSERT_FLOAT_WITHIN(0.5, 64.3, angles[2]);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_ik_zero);
    RUN_TEST(test_ik_pure_alpha_x);
    RUN_TEST(test_ik_pure_alpha_y);
    return UNITY_END();
}
```

- [ ] **Step 6：写正运动学 + 闭环往返测试（确保 IK 公式与几何一致）**

扩展 `src/control.h` — 加正运动学声明：
```cpp
// 正运动学：3 个舵机角度 [度] → 板倾角 (alpha_x, alpha_y) [rad]
void control_forward_kinematics(const double angles_deg[3], double& alpha_x, double& alpha_y);
```

扩展 `src/control.cpp` — 加实现：
```cpp
void control_forward_kinematics(const double angles_deg[3], double& alpha_x, double& alpha_y) {
    const double R = GEOM_R_PLATE;
    const double r = GEOM_R_ARM;
    const double theta0 = GEOM_THETA0;
    double dh[3];
    for (int i = 0; i < 3; i++) {
        double arg = (angles_deg[i] - theta0) * M_PI / 180.0;
        // 反 asin (小角近似：sin ≈ arg)
        dh[i] = r * sin(arg);
    }
    alpha_x =  dh[0] / R;
    alpha_y = (dh[1] - dh[2]) / (sqrt(3.0) * R);
}
```

新增 `test/test_forward_kine/test_forward_kine.cpp`:
```cpp
#include <unity.h>
#include <cmath>
#include "control.h"

void setUp(void) {}
void tearDown(void) {}

void test_roundtrip_zero(void) {
    double angles[3] = {90, 90, 90};
    double ax, ay;
    control_forward_kinematics(angles, ax, ay);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 0.0, ax);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 0.0, ay);
}

void test_roundtrip_inverse_then_forward(void) {
    // IK -> FK 应回到原值
    double angles_in[3] = {100, 85, 95};  // 任意倾角
    double ax, ay;
    control_forward_kinematics(angles_in, ax, ay);
    double angles_out[3];
    control_inverse_kinematics(ax, ay, angles_out);
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_FLOAT_WITHIN(0.5, angles_in[i], angles_out[i]);
    }
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_roundtrip_zero);
    RUN_TEST(test_roundtrip_inverse_then_forward);
    return UNITY_END();
}
```

- [ ] **Step 7：跑所有 PC 测试**

Run: `pio test -e native`
Expected: IK 3 个 + FK 2 个 + PID 4 个 + 舵机 3 个 + smoke 1 个 + 视觉合成 3 个 = **14 个测试全 PASS**。

- [ ] **Step 8：commit**

```bash
git add src/control.h src/control.cpp test/test_forward_kine/test_forward_kine.cpp
git commit -m "M4: forward kinematics + round-trip test (FK then IK preserves angles)"
```

---

## Task 4.2：PID 类（TDD）

**Files:**
- Modify: `src/control.h`
- Create: `src/control.cpp`（增加 PID 实现）
- Create: `test/test_pid/test_pid.cpp`

- [ ] **Step 1：往 control.h 加 PID 类**

编辑 `src/control.h` — 在 inverse_kinematics 声明前加：
```cpp
class PID {
public:
    PID(double kp, double ki, double kd, double out_min, double out_max, double lpf_alpha);
    double update(double setpoint, double measured, double dt);
    void reset();
private:
    double kp_, ki_, kd_;
    double out_min_, out_max_;
    double lpf_alpha_;
    double integral_;
    double last_error_;
    double last_deriv_;
    bool first_update_;
};
```

- [ ] **Step 2：写失败的 PID 测试**

`test/test_pid/test_pid.cpp`:
```cpp
#include <unity.h>
#include "control.h"

void setUp(void) {}
void tearDown(void) {}

void test_pid_proportional(void) {
    PID pid(1.0, 0.0, 0.0, -10, 10, 0.2);
    double out = pid.update(1.0, 0.0, 0.1);  // error=1, Kp=1
    TEST_ASSERT_FLOAT_WITHIN(0.01, 1.0, out);
}

void test_pid_zero_error(void) {
    PID pid(1.0, 0.0, 0.0, -10, 10, 0.2);
    double out = pid.update(1.0, 1.0, 0.1);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.0, out);
}

void test_pid_integral(void) {
    PID pid(0.0, 1.0, 0.0, -10, 10, 0.2);
    double out1 = pid.update(1.0, 0.0, 0.1);  // integral = 0.1
    double out2 = pid.update(1.0, 0.0, 0.1);  // integral = 0.2
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.2, out2);
}

void test_pid_saturation(void) {
    PID pid(1.0, 0.0, 0.0, -0.5, 0.5, 0.2);
    double out = pid.update(1.0, 0.0, 0.1);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.5, out);  // 饱和到 0.5
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_pid_proportional);
    RUN_TEST(test_pid_zero_error);
    RUN_TEST(test_pid_integral);
    RUN_TEST(test_pid_saturation);
    return UNITY_END();
}
```

- [ ] **Step 3：跑测试 — 验证失败**

Run: `pio test -e native`
Expected: FAIL（PID 类未定义）

- [ ] **Step 4：实现 PID（编辑 control.cpp）**

编辑 `src/control.cpp` — 在 inverse_kinematics 实现后加：
```cpp
PID::PID(double kp, double ki, double kd, double out_min, double out_max, double lpf_alpha)
    : kp_(kp), ki_(ki), kd_(kd),
      out_min_(out_min), out_max_(out_max), lpf_alpha_(lpf_alpha),
      integral_(0), last_error_(0), last_deriv_(0),
      first_update_(true) {}

void PID::reset() {
    integral_ = 0;
    last_error_ = 0;
    last_deriv_ = 0;
    first_update_ = true;
}

double PID::update(double setpoint, double measured, double dt) {
    double error = setpoint - measured;
    integral_ += error * dt;
    double deriv;
    if (first_update_) {
        deriv = 0;
        first_update_ = false;
    } else {
        double raw_deriv = (error - last_error_) / dt;
        deriv = lpf_alpha_ * raw_deriv + (1 - lpf_alpha_) * last_deriv_;
        last_deriv_ = deriv;
    }
    last_error_ = error;
    double out = kp_ * error + ki_ * integral_ + kd_ * deriv;
    if (out > out_max_) out = out_max_;
    if (out < out_min_) out = out_min_;
    return out;
}
```

- [ ] **Step 5：跑测试 — 验证通过**

Run: `pio test -e native`
Expected: 4 个 PID 测试 + 3 个 IK 测试全 PASS。

- [ ] **Step 6：commit**

```bash
git add src/control.h src/control.cpp test/test_pid/test_pid.cpp
git commit -m "M4: PID class with proportional/integral/derivative/saturation/LPF"
```

---

## Task 4.3：硬件联调 — 板倾斜测试

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1：写 main.cpp，命令几个倾角**

`src/main.cpp`:
```cpp
#include <Arduino.h>
#include <FreeRTOS.h>
#include "servo_driver.h"
#include "camera.h"
#include "control.h"
#include "tasks.h"
#include "config.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M4: open-loop tilt test");

    servo_driver_init();
    if (camera_init() != 0) {
        Serial.println("CAMERA INIT FAILED");
        while (true) { delay(1000); }
    }

    sem_frame_ready = xSemaphoreCreateBinary();
    xTaskCreate(task_camera_entry,  "cam", TASK_STACK_CAMERA,  nullptr, TASK_PRIO_CAMERA,  nullptr);
    // 暂时不创建 control/web/debug — open-loop 测试
}

void loop() {
    // 4 个倾角命令
    struct { double ax, ay; const char* name; } cmds[] = {
        {0,    0,   "level"},
        {0.1,  0,   "+X tilt"},
        {0,    0.1, "+Y tilt"},
        {-0.1, -0.1, "diagonal"},
    };
    for (int i = 0; i < 4; i++) {
        double angles[3];
        control_inverse_kinematics(cmds[i].ax, cmds[i].ay, angles);
        Serial.printf("%s: %.1f %.1f %.1f\n", cmds[i].name, angles[0], angles[1], angles[2]);
        servo_driver_set_angles(angles);
        delay(3000);  // 每个姿态停 3 秒，看板
    }
}
```

- [ ] **Step 2：编译 + 烧录**

Run: `pio run -e esp32cam -t upload`
Expected: 烧录成功。

- [ ] **Step 3：手动验证**

把板装上（连杆接好），板上面放水平仪：
- 0-3s：板水平 ✓
- 3-6s：板 +X 倾斜（servo 0 一侧抬起）✓
- 6-9s：板 +Y 倾斜（servo 0 + servo 1/2 一侧抬起）✓
- 9-12s：对角倾斜
- 循环

如果板倾斜方向反了，调整 control.cpp 里的 `dh[i] = ...` 系数符号。

- [ ] **Step 4：commit**

```bash
git add src/main.cpp
git commit -m "M4: open-loop tilt test (4 commands, verify with physical level)"
```

---

# Milestone 5：闭环控制

> 目标：球放中心能稳 30 秒。Spec §11 M5、§8 调参起点。

## Task 5.1：连接 vision → control → servo

**Files:**
- Modify: `src/tasks.cpp`
- Create: `src/state.h`
- Create: `src/state.cpp`

- [ ] **Step 1：写 state.h**

`src/state.h`:
```cpp
#pragma once

enum class SystemState {
    INIT,
    CALIBRATE,
    BALANCE,
    FAULT,
    NO_BALL
};

struct StateSnapshot {
    SystemState state;
    double x_norm;
    double y_norm;
    double alpha_x;
    double alpha_y;
    double angles_deg[3];
    unsigned long timestamp_ms;
};

// 当前状态（无锁，4 字节原子读）
extern volatile SystemState g_state;
const char* state_name(SystemState s);
```

- [ ] **Step 2：写 state.cpp**

`src/state.cpp`:
```cpp
#include "state.h"

volatile SystemState g_state = SystemState::INIT;

const char* state_name(SystemState s) {
    switch (s) {
        case SystemState::INIT: return "INIT";
        case SystemState::CALIBRATE: return "CALIBRATE";
        case SystemState::BALANCE: return "BALANCE";
        case SystemState::FAULT: return "FAULT";
        case SystemState::NO_BALL: return "NO_BALL";
    }
    return "?";
}
```

- [ ] **Step 3：改 tasks.cpp — 接入 vision + control + servo**

`src/tasks.cpp`:
```cpp
#include "tasks.h"
#include "camera.h"
#include "vision.h"
#include "control.h"
#include "servo_driver.h"
#include "state.h"
#include "config.h"

SemaphoreHandle_t sem_frame_ready = nullptr;

// 共享状态（debug 任务读）
static StateSnapshot snapshot = {};
static portMUX_TYPE snapshot_mux = portMUX_INITIALIZER_UNLOCKED;

StateSnapshot snapshot_get() {
    StateSnapshot s;
    taskENTER_CRITICAL(&snapshot_mux);
    s = snapshot;
    taskEXIT_CRITICAL(&snapshot_mux);
    return s;
}

void task_camera_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000 / CTRL_PERIOD_HZ);
    TickType_t last = xTaskGetTickCount();
    while (true) {
        int slot;
        camera_capture(&slot);
        xSemaphoreGive(sem_frame_ready);
        vTaskDelayUntil(&last, period);
    }
}

void task_control_entry(void* arg) {
    (void)arg;
    PID pid_x(CTRL_KP_X, CTRL_KI_X, CTRL_KD_X,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    PID pid_y(CTRL_KP_Y, CTRL_KI_Y, CTRL_KD_Y,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    const double dt = 1.0 / CTRL_PERIOD_HZ;

    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) == pdTRUE) {
            int w, h;
            const uint16_t* buf = camera_get_latest(&w, &h);

            BallPos pos;
            bool found = vision_find_ball(buf, w, h, &pos);

            // 简单 v1：找到就用，找不到就 PID 输出 0（舵机归中）
            double ax = 0, ay = 0;
            if (found) {
                ax = pid_x.update(0.0, pos.x_norm, dt);
                ay = pid_y.update(0.0, pos.y_norm, dt);
            } else {
                pid_x.reset();
                pid_y.reset();
            }

            double angles[3];
            control_inverse_kinematics(ax, ay, angles);
            servo_driver_set_angles(angles);

            taskENTER_CRITICAL(&snapshot_mux);
            snapshot.state = found ? SystemState::BALANCE : SystemState::NO_BALL;
            snapshot.x_norm = pos.x_norm;
            snapshot.y_norm = pos.y_norm;
            snapshot.alpha_x = ax;
            snapshot.alpha_y = ay;
            for (int i = 0; i < 3; i++) snapshot.angles_deg[i] = angles[i];
            snapshot.timestamp_ms = millis();
            taskEXIT_CRITICAL(&snapshot_mux);
        }
    }
}

void task_web_entry(void* arg) {
    (void)arg;
    vTaskSuspend(nullptr);
}

void task_debug_entry(void* arg) {
    (void)arg;
    vTaskSuspend(nullptr);
}
```

- [ ] **Step 4：在 main.cpp 创建 control 任务**

编辑 `src/main.cpp` — setup() 末尾加：
```cpp
    xTaskCreate(task_control_entry, "ctl", TASK_STACK_CONTROL, nullptr, TASK_PRIO_CONTROL, nullptr);
```

- [ ] **Step 5：编译 + 烧录**

Run: `pio run -e esp32cam -t upload`
Expected: 烧录成功。

- [ ] **Step 6：commit**

```bash
git add src/state.h src/state.cpp src/tasks.cpp src/main.cpp
git commit -m "M5: closed-loop control — vision -> PID -> IK -> servo wired in task_control"
```

---

## Task 5.2：串口 debug 任务

**Files:**
- Create: `src/debug.h`
- Create: `src/debug.cpp`
- Modify: `src/tasks.cpp`

- [ ] **Step 1：写 debug.h**

`src/debug.h`:
```cpp
#pragma once
#include "state.h"

// snapshot 模块对外接口
StateSnapshot snapshot_get();
void snapshot_set(const StateSnapshot& s);
```

- [ ] **Step 2：写 debug.cpp**

`src/debug.cpp`:
```cpp
#include "debug.h"
#include <Arduino.h>
#include <FreeRTOS.h>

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
```

- [ ] **Step 2.5：改 tasks.cpp — 移除 local snapshot 存储，加 #include "debug.h"**

编辑 `src/tasks.cpp` — 把文件开头的：
```cpp
#include "tasks.h"
#include "camera.h"
#include "vision.h"
#include "control.h"
#include "servo_driver.h"
#include "state.h"
#include "config.h"

SemaphoreHandle_t sem_frame_ready = nullptr;

// 共享状态（debug 任务读）
static StateSnapshot snapshot = {};
static portMUX_TYPE snapshot_mux = portMUX_INITIALIZER_UNLOCKED;

StateSnapshot snapshot_get() {
    StateSnapshot s;
    taskENTER_CRITICAL(&snapshot_mux);
    s = snapshot;
    taskEXIT_CRITICAL(&snapshot_mux);
    return s;
}
```

替换为：
```cpp
#include "tasks.h"
#include "camera.h"
#include "vision.h"
#include "control.h"
#include "servo_driver.h"
#include "state.h"
#include "debug.h"
#include "config.h"

SemaphoreHandle_t sem_frame_ready = nullptr;
```

然后把 `task_control_entry` 里的 `taskENTER_CRITICAL...snapshot...taskEXIT_CRITICAL` 整段替换为：
```cpp
            StateSnapshot snap = {};
            snap.state = found ? SystemState::BALANCE : SystemState::NO_BALL;
            snap.x_norm = pos.x_norm;
            snap.y_norm = pos.y_norm;
            snap.alpha_x = ax;
            snap.alpha_y = ay;
            for (int i = 0; i < 3; i++) snap.angles_deg[i] = angles[i];
            snap.timestamp_ms = millis();
            snapshot_set(snap);
```

同样在 Task 7.2 的最终 tasks.cpp 里把所有 `taskENTER_CRITICAL(&snapshot_mux)...taskEXIT_CRITICAL` 块替换为 `snapshot_set(snap)`。

- [ ] **Step 3：改 tasks.cpp — 实现 debug 任务**

编辑 `src/tasks.cpp` — 替换 task_debug_entry：
```cpp
void task_debug_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(200);  // 5Hz
    TickType_t last = xTaskGetTickCount();
    while (true) {
        StateSnapshot s = snapshot_get();
        Serial.printf("%lu %s x=%.3f y=%.3f ax=%.3f ay=%.3f a=[%.1f,%.1f,%.1f]\n",
                      s.timestamp_ms, state_name(s.state),
                      s.x_norm, s.y_norm, s.alpha_x, s.alpha_y,
                      s.angles_deg[0], s.angles_deg[1], s.angles_deg[2]);
        vTaskDelayUntil(&last, period);
    }
}
```

- [ ] **Step 4：在 main.cpp 创建 debug 任务**

编辑 `src/main.cpp` — 加：
```cpp
    xTaskCreate(task_debug_entry, "dbg", TASK_STACK_DEBUG, nullptr, TASK_PRIO_DEBUG, nullptr);
```

- [ ] **Step 5：编译 + 烧录 + 串口监视**

Run: `pio run -e esp32cam -t upload && pio device monitor -p COM5`
Expected: 看到 5Hz 的状态帧输出。

- [ ] **Step 6：commit**

```bash
git add src/debug.h src/debug.cpp src/tasks.cpp src/main.cpp
git commit -m "M5: debug task prints 5Hz state frame (position, PID output, servo angles)"
```

---

## Task 5.3：初始 PID 调参

**Files:**
- Modify: `src/config.h`

> **不写代码 commit — 调参是迭代的**。最终参数改到 config.h 后单 commit。

- [ ] **Step 1：Ki = 0，先用纯 PD**

编辑 `config.h`:
```cpp
#define CTRL_KI_X  0.0
#define CTRL_KI_Y  0.0
```

- [ ] **Step 2：低 Kp 起步（0.5）**

```cpp
#define CTRL_KP_X  0.5
#define CTRL_KP_Y  0.5
```

烧录，球放中心。球应该漂移（积分项 0，稳态有偏）。

- [ ] **Step 3：慢慢加 Kp（每次 ×2）**

依次 1.0, 2.0, 4.0, 8.0。每次烧录看球响应：能拉回中心但不振荡。

- [ ] **Step 4：加 Kd 抑制振荡**

如果球来回振荡 → 加 Kd（0.5, 1.0, 1.5, 2.0）。Kd 太大会让控制变迟钝。

- [ ] **Step 5：加 Ki 消除稳态误差**

最后加 Ki（0.1, 0.5, 1.0）。Ki 太大会积分饱和、超调。

- [ ] **Step 6：记录最终参数到 config.h，commit**

```bash
git add src/config.h
git commit -m "M5: tune PID to (Kp=..., Ki=..., Kd=...) for stable centering"
```

---

## Task 5.4：稳定性验证

**Files:**
- 无（验证步骤）

- [ ] **Step 1：球放中心**

球放板上中心位置。

- [ ] **Step 2：跑 30 秒**

看球在中心 ±2cm 内是否能稳 30 秒。

- [ ] **Step 3：记录最大偏移**

从串口状态帧记录 `max(|x_norm|, |y_norm|)`，转换到 mm：`|x_norm| × 50mm`。

- [ ] **Step 4：（如不达标）回到 Task 5.3 继续调参**

---

# Milestone 6：Web 实时画面

> 目标：浏览器看相机画面。Spec §11 M6。

## Task 6.1：Web 状态页（v1 无图，v1.1 再加 MJPEG）

> **范围调整**：spec §11 M6 原本要求"web 看图"。但 ESP32-CAM 相机以 `PIXFORMAT_RGB565` 模式输出时无法直接产生 JPEG — 需要额外 JPEG 编码库（用户网络 TLS 不通拉不到 lib），或切换到 `PIXFORMAT_JPEG` 模式 + 软件解码给视觉用（CPU 重）。
>
> **v1 妥协**：M6 只做**文本状态页**（实时显示球位置、舵机角度、PID 输出、状态机状态）。**MJPEG 视频流留到 v1.1**。状态页足够调参，肉眼看图可用手机另拍。

**Files:**
- Create: `src/web_stream.h`
- Create: `src/web_stream.cpp`
- Modify: `src/tasks.cpp`
- Modify: `platformio.ini`

- [ ] **Step 1：写 web_stream.h**

`src/web_stream.h`:
```cpp
#pragma once
void web_stream_start();
void web_stream_stop();
```

- [ ] **Step 2：写 web_stream.cpp**

`src/web_stream.cpp`:
```cpp
#include "web_stream.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "debug.h"
#include "state.h"

static WebServer server(80);

#ifndef WIFI_SSID
#define WIFI_SSID "your-ssid"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "your-pass"
#endif

static void handle_root() {
    StateSnapshot s = snapshot_get();
    char html[512];
    snprintf(html, sizeof(html),
        "<!DOCTYPE html><html><head>"
        "<meta http-equiv='refresh' content='1'>"
        "<title>Ball-on-Plate</title></head><body>"
        "<h1>Ball-on-Plate v1</h1>"
        "<table border='1' cellpadding='8'>"
        "<tr><th>State</th><td>%s</td></tr>"
        "<tr><th>x (norm)</th><td>%.3f</td></tr>"
        "<tr><th>y (norm)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_x (rad)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_y (rad)</th><td>%.3f</td></tr>"
        "<tr><th>Servo 0 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 1 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 2 (deg)</th><td>%.1f</td></tr>"
        "</table></body></html>",
        state_name(s.state),
        s.x_norm, s.y_norm, s.alpha_x, s.alpha_y,
        s.angles_deg[0], s.angles_deg[1], s.angles_deg[2]);
    server.send(200, "text/html", html);
}

void web_stream_start() {
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.print("WiFi connecting");
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries++ < 20) {
        delay(500);
        Serial.print(".");
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println(" FAILED");
        return;
    }
    // ⚠️ WiFi.localIP().toString() 返回临时 String；c_str() 不能跨语句用
    //    先存到 local String 再读
    String ip = WiFi.localIP().toString();
    Serial.printf(" OK, IP: %s\n", ip.c_str());
    server.on("/", handle_root);
    server.begin();
}

void web_stream_stop() {
    server.stop();
    WiFi.disconnect();
}
```

- [ ] **Step 3：往 platformio.ini 加 WiFi 配置占位**

编辑 `platformio.ini` — `[env:esp32cam]` 段 build_flags 改为：
```ini
build_flags = 
    -DCORE_DEBUG_LEVEL=3
    -DWIFI_SSID=\"your-ssid\"
    -DWIFI_PASS=\"your-pass\"
```

> 占位 — 装机时改成自己 WiFi。

- [ ] **Step 4：改 tasks.cpp — web 任务**

编辑 `src/tasks.cpp` — 替换 task_web_entry：
```cpp
void task_web_entry(void* arg) {
    (void)arg;
    web_stream_start();
    while (true) {
        server.handleClient();
        delay(50);
    }
}
```

- [ ] **Step 5：在 main.cpp 创建 web 任务**

编辑 `src/main.cpp` — 加：
```cpp
    xTaskCreate(task_web_entry, "web", TASK_STACK_WEB, nullptr, TASK_PRIO_WEB, nullptr);
```

- [ ] **Step 6：编译 + 烧录**

Run: `pio run -e esp32cam -t upload`
Expected: 烧录成功；串口看到 `WiFi connecting... OK, IP: 192.168.x.x`。

- [ ] **Step 7：浏览器验证**

浏览器访问串口输出的 IP：
- 应看到 1Hz 自动刷新的状态页
- 球位置、舵机角度、PID 输出、状态机名称都在表里

- [ ] **Step 8：commit**

```bash
git add src/web_stream.h src/web_stream.cpp src/tasks.cpp src/main.cpp platformio.ini
git commit -m "M6: web status page (text-only, MJPEG deferred to v1.1)"
```

---

# Milestone 7：状态机 + 鲁棒性

> 目标：实现 INIT/CALIBRATE/BALANCE/FAULT/NO_BALL 完整状态机 + 安全模式 + 扰动测试。Spec §6、§11 M7。

## Task 7.1：状态机（TDD on state transitions）

**Files:**
- Modify: `src/state.h`
- Modify: `src/state.cpp`
- Create: `test/test_state/test_state.cpp`

- [ ] **Step 1：扩展 state.h 加转换规则**

编辑 `src/state.h` — 在 SystemState enum 后加：
```cpp
struct StateInput {
    bool ball_found;
    bool ball_in_bounds;  // sqrt(x^2+y^2) < STATE_FAULT_RADIUS_NORM
    unsigned long no_ball_frames;
    unsigned long out_of_bounds_frames;
};

SystemState state_transition(SystemState current, const StateInput& in);
```

- [ ] **Step 2：写测试**

`test/test_state/test_state.cpp`:
```cpp
#include <unity.h>
#include "state.h"

void setUp(void) {}
void tearDown(void) {}

void test_init_to_calibrate_on_ball_found(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::CALIBRATE, state_transition(SystemState::INIT, in));
}

void test_calibrate_to_balance_on_ball(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::CALIBRATE, in));
}

void test_balance_to_fault_after_out_of_bounds(void) {
    StateInput in = {true, false, 0, STATE_FRAMES_OUT_OF_BOUNDS};
    TEST_ASSERT_EQUAL(SystemState::FAULT, state_transition(SystemState::BALANCE, in));
}

void test_balance_to_no_ball_after_threshold(void) {
    StateInput in = {false, false, STATE_FRAMES_NO_BALL, 0};
    TEST_ASSERT_EQUAL(SystemState::NO_BALL, state_transition(SystemState::BALANCE, in));
}

void test_no_ball_to_balance_on_recovery(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::NO_BALL, in));
}

void test_fault_to_balance_on_recovery(void) {
    StateInput in = {true, true, 0, 0};
    TEST_ASSERT_EQUAL(SystemState::BALANCE, state_transition(SystemState::FAULT, in));
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_init_to_calibrate_on_ball_found);
    RUN_TEST(test_calibrate_to_balance_on_ball);
    RUN_TEST(test_balance_to_fault_after_out_of_bounds);
    RUN_TEST(test_balance_to_no_ball_after_threshold);
    RUN_TEST(test_no_ball_to_balance_on_recovery);
    RUN_TEST(test_fault_to_balance_on_recovery);
    return UNITY_END();
}
```

- [ ] **Step 3：跑测试 — 验证失败**

Run: `pio test -e native`
Expected: FAIL（state_transition 未定义）

- [ ] **Step 4：实现 state_transition**

编辑 `src/state.cpp` — 加：
```cpp
SystemState state_transition(SystemState current, const StateInput& in) {
    switch (current) {
        case SystemState::INIT:
            return in.ball_found ? SystemState::CALIBRATE : SystemState::INIT;
        case SystemState::CALIBRATE:
            return in.ball_found ? SystemState::BALANCE : SystemState::CALIBRATE;
        case SystemState::BALANCE:
            if (!in.ball_found && in.no_ball_frames >= STATE_FRAMES_NO_BALL) {
                return SystemState::NO_BALL;
            }
            if (!in.ball_in_bounds && in.out_of_bounds_frames >= STATE_FRAMES_OUT_OF_BOUNDS) {
                return SystemState::FAULT;
            }
            return SystemState::BALANCE;
        case SystemState::FAULT:
        case SystemState::NO_BALL:
            return in.ball_found && in.ball_in_bounds ? SystemState::BALANCE : current;
    }
    return current;
}
```

- [ ] **Step 5：跑测试 — 验证通过**

Run: `pio test -e native`
Expected: 6 个 state 测试 + 之前所有测试全 PASS。

- [ ] **Step 6：commit**

```bash
git add src/state.h src/state.cpp test/test_state/test_state.cpp
git commit -m "M7: state machine (INIT/CALIBRATE/BALANCE/FAULT/NO_BALL) with TDD"
```

---

## Task 7.2：控制任务接入状态机

**Files:**
- Modify: `src/tasks.cpp`

- [ ] **Step 1：编辑 task_control_entry — 加状态机 + 衰减逻辑**

把 task_control_entry 替换为：
```cpp
void task_control_entry(void* arg) {
    (void)arg;
    PID pid_x(CTRL_KP_X, CTRL_KI_X, CTRL_KD_X,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    PID pid_y(CTRL_KP_Y, CTRL_KI_Y, CTRL_KD_Y,
              CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
    const double dt = 1.0 / CTRL_PERIOD_HZ;

    SystemState state = SystemState::INIT;
    unsigned long no_ball_frames = 0;
    unsigned long out_of_bounds_frames = 0;
    BallPos last_pos = {0, 0, 0};
    int decay_frames = 0;

    while (true) {
        if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) != pdTRUE) continue;

        int w, h;
        const uint16_t* buf = camera_get_latest(&w, &h);
        BallPos pos;
        bool found = vision_find_ball(buf, w, h, &pos);

        BallPos pos_use = pos;
        if (!found) {
            no_ball_frames++;
            if (decay_frames < STATE_DECAY_CAP_FRAMES) {
                pos_use = last_pos;
                last_pos.x_norm *= STATE_DECAY_PER_FRAME;
                last_pos.y_norm *= STATE_DECAY_PER_FRAME;
                decay_frames++;
            }
        } else {
            no_ball_frames = 0;
            decay_frames = 0;
            last_pos = pos;
        }

        bool in_bounds = (pos_use.x_norm*pos_use.x_norm + pos_use.y_norm*pos_use.y_norm)
                          < STATE_FAULT_RADIUS_NORM * STATE_FAULT_RADIUS_NORM;
        if (in_bounds) out_of_bounds_frames = 0;
        else out_of_bounds_frames++;

        StateInput input = {found, in_bounds, no_ball_frames, out_of_bounds_frames};
        state = state_transition(state, input);

        double ax = 0, ay = 0;
        if (state == SystemState::BALANCE) {
            ax = pid_x.update(0.0, pos_use.x_norm, dt);
            ay = pid_y.update(0.0, pos_use.y_norm, dt);
        } else {
            pid_x.reset();
            pid_y.reset();
            // 舵机归中（角度 90°）
        }

        double angles[3];
        if (state == SystemState::BALANCE) {
            control_inverse_kinematics(ax, ay, angles);
        } else {
            angles[0] = angles[1] = angles[2] = GEOM_THETA0;
        }
        servo_driver_set_angles(angles);

        taskENTER_CRITICAL(&snapshot_mux);
        snapshot.state = state;
        snapshot.x_norm = pos_use.x_norm;
        snapshot.y_norm = pos_use.y_norm;
        snapshot.alpha_x = ax;
        snapshot.alpha_y = ay;
        for (int i = 0; i < 3; i++) snapshot.angles_deg[i] = angles[i];
        snapshot.timestamp_ms = millis();
        taskEXIT_CRITICAL(&snapshot_mux);
    }
}
```

- [ ] **Step 2：编译 + 烧录 + 串口监视**

Run: `pio run -e esp32cam -t upload && pio device monitor -p COM5`
Expected: 状态字段在 INIT/CALIBRATE/BALANCE/FAULT/NO_BALL 间切换。

- [ ] **Step 3：测试状态转移**

- 放球 → 状态从 INIT → CALIBRATE → BALANCE
- 推球出界 → BALANCE → FAULT（舵机归中）
- 球回中心 → FAULT → BALANCE
- 拿走球 → BALANCE → NO_BALL（舵机归中）
- 放回球 → NO_BALL → BALANCE

- [ ] **Step 4：commit**

```bash
git add src/tasks.cpp
git commit -m "M7: state machine wired into control task (decay + thresholds)"
```

---

## Task 7.3：看门狗

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1：加 esp_task_wdt**

编辑 `src/main.cpp` — 在 setup() 末尾加：
```cpp
    #include <esp_task_wdt.h>
    esp_task_wdt_init(10, true);  // 10s timeout, panic on trigger
    esp_task_wdt_add(nullptr);   // 当前 loop task
```

- [ ] **Step 2：在 loop() 里喂狗**

编辑 `src/main.cpp` — 替换 loop：
```cpp
void loop() {
    esp_task_wdt_reset();
    delay(1000);
}
```

- [ ] **Step 3：编译 + 烧录**

Run: `pio run -e esp32cam -t upload`
Expected: 烧录成功。如果主线程 hang 10s 设备重启。

- [ ] **Step 4：commit**

```bash
git add src/main.cpp
git commit -m "M7: watchdog (10s timeout) added to main loop"
```

---

## Task 7.4：扰动测试

**Files:**
- 无（验证步骤）

- [ ] **Step 1：球放中心 + 系统稳态**

球放板上，状态 = BALANCE，球在 ±2cm 内。

- [ ] **Step 2：轻推球**

用手指轻推球到一边（10-20mm）。看：
- 球能否在 1-2 秒内被拉回中心？
- 拉回过程 PID 输出是否饱和？
- 状态是否误进 FAULT？

- [ ] **Step 3：记录 + 调参**

- 如拉不回 → 加 Kp
- 如振荡 → 加 Kd
- 如误进 FAULT → 调整 `STATE_FRAMES_OUT_OF_BOUNDS` 阈值

- [ ] **Step 4：commit 调参结果**

```bash
git add src/config.h
git commit -m "M7: tune state thresholds + PID for disturbance rejection"
```

---

## Task 7.5：长时间运行测试

**Files:**
- 无

- [ ] **Step 1：球放中心**

- [ ] **Step 2：跑 1 小时**

1 小时不干预。记录：
- 串口状态帧最后 1 行
- 任何状态切换
- LED 状态

- [ ] **Step 3：（失败时）查问题**

- 球跑出界 → PID 调参
- 状态卡在 NO_BALL → 视觉算法不稳
- 系统重启 → 看门狗触发，找 hang 的任务
- WiFi 断 → 重启路由器或加 reconnect

- [ ] **Step 4：commit 任何修复**

```bash
git add ...
git commit -m "M7: long-run fixes (whichever issue came up)"
```

---

# 跨切关注点

## Git 提交规范

每个 task 至少 1 个 commit。Commit message 格式：
- `M<n>: <一句话总结>` — 单个 task 完成后
- `M<n>: <前半> + <后半>` — task 内多步用 + 分隔

不 commit：
- 编译中间文件（.pio/ 在 .gitignore 里）
- experiments/ 目录（M3 末尾清理）
- 调试用的 print（用完后删）

## 调试技巧

- 串口绘图仪：`pio device monitor -p COM5` → 看到状态帧
- 用 PlatformIO 监视器过滤：`pio device monitor -p COM5 --filter time`
- LED 闪烁次数编码错误：1=相机失败，2=舵机失败，3=WiFi失败
- 重启看 boot log：`pio device monitor -p COM5` + 按 RST 按钮

## 常见陷阱

- **GPIO 12 启动冲突**：必须用 GPIO 14/13/15（spec §8 已定）
- **PSRAM 分配失败**：4MB PSRAM 板上 2×320×240×2 = 306KB，绰绰有余；如果换成 VGA 帧会爆
- **舵机堵转**：板被外力压住时舵机会堵转电流 ~700mA，3 路同时 = 2.1A；安全模式能避免长期堵转
- **WiFi 中断**：web 流会断开但不影响控制；如果 WiFi 反复断，加 static IP 或关 WiFi
- **球反光漂移**：自然光下反光高光位置变化 → 视觉算法不稳 → 备选 v1.1 加 LED

## 关联 spec 章节速查

| 任务 | spec 章节 |
|---|---|
| Task 1.1 | §11 M1 |
| Task 2.1 | §4 config 约定 |
| Task 2.2-2.4 | §3 Boot 顺序, §4 servo_driver API, §8 GPIO |
| Task 3.1-3.5 | §3 相机帧缓冲, §4 vision API, §8 视觉挑战, §11 M3 |
| Task 4.1-4.3 | §9 IK 公式, §11 M4 |
| Task 5.1-5.4 | §5 数据流, §8 PID 调参, §11 M5 |
| Task 6.1 | §11 M6 |
| Task 7.1-7.5 | §5 状态机, §6 错误处理, §11 M7 |
