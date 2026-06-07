# 调参页 PR 2 — 机械 tab（含校准） + PID tab（含曲线）实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 PR 1 已建好的设置页骨架上填充机械 tab（4 字段 + 完整校准模式）和 PID tab（9 字段 + 三组实时曲线 + 窗口切换 + 暂停 + 复位积分），后端新增曲线 ring buffer、5 个 API 端点、CALIBRATION 状态。完成后用户能通过 Web 完整调参一个 ESP32-CAM 滚球平衡系统。

**Architecture:** 新 `lib/trace/` 模块用 30Hz 控制循环 push、1Hz Web 拉取的 ring buffer（900 样本 = 30s，36 字节/样本，~32 KB heap）。状态机加 `CALIBRATION` 自循环，由 `/api/calibrate/enter` 进入、`/api/calibrate/exit` 或心跳超时退出。心跳变量 `g_last_calib_heartbeat_ms` 是 `src/web_api.cpp` 的 file-scope 全局（**非 static**），`extern` 给 tasks.cpp 读。前端 uPlot 渲染三图（位置 / α / 舵机），1Hz 拉 `/api/trace?n=35` + 前端 buffer + 时间窗口修剪。

**Tech Stack:** ESP32 Arduino + FreeRTOS、ArduinoJson v7、Unity（native test）、uPlot v1.6.x（vendor 进 `data/lib/`）、Vanilla JS。

**Spec:** `docs/superpowers/specs/2026-06-07-tuning-page-design.md`（§4.3-4.5 状态机+API、§5 trace 管线、§6.3-6.4 前端、§8 PR 2 任务、§7 测试）

**Depends on:** PR 1 已合并 / 已在 feature/tuning 分支上完成。

---

## 文件结构

| 文件 | 操作 | 职责 |
|---|---|---|
| `lib/trace/trace.h` | 新增 | `trace_sample_t` + 公共接口（`trace_init` / `trace_push` / `trace_dump_recent`） |
| `lib/trace/trace.cpp` | 新增 | 900 样本 ring buffer + 模块私有 mutex + native stub |
| `lib/state/state.h` | 修改 | enum 加 `CALIBRATION` |
| `lib/state/state.cpp` | 修改 | `state_name` 加 `"CALIBRATION"` + `state_transition` 加顶部旁路 |
| `lib/control/control.{h,cpp}` | 修改 | PID 类加 `reset_i_only()` 方法 |
| `src/tasks.cpp` | 修改 | 控制循环：CALIBRATION 分支 + `trace_push` + 每帧检查心跳超时 |
| `src/web_api.h` | 修改 | `extern unsigned long g_last_calib_heartbeat_ms;` |
| `src/web_api.cpp` | 修改 | 定义 file-scope `g_last_calib_heartbeat_ms`（非 static） + 5 新端点 |
| `test/native/test_trace.cpp` | 新增 | trace 模块单测 |
| `test/native/test_state_calibration.cpp` | 新增 | CALIBRATION 自循环单测 |
| `data/lib/uPlot.iife.min.js` | 新增 | uPlot v1.6.x JS bundle |
| `data/lib/uPlot.min.css` | 新增 | uPlot styles |
| `data/panel_settings.htm` | 修改 | 替换 PR 1 占位 → 机械 tab + PID tab 完整 |
| `data/style.css` | 修改 | 校准滑块、CALIBRATION 徽章、uPlot 容器样式 |

---

### Task 1: 创建 lib/trace/ 模块

**Files:**
- Create: `lib/trace/trace.h`
- Create: `lib/trace/trace.cpp`

- [ ] **Step 1: 写 `trace.h`**

```cpp
#pragma once
#include <stdint.h>
#include <stddef.h>

struct trace_sample_t {
    uint32_t t_ms;
    uint8_t  state;
    float    x_norm, y_norm;
    float    alpha_x, alpha_y;
    float    s0_deg, s1_deg, s2_deg;
};

// 启动调用（main.cpp setup 里）
void trace_init();

// 控制循环里调，30Hz
void trace_push(const trace_sample_t& s);

// API handler 里调；最多 n 个最近样本按时间正序拷到 out；返回实际拷贝数
size_t trace_dump_recent(uint32_t n, trace_sample_t out[]);
```

- [ ] **Step 2: 写 `trace.cpp`（含 native stub）**

```cpp
#include "trace.h"
#include <string.h>

#ifdef PIO_UNIT_TESTING
  #include <mutex>
  static std::mutex mtx;
  #define LOCK std::lock_guard<std::mutex> _l(mtx)
#else
  #include <freertos/FreeRTOS.h>
  #include <freertos/semphr.h>
  static SemaphoreHandle_t mtx = nullptr;
  struct ScopedLock { ScopedLock(){ if (mtx) xSemaphoreTake(mtx, portMAX_DELAY); } ~ScopedLock(){ if (mtx) xSemaphoreGive(mtx); } };
  #define LOCK ScopedLock _l
#endif

static constexpr size_t TRACE_CAP = 900;
static trace_sample_t ring[TRACE_CAP];
static uint32_t head = 0;       // 下一个写入下标
static uint32_t total = 0;      // 累计写入数（单调）

void trace_init() {
#ifndef PIO_UNIT_TESTING
    if (!mtx) mtx = xSemaphoreCreateMutex();
#endif
    LOCK; head = 0; total = 0;
    memset(ring, 0, sizeof(ring));
}

void trace_push(const trace_sample_t& s) {
    LOCK;
    ring[head] = s;
    head = (head + 1) % TRACE_CAP;
    total++;
}

size_t trace_dump_recent(uint32_t n, trace_sample_t out[]) {
    LOCK;
    if (n > total) n = total;
    if (n > TRACE_CAP) n = TRACE_CAP;
    // 起点 = head - n（环形）
    uint32_t start = (head + TRACE_CAP - n) % TRACE_CAP;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = ring[(start + i) % TRACE_CAP];
    }
    return n;
}
```

