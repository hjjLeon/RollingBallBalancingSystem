# Ball-on-Plate 平衡系统 v1 设计

**日期**：2026-06-06
**状态**：设计确认，待实现
**硬件**：ESP32-CAM (AI-Thinker) + 3× MG90S 舵机 + 100mm 圆板 + 6mm 钢珠

---

## 1. 目标与范围

### v1 成功标准
- 6mm 钢珠放在 100mm 圆板中心
- 系统在 30 秒内将球稳定在板中心 ±2cm 范围
- 抗小扰动（轻推球）后能拉回中心
- 球出界时进入安全模式，舵机归中

### 不在 v1 范围
- 多球同时平衡
- 目标点动态跟踪
- Web 调参面板（v1 只用 web 看实时画面）
- 仿真先行（v1 直接上硬件）

---

## 2. 设计决策汇总

| 决策项 | 选择 | 原因 |
|---|---|---|
| 轴向 | 双轴 2D | 经典 ball-on-plate 题目 |
| 机械结构 | 3 舵机 + 连杆三点支撑 | 板小、机构简单 |
| 球 | 6mm 钢珠 | 用户指定 |
| 板 | 100mm 直径亚克力圆板 | 用户指定 |
| 视觉 | HSV 颜色阈值 + 质心 | QVGA 下 <10ms |
| 控制 | 双 PID + 逆运动学 | 模块化好，v1 够用 |
| ESP32 型号 | AI-Thinker ESP32-CAM | 4MB PSRAM，社区资源多 |
| 舵机 | MG90S × 3 | 2.2kg·cm，金属齿，~10 元/个 |
| 电源 | 单一 5V/3A 适配器 | 接线最简 |
| 调试 | 串口状态帧 + Web MJPEG 看图 | 既能调参又能看图 |
| 实现路径 | 模块化多文件 + 类封装 | 长期迭代 |

---

## 3. 架构

**单板闭环** — ESP32-CAM 独立完成图像采集、视觉处理、控制、PWM 输出，**不引入外部计算节点**。

### FreeRTOS 任务划分

| 任务 | 职责 | 周期 | 优先级 |
|---|---|---|---|
| `task_camera` | OV2640 抓帧到 PSRAM | 30 Hz | 中 |
| `task_control` | 视觉→PID→IK→PWM | 30 Hz（与相机同频） | 高 |
| `task_web` | HTTP server + MJPEG stream | 持续 | 低 |
| `task_debug` | 串口状态帧 | 5 Hz | 低 |

### 任务间通信
- **相机→控制**：二值信号量 `sem_frame_ready`
- **控制→调试**：共享 `StateSnapshot` 结构体 + mutex
- **控制→舵机**：直接函数调用（同一任务上下文）

### 相机帧缓冲
- PSRAM 中维护 **2 帧环形缓冲**（每帧 320×240×2 = 153KB，共 306KB）
- `task_camera` 写入最新帧，环形推进
- `task_control` 读最新完整帧
- `task_web` 读同一最新帧（MJPEG 输出）
- 避免控制循环与 web 流相互阻塞

### Boot 顺序（**关键安全步骤**）
1. **机械装配阶段**：将所有舵机的机械臂固定到 θ0 = 90°（即舵机 PWM = 1500μs 的中位角）
2. **上电后 `setup()` 顺序**：
   - `Serial.begin()` 调试串口
   - `servo_driver::init()`：先 `ledcWrite(1500μs)` 三个通道，**再** `ledcAttachPin`（避免 GPIO 浮空时舵机乱跑）
   - `delay(500)` 等待舵机归位
   - `camera::init()`
   - `vision::init()`（HSV 阈值从 `config.h` 读入）
   - 创建 4 个 FreeRTOS 任务
3. **若 boot 失败**：连续打印错误码 + LED 闪烁，不进入控制循环

### 为什么 4 任务而不是单 loop
- 相机抓帧 ~30ms 阻塞，单 loop 会拖慢 PID 节奏
- 拆任务后 PID 周期稳定为 33ms

