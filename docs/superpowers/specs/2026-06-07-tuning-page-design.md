# 调参页（Tuning Page） — 设计文档

## 1. 概述

为 ESP32-CAM 滚球平衡系统 Web 界面新增第 5 个导航 tab：「设置」。该页面内部再分三个子 tab —— **机械参数**、**PID 调试**、**系统设置** —— 把当前硬编码在 `src/config.h` 里的 19 项可调参数（GEOM × 4、CTRL × 9、STATE × 6）变成运行时可调的字段，持久化到 LittleFS 上的 `/config.json`。

核心设计决策：

- **热更生效**：改值通过 mutex-protected 的 runtime config 立刻进入控制循环，无需重启。
- **改即应用 + 显式保存**：UI 改值立即 patch 到后端 runtime（影响控制行为），但 LittleFS 落盘要点 [保存到设备] 按钮。这避免每次拖滑块都写 flash，并提供清晰的"试错→回退"心智模型。
- **宽松回退**：配置文件不存在/损坏/缺字段/超界 → 都能恢复到 baked-in 默认（`config.h` 宏值）。任何场景下 ESP32 都能启动。
- **PID 调试曲线**：三舵机角度、αX/αY、球 x/y 七条数据，按物理含义分三组用 [uPlot](https://github.com/leeoniya/uPlot) 渲染。后端 30Hz 推 ring buffer，前端 1Hz 批量 GET `/api/trace`。
- **机械校准模式**：机械 tab 提供 [进入校准] → 直接拖滑块控制三舵机 → 看实物对齐板水平。后端新增 `CALIBRATION` 状态隔离正常控制循环。
- **延迟项**：配置 JSON 的导出/导入按钮 UI 先放出来（disabled），等独立分支的"通用文件下载组件"合并后单独小 PR 接通。

## 2. 架构

```
┌────────────────────────────────────────────────────────────────┐
│ 浏览器                                                          │
│  index.html                                                     │
│   ├─ 顶部 nav: 状态 | 文件 | 固件 | 系统信息 | 设置 (新)         │
│   └─ iframe → panel_settings.htm                                │
│        ├─ 内部 tab: 机械 | PID | 系统  (div 显隐切换)            │
│        ├─ sticky 顶条: dirty 徽章 + [保存] + [重置为已保存]      │
│        ├─ 机械 tab: 4 字段 + [进入校准] → 三舵机滑块             │
│        ├─ PID tab:  9 字段 + 三 uPlot 图 + 暂停 + 时间窗口切换    │
│        └─ 系统 tab: 6 字段 + [恢复出厂] + [重启] + [导出/导入占位]│
└────────────────────────────────────────────────────────────────┘
                       │ HTTP (同步 WebServer)
                       ▼
┌────────────────────────────────────────────────────────────────┐
│ ESP32 后端                                                      │
│                                                                  │
│  新模块 lib/runtime_config/:                                    │
│   • config_t (19 字段)                                           │
│   • mutex 保护的 g_runtime + g_saved 影像                        │
│   • rc_init() / rc_get_snapshot() / rc_set_from_json()           │
│   • rc_save_to_fs() / rc_reset_to_defaults() / rc_revert()       │
│                                                                  │
│  新模块 lib/trace/:                                              │
│   • trace_sample_t × 900 (30Hz × 30s) ring buffer                │
│   • trace_push() (控制循环调) / trace_dump_recent() (API 调)     │
│                                                                  │
│  web_api.cpp 新增端点:                                          │
│   GET  /api/config            读 runtime                          │
│   POST /api/config            patch runtime (mutex)               │
│   POST /api/config/save       persist runtime → fs                │
│   POST /api/config/reset      runtime ← baked-in 默认             │
│   POST /api/config/revert     runtime ← g_saved (丢弃未保存改动)  │
│   GET  /api/trace?n=N         读最近 N 个样本                     │
│   POST /api/pid/reset_i       清零 PID 积分项                     │
│   POST /api/calibrate/enter   state → CALIBRATION                 │
│   POST /api/calibrate/exit    state → INIT                        │
│   POST /api/servo/test        校准模式下直发 PWM                  │
│                                                                  │
│  lib/control/control.cpp 改:                                    │
│   • 每帧从 rc_get_snapshot() 取 KP/KI/KD + GEOM_*               │
│                                                                  │
│  lib/state/state.cpp 改:                                        │
│   • 阈值从 rc 取                                                  │
│   • 新增 CALIBRATION 状态                                        │
│                                                                  │
│  tasks.cpp 控制任务:                                            │
│   • 每帧把 snapshot 推 trace ring buffer                         │
│   • CALIBRATION 时不跑 PID,不调反解算,不写 servo                  │
│   • 心跳超时自动 exit calibration                                │
└────────────────────────────────────────────────────────────────┘
                       │
                       ▼ LittleFS (min_spiffs.csv ~1.5MB)
              /config.json         持久化配置
              /config.json.broken  解析失败时备份
              /panel_settings.htm  设置页 (新)
              /lib/uplot.min.js    曲线库 (新, ~40KB)
              /lib/uplot.min.css   曲线库样式 (新, ~3KB)
```

### 文件变更清单

| 文件 | 操作 | 说明 |
|---|---|---|
| `lib/runtime_config/runtime_config.{h,cpp}` | 新增 | 运行时配置 + 持久化 |
| `lib/trace/trace.{h,cpp}` | 新增 | snapshot ring buffer |
| `lib/fs_manager/fs_manager.{h,cpp}` | 修改 | 加 `fs_read_string` / `fs_write_string` |
| `lib/state/state.{h,cpp}` | 修改 | 加 `CALIBRATION` enum + transition 旁路 |
| `lib/control/control.cpp` | 修改 | 从 rc 取参数（不再读宏） |
| `src/tasks.cpp` | 修改 | trace_push + CALIBRATION 分支 + 心跳超时 |
| `src/main.cpp` | 修改 | 启动调 `rc_init()` + `trace_init()` |
| `src/web_api.cpp` | 修改 | 9 个新端点 |
| `src/config.h` | 修改 | 可调宏保留为 baked-in 默认来源；不可调宏不动 |
| `data/index.html` | 修改 | nav 加"设置"按钮 |
| `data/panel_settings.htm` | 新增 | 三 tab 主页面 |
| `data/style.css` | 修改 | tab/徽章/滑块/曲线容器样式 |
| `data/lib/uplot.min.js` | 新增 | uPlot 库（vendor in） |
| `data/lib/uplot.min.css` | 新增 | uPlot 样式 |
| `test/native/test_runtime_config.cpp` | 新增 | rc 单元测试 |
| `test/native/test_trace.cpp` | 新增 | trace 单元测试 |

## 3. 数据层

### 3.1 `/config.json` Schema

```json
{
  "version": 1,
  "geom": {
    "r_plate_mm": 50.0,
    "r_arm_mm": 10.0,
    "l_link_mm": 30.0,
    "theta0_deg": 90.0
  },
  "ctrl": {
    "kp_x": 8.0, "ki_x": 0.5, "kd_x": 1.5,
    "kp_y": 8.0, "ki_y": 0.5, "kd_y": 1.5,
    "out_min_rad": -0.15,
    "out_max_rad":  0.15,
    "deriv_lpf_alpha": 0.2
  },
  "state": {
    "frames_out_of_bounds": 15,
    "frames_no_ball": 25,
    "decay_per_frame": 0.85,
    "decay_cap_frames": 5,
    "fault_radius_norm": 1.3,
    "frames_recover": 5
  }
}
```

`version` 为 forward-compat 钩子；当前规范 = 1。加字段不动 version；改语义时 +1 并加迁移逻辑。

### 3.2 C++ `config_t`

```cpp
struct config_t {
    struct { double r_plate_mm, r_arm_mm, l_link_mm, theta0_deg; } geom;
    struct { double kp_x, ki_x, kd_x, kp_y, ki_y, kd_y,
                    out_min_rad, out_max_rad, deriv_lpf_alpha; } ctrl;
    struct { uint32_t frames_out_of_bounds, frames_no_ball, decay_cap_frames, frames_recover;
             double decay_per_frame, fault_radius_norm; } state;
};
```

### 3.3 `lib/runtime_config/` 公共接口

```cpp
void      rc_init();                          // 启动调用
config_t  rc_get_snapshot();                  // 一次性拷出全部字段（thread-safe）
bool      rc_set_from_json(const JsonObject&);// 验证 + clamp + 写 runtime
bool      rc_save_to_fs();                    // runtime → /config.json
bool      rc_reset_to_defaults();             // runtime ← baked-in
bool      rc_revert_to_saved();               // runtime ← g_saved
bool      rc_is_dirty();                      // runtime != g_saved
JsonDocument rc_to_json();                    // 完整序列化
```

**线程安全策略：** 控制循环不持锁跨多帧。每帧调一次 `rc_get_snapshot()` 拷一份完整 struct 到栈上，循环里读栈拷贝。一次锁开销 ~1µs 对 30Hz 周期忽略不计。

### 3.4 启动加载流程

```
rc_init():
  config_t defaults = baked_in_from_macros();   // 从 config.h 宏读
  if (!fs_exists("/config.json")):
      g_runtime = g_saved = defaults
      rc_save_to_fs()
      log("config: bootstrapped defaults to /config.json")
      return

  string raw = fs_read_string("/config.json")
  JsonDocument doc
  if (deserializeJson(doc, raw) != Ok):
      fs_rename("/config.json", "/config.json.broken")
      g_runtime = g_saved = defaults
      rc_save_to_fs()
      log("config: parse failed, backed up to .broken, restored defaults")
      return

  g_runtime = merge_with_clamp(doc, defaults)
  g_saved   = g_runtime
```

**版本兼容：** `/config.json` 缺少 `version` 字段视为 `v1`（向后兼容 versioning 引入前的文件）。`version > 1` 视为未来格式 → 当前实现按 v1 解析存在的字段、报警告日志、不阻塞。

**`merge_with_clamp` 规则：**
- 字段缺失 → defaults 对应值，日志 `[config] missing field 'ctrl.kp_y', using default 8.0`
- 字段类型错 → 同上 + 日志 `wrong type`
- 字段超合法范围 → clamp 到边界 + 日志 `clamped 'ctrl.kp_x' from 99.0 to 50.0`

### 3.5 合法范围表（节选）

| 字段 | min | max | 说明 |
|---|---|---|---|
| `geom.r_plate_mm` | 10 | 200 | 物理板半径 |
| `geom.r_arm_mm` | 1 | 50 | |
| `geom.l_link_mm` | 5 | 100 | |
| `geom.theta0_deg` | 60 | 120 | 中位偏移合理域 |
| `ctrl.kp_*` | 0 | 50 | 上限避免发散 |
| `ctrl.ki_*` | 0 | 10 | |
| `ctrl.kd_*` | 0 | 5 | |
| `ctrl.out_*_rad` | -0.5 | 0.5 | 物理板倾角极限 |
| `ctrl.deriv_lpf_alpha` | 0 | 1 | |
| `state.frames_out_of_bounds` | 1 | 60 | |
| `state.frames_no_ball` | 1 | 60 | |
| `state.decay_per_frame` | 0 | 1 | |
| `state.decay_cap_frames` | 0 | 30 | |
| `state.fault_radius_norm` | 1.0 | 2.0 | < 1 会永远 fault |
| `state.frames_recover` | 1 | 30 | |

完整表在 `runtime_config.cpp` 顶部集中定义。

### 3.6 `config.h` 处理

保留所有 `#define`，但**可调字段**的宏只作 baked-in 默认值来源（`baked_in_from_macros()` 函数把宏抄到 struct）。控制/状态代码不再直接读 `CTRL_KP_X` 等宏，改读 `rc_get_snapshot().ctrl.kp_x`。GPIO/PWM/任务栈/OTA/FS 限额宏保留为编译期常量。

## 4. 后端 API + 状态机扩展

### 4.1 端点全表

| 方法 | 路径 | 请求体 | 响应 200 | 错误码 |
|---|---|---|---|---|
| GET | `/api/config` | — | `{config_t JSON}` | — |
| POST | `/api/config` | `{部分或全部字段}` | `{"ok":true,"dirty":true}` | 400 类型错 / NaN |
| POST | `/api/config/save` | — | `{"ok":true}` | 500 fs 写失败 |
| POST | `/api/config/reset` | — | `{"ok":true,"dirty":true}` | — |
| POST | `/api/config/revert` | — | `{"ok":true,"dirty":false}` | — |
| GET | `/api/trace?n=N` | query `n` (1-900, 默认 60) | `{now_ms, samples[]}` | — |
| POST | `/api/pid/reset_i` | — | `{"ok":true}` | 409 非 BALANCE |
| POST | `/api/calibrate/enter` | — | `{"ok":true}` | 409 已在 CALIBRATION |
| POST | `/api/calibrate/exit` | — | `{"ok":true}` | 409 非 CALIBRATION |
| POST | `/api/servo/test` | `{"angles":[a,b,c],"hb":ms}` | `{"ok":true}` | 409 非 CALIBRATION / 400 越界 |

### 4.2 端点设计要点

- `POST /api/config` **增量 patch** —— 只传变化字段，节省带宽和 ArduinoJson heap。后端 `rc_set_from_json(obj)` 遍历对象，对存在的键 clamp + 写 runtime；缺失的键不动。
- `POST /api/config/save` 不带 body，单纯把当前 runtime 落盘。apply ≠ save 语义清晰。
- `POST /api/config/revert` 把 runtime 回退到 g_saved，丢弃所有未保存改动；不写盘。
- `GET /api/config` 始终返回完整 JSON。
- 所有 POST 写 runtime 前先抢 mutex（runtime_config 模块内部）。

### 4.3 状态机扩展

**先处理命名冲突：** `lib/state/state.h` 已存在 `SystemState::CALIBRATE` 枚举值，但其当前语义是"球被发现后到稳定平衡之间的暖机过渡"（`INIT → ball_found → CALIBRATE → ball_found → BALANCE`），与本 spec 要新增的"用户手动校准模式"完全不同。

**决策（PR 1 范围）：** 将现有 `CALIBRATE` 重命名为 `WARMUP`（语义更准确）。涉及改动：

- `lib/state/state.{h,cpp}`：enum 重命名 + `state_name()` 返回字符串改 `"WARMUP"`
- `src/tasks.cpp`：所有 `SystemState::CALIBRATE` 引用改 `WARMUP`
- `test/test_state/test_state.cpp`：同样改
- `README.md`：状态机示意改名
- 已归档的 spec/plan 文档（`docs/superpowers/specs/2026-06-06-ball-balancing-system-design.md`、`docs/superpowers/plans/2026-06-06-ball-balancing-system.md`）**不动**——它们是历史记录，重命名会破坏 git blame 含义
- 前端 `panel_status.htm`：grep 验证当前无 `'CALIBRATE'` 字符串引用（PR 1 实施前再确认一次）；状态徽章 class 当前只判断 `'BALANCE'` / `'FAULT'`，其他状态走默认 `badge-other` 分支，重命名透明

**新增 `CALIBRATION`（PR 2 范围）：**

```cpp
enum class SystemState {
    INIT,
    WARMUP,        // 原 CALIBRATE，PR 1 重命名
    BALANCE,
    FAULT,
    NO_BALL,
    CALIBRATION,   // 新增，PR 2 — 用户手动校准模式
};
```

**`CALIBRATION` 状态语义：**
- 仅由 `POST /api/calibrate/enter` 进入。其他过渡条件全部禁用。
- 控制循环不跑 PID、不调反解算、不写 servo angles。
- 相机任务**仍采集帧**（用户可能想看球落点），但视觉/PID 结果被丢弃。
- 退出靠 `POST /api/calibrate/exit` 或心跳超时（见 4.4）。退出后 state ← `INIT`，控制循环重新进入正常状态机。
- snapshot 仍推 ring buffer（曲线显示舵机响应），`snap.state` 字段返回 `"CALIBRATION"`。

`state_transition()` 在函数顶部加：`if (current == CALIBRATION) return CALIBRATION;`

### 4.4 校准模式安全护栏

`POST /api/servo/test` 请求体：

```json
{"angles": [s0_deg, s1_deg, s2_deg], "hb": 2000}
```

护栏：

1. **状态检查**：非 CALIBRATION → 409。
2. **角度限位**：每个角度必须在 `[theta0 - 30, theta0 + 30]` 内，超出 → 400。物理板倾角不超过 ~10°（对应 ±30° 舵机偏）能避免连杆撞结构。
3. **心跳超时**：
   - 每次 `POST /api/servo/test` 调用刷新 `g_last_calib_heartbeat_ms = millis()`。
   - **前端还每 1.5s 复发一次"上次角度"作 keep-alive**（即用户停手不拖时），这次复发就是普通的 `POST /api/servo/test`，自然刷新心跳。
   - 控制循环每帧检查：
     ```
     if (state == CALIBRATION && millis() - g_last_calib_heartbeat_ms > timeout_ms)
         自动调 exit
     ```
   - `timeout_ms = max(client_hb × 2, 5000)`。客户端 `hb: 2000` → timeout = 5000 ms。1.5s keep-alive 安全覆盖。
   - 网络断开 / 浏览器关页 / 客户端崩溃 → 5s 后自动 exit。
   - `g_last_calib_heartbeat_ms` 是 file-scope 全局（**非 `static`** —— `static` 会限内部链接，无法跨翻译单元）于 `src/web_api.cpp` 定义，`extern unsigned long g_last_calib_heartbeat_ms;` 声明于 `src/web_api.h`，`src/tasks.cpp` `#include "web_api.h"` 后即可读。**仅在 PR 2 引入**，不属于 `lib/runtime_config/` 或 `lib/trace/`。
4. **校准模式下机械参数表单锁定**：进入 CALIBRATION 后，前端机械 tab 的 4 个数值输入框全部 `disabled` + tooltip "退出校准后可编辑"。理由：滑块范围 `[θ₀-30, θ₀+30]` 依赖当前 `θ₀`，若校准期间 `θ₀` 变化滑块需重算，会引入双状态来源（"已应用 θ₀" vs "滑块限位"），状态空间复杂。锁定是最简且无意外的处理。其他 tab（PID、系统）字段不锁。
5. **服务端日志**：每次进入/退出 CALIBRATION 在 Serial 打日志。

### 4.5 `POST /api/pid/reset_i`

清零 I_x / I_y 积分项（保留上次 D 值避免微分冲击）。仅在 state == BALANCE 时允许，否则 409。`PID` 类加新方法 `reset_i_only()`。

## 5. 曲线数据管线

### 5.1 Ring buffer 结构

```cpp
struct trace_sample_t {
    uint32_t t_ms;
    uint8_t  state;
    float    x_norm, y_norm;
    float    alpha_x, alpha_y;
    float    s0_deg, s1_deg, s2_deg;
}; // sizeof ≈ 36 字节（含对齐）

constexpr size_t TRACE_CAP = 900;  // 30Hz × 30s
```

**内存预算：** 900 × 36 = 32.4 KB heap，常驻。

### 5.2 公共接口（`lib/trace/`）

```cpp
void   trace_init();
void   trace_push(const trace_sample_t&);                  // 控制循环调
size_t trace_dump_recent(uint32_t n, trace_sample_t out[]); // API 调
```

### 5.3 线程模型

`trace_mtx` 是模块私有 `SemaphoreHandle_t`，在 `lib/trace/trace.cpp` 内 `static` 声明，不通过 `trace.h` 暴露。所有访问只能通过 `trace_push` / `trace_dump_recent` 两个公共函数走。Native test 模式（`PIO_UNIT_TESTING`）下用 `std::mutex` stub 替代（沿用 `lib/fs_manager/` 同样做法）。

- 控制任务 30Hz 调 `trace_push()`：抢 `trace_mtx` → 写一个 sample → 释放。临界区 < 50 µs。
- web 任务在 handler 里调 `trace_dump_recent(n, buf)`：抢同一把 mtx → memcpy n 个样本 → 释放。n=35 拷贝 1.26 KB，临界区 < 100 µs。
- 30Hz × 50µs = 0.15% CPU，可忽略。

控制循环里在 `snapshot_set()` 之后追加：

```cpp
if (state != SystemState::INIT) {
    trace_sample_t ts = { snap.timestamp_ms, (uint8_t)snap.state, ... };
    trace_push(ts);
}
```

INIT 状态跳过避免污染曲线；CALIBRATION 继续推。

### 5.4 `GET /api/trace?n=N` 响应

```json
{
  "now_ms": 12345678,
  "samples": [
    [12345544, 1, 0.123, -0.045, 0.018, -0.007, 88.2, 91.7, 90.4],
    [12345578, 1, 0.119, -0.040, 0.017, -0.006, 88.5, 91.4, 90.5]
  ]
}
```

数组格式固定顺序：`[t_ms, state, x, y, ax, ay, s0, s1, s2]`。典型拉取 n=35 大约 2.5 KB。

### 5.5 前端拉取节奏

```
初始（PID tab 打开时）:
  GET /api/trace?n=<window×30>   // 一次填满窗口
  seq = samples[-1].t_ms

1Hz 循环:
  GET /api/trace?n=35
  去重: 丢弃 t_ms <= seq
  buffer.append(new_samples)
  while buffer[0].t_ms < buffer[-1].t_ms - window_ms × 1.1:
      buffer.shift()
  seq = buffer[-1].t_ms
  charts.forEach(c => c.setData(...))
```

**窗口切换：** 切到更长窗口 → 立刻拉一次 `n = window × 30` 填满；切到更短窗口 → 不拉，只修剪 buffer。

**暂停按钮：** 仅暂停 1Hz 轮询和 redraw，buffer 不丢；恢复时拉 35 个补隙。

## 6. 前端架构

### 6.1 文件结构

```
data/
  index.html                ← 修改: nav 加"设置"按钮
  panel_settings.htm        ← 新增: 三 tab 容器 + 业务逻辑
  style.css                 ← 修改: tab/徽章/滑块/canvas 容器样式
  lib/
    uplot.min.js            ← 新增: 曲线库 (~40KB)
    uplot.min.css           ← 新增: 曲线库样式 (~3KB)
```

**不在 settings 内部再嵌 iframe**：用 `<div>` 显隐切换。

### 6.2 顶层结构

```
┌────────────────────────────────────────────────────────────┐
│ [机械] [PID] [系统]               ● 未保存改动 [保存] [↺]    │  ← sticky 顶条
├────────────────────────────────────────────────────────────┤
│   <tab 内容区>                                                │
└────────────────────────────────────────────────────────────┘
```

顶条三件套：
- **dirty 徽章** `● 未保存改动` —— 本地 baseline 对比 + GET /api/config 兜底校验
- **[保存到设备]** —— POST `/api/config/save`，成功后徽章消失
- **[重置为已保存]** —— POST `/api/config/revert` + GET `/api/config` 刷新表单

### 6.3 机械 tab

```
板半径 r_plate (mm)      [   50.0 ] (10–200)
舵机臂长 r_arm (mm)      [   10.0 ] (1–50)
连杆长 l_link (mm)       [   30.0 ] (5–100)
舵机中位 θ₀ (deg)        [   90.0 ] (60–120)

[进入校准模式]
```

数值控件 `<input type="number" step="0.1">`，旁显示合法范围。失焦或回车触发增量 POST `/api/config`。后端 clamp 后 GET 拉回写到表单。

**校准模式 UI**（点 [进入校准模式] 后展开）：

```
⚠ 控制循环已暂停。拖动滑块调整舵机角度，对齐板水平。

舵机 0 (S0)   [─────●────────] 88.2°  [输入框]
舵机 1 (S1)   [──────●───────] 91.7°  [输入框]
舵机 2 (S2)   [─────●────────] 90.4°  [输入框]

[全部归中位 (θ₀)]    [退出校准]
```

滑块范围 `[θ₀-30, θ₀+30]`（θ₀ 字段改变时滑块限位重算）。拖动 throttle 50ms 触发 `POST /api/servo/test`（hb: 2000）。前端 setInterval 1.5s 自动复发最后一次角度做 keep-alive。

### 6.4 PID tab

```
PID 参数:
        X 轴         Y 轴
  KP  [ 8.0  ]    [ 8.0  ]   (0–50)
  KI  [ 0.5  ]    [ 0.5  ]   (0–10)
  KD  [ 1.5  ]    [ 1.5  ]   (0–5)

  输出限幅 ±α (rad)  [ 0.15 ]  (0–0.5)
  D 滤波 α           [ 0.20 ]  (0–1)

  [复位积分 (I=0)]

曲线 [窗口: 2s|5s|15s|30s] [⏸ 暂停]:
  ① 球位置 (归一化 ±1)    <uPlot canvas>   ● x  ● y
  ② PID 输出 α (rad)      <uPlot canvas>   ● αX ● αY
  ③ 舵机角度 (°)          <uPlot canvas>   ● S0 ● S1 ● S2
```

**复位积分** 仅在 state == BALANCE 时启用（disabled + tooltip "需要 BALANCE 状态"）。状态从 `/api/status` 轮询拿。

**为什么用 uPlot 而非自造 vanilla canvas：** 自造要 ~150 行处理 HiDPI/网格/legend/缩放/tooltip，且容易遗漏边界情况。uPlot 40KB（gz ~15KB），三图共享一份；API 是 `new uPlot(opts, data, container)` + `chart.setData(newData)`，与我们的 buffer 模型完全对应。MIT 协议，零依赖，可直接 vendor in 到 `data/lib/`。LittleFS 分区 ~1.5MB，43KB 静态资源占 2.7%，无压力。

### 6.5 系统 tab

```
状态机阈值:
  出界判 fault 帧数         [ 15 ]  (1–60)
  无球判 NO_BALL 帧数       [ 25 ]  (1–60)
  无球时使用历史衰减系数    [ 0.85 ] (0–1)
  历史衰减最长帧数          [ 5 ]   (0–30)
  出界半径阈值 (norm)       [ 1.3 ] (1.0–2.0)
  恢复需稳定帧数            [ 5 ]   (1–30)

操作:
  [恢复出厂默认]   [重启设备]
  [导出 config.json]  [导入 config.json]
      (占位 — 等下载组件合并后启用)
```

### 6.6 dirty 状态追踪

```js
let baseline = {};         // GET /api/config 时填
let workingCopy = {};
let dirty = false;

function onFieldChange(path, newVal) {
    setNested(workingCopy, path, newVal);
    dirty = !deepEqual(workingCopy, baseline);
    updateDirtyBadge();
    debouncedPatch(path, newVal);  // 250ms 防抖发 POST /api/config
}

function onSaveClick() {
    fetch('/api/config/save', {method:'POST'})
        .then(r => r.json())
        .then(j => { if (j.ok) { baseline = structuredClone(workingCopy); dirty = false; updateDirtyBadge(); } });
}

function onRevertClick() {
    fetch('/api/config/revert', {method:'POST'})
        .then(() => fetch('/api/config'))
        .then(r => r.json())
        .then(cfg => { workingCopy = cfg; baseline = structuredClone(cfg); dirty = false; updateDirtyBadge(); fillForm(cfg); });
}
```

### 6.7 库选型摘要

**仅引入 uPlot**。其他可能想引入的都自造 / 用原生：

| 需求 | 决策 |
|---|---|
| 曲线 | **uPlot** —— 体积小、API 匹配、零依赖 |
| 深比较 `deepEqual` | 自造 ~5 行 —— lodash 全量 70KB，按需也 10KB，杀鸡用牛刀 |
| Debounce | 自造 ~3 行 |
| 数值输入 | 原生 `<input type=number>` |
| 状态管理 | 全局对象 —— Alpine/Vue 200KB+，3 tab 不需要 |

## 7. 测试策略

### 7.1 Native 单元测试

注：`pio test -e native` 当前因 g++ PATH 问题在本机跑不通（pre-existing，全分支同样，不阻塞 PR）。代码仍按可测写，工具链修好后能跑。

**runtime_config（PR 1）：**
- `test_rc_loads_defaults_when_missing`
- `test_rc_parses_well_formed`
- `test_rc_handles_corrupt_json`
- `test_rc_fills_missing_fields`
- `test_rc_clamps_out_of_range`
- `test_rc_save_then_load_roundtrip`
- `test_rc_revert_resets_runtime_to_saved`
- `test_rc_thread_safety_smoke`（std::thread × 1k 读写）

**trace（PR 2）：**
- `test_trace_push_increments_count`
- `test_trace_wraps_at_capacity`
- `test_trace_dump_n_returns_chronological`
- `test_trace_dump_n_clamps_to_count`

**state（PR 1 + PR 2）：**
- `test_state_warmup_renamed_from_calibrate`（PR 1：调用 `state_name(SystemState::WARMUP)` → 字符串 `"WARMUP"`；不再有 `CALIBRATE`）
- `test_state_transition_warmup_path`（PR 1：INIT → ball_found → WARMUP → ball_found → BALANCE 路径回归测）
- `test_state_calibration_self_loop`（PR 2：current=CALIBRATION 时 `state_transition` 不论 input 都返回 CALIBRATION）

**校准心跳超时（PR 2，集成测）：** 由于 `g_last_calib_heartbeat_ms` 住在 `src/web_api.cpp` 且依赖 `millis()`/`WebServer`，native 单元测试覆盖成本高。改在设备级集成测试里覆盖（见 §7.2 PR 2 第 7 条「拔网线 30s → 自动 exit」）。如需 native 覆盖，可把超时判定逻辑抽成纯函数 `should_exit_calibration(uint32_t now_ms, uint32_t last_hb_ms, uint32_t timeout_ms) → bool`，加 `test_calibration_heartbeat_timeout_pure`。**列为推荐，不在 PR 2 必做范围。**

### 7.2 设备级集成测试（手工，PR 验收前必跑）

**PR 1 验收清单：**
- [ ] 全新设备首启：未上传 `data/`，烧固件 → 启动成功 → 串口 "config: bootstrapped defaults" → web 设置页打开 → 系统 tab 全默认值
- [ ] 改 state 字段立即生效（让球在边界附近，`frames_out_of_bounds` 改 5 vs 改 30 入 FAULT 时机差异）
- [ ] 改值后顶部出"未保存" → 关闭浏览器 → 重连 → 改动仍在内存
- [ ] 点 [保存到设备] → 重启 → 改动持久化
- [ ] 点 [重置为已保存] → 表单 + 后端 runtime 都回 saved
- [ ] 手工把 `/config.json` 改坏 → 重启 → 启动成功 → 串口 "parse failed, backed up" → `.broken` 文件存在
- [ ] 点 [恢复出厂默认] → runtime 全回 baked-in → dirty 徽章亮

**PR 2 追加验收：**
- [ ] PID tab 打开 → 三图各画出一条线（球静止时近水平）
- [ ] 故意扰动球 → 三图同步显示扰动 → 30Hz 密度可见振荡
- [ ] 切窗口 2s → 15s → 30s → 切完瞬间数据填满
- [ ] 暂停 → 曲线定格 → 恢复 → 跳一下补齐
- [ ] PID 在 BALANCE 状态下点 [复位积分] → 球短暂偏移后回正
- [ ] 改 KP_X 立即生效（点小→响应慢，点大→开始振荡）
- [ ] 机械 tab → [进入校准] → 状态徽章变 CALIBRATION → 控制循环停 → 拖滑块 → 舵机响应 → 拔网线 30s → 自动 exit → 状态回 INIT
- [ ] 校准模式下 `POST /api/servo/test` angle 超 ±30° → 400 → 舵机不动
- [ ] 校准退出 → 控制循环重启 → PID 工作如常

### 7.3 浏览器端到端（手工）

- [ ] Chrome / Safari / Firefox 三端布局正常
- [ ] 移动浏览器 tab 可点、表单可填
- [ ] 同时两个浏览器开同一设备 → 一个改值 → 另一个 GET /api/config 能看到

## 8. 交付切片

### PR 1：地基 + 系统 tab

| # | 任务 | 文件 | 体积估 |
|---|---|---|---|
| P1.1 | 新模块 `lib/runtime_config/` | `runtime_config.{h,cpp}` | ~250 行 |
| P1.2 | `fs_manager` 加 `fs_read_string` / `fs_write_string` | `lib/fs_manager/` | ~30 行 |
| P1.3 | 全代码搜替可调宏 → `rc_get_snapshot().*` | `lib/control/`, `lib/state/`, `src/tasks.cpp` | ~50 行变更 |
| P1.4 | **state enum 重命名** `CALIBRATE` → `WARMUP`（全文件同步） | `lib/state/state.{h,cpp}`, `src/tasks.cpp`, `test/test_state/`, `README.md` | ~20 行变更 |
| P1.5 | `main.cpp` 调 `rc_init()` | `src/main.cpp` | +3 行 |
| P1.6 | API `/api/config`, `/save`, `/reset`, `/revert` | `src/web_api.cpp` | ~120 行 |
| P1.7 | `index.html` nav 加按钮 | `data/index.html` | +1 行 |
| P1.8 | `panel_settings.htm` 三 tab 骨架 + 系统 tab + dirty + 保存/重置 | `data/panel_settings.htm` | ~250 行 |
| P1.9 | `style.css` 加 tab/徽章/按钮样式 | `data/style.css` | ~50 行 |
| P1.10 | Native 单测：runtime_config + state(WARMUP 路径) | `test/native/test_runtime_config.cpp`, `test/test_state/` | ~220 行 |

**总估 diff：** ~970 行。

### PR 2：机械 tab + PID tab + 校准模式

| # | 任务 | 文件 | 体积估 |
|---|---|---|---|
| P2.1 | 新模块 `lib/trace/`（含 `static SemaphoreHandle_t trace_mtx`） | `trace.{h,cpp}` | ~100 行 |
| P2.2 | `state` 加 `CALIBRATION` enum + transition 旁路 | `lib/state/state.{h,cpp}` | ~20 行 |
| P2.3 | `tasks.cpp`：控制循环 CALIBRATION 分支 + `trace_push()` + 每帧检查心跳超时（读 `g_last_calib_heartbeat_ms`） | `src/tasks.cpp` | ~40 行 |
| P2.4 | API `/api/trace`, `/calibrate/{enter,exit}`, `/servo/test`, `/pid/reset_i`；在 `src/web_api.cpp` 定义 file-scope `unsigned long g_last_calib_heartbeat_ms`（非 `static`），`src/web_api.h` 加 `extern` 声明，`src/tasks.cpp` include 后读 | `src/web_api.cpp`, `src/web_api.h` | ~150 行 |
| P2.5 | uPlot 库 vendor in | `data/lib/uplot.min.{js,css}` | 43 KB 二进制 |
| P2.6 | `panel_settings.htm` 机械 tab 含校准 UI（含 CALIBRATION 状态下机械参数锁定逻辑） | `data/panel_settings.htm` | +200 行 |
| P2.7 | `panel_settings.htm` PID tab 含 9 字段 + 三图 + 窗口 + 暂停 + 复位积分 | `data/panel_settings.htm` | +250 行 |
| P2.8 | `style.css` 加滑块/徽章/曲线容器样式 | `data/style.css` | ~30 行 |
| P2.9 | Native 单测：trace + state(CALIBRATION 自循环) | `test/native/test_trace.cpp`, `test/test_state/` | ~170 行 |

**总估 diff：** ~960 行 + 43 KB 静态资源。

### 延迟项（独立后续 PR，**不在本次** 范围）

| # | 任务 | 触发条件 |
|---|---|---|
| FUT.1 | 接通 [导出 config.json] 下载按钮 | 文件下载组件分支合并后 |
| FUT.2 | 接通 [导入 config.json] 上传按钮 | 同上 + 复用 `data/upload.js` |

UI 按钮在 PR 1 就放出来但 disabled + tooltip "等待下载组件合并"。FUT.1/2 是 ~30 行的接通改动。

## 9. 风险与缓解

| 风险 | 缓解 |
|---|---|
| `rc_get_snapshot` 30Hz 锁开销超预期 → 控制周期抖动 | trace 配套测：单帧 control loop 时长记 → P95 上升 < 100µs；超阈值改 atomic-per-field 拆细锁 |
| uPlot 在弱设备浏览器（树莓派触摸屏）性能差 | 提供降级开关 URL `?simple=1` 切回 vanilla canvas（不在 PR 2 范围，backup plan） |
| 校准模式忘 exit / 心跳失效 → 舵机长期持电烫 | 5s 心跳超时硬下限 + Serial 告警日志（PR 2 范围） |
| OTA 后 `/config.json` 被 fs OTA 覆盖丢失用户改动 | bundle OTA 是"整个 littlefs 镜像覆盖"，用户保存的 config 在 OTA 后**会丢**。**已知限制，不本次解决**。FUT 项：未来加 OTA hook 把 `/config.json` 备份到 NVS 然后 OTA 后还原。Spec 文档同步加"OTA 前请导出配置"提示 |

## 10. 不变量摘要

1. **唯一真理源**：`runtime_config` 在内存中是权威。控制循环、状态机全部从它读。LittleFS 上 `/config.json` 只是上次保存的影像。
2. **三态视图**：启动后 `runtime == saved == defaults_from_fs`。用户改值后 `runtime != saved`（页面亮"未保存"）。点保存后 `runtime == saved` 写盘。
3. **config.h 仍有意义**：可调字段的"出厂默认值"以 `#define` 保留作为 baked-in fallback。GPIO/PWM/任务/OTA/FS 限额宏不动。
4. **线程安全**：`runtime_config` 字段以拷贝语义暴露（`get_snapshot()` 返回值类型 struct），避免控制循环跨锁持续访问。
5. **离线自包含**：所有 css/js 在 `panel_settings.htm` 内联 + 引用 `/style.css` + vendor 进 `/lib/uplot.*`。无外部 CDN，无字体引用。