- [ ] **Step 3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add lib/trace/
git commit -m "feat(trace): add ring buffer module (900 samples, module-private mutex)"
```

---

### Task 2: trace 模块单元测试

**Files:**
- Create: `test/native/test_trace.cpp`

- [ ] **Step 1: 写测试**

```cpp
#include <unity.h>
#include "trace.h"

void setUp() { trace_init(); }
void tearDown() {}

trace_sample_t mk(uint32_t t, float x) {
    return {t, 0, x, 0, 0, 0, 0, 0, 0};
}

void test_push_then_dump_returns_chronological() {
    for (uint32_t i = 0; i < 5; i++) trace_push(mk(i*100, i));
    trace_sample_t out[5];
    size_t n = trace_dump_recent(5, out);
    TEST_ASSERT_EQUAL_UINT(5, n);
    TEST_ASSERT_EQUAL_UINT32(0, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(400, out[4].t_ms);
}

void test_wraps_at_capacity() {
    // push 1000 个（cap=900），最近 900 应是 t=100..999
    for (uint32_t i = 0; i < 1000; i++) trace_push(mk(i, i));
    trace_sample_t out[900];
    size_t n = trace_dump_recent(900, out);
    TEST_ASSERT_EQUAL_UINT(900, n);
    TEST_ASSERT_EQUAL_UINT32(100, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(999, out[899].t_ms);
}

void test_dump_n_clamps_to_total() {
    trace_push(mk(5, 1));
    trace_push(mk(10, 2));
    trace_sample_t out[100];
    size_t n = trace_dump_recent(100, out);
    TEST_ASSERT_EQUAL_UINT(2, n);
    TEST_ASSERT_EQUAL_UINT32(5, out[0].t_ms);
    TEST_ASSERT_EQUAL_UINT32(10, out[1].t_ms);
}

void test_dump_zero_returns_zero() {
    trace_sample_t out[1];
    TEST_ASSERT_EQUAL_UINT(0, trace_dump_recent(5, out));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_push_then_dump_returns_chronological);
    RUN_TEST(test_wraps_at_capacity);
    RUN_TEST(test_dump_n_clamps_to_total);
    RUN_TEST(test_dump_zero_returns_zero);
    return UNITY_END();
}
```

- [ ] **Step 2: 跑测试（如 native 可跑）**

Run: `pio test -e native -f test_trace`
Expected: 4 tests pass。如 native broken（记忆 `project-native-test-broken`），仅编译验证。

- [ ] **Step 3: 提交**

```bash
git add test/native/test_trace.cpp
git commit -m "test(trace): cover push/dump/wrap/clamp behavior"
```

---

### Task 3: state 加 CALIBRATION

**Files:**
- Modify: `lib/state/state.h`
- Modify: `lib/state/state.cpp`

- [ ] **Step 1: 改 `state.h` enum**

```cpp
enum class SystemState {
    INIT,
    WARMUP,
    BALANCE,
    FAULT,
    NO_BALL,
    CALIBRATION,   // 新增 — 手动校准模式
};
```

- [ ] **Step 2: 改 `state.cpp` 的 `state_name` 和 `state_transition`**

```cpp
const char* state_name(SystemState s) {
    switch (s) {
        case SystemState::INIT: return "INIT";
        case SystemState::WARMUP: return "WARMUP";
        case SystemState::BALANCE: return "BALANCE";
        case SystemState::FAULT: return "FAULT";
        case SystemState::NO_BALL: return "NO_BALL";
        case SystemState::CALIBRATION: return "CALIBRATION";   // 新增
    }
    return "?";
}

SystemState state_transition(SystemState current, const StateInput& in, const config_t& cfg) {
    // === 新增：CALIBRATION 是吸收态，只能由外部 API 退出 ===
    if (current == SystemState::CALIBRATION) return SystemState::CALIBRATION;

    // ... 原有 switch 不变（用 WARMUP 取代历史的 CALIBRATE）
    switch (current) { ... }
}
```

注：`state_transition` 的签名在 PR 1 Task 9 已改为接受 `const config_t&`。

- [ ] **Step 3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add lib/state/
git commit -m "feat(state): add CALIBRATION enum (self-loop, exit only via API)"
```

---

### Task 4: state CALIBRATION 单测

**Files:**
- Create: `test/native/test_state_calibration.cpp`

- [ ] **Step 1: 写测试**

```cpp
#include <unity.h>
#include "state.h"
#include "runtime_config.h"

void test_calibration_is_absorbing_state() {
    // 不管 input 是什么，CALIBRATION → CALIBRATION
    config_t cfg{};
    cfg.state.frames_no_ball = 5;
    cfg.state.frames_out_of_bounds = 5;
    cfg.state.fault_radius_norm = 1.3;
    cfg.state.frames_recover = 3;

    StateInput in_no_ball = {false, true, 100, 0};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_no_ball, cfg) == SystemState::CALIBRATION);

    StateInput in_out_of_bounds = {true, false, 0, 100};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_out_of_bounds, cfg) == SystemState::CALIBRATION);

    StateInput in_good = {true, true, 0, 0};
    TEST_ASSERT(state_transition(SystemState::CALIBRATION, in_good, cfg) == SystemState::CALIBRATION);
}

void test_state_name_includes_calibration() {
    TEST_ASSERT_EQUAL_STRING("CALIBRATION", state_name(SystemState::CALIBRATION));
    TEST_ASSERT_EQUAL_STRING("WARMUP", state_name(SystemState::WARMUP));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_calibration_is_absorbing_state);
    RUN_TEST(test_state_name_includes_calibration);
    return UNITY_END();
}
```

- [ ] **Step 2: 跑测试（如 native 可跑）**

Run: `pio test -e native -f test_state_calibration`
Expected: 2 tests pass。

- [ ] **Step 3: 提交**

```bash
git add test/native/test_state_calibration.cpp
git commit -m "test(state): CALIBRATION self-loop + state_name"
```

---

### Task 5: PID 类加 reset_i_only

**Files:**
- Modify: `lib/control/control.h`
- Modify: `lib/control/control.cpp`

- [ ] **Step 1: 加方法声明 + 实现**

```cpp
// control.h
class PID {
public:
    // ... existing
    void reset_i_only();   // 清零积分，保留上次 D 状态
};

// control.cpp
void PID::reset_i_only() {
    integral_ = 0.0;
    // 注意：last_err_ / last_d_ 保留（避免下一帧微分冲击）
}
```

如果当前 PID 类成员命名不同，按实际改。

- [ ] **Step 2: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 3: 提交**

```bash
git add lib/control/
git commit -m "feat(pid): add reset_i_only (zero integral, keep derivative state)"
```

---

### Task 6: web_api 加 g_last_calib_heartbeat_ms 与 5 个新端点

**Files:**
- Modify: `src/web_api.h`
- Modify: `src/web_api.cpp`

- [ ] **Step 1: 在 `web_api.h` 末尾加 extern 声明**

```cpp
// === 校准心跳（tasks.cpp 读取以判定超时）===
// 定义在 web_api.cpp（file-scope，非 static — static 会限内部链接）
extern unsigned long g_last_calib_heartbeat_ms;
extern unsigned long g_last_calib_hb_value_ms;   // 客户端最近发的 hb 值
```

- [ ] **Step 2: 在 `web_api.cpp` 顶部定义**

```cpp
#include "trace.h"

// === 校准心跳 ===
unsigned long g_last_calib_heartbeat_ms = 0;    // 上次 servo/test 调用时刻
unsigned long g_last_calib_hb_value_ms = 2000;  // 客户端要求的心跳间隔（默认 2s）
```

- [ ] **Step 3: 加 `/api/trace` handler**

```cpp
static void handle_api_trace(WebServer& server) {
    uint32_t n = 60;  // 默认 2s
    if (server.hasArg("n")) {
        long v = server.arg("n").toInt();
        if (v < 1) v = 1;
        if (v > 900) v = 900;
        n = (uint32_t)v;
    }
    static trace_sample_t buf[900];
    size_t got = trace_dump_recent(n, buf);

    JsonDocument doc;
    doc["now_ms"] = millis();
    JsonArray arr = doc["samples"].to<JsonArray>();
    for (size_t i = 0; i < got; i++) {
        JsonArray row = arr.add<JsonArray>();
        row.add(buf[i].t_ms);
        row.add(buf[i].state);
        row.add(buf[i].x_norm);
        row.add(buf[i].y_norm);
        row.add(buf[i].alpha_x);
        row.add(buf[i].alpha_y);
        row.add(buf[i].s0_deg);
        row.add(buf[i].s1_deg);
        row.add(buf[i].s2_deg);
    }
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
}
```

注意：900 × 36 bytes = 32 KB static buf；如担心栈，放 file-scope `static`。

- [ ] **Step 4: 加 calibrate / servo_test / pid_reset_i handler**

```cpp
extern volatile SystemState g_state;   // 假定 state.h 已暴露

static void handle_api_calibrate_enter(WebServer& server) {
    if (g_state == SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"already in CALIBRATION\"}");
        return;
    }
    g_state = SystemState::CALIBRATION;
    g_last_calib_heartbeat_ms = millis();
    Serial.println("[calib] enter CALIBRATION");
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_calibrate_exit(WebServer& server) {
    if (g_state != SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in CALIBRATION\"}");
        return;
    }
    g_state = SystemState::INIT;
    Serial.println("[calib] exit CALIBRATION");
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_servo_test(WebServer& server) {
    if (g_state != SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in CALIBRATION\"}");
        return;
    }
    String body = server.arg("plain");
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad json\"}");
        return;
    }
    JsonArray angles = doc["angles"].as<JsonArray>();
    if (angles.size() != 3) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"angles must be 3\"}");
        return;
    }
    config_t cfg = rc_get_snapshot();
    double theta0 = cfg.geom.theta0_deg;
    double lo = theta0 - 30, hi = theta0 + 30;
    double a[3];
    for (int i = 0; i < 3; i++) {
        a[i] = angles[i];
        if (a[i] < lo || a[i] > hi) {
            char err[128];
            snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"angle[%d]=%.1f out of [%.1f,%.1f]\"}",
                     i, a[i], lo, hi);
            server.send(400, "application/json", err);
            return;
        }
    }
    servo_driver_set_angles(a);
    g_last_calib_heartbeat_ms = millis();
    // 记下客户端要求的心跳间隔（用于动态 timeout）
    if (doc["hb"].is<unsigned long>()) {
        unsigned long hb = doc["hb"];
        if (hb >= 100 && hb <= 60000) g_last_calib_hb_value_ms = hb;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_pid_reset_i(WebServer& server) {
    if (g_state != SystemState::BALANCE) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in BALANCE\"}");
        return;
    }
    pid_reset_i_request();   // 见 Task 7 — tasks.cpp 提供 flag
    server.send(200, "application/json", "{\"ok\":true}");
}
```

- [ ] **Step 5: 在 `web_api_register` 末尾注册**

```cpp
server.on("/api/trace",            HTTP_GET,  [&server](){ handle_api_trace(server); });
server.on("/api/calibrate/enter",  HTTP_POST, [&server](){ handle_api_calibrate_enter(server); });
server.on("/api/calibrate/exit",   HTTP_POST, [&server](){ handle_api_calibrate_exit(server); });
server.on("/api/servo/test",       HTTP_POST, [&server](){ handle_api_servo_test(server); });
server.on("/api/pid/reset_i",      HTTP_POST, [&server](){ handle_api_pid_reset_i(server); });
```

- [ ] **Step 6: 加 include**

```cpp
#include "trace.h"
#include "state.h"
#include "runtime_config.h"
#include "servo_driver.h"
```

- [ ] **Step 7: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。除 `pid_reset_i_request` 暂未实现 → 链接错；可暂用空 stub `static void pid_reset_i_request() {}` 占位，Task 7 时再实现。

- [ ] **Step 8: 提交**

```bash
git add src/web_api.h src/web_api.cpp
git commit -m "feat(api): trace/calibrate/servo/pid endpoints + g_last_calib_heartbeat_ms"
```

---

### Task 7: tasks.cpp 接入 trace + CALIBRATION + 心跳超时 + reset_i flag

**Files:**
- Modify: `src/tasks.cpp`

- [ ] **Step 1: 加 includes + flags**

```cpp
#include "trace.h"
#include "web_api.h"   // for g_last_calib_heartbeat_ms

static volatile bool g_reset_i_pending = false;
void pid_reset_i_request() { g_reset_i_pending = true; }   // 给 web_api.cpp 调
```

把空 stub 删掉。

- [ ] **Step 2: 改 `task_control_entry`**

把每帧主循环改成（伪代码 diff）：

```cpp
while (true) {
    if (xSemaphoreTake(sem_frame_ready, portMAX_DELAY) != pdTRUE) continue;

    config_t cfg = rc_get_snapshot();
    // 热更 PID 参数
    pid_x.set_gains(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x);
    pid_y.set_gains(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y);
    pid_x.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);
    pid_y.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);

    // === 新增：CALIBRATION 心跳超时检查（spec §4.4: timeout = max(hb*2, 5000)） ===
    SystemState cur = g_state;   // 抓一次
    if (cur == SystemState::CALIBRATION) {
        unsigned long timeout = g_last_calib_hb_value_ms * 2;
        if (timeout < 5000) timeout = 5000;   // spec 硬下限
        if (millis() - g_last_calib_heartbeat_ms > timeout) {
            g_state = SystemState::INIT;
            Serial.printf("[calib] heartbeat timeout (%lu ms), auto-exit\n", timeout);
            cur = SystemState::INIT;
        }
    }

    // === 新增：reset_i flag ===
    if (g_reset_i_pending) {
        pid_x.reset_i_only();
        pid_y.reset_i_only();
        g_reset_i_pending = false;
    }

    int w, h;
    const uint16_t* buf = camera_get_latest(&w, &h);

    BallPos pos;
    bool found = false;

    // === 新增：CALIBRATION 分支 — 不跑 vision/PID/servo（servo 由 /api/servo/test 直接写） ===
    if (cur != SystemState::CALIBRATION) {
        found = vision_find_ball(buf, w, h, &pos);
        // ... 原有逻辑：no_ball_frames / decay / 出界判定 / state_transition / PID / servo
    }

    // === 改：snapshot 用 cur 而非 state ===
    StateSnapshot snap = {};
    snap.state = cur;
    snap.x_norm = pos_use.x_norm;   // 若 CALIBRATION，pos_use 不变（上轮值）
    snap.y_norm = pos_use.y_norm;
    snap.alpha_x = ax;
    snap.alpha_y = ay;
    snap.angles_deg[0] = angles[0];
    snap.angles_deg[1] = angles[1];
    snap.angles_deg[2] = angles[2];
    snap.timestamp_ms = millis();
    snapshot_set(snap);

    // === 新增：trace_push ===
    if (cur != SystemState::INIT) {
        trace_sample_t ts = {
            snap.timestamp_ms,
            (uint8_t)snap.state,
            (float)snap.x_norm, (float)snap.y_norm,
            (float)snap.alpha_x, (float)snap.alpha_y,
            (float)snap.angles_deg[0], (float)snap.angles_deg[1], (float)snap.angles_deg[2]
        };
        trace_push(ts);
    }
}
```

注：当前 `task_control_entry` 在最上面定义局部 `SystemState state` 变量。新版必须：
- **删除局部 `state` 声明**（PR 1 已把 `g_state` 改为全局 `volatile`，避免双源 truth）
- 每帧循环顶部 `SystemState cur = g_state;` 拷一份用
- `state_transition` 返回值写回 `g_state`（不是局部）
- 把原本读 `state` 的所有点（snapshot 写入、CALIBRATION 分支）改成读 `cur`

同样，`pos_use` / `ax` / `ay` / `angles[3]` 在原代码中是 BALANCE 分支内的局部声明 —— 因为 trace_push 需要在所有分支用，**必须把这些声明上提到函数顶层**，并在 BALANCE 之外的分支也给默认值（例如 angles 初始为 `{cfg.geom.theta0_deg, ...}`，ax/ay 为 0，pos_use 为 last_pos）。

- [ ] **Step 3: trace_init 加到 main.cpp setup**

修改 `src/main.cpp`：

```cpp
#include "trace.h"
// ... 在 fs_mount + rc_init 之后
trace_init();
```

- [ ] **Step 4: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 5: 提交**

```bash
git add src/tasks.cpp src/main.cpp
git commit -m "feat(tasks): trace_push + CALIBRATION branch + heartbeat timeout + reset_i pending flag"
```

---

### Task 8: vendor uPlot 到 data/lib/

**Files:**
- Create: `data/lib/uPlot.iife.min.js`
- Create: `data/lib/uPlot.min.css`

- [ ] **Step 1: 下载 uPlot v1.6.x release**

```bash
mkdir -p data/lib
curl -L -o data/lib/uPlot.iife.min.js https://cdn.jsdelivr.net/npm/uplot@1.6.30/dist/uPlot.iife.min.js
curl -L -o data/lib/uPlot.min.css      https://cdn.jsdelivr.net/npm/uplot@1.6.30/dist/uPlot.min.css
```

如外部网络访问失败，从 https://github.com/leeoniya/uPlot/releases 手动下载等价文件。

- [ ] **Step 2: 验证文件大小**

```bash
ls -la data/lib/
```

Expected: `uPlot.iife.min.js` 约 40–50 KB；`uPlot.min.css` 约 2–4 KB。

- [ ] **Step 3: 提交**

```bash
git add data/lib/
git commit -m "feat(deps): vendor uPlot v1.6.30 for PID trace charts"
```

---

### Task 9: panel_settings.htm 机械 tab（4 字段 + 校准模式）

**Files:**
- Modify: `data/panel_settings.htm`

- [ ] **Step 1: 替换机械 tab 占位为完整实现**

把 `<div class="tab-pane" data-pane="mech">` 内的占位 `<p>` 替换为：

```html
<table class="cfg-table" id="mech-table">
    <tr><th>板半径 r_plate (mm)</th>
        <td><input type="number" step="0.1" data-path="geom.r_plate_mm"></td>
        <td class="range">(10–200)</td></tr>
    <tr><th>舵机臂长 r_arm (mm)</th>
        <td><input type="number" step="0.1" data-path="geom.r_arm_mm"></td>
        <td class="range">(1–50)</td></tr>
    <tr><th>连杆长 l_link (mm)</th>
        <td><input type="number" step="0.1" data-path="geom.l_link_mm"></td>
        <td class="range">(5–100)</td></tr>
    <tr><th>舵机中位 θ₀ (deg)</th>
        <td><input type="number" step="0.1" data-path="geom.theta0_deg"></td>
        <td class="range">(60–120)</td></tr>
</table>

<div class="action-row">
    <button id="btn-calib-enter" class="btn">进入校准模式</button>
</div>

<!-- 校准模式 UI，进入后显示 -->
<div id="calib-ui" class="calib-ui hidden">
    <h3>校准模式 <span id="calib-badge" class="badge badge-warn">CALIBRATION</span></h3>
    <p class="warn">⚠ 控制循环已暂停。拖动滑块调整舵机角度，对齐板水平。</p>

    <div class="calib-servo">
        <label>舵机 0 (S0)</label>
        <input type="range" id="calib-s0" step="0.1">
        <input type="number" id="calib-s0-num" step="0.1" style="width:80px">
        <span id="calib-s0-disp">--°</span>
    </div>
    <div class="calib-servo">
        <label>舵机 1 (S1)</label>
        <input type="range" id="calib-s1" step="0.1">
        <input type="number" id="calib-s1-num" step="0.1" style="width:80px">
        <span id="calib-s1-disp">--°</span>
    </div>
    <div class="calib-servo">
        <label>舵机 2 (S2)</label>
        <input type="range" id="calib-s2" step="0.1">
        <input type="number" id="calib-s2-num" step="0.1" style="width:80px">
        <span id="calib-s2-disp">--°</span>
    </div>

    <div class="action-row">
        <button id="btn-calib-center" class="btn">全部归中位 (θ₀)</button>
        <button id="btn-calib-exit"   class="btn btn-danger">退出校准</button>
    </div>
</div>
```

- [ ] **Step 2: 在 script 块底部加机械 tab + 校准逻辑**

```js
// === 机械 tab + 校准模式 ===
let calibKeepAlive = null;
let lastCalibAngles = null;

function setMechFieldsDisabled(disabled) {
    $$('#mech-table input').forEach(el => { el.disabled = disabled; el.title = disabled ? '退出校准后可编辑' : ''; });
}

function updateSliderRanges() {
    const theta0 = workingCopy && workingCopy.geom && workingCopy.geom.theta0_deg;
    if (theta0 === undefined) return;
    const lo = theta0 - 30, hi = theta0 + 30, mid = theta0;
    ['s0','s1','s2'].forEach(k => {
        const r = $('#calib-'+k);
        const n = $('#calib-'+k+'-num');
        r.min = lo; r.max = hi; r.value = mid;
        n.min = lo; n.max = hi; n.value = mid;
        $('#calib-'+k+'-disp').textContent = mid.toFixed(1) + '°';
    });
}

function sendServoTest() {
    const angles = ['s0','s1','s2'].map(k => parseFloat($('#calib-'+k).value));
    lastCalibAngles = angles;
    fetch('/api/servo/test', {
        method:'POST',
        headers:{'Content-Type':'application/json'},
        body: JSON.stringify({angles, hb: 2000})
    });
}

let servoThrottle = null;
function throttledServoTest() {
    if (servoThrottle) return;
    servoThrottle = setTimeout(() => { servoThrottle = null; sendServoTest(); }, 50);
}

function bindCalibSlider(k) {
    const r = $('#calib-'+k);
    const n = $('#calib-'+k+'-num');
    const d = $('#calib-'+k+'-disp');
    r.oninput = () => { n.value = r.value; d.textContent = parseFloat(r.value).toFixed(1)+'°'; throttledServoTest(); };
    n.onchange = () => { r.value = n.value; d.textContent = parseFloat(n.value).toFixed(1)+'°'; throttledServoTest(); };
}
bindCalibSlider('s0'); bindCalibSlider('s1'); bindCalibSlider('s2');

$('#btn-calib-enter').onclick = () => {
    fetch('/api/calibrate/enter', {method:'POST'}).then(r => r.json()).then(j => {
        if (!j.ok) { alert('校准失败：' + j.error); return; }
        updateSliderRanges();
        $('#calib-ui').classList.remove('hidden');
        $('#btn-calib-enter').disabled = true;
        setMechFieldsDisabled(true);
        // 起手发一次（中位）
        sendServoTest();
        // 1.5s keep-alive
        calibKeepAlive = setInterval(() => { if (lastCalibAngles) sendServoTest(); }, 1500);
    });
};
$('#btn-calib-exit').onclick = () => {
    fetch('/api/calibrate/exit', {method:'POST'}).then(() => {
        $('#calib-ui').classList.add('hidden');
        $('#btn-calib-enter').disabled = false;
        setMechFieldsDisabled(false);
        clearInterval(calibKeepAlive); calibKeepAlive = null;
        lastCalibAngles = null;
    });
};
$('#btn-calib-center').onclick = () => {
    const theta0 = workingCopy.geom.theta0_deg;
    ['s0','s1','s2'].forEach(k => {
        $('#calib-'+k).value = theta0;
        $('#calib-'+k+'-num').value = theta0;
        $('#calib-'+k+'-disp').textContent = theta0.toFixed(1)+'°';
    });
    sendServoTest();
};
```

- [ ] **Step 3: 烧 fs + 浏览器测试**

```bash
pio run -e esp32cam -t uploadfs
```

打开 /设置 → 机械 tab 显示 4 字段 → [进入校准模式] → 状态变 CALIBRATION → 拖滑块 → 串口看到 servo_test 调用 → 退出。

- [ ] **Step 4: 提交**

```bash
git add data/panel_settings.htm
git commit -m "feat(web): mechanical tab with 4 GEOM fields + full calibration mode UI"
```

---

### Task 10: panel_settings.htm PID tab（9 字段 + 三 uPlot 图 + 暂停 + 窗口切换 + 复位积分）

**Files:**
- Modify: `data/panel_settings.htm`

- [ ] **Step 1: 顶部加 uPlot 资源**

在 `<link rel="stylesheet" href="/style.css">` 后加：

```html
<link rel="stylesheet" href="/lib/uPlot.min.css">
<script src="/lib/uPlot.iife.min.js"></script>
```

- [ ] **Step 2: 替换 PID tab 占位**

```html
<h3>PID 参数</h3>
<table class="cfg-table">
    <tr><th></th><th>X 轴</th><th>Y 轴</th><th></th></tr>
    <tr><th>KP</th>
        <td><input type="number" step="0.1" data-path="ctrl.kp_x"></td>
        <td><input type="number" step="0.1" data-path="ctrl.kp_y"></td>
        <td class="range">(0–50)</td></tr>
    <tr><th>KI</th>
        <td><input type="number" step="0.01" data-path="ctrl.ki_x"></td>
        <td><input type="number" step="0.01" data-path="ctrl.ki_y"></td>
        <td class="range">(0–10)</td></tr>
    <tr><th>KD</th>
        <td><input type="number" step="0.01" data-path="ctrl.kd_x"></td>
        <td><input type="number" step="0.01" data-path="ctrl.kd_y"></td>
        <td class="range">(0–5)</td></tr>
    <tr><th>输出限幅 ±α (rad)</th>
        <td colspan="2">
            <input type="number" step="0.01" data-path="ctrl.out_min_rad" style="width:80px"> ~
            <input type="number" step="0.01" data-path="ctrl.out_max_rad" style="width:80px">
        </td>
        <td class="range">(-0.5–0.5)</td></tr>
    <tr><th>D 滤波 α</th>
        <td colspan="2"><input type="number" step="0.01" data-path="ctrl.deriv_lpf_alpha"></td>
        <td class="range">(0–1)</td></tr>
</table>

<div class="action-row">
    <button id="btn-pid-reset-i" class="btn" disabled title="仅 BALANCE 时可用">复位积分 (I=0)</button>
</div>

<h3>曲线
    <select id="trace-window">
        <option value="2">2s</option>
        <option value="5" selected>5s</option>
        <option value="15">15s</option>
        <option value="30">30s</option>
    </select>
    <button id="btn-trace-pause" class="btn">⏸ 暂停</button>
</h3>

<div class="chart-block">
    <div class="chart-title">球位置 (归一化 ±1)</div>
    <div id="chart-pos"></div>
</div>
<div class="chart-block">
    <div class="chart-title">PID 输出 α (rad)</div>
    <div id="chart-alpha"></div>
</div>
<div class="chart-block">
    <div class="chart-title">舵机角度 (°)</div>
    <div id="chart-servo"></div>
</div>
```

- [ ] **Step 3: script 加 PID tab + uPlot 逻辑**

```js
// === PID 曲线 ===
const traceBuf = [];      // [{t, x, y, ax, ay, s0, s1, s2}, ...]
let lastSeq = 0;
let tracePaused = false;
let traceWindowSec = 5;
let tracePullTimer = null;
let charts = { pos: null, alpha: null, servo: null };

function makeChart(elId, fields, colors, yRange) {
    const opts = {
        width: $('#'+elId).clientWidth || 600,
        height: 130,
        scales: { x: { time: false }, y: yRange ? { auto: false, range: yRange } : { auto: true } },
        series: [
            { label: 't (ms)' },
            ...fields.map((f, i) => ({ label: f, stroke: colors[i], width: 1.5 }))
        ],
        axes: [
            { space: 60 },
            { space: 30 }
        ],
        cursor: { show: false }
    };
    return new uPlot(opts, [[],...fields.map(()=>[])], $('#'+elId));
}

function initCharts() {
    if (charts.pos) return;
    // yRange 注：α 限幅按 spec 可达 ±0.5，position 归一化通常 ±1（超界 ~1.3 入 FAULT），舵机用 auto
    charts.pos   = makeChart('chart-pos',   ['x','y'],         ['#16a085','#27ae60'], [-1.5,1.5]);
    charts.alpha = makeChart('chart-alpha', ['αX','αY'],       ['#3498db','#2c3e50'], [-0.55,0.55]);
    charts.servo = makeChart('chart-servo', ['S0','S1','S2'],  ['#e74c3c','#f39c12','#9b59b6'], null);
}

function pruneBuf() {
    if (!traceBuf.length) return;
    const cutoff = traceBuf[traceBuf.length-1].t - traceWindowSec * 1000 * 1.1;
    while (traceBuf.length && traceBuf[0].t < cutoff) traceBuf.shift();
}

function redrawCharts() {
    if (!traceBuf.length) return;
    const ts = traceBuf.map(s => s.t);
    charts.pos.setData([ts, traceBuf.map(s=>s.x), traceBuf.map(s=>s.y)]);
    charts.alpha.setData([ts, traceBuf.map(s=>s.ax), traceBuf.map(s=>s.ay)]);
    charts.servo.setData([ts, traceBuf.map(s=>s.s0), traceBuf.map(s=>s.s1), traceBuf.map(s=>s.s2)]);
}

function fetchTrace(n) {
    return fetch('/api/trace?n=' + n).then(r => r.json()).then(j => {
        const fresh = j.samples.filter(row => row[0] > lastSeq);
        fresh.forEach(row => {
            traceBuf.push({ t: row[0], state: row[1], x: row[2], y: row[3], ax: row[4], ay: row[5], s0: row[6], s1: row[7], s2: row[8] });
        });
        if (fresh.length) lastSeq = fresh[fresh.length-1].t;
        pruneBuf();
        redrawCharts();
    });
}

function startTracePolling() {
    initCharts();
    // 初始填满
    fetchTrace(traceWindowSec * 30);
    if (tracePullTimer) clearInterval(tracePullTimer);
    tracePullTimer = setInterval(() => {
        if (!tracePaused) fetchTrace(35);
    }, 1000);
}

function stopTracePolling() {
    if (tracePullTimer) { clearInterval(tracePullTimer); tracePullTimer = null; }
}

// 切到 PID tab 时启动；离开时停止
$$('.tab-btn').forEach(btn => {
    btn.addEventListener('click', () => {
        if (btn.dataset.tab === 'pid') startTracePolling();
        else stopTracePolling();
    });
});

$('#trace-window').onchange = () => {
    traceWindowSec = parseFloat($('#trace-window').value);
    if (!tracePaused) fetchTrace(traceWindowSec * 30);
};

$('#btn-trace-pause').onclick = () => {
    tracePaused = !tracePaused;
    $('#btn-trace-pause').textContent = tracePaused ? '▶ 继续' : '⏸ 暂停';
    if (!tracePaused) fetchTrace(35);
};

$('#btn-pid-reset-i').onclick = () => {
    fetch('/api/pid/reset_i', {method:'POST'}).then(r => r.json()).then(j => {
        if (!j.ok) alert('复位失败：' + j.error);
    });
};

// 根据 state 启停 reset_i 按钮（用 /api/status 轮询）
setInterval(() => {
    fetch('/api/status').then(r => r.json()).then(s => {
        $('#btn-pid-reset-i').disabled = (s.state !== 'BALANCE');
    });
}, 1000);
```

- [ ] **Step 4: 烧 fs + 浏览器验证**

```bash
pio run -e esp32cam -t uploadfs
```

打开 /设置 → 切 PID tab → 三图应在 1-2 秒内填出曲线 → 扰动球能看到振荡。

- [ ] **Step 5: 提交**

```bash
git add data/panel_settings.htm
git commit -m "feat(web): PID tab with 9 fields, 3 uPlot charts, window switch, pause, reset_i"
```

---

### Task 11: style.css 加滑块、徽章、曲线容器样式

**Files:**
- Modify: `data/style.css`

- [ ] **Step 1: 末尾追加**

```css
/* === 校准模式 === */
.calib-ui { margin-top: 12px; padding: 12px; background: #fff5e6; border-left: 4px solid #f39c12; border-radius: 4px; }
.calib-ui .warn { color: #d35400; margin-bottom: 12px; }
.calib-servo { display: flex; align-items: center; gap: 10px; margin: 8px 0; }
.calib-servo label { width: 90px; }
.calib-servo input[type=range] { flex: 1; max-width: 400px; }
.calib-servo span { font-family: monospace; min-width: 60px; }
.badge { display: inline-block; padding: 2px 8px; border-radius: 4px; font-size: 12px; font-weight: bold; }
.badge-warn { background: #f39c12; color: #fff; }

/* === 曲线 === */
.chart-block { margin-bottom: 12px; padding: 8px; background: #fafafa; border: 1px solid #eee; border-radius: 4px; }
.chart-title { font-weight: bold; color: #555; margin-bottom: 6px; }

/* uPlot 容器默认宽度 */
#chart-pos, #chart-alpha, #chart-servo { width: 100%; min-height: 130px; }
```

- [ ] **Step 2: 烧 fs + 视觉验证**

Run: `pio run -e esp32cam -t uploadfs`
Expected: 校准模式背景橙色提示框，滑块响应，曲线居中。

- [ ] **Step 3: 提交**

```bash
git add data/style.css
git commit -m "feat(web): styles for calibration sliders, badges, chart blocks"
```

---

### Task 12: 设备级集成测试（验收清单）

**Files:** 无新文件，跑 spec §7.2 PR 2 验收清单。

- [ ] **Step 1: PID tab 基础显示**

打开 /设置 → 切 PID tab → 三图各显示一条线（球静止时近水平），1Hz 更新可见。

- [ ] **Step 2: 扰动响应**

故意扰动球 → 三图同步显示扰动；30Hz 数据密度能看出振荡形状。

- [ ] **Step 3: 窗口切换**

切 2s / 5s / 15s / 30s → 切完瞬间数据填满（约 1s 内）。

- [ ] **Step 4: 暂停 / 继续**

按 [⏸ 暂停] → 曲线定格；按 [▶ 继续] → 数据跳一下补齐。

- [ ] **Step 5: 复位积分**

球 BALANCE 时按 [复位积分] → 球短暂偏移后回正（积分项清零体感）。

- [ ] **Step 6: 改 KP_X 立即生效**

机械 tab → 改 KP_X 0 → 球漂走；改 12 → 振荡。

- [ ] **Step 7: 校准模式完整流程**

机械 tab → [进入校准模式] → 状态徽章变 CALIBRATION → 控制循环停 → 拖三个滑块 → 舵机响应 → [全部归中位] → [退出校准] → 状态回 INIT → 控制循环恢复。

- [ ] **Step 8: 校准心跳超时**

[进入校准模式] → 拔网线 / 关浏览器 → 等 5 秒 → 串口出现 `[calib] heartbeat timeout, auto-exit` → 状态回 INIT。

- [ ] **Step 9: 角度限位**

`curl -X POST .../api/servo/test -d '{"angles":[200,90,90],"hb":2000}'` → 应返回 400。

- [ ] **Step 10: 校准退出后控制恢复**

校准退出 → PID 工作如常（球可平衡）。

- [ ] **Step 11: 浏览器兼容性**

Chrome / Firefox / Safari 三端打开 → 设置页布局正常，曲线渲染流畅。

- [ ] **Step 12: 记录到 PR 描述**

把 11 条结果（pass/fail + 截图）贴 PR description。

- [ ] **Step 13: 准备 PR**

```bash
git push origin feature/tuning
gh pr create --title "feat: tuning page PR 2 — mechanical(calibration) + PID(charts)" \
             --body-file <(cat <<EOF
Implements PR 2 of docs/superpowers/specs/2026-06-07-tuning-page-design.md

- trace ring buffer (lib/trace/)
- CALIBRATION state with heartbeat timeout
- 5 new API endpoints (/api/trace, /calibrate/enter+exit, /servo/test, /pid/reset_i)
- Mechanical tab with 4 GEOM fields + full calibration mode UI
- PID tab with 9 fields, 3 uPlot charts, window switch, pause, reset_i
- uPlot v1.6.30 vendored to data/lib/
- Acceptance checklist results: <paste from Step 12>

Deferred (separate PR): export/import config.json (waits for file-download component merge)
EOF
)
```

---

## PR 2 完成定义

- [ ] 全部 12 task commit 链路完整
- [ ] `pio run -e esp32cam` 编译通过
- [ ] Native 测试可编译（如可跑则全 pass）
- [ ] 设备级集成测试 11 条全 pass（Task 12）
- [ ] 机械 / PID / 系统 三 tab 在浏览器完整可用
- [ ] PR 描述含验收清单结果