---

## 4. 模块拆分

```
src/
├── config.h              # 真理之源：所有常量集中
├── camera.h / .cpp       # OV2640 初始化 + 抓帧
├── vision.h / .cpp       # HSV 阈值 → 质心 → 归一化坐标
├── control.h / .cpp      # PID 类 + 逆运动学
├── servo_driver.h / .cpp # 3 路 LEDC PWM 输出
├── web_stream.h / .cpp   # CameraWebServer 例程精简版
├── debug.h / .cpp        # 串口状态帧格式化
└── main.cpp              # 4 任务创建 + setup
```

### 模块对外 API

| 模块 | 对外 API | 不暴露 |
|---|---|---|
| `camera` | `init()` / `capture(slot_idx*)` / `get_latest_buf(uint16_t**, int* w, int* h)` / `release(slot_idx)` | I2C 寄存器、双缓冲内部索引 |
| `vision` | `find_ball(const uint16_t* rgb565, int w, int h, BallPos* out)` → bool | HSV 转换循环、阈值调参 |
| `control` | `pid_x`, `pid_y` 实例; `inverse_kinematics(αx, αy, angles[3])` | 微分/积分项、矩阵运算 |
| `servo_driver` | `set_angles(angles[3])` / `disarm()` | LEDC channel 配置 |
| `web_stream` | `start()` / `stop()` | HTTP 协议、MJPEG 分块 |

### 关键约定
- `config.h` 是唯一调参入口（HSV 阈值、PID 参数、引脚、几何参数）
- `vision` 不依赖 `control`，`control` 不依赖 `vision`（PC 单测时不需要相机）
- `main.cpp` 不写业务逻辑，只 setup + 任务创建

---

## 5. 数据流

### 单帧处理流水线

```
[30 Hz tick]  camera.capture()              ~5ms
                  ↓ RGB565 320×240 PSRAM buffer（双缓冲 slot A/B）
              vision.find_ball()            ~8ms
                  ↓ BallPos {x, y, found, area}
              pid_x.update()                ~10μs
              pid_y.update()                ~10μs
                  ↓ (αx, αy) in radians
              inverse_kinematics()          ~50μs
                  ↓ angles[3] in degrees
              servo_driver.set_angles()     ~20μs
                                            ──────
                                  总计 ~13ms（33ms 周期 - 13ms 工作 = 20ms 余量）
```

> **30 Hz 是 v1 起点，不是上限**。6mm 钢珠在倾斜板上加速度约 170mm/s²，30Hz 接近实用控制下限。**v1.1 目标 50 Hz**（跳帧处理视觉），需要同步提升相机曝光或换 ESP32-S3。

### 坐标归一化
- 物理板 100mm 直径，相机视野覆盖 ~150×150mm
- vision 输出 `x_norm, y_norm ∈ [-1, 1]`，0 = 板中心
- PID 对 `x_norm` 工作，不直接处理像素

### 找不到球的处理（具体规则）
- 单帧 `find_ball` 返回 false → PID 输入用上一次的位置乘以衰减系数
  - **衰减规则**：`pos_use = pos_last × 0.85`，最多 5 帧
  - 5 帧内恢复 → 直接用新值
  - 5 帧后仍无 → `STATE_NO_BALL`
- 连续 **25 帧**（约 833ms）找不到球 → `STATE_NO_BALL`
  - 原因：30Hz 下相机偶发掉帧（WiFi 中断、PSDMA 抖动）会丢 1-2 帧；阈值 10 帧会频繁误触发
  - 25 帧 ≈ 一只手能完成"放球"操作的时间
- `STATE_NO_BALL` 行为：PID 清积分、舵机归中、视觉继续
- 重新找到 → 立即回 `STATE_BALANCE`（不需要延迟）

### 状态机
```
       ┌────────────┐
       │  INIT      │  相机/舵机/HSV 阈值初始化
       └─────┬──────┘
             ↓
       ┌────────────┐
  ┌───►│  CALIBRATE │  检测到球 → 转 BALANCE
  │    └─────┬──────┘
  │          ↓
  │    ┌────────────┐  ← 球回来 (任意状态)
  │    │  BALANCE   │ ────────────────────────┐
  │    └─────┬──────┘                         │
  │          ├── (球出界 15 帧) ─────────────► FAULT
  │          └── (25 帧未检测到球) ─────────► NO_BALL
  │                                          │
  │    ┌────────────┐  ←──── 球回 5 帧 ───────┘
  │    │  FAULT     │  舵机归中
  │    └─────┬──────┘
  │          ↓ (25 帧无球)
  │    ┌────────────┐
  │    │  NO_BALL   │  舵机归中，PID 清积分
  │    └─────┬──────┘
  │          ↓ (重新找到球)
  └──────────┘
```

---

## 6. 错误处理与安全模式

**原则**：错误默认让系统停下，不冒险烧舵机。

| 故障 | 检测 | 处理 |
|---|---|---|
| 相机初始化失败 | `camera.init() != 0` | 串口打印 → 5s 后重试 → 3 次失败重启 |
| 抓帧超时 | `capture() > 100ms` | 释放 fb、跳过本周期 |
| 球出界 | `sqrt(x²+y²) > 1.3` 持续 15 帧 | `STATE_FAULT`、舵机归中 |
| PID 输出饱和 | `\|u\| > 0.8 × u_max` 持续 30 帧 | 串口告警"参数过大" |
| 看门狗 | `esp_task_wdt` 10s 无响应 | 重启 |

### `STATE_FAULT` 行为
- 所有舵机归中（1500μs）
- 视觉继续运行（看球是否回来）
- 球回到界内（连续 5 帧）→ 自动回 `STATE_BALANCE`
- 串口持续输出当前状态码

### 为什么不让系统"努力尝试"
- 球出界后硬拉舵机到极限 → 3 路堵转电流 ~4.5A，超过 5V/3A 适配器容量
- 安全模式让用户能安全把球放回

---

## 7. 测试策略

### v1 测试矩阵

| 类型 | 内容 | 跑在哪 |
|---|---|---|
| 单测 | PID 阶跃响应、积分饱和 | PC（PlatformIO `test/`） |
| 单测 | 逆运动学：已知 (αx,αy) → 解出 → 代入正运动学回算 | PC |
| 单测 | HSV 阈值：合成图（白底+绿色圆）→ find_ball 位置 | PC（手动构造 RGB 数组，不引第三方库） |
| 集成 | 抓帧→视觉→控制→PWM 端到端 | ESP32 |
| 集成 | 标定：球放 4 角 + 中心，记录像素位置 | ESP32 |
| 稳定性 | 球放中心 → 30s 内不超出 ±5cm | ESP32 |
| 扰动 | 轻推球 → 拉回中心 | ESP32 |

### PC 测试"偷梁换柱"
- `camera` 初始化：mock 返回固定 fb
- 抓帧：手动构造 320×240 RGB565 数组
- vision / control 模块**不依赖 ESP32 硬件**就能在 Linux 上跑

### 为什么不追求 100% 覆盖率
- 1 人硬件实验，过度单测投入产出不成比例
- 纯函数（PID、IK、HSV）单测性价比高
- 集成测试靠硬件跑

---

## 8. 物理与电气参数

### 机械（默认值，装配时定细节）
- 板：100mm 直径亚克力圆板，厚度 ~3mm
- 球：6mm 钢珠
- 三舵机 120° 等分布置，**通过连杆**驱动板
- 待定：板厚度、连杆长度、舵机臂长度、舵机到板中心距离

### 相机安装与视野
- 相机距离板面 **~150mm**（俯视，正对板中心）
- AI-Thinker OV2640 FOV 约 67°对角
- 在 150mm 高度下，~150×150mm 视野范围，6mm 球约占 **6-8 像素直径**
- **像素数偏少是已知风险**：HSV 阈值要在 6-8 像素上做质心，对噪声敏感
- 备选：拉低相机高度到 100mm → 球占 ~10 像素；或换变焦镜头（成本↑）

### 电气
- 单一 5V/3A 适配器 → 板子 5V 排针（VIN）
- 舵机电源从 5V 直接取，**不经过 ESP32 5V 引脚**（电流太大）
- 共地：ESP32 GND、舵机 GND、电源 GND 接到一起
- 相机 LED flash 默认关闭

### GPIO 引脚（AI-Thinker ESP32-CAM）

| 用途 | GPIO | 备注 |
|---|---|---|
| 舵机 0 PWM | GPIO 12 | LEDC channel 0 |
| 舵机 1 PWM | GPIO 13 | LEDC channel 1 |
| 舵机 2 PWM | GPIO 15 | LEDC channel 2 |
| 状态 LED | GPIO 33 | 板载红色 LED，反相 |
| 串口 | GPIO 1/3 | TX/RX，CH340 |

> GPIO 12 在启动时影响 flash 电压 — LEDC 初始化要放在 `setup()` 末尾，避免影响启动。

### PID 初值（硬件上调参起点）
```
Kp_x = Kp_y = 8.0
Ki_x = Ki_y = 0.5
Kd_x = Kd_y = 1.5
输出饱和 ±0.15 rad (±8.6°)
微分低通 α = 0.2
```

### 调参起点预期
- **稳态**：1cm 球偏移（x_norm ≈ 0.2）→ PID 输出 ≈ 1.6 rad → 超过饱和 ±0.15 rad → 实际指令到舵机 ≈ 0.15 rad ≈ 8.6°
- **结论**：Kp=8 在 ±0.2 偏移内接近饱和，**Kp 偏大**。但作为"先看动态响应"的起点可以。
- **第一次上电调参顺序**：
  1. 把 Kp、Ki 都设为 0，Kd 不变（纯阻尼）
  2. 慢慢加 Kp 到球开始轻微振荡
  3. 加 Kd 抑制振荡
  4. 加 Ki 消除稳态误差
- 调参期间用串口绘图仪观察位置曲线和 PWM 输出

---

## 9. 附录 A：连杆机构逆运动学

### 坐标系统（俯视板面）
```
        +Y (前方)
         │
         │  ● Servo 0    (0, +R)
         │ ╱ ╲
   ─────●───────●───── +X (右方)
       ╱        ╲
   Servo 1    Servo 2
  (-√3/2·R,   (+√3/2·R,
   -R/2)        -R/2)
```
- +X = 右；+Y = 前；+Z = 上（板法线）
- 倾角 (αx, αy)：
  - αx = 绕 X 轴旋转（正方向：+Y 一侧向上抬）
  - αy = 绕 Y 轴旋转（正方向：+X 一侧向下）

### 几何参数（默认值，装配时实测校准）
| 符号 | 含义 | 默认值 | 备注 |
|---|---|---|---|
| R | 舵机支撑点到板中心距离 | 50mm | = 板半径 |
| r | 舵机臂长 | 10mm | 标准 MG90S 舵盘半径 |
| L | 连杆长度 | 30mm | 装配时定 |
| θ0 | 舵机中位角 | 90° | = 1500μs PWM |

### 正运动学（舵机角度 → 板倾角）
支撑点 i 的高度变化（小角近似）：

```
Δh_i ≈ r · sin(θ_i - θ0)
```

板倾角：
```
αx =  Δh_0 / R                                     = r·sin(θ_0-θ0) / R
αy = (Δh_1 - Δh_2) / (√3·R)
```

### 逆运动学（板倾角 → 舵机角度）
```
Δh_0 =  R·αx
Δh_1 = -R/2·αx  +  (√3/2)·R·αy
Δh_2 = -R/2·αx  -  (√3/2)·R·αy

θ_0 = θ0 + asin( Δh_0 / r )
θ_1 = θ0 + asin( Δh_1 / r )
θ_2 = θ0 + asin( Δh_2 / r )
```

**单位约定**：
- αx, αy 用弧度
- θ_0, θ_1, θ_2 用度
- PWM 输出时再 `θ_pwm = 1500 + (θ_i - 90°) · (2000/180)` μs

### 验证
- 当 (αx, αy) = (0, 0)：三个舵机都到 θ0 = 90°，板水平 ✓
- 当 αx = 0.1, αy = 0：servo 0 在 90° + asin(5/10) ≈ 90° + 30° = 120°（板 +Y 侧向上抬），servo 1、2 对称下压 ✓

### 装配标定
- 默认参数仅供 PC 单元测试，**实际装配必须测量 r、L、θ0 真实值**
- 标定流程：物理水平仪放板上 → 微调三个舵机 PWM 直到板水平 → 记录 θ0 真实值
- 在 config.h 注释中标明"实际值由装配决定"

---

## 10. 附录 B：PC 端视觉测试构造

不引第三方库。手工构造测试帧：

```cpp
// 320×240 RGB565 帧，中心放一个绿色球
uint16_t frame[320 * 240];
memset(frame, 0xFFFF, sizeof(frame));  // 白底
// 在中心 (160, 120) 画 6 像素半径绿色圆
uint16_t green = 0x07E0;  // RGB565 纯绿
for (int dy = -6; dy <= 6; dy++) {
    for (int dx = -6; dx <= 6; dx++) {
        if (dx*dx + dy*dy <= 36) {
            frame[(120+dy)*320 + (160+dx)] = green;
        }
    }
}

// 调 find_ball（API 与 §4 一致）
BallPos pos;
bool found = vision::find_ball(frame, 320, 240, &pos);
assert(found);
assert(std::abs(pos.x_norm) < 0.05);
assert(std::abs(pos.y_norm) < 0.05);
```

**IK 单元测试**（PC 端）：
```cpp
// 已知 (αx, αy) = (0.1, 0) → 验证解算出的三个角度代入正运动学能否还原
double angles[3];
control::inverse_kinematics(0.1, 0.0, angles);

// 装配默认值 R=50, r=10, θ0=90
double dh[3] = {
    50*0.1,                              // = 5mm
    -50/2*0.1 + std::sqrt(3)/2*50*0,     // = -2.5mm
    -50/2*0.1 - std::sqrt(3)/2*50*0      // = -2.5mm
};
double expected[3] = {
    90 + std::asin(dh[0]/10) * 180/M_PI,  // ≈ 120°
    90 + std::asin(dh[1]/10) * 180/M_PI,  // ≈ 75.5°
    90 + std::asin(dh[2]/10) * 180/M_PI   // ≈ 75.5°
};
for (int i = 0; i < 3; i++) {
    assert(std::abs(angles[i] - expected[i]) < 0.1);
}
```

> 跑 PC 测试时需要把 `vision::find_ball` 和 `control::inverse_kinematics` 编译为 host 平台。PlatformIO 支持 `test/` 目录跨平台编译。

---

## 11. 实现阶段（v1 里程碑）

1. **M1**：环境验证 — hello-world 编译 + 烧录（已知待完成）
2. **M2**：硬件搭起来 — 3 舵机 + 连杆 + 板 + 球
3. **M3**：相机 + 视觉 — 抓帧 + HSV + 质心，串口打印位置
4. **M4**：开环舵机测试 — 写 3 路 PWM，确认板能倾斜到预期角度
5. **M5**：闭环控制 — PID + IK，串口调参，球在中心能稳住
6. **M6**：Web 看图 — CameraWebServer 精简版
7. **M7**：扰动测试 + 长时间运行 + 调参收尾

每个 M 完成都有 demo（球能稳 X 秒 / 串口输出 / 截图）。
