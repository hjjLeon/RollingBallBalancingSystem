# 调参页 PR 1 — 地基与系统 tab 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 把现有 `src/config.h` 里 19 项可调宏迁移到运行时配置层，提供 LittleFS 持久化 + 宽松回退 + REST API + Web 「设置」页（含三 tab 骨架与系统 tab 全功能）。完成后用户能通过 Web 调整 6 项 STATE 阈值并持久化，PID/几何 tab 是占位（按钮 disabled），等 PR 2。

**Architecture:** 新 `lib/runtime_config/` 模块用 mutex 保护 `g_runtime` 与 `g_saved` 两份 `config_t`。控制循环每帧调 `rc_get_snapshot()` 拷一份到栈。后端新增 5 个 `/api/config*` 端点（GET / POST patch / POST save / POST reset / POST revert）。前端新 `panel_settings.htm` 用 div 显隐切换三 tab，dirty 状态本地追踪。同时把现有 `SystemState::CALIBRATE`（暖机过渡态）重命名为 `WARMUP`，给 PR 2 的"手动校准"`CALIBRATION` 让位。

**Tech Stack:** ESP32 Arduino + FreeRTOS、ArduinoJson v7、LittleFS、Unity（native test）、Vanilla JS、CSS。

**Spec:** `docs/superpowers/specs/2026-06-07-tuning-page-design.md`（§3 数据层、§4 API+状态机、§6 前端、§8 PR 1 任务表、§7 测试）

---

## 文件结构

| 文件 | 操作 | 职责 |
|---|---|---|
| `lib/runtime_config/runtime_config.h` | 新增 | 公共接口 + `config_t` struct 定义 |
| `lib/runtime_config/runtime_config.cpp` | 新增 | mutex/g_runtime/g_saved/加载/持久化/clamp 表 |
| `lib/fs_manager/fs_manager.h` | 修改 | 加 `fs_read_string` / `fs_write_string` 声明 |
| `lib/fs_manager/fs_manager.cpp` | 修改 | 实现 + native stub |
| `lib/state/state.h` | 修改 | enum `CALIBRATE` → `WARMUP` |
| `lib/state/state.cpp` | 修改 | switch case + `state_name` 字符串 |
| `lib/control/control.cpp` | 修改 | `CTRL_*` / `GEOM_*` 宏读取 → `rc_get_snapshot()` |
| `src/tasks.cpp` | 修改 | 同上 + `WARMUP` 引用 |
| `src/main.cpp` | 修改 | `setup()` 加 `rc_init()` |
| `src/web_api.cpp` | 修改 | 4 个 `/api/config*` handler + 注册 |
| `test/test_state/test_state.cpp` | 修改 | `CALIBRATE` → `WARMUP`（含 test 函数名 + `RUN_TEST` 调用） |
| `test/test_runtime_config/test_runtime_config.cpp` | 新增 | rc 模块单元测试（per-module 目录，与现有 `test/test_*` 风格一致） |
| `data/index.html` | 修改 | nav 加「设置」按钮 |
| `data/panel_settings.htm` | 新增 | 三 tab 容器 + dirty + 系统 tab |
| `data/style.css` | 修改 | tab / 徽章 / 按钮样式 |
| `README.md` | 修改 | 状态机示意改 WARMUP |

---

### Task 1: fs_manager 加 write/rename 辅助（复用现有 fs_read）

**Note:** `fs_manager.h` 已有 `String fs_read(const char*)`（返回 `String`，文件不存在返回空），直接复用，不新增 `fs_read_string`。新加 `fs_write_string`（接受 `String`，原子覆盖写）和 `fs_rename`（损坏文件备份用）。

**Files:**
- Modify: `lib/fs_manager/fs_manager.h`
- Modify: `lib/fs_manager/fs_manager.cpp`

- [ ] **Step 1: 在 `fs_manager.h` 末尾加声明**

```cpp
// === runtime_config 用的辅助 ===
bool fs_write_string(const char* path, const String& contents);  // 原子覆盖写
bool fs_rename(const char* from, const char* to);                // 用于 .broken 备份
// (fs_read 已存在，runtime_config 直接复用)
```

- [ ] **Step 2: 实现于 `fs_manager.cpp`**

```cpp
bool fs_write_string(const char* path, const String& contents) {
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    size_t n = f.write((const uint8_t*)contents.c_str(), contents.length());
    f.close();
    return n == contents.length();
}

bool fs_rename(const char* from, const char* to) {
    return LittleFS.rename(from, to);
}
```

- [ ] **Step 3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译通过，无新警告。

- [ ] **Step 4: 提交**

```bash
git add lib/fs_manager/
git commit -m "feat(fs): add fs_write_string and fs_rename helpers (reuse fs_read)"
```

---

### Task 2: 创建 runtime_config 模块骨架

**Files:**
- Create: `lib/runtime_config/runtime_config.h`
- Create: `lib/runtime_config/runtime_config.cpp`

- [ ] **Step 1: 写 `runtime_config.h`（接口 + struct）**

```cpp
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

struct config_t {
    struct {
        double r_plate_mm;
        double r_arm_mm;
        double l_link_mm;
        double theta0_deg;
    } geom;

    struct {
        double kp_x, ki_x, kd_x;
        double kp_y, ki_y, kd_y;
        double out_min_rad, out_max_rad;
        double deriv_lpf_alpha;
    } ctrl;

    struct {
        uint32_t frames_out_of_bounds;
        uint32_t frames_no_ball;
        double   decay_per_frame;
        uint32_t decay_cap_frames;
        double   fault_radius_norm;
        uint32_t frames_recover;
    } state;
};

// 启动调用，加载 /config.json 或注入默认
void rc_init();

// 一次性拷贝快照（thread-safe）
config_t rc_get_snapshot();

// 增量 patch：JSON 对象中存在的字段写 runtime（clamp），缺失字段不动
bool rc_set_from_json(const JsonObject& patch);

// 持久化 runtime → /config.json
bool rc_save_to_fs();

// runtime ← baked-in 默认（不写盘）
bool rc_reset_to_defaults();

// runtime ← g_saved（丢弃未保存改动，不写盘）
bool rc_revert_to_saved();

// runtime != g_saved
bool rc_is_dirty();

// 完整序列化（用于 GET /api/config）
JsonDocument rc_to_json();
```

- [ ] **Step 2: 写 `runtime_config.cpp` 骨架（全部 stub，仅让编译通过）**

```cpp
#include "runtime_config.h"
#include "config.h"
#include "fs_manager.h"

#ifdef PIO_UNIT_TESTING
  #include <mutex>
  static std::mutex g_mtx;
  #define LOCK   std::lock_guard<std::mutex> _l(g_mtx)
#else
  #include <freertos/FreeRTOS.h>
  #include <freertos/semphr.h>
  static SemaphoreHandle_t g_mtx = nullptr;
  static inline void lock()   { if (g_mtx) xSemaphoreTake(g_mtx, portMAX_DELAY); }
  static inline void unlock() { if (g_mtx) xSemaphoreGive(g_mtx); }
  struct ScopedLock { ScopedLock(){lock();} ~ScopedLock(){unlock();} };
  #define LOCK ScopedLock _l
#endif

static config_t g_runtime;
static config_t g_saved;

void rc_init() { /* TODO Task 4 */ }
config_t rc_get_snapshot() { LOCK; return g_runtime; }
bool rc_set_from_json(const JsonObject&) { return false; /* TODO Task 8 */ }
bool rc_save_to_fs() { return false; /* TODO Task 9 */ }
bool rc_reset_to_defaults() { return false; /* TODO Task 9 */ }
bool rc_revert_to_saved() { return false; /* TODO Task 9 */ }
bool rc_is_dirty() { return false; /* TODO Task 10 */ }
JsonDocument rc_to_json() { return JsonDocument(); /* TODO Task 10 */ }
```

- [ ] **Step 3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译通过。骨架不被引用，无副作用。

- [ ] **Step 4: 提交**

```bash
git add lib/runtime_config/
git commit -m "feat(rc): scaffold runtime_config module with config_t and stubs"
```

---

### Task 3: baked-in 默认值映射

**Files:**
- Modify: `lib/runtime_config/runtime_config.cpp`
- Create: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1: 写失败测试 `test_baked_in_defaults`**

```cpp
// test/test_runtime_config/test_runtime_config.cpp
#include <unity.h>
#include "runtime_config.h"
#include "config.h"

extern config_t baked_in_from_macros();  // 暴露供测试

void test_baked_in_matches_macros() {
    config_t d = baked_in_from_macros();
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, d.geom.r_plate_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_ARM,   d.geom.r_arm_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_L_LINK,  d.geom.l_link_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_THETA0,  d.geom.theta0_deg);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X,    d.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KI_X,    d.ctrl.ki_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KD_X,    d.ctrl.kd_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_OUT_MIN_RAD, d.ctrl.out_min_rad);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_DERIV_LPF_ALPHA, d.ctrl.deriv_lpf_alpha);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_OUT_OF_BOUNDS, d.state.frames_out_of_bounds);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_NO_BALL, d.state.frames_no_ball);
    TEST_ASSERT_EQUAL_DOUBLE(STATE_DECAY_PER_FRAME, d.state.decay_per_frame);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_baked_in_matches_macros);
    return UNITY_END();
}
```

- [ ] **Step 2: 跑测试看失败（链接错：未定义 `baked_in_from_macros`）**

Run: `pio test -e native -f test_runtime_config`
Expected: 链接失败。

注：如本机 native 环境破损（见记忆 `project-native-test-broken`），无法跑也接受 —— 但代码必须可编译。改为编译验证 `pio run -e esp32cam` 应通过。

- [ ] **Step 3: 实现 `baked_in_from_macros` 于 `runtime_config.cpp`**

```cpp
config_t baked_in_from_macros() {
    config_t d{};
    d.geom.r_plate_mm = GEOM_R_PLATE;
    d.geom.r_arm_mm   = GEOM_R_ARM;
    d.geom.l_link_mm  = GEOM_L_LINK;
    d.geom.theta0_deg = GEOM_THETA0;
    d.ctrl.kp_x = CTRL_KP_X; d.ctrl.ki_x = CTRL_KI_X; d.ctrl.kd_x = CTRL_KD_X;
    d.ctrl.kp_y = CTRL_KP_Y; d.ctrl.ki_y = CTRL_KI_Y; d.ctrl.kd_y = CTRL_KD_Y;
    d.ctrl.out_min_rad = CTRL_OUT_MIN_RAD;
    d.ctrl.out_max_rad = CTRL_OUT_MAX_RAD;
    d.ctrl.deriv_lpf_alpha = CTRL_DERIV_LPF_ALPHA;
    d.state.frames_out_of_bounds = STATE_FRAMES_OUT_OF_BOUNDS;
    d.state.frames_no_ball = STATE_FRAMES_NO_BALL;
    d.state.decay_per_frame = STATE_DECAY_PER_FRAME;
    d.state.decay_cap_frames = STATE_DECAY_CAP_FRAMES;
    d.state.fault_radius_norm = STATE_FAULT_RADIUS_NORM;
    d.state.frames_recover = STATE_FRAMES_RECOVER;
    return d;
}
```

- [ ] **Step 4: 跑测试看通过（或至少编译通过）**

Run: `pio run -e esp32cam` (build) + `pio test -e native -f test_runtime_config` if native works
Expected: build 通过；如 native 可跑，测试通过。

- [ ] **Step 5: 提交**

```bash
git add lib/runtime_config/runtime_config.cpp test/test_runtime_config/
git commit -m "feat(rc): baked_in_from_macros derives config_t from config.h"
```

---

### Task 4: rc_init 启动加载（不存在 → 默认）

**Files:**
- Modify: `lib/runtime_config/runtime_config.cpp`
- Modify: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1: 加测试 `test_rc_init_bootstraps_when_missing`**

```cpp
void test_rc_init_bootstraps_when_missing() {
    // setUp 前应有 hook 把 LittleFS 模拟为 "没有 /config.json"
    // （借 fs_manager native stub；如需新增，把任务挂到 fs_manager 一并改）
    rc_init();
    config_t s = rc_get_snapshot();
    // 应等于 baked-in
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);
    // 应已落盘
    TEST_ASSERT_TRUE(fs_exists("/config.json"));
}
```

- [ ] **Step 2: 实现 `rc_init`（路径 A：不存在）**

```cpp
void rc_init() {
#ifndef PIO_UNIT_TESTING
    if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
#endif

    config_t defaults = baked_in_from_macros();

    if (!fs_exists("/config.json")) {
        { LOCK; g_runtime = defaults; g_saved = defaults; }
        rc_save_to_fs();
        Serial.println("[config] bootstrapped defaults to /config.json");
        return;
    }
    // TODO: Task 5/6/7 — 加载与回退
}
```

- [ ] **Step 3: 验证编译 + 测试（若可跑）**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add lib/runtime_config/runtime_config.cpp test/test_runtime_config/
git commit -m "feat(rc): rc_init bootstraps defaults when /config.json missing"
```

---

### Task 5: merge_with_clamp + 范围表

**Files:**
- Modify: `lib/runtime_config/runtime_config.cpp`
- Modify: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1: 加范围表（顶部 static const）**

```cpp
// === 合法范围表（见 spec §3.5）===
struct range_d { double min, max; };
struct range_u { uint32_t min, max; };

static constexpr range_d R_R_PLATE   = {10, 200};
static constexpr range_d R_R_ARM     = {1, 50};
static constexpr range_d R_L_LINK    = {5, 100};
static constexpr range_d R_THETA0    = {60, 120};
static constexpr range_d R_KP        = {0, 50};
static constexpr range_d R_KI        = {0, 10};
static constexpr range_d R_KD        = {0, 5};
static constexpr range_d R_OUT_RAD   = {-0.5, 0.5};
static constexpr range_d R_LPF       = {0, 1};
static constexpr range_u R_FRAMES_OB = {1, 60};
static constexpr range_u R_FRAMES_NB = {1, 60};
static constexpr range_d R_DECAY_PF  = {0, 1};
static constexpr range_u R_DECAY_CF  = {0, 30};
static constexpr range_d R_FAULT_R   = {1.0, 2.0};
static constexpr range_u R_FRAMES_RC = {1, 30};

template<typename T> static T clamp_(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
```

- [ ] **Step 2: 写测试 `test_merge_clamps_out_of_range`**

```cpp
void test_merge_clamps_out_of_range() {
    JsonDocument doc;
    doc["ctrl"]["kp_x"] = 99.0;       // > 50
    doc["geom"]["theta0_deg"] = 200;  // > 120
    config_t out = baked_in_from_macros();
    apply_json_to_config(doc.as<JsonObject>(), out);   // 暴露给测试
    TEST_ASSERT_EQUAL_DOUBLE(50.0, out.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(120.0, out.geom.theta0_deg);
}
```

- [ ] **Step 3: 实现 `apply_json_to_config`**

```cpp
// 把 JSON 对象里存在的字段 clamp 后写到 cfg；缺失字段不动；类型错忽略
static void apply_json_to_config(const JsonObject& j, config_t& cfg) {
    if (auto g = j["geom"].as<JsonObject>()) {
        if (g["r_plate_mm"].is<double>()) cfg.geom.r_plate_mm = clamp_<double>(g["r_plate_mm"], R_R_PLATE.min, R_R_PLATE.max);
        if (g["r_arm_mm"].is<double>())   cfg.geom.r_arm_mm   = clamp_<double>(g["r_arm_mm"], R_R_ARM.min, R_R_ARM.max);
        if (g["l_link_mm"].is<double>())  cfg.geom.l_link_mm  = clamp_<double>(g["l_link_mm"], R_L_LINK.min, R_L_LINK.max);
        if (g["theta0_deg"].is<double>()) cfg.geom.theta0_deg = clamp_<double>(g["theta0_deg"], R_THETA0.min, R_THETA0.max);
    }
    if (auto c = j["ctrl"].as<JsonObject>()) {
        if (c["kp_x"].is<double>()) cfg.ctrl.kp_x = clamp_<double>(c["kp_x"], R_KP.min, R_KP.max);
        if (c["ki_x"].is<double>()) cfg.ctrl.ki_x = clamp_<double>(c["ki_x"], R_KI.min, R_KI.max);
        if (c["kd_x"].is<double>()) cfg.ctrl.kd_x = clamp_<double>(c["kd_x"], R_KD.min, R_KD.max);
        if (c["kp_y"].is<double>()) cfg.ctrl.kp_y = clamp_<double>(c["kp_y"], R_KP.min, R_KP.max);
        if (c["ki_y"].is<double>()) cfg.ctrl.ki_y = clamp_<double>(c["ki_y"], R_KI.min, R_KI.max);
        if (c["kd_y"].is<double>()) cfg.ctrl.kd_y = clamp_<double>(c["kd_y"], R_KD.min, R_KD.max);
        if (c["out_min_rad"].is<double>()) cfg.ctrl.out_min_rad = clamp_<double>(c["out_min_rad"], R_OUT_RAD.min, R_OUT_RAD.max);
        if (c["out_max_rad"].is<double>()) cfg.ctrl.out_max_rad = clamp_<double>(c["out_max_rad"], R_OUT_RAD.min, R_OUT_RAD.max);
        if (c["deriv_lpf_alpha"].is<double>()) cfg.ctrl.deriv_lpf_alpha = clamp_<double>(c["deriv_lpf_alpha"], R_LPF.min, R_LPF.max);
    }
    if (auto s = j["state"].as<JsonObject>()) {
        if (s["frames_out_of_bounds"].is<uint32_t>()) cfg.state.frames_out_of_bounds = clamp_<uint32_t>(s["frames_out_of_bounds"], R_FRAMES_OB.min, R_FRAMES_OB.max);
        if (s["frames_no_ball"].is<uint32_t>()) cfg.state.frames_no_ball = clamp_<uint32_t>(s["frames_no_ball"], R_FRAMES_NB.min, R_FRAMES_NB.max);
        if (s["decay_per_frame"].is<double>()) cfg.state.decay_per_frame = clamp_<double>(s["decay_per_frame"], R_DECAY_PF.min, R_DECAY_PF.max);
        if (s["decay_cap_frames"].is<uint32_t>()) cfg.state.decay_cap_frames = clamp_<uint32_t>(s["decay_cap_frames"], R_DECAY_CF.min, R_DECAY_CF.max);
        if (s["fault_radius_norm"].is<double>()) cfg.state.fault_radius_norm = clamp_<double>(s["fault_radius_norm"], R_FAULT_R.min, R_FAULT_R.max);
        if (s["frames_recover"].is<uint32_t>()) cfg.state.frames_recover = clamp_<uint32_t>(s["frames_recover"], R_FRAMES_RC.min, R_FRAMES_RC.max);
    }
}
```

- [ ] **Step 4: 编译 + 测试**

Run: `pio run -e esp32cam` + `pio test -e native -f test_runtime_config` (if works)
Expected: 全通过。

- [ ] **Step 5: 提交**

```bash
git add lib/runtime_config/runtime_config.cpp test/test_runtime_config/test_runtime_config.cpp
git commit -m "feat(rc): apply_json_to_config with per-field clamp ranges"
```

---

### Task 6: rc_init 加载合法 / 损坏 / 缺字段路径

**Files:**
- Modify: `lib/runtime_config/runtime_config.cpp`
- Modify: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1: 加测试 3 个**

```cpp
void test_rc_init_loads_well_formed() {
    fs_write_string("/config.json", "{\"ctrl\":{\"kp_x\":12.5}}");
    rc_init();
    config_t s = rc_get_snapshot();
    TEST_ASSERT_EQUAL_DOUBLE(12.5, s.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);  // 未提及字段 → 默认
}

void test_rc_init_handles_corrupt_json() {
    fs_write_string("/config.json", "{not valid json");
    rc_init();
    TEST_ASSERT_TRUE(fs_exists("/config.json.broken"));
    config_t s = rc_get_snapshot();
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);  // 默认
}

void test_rc_init_treats_missing_version_as_v1() {
    // 不带 version 字段，应正常加载
    fs_write_string("/config.json", "{\"ctrl\":{\"ki_x\":0.3}}");
    rc_init();
    TEST_ASSERT_EQUAL_DOUBLE(0.3, rc_get_snapshot().ctrl.ki_x);
}
```

- [ ] **Step 2: 完成 `rc_init` 剩余路径**

```cpp
void rc_init() {
#ifndef PIO_UNIT_TESTING
    if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
#endif
    config_t defaults = baked_in_from_macros();

    if (!fs_exists("/config.json")) {
        { LOCK; g_runtime = defaults; g_saved = defaults; }
        rc_save_to_fs();
        Serial.println("[config] bootstrapped defaults to /config.json");
        return;
    }

    String raw = fs_read("/config.json");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, raw);
    if (err) {
        fs_rename("/config.json", "/config.json.broken");
        { LOCK; g_runtime = defaults; g_saved = defaults; }
        rc_save_to_fs();
        Serial.printf("[config] parse failed (%s), backed up to .broken, restored defaults\n", err.c_str());
        return;
    }

    int ver = doc["version"] | 1;   // 缺失 → 1
    if (ver > 1) Serial.printf("[config] version %d > 1, parsing as v1\n", ver);

    config_t merged = defaults;
    apply_json_to_config(doc.as<JsonObject>(), merged);
    { LOCK; g_runtime = merged; g_saved = merged; }
}
```

- [ ] **Step 3: 编译 + 测试**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add lib/runtime_config/runtime_config.cpp test/test_runtime_config/test_runtime_config.cpp
git commit -m "feat(rc): rc_init handles missing/corrupt/well-formed/missing-version paths"
```

---

### Task 7: rc_set_from_json / rc_save / rc_reset / rc_revert / rc_is_dirty / rc_to_json

**Files:**
- Modify: `lib/runtime_config/runtime_config.cpp`
- Modify: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1: 加测试 4 个**

```cpp
void test_rc_set_then_save_roundtrip() {
    rc_init();
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    TEST_ASSERT_EQUAL_DOUBLE(7.7, rc_get_snapshot().ctrl.kp_x);
    TEST_ASSERT_TRUE(rc_is_dirty());
    rc_save_to_fs();
    TEST_ASSERT_FALSE(rc_is_dirty());
    // 重新 load
    rc_init();
    TEST_ASSERT_EQUAL_DOUBLE(7.7, rc_get_snapshot().ctrl.kp_x);
}

void test_rc_revert_drops_unsaved() {
    rc_init();
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    rc_revert_to_saved();
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X, rc_get_snapshot().ctrl.kp_x);
    TEST_ASSERT_FALSE(rc_is_dirty());
}

void test_rc_reset_to_defaults_marks_dirty() {
    rc_init();
    rc_reset_to_defaults();
    // runtime 是默认，saved 仍是 saved（启动后等于 defaults，所以这里 dirty=false）
    // 改成：保存 saved 为非默认，再 reset，验证 dirty
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    rc_save_to_fs();
    rc_reset_to_defaults();
    TEST_ASSERT_TRUE(rc_is_dirty());
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X, rc_get_snapshot().ctrl.kp_x);
}

void test_rc_to_json_completeness() {
    rc_init();
    JsonDocument doc = rc_to_json();
    TEST_ASSERT_EQUAL_INT(1, doc["version"].as<int>());
    TEST_ASSERT_TRUE(doc["geom"]["r_plate_mm"].is<double>());
    TEST_ASSERT_TRUE(doc["ctrl"]["kp_x"].is<double>());
    TEST_ASSERT_TRUE(doc["state"]["frames_out_of_bounds"].is<uint32_t>());
}
```

- [ ] **Step 2: 实现剩余函数**

```cpp
bool rc_set_from_json(const JsonObject& patch) {
    LOCK;
    apply_json_to_config(patch, g_runtime);
    return true;
}

bool rc_save_to_fs() {
    JsonDocument doc;
    {
        LOCK;
        // 写到 doc — 由 rc_to_json 内部完成，但要复用：抽 helper 不持锁
    }
    doc = rc_to_json();
    String out;
    serializeJson(doc, out);
    bool ok = fs_write_string("/config.json", out);
    if (ok) { LOCK; g_saved = g_runtime; }
    return ok;
}

bool rc_reset_to_defaults() {
    LOCK; g_runtime = baked_in_from_macros();
    return true;
}

bool rc_revert_to_saved() {
    LOCK; g_runtime = g_saved;
    return true;
}

bool rc_is_dirty() {
    LOCK;
    // 简单字节级 memcmp 即可，因为 struct 是 POD
    return memcmp(&g_runtime, &g_saved, sizeof(config_t)) != 0;
}

JsonDocument rc_to_json() {
    LOCK;
    JsonDocument doc;
    doc["version"] = 1;
    auto g = doc["geom"].to<JsonObject>();
    g["r_plate_mm"] = g_runtime.geom.r_plate_mm;
    g["r_arm_mm"]   = g_runtime.geom.r_arm_mm;
    g["l_link_mm"]  = g_runtime.geom.l_link_mm;
    g["theta0_deg"] = g_runtime.geom.theta0_deg;
    auto c = doc["ctrl"].to<JsonObject>();
    c["kp_x"] = g_runtime.ctrl.kp_x; c["ki_x"] = g_runtime.ctrl.ki_x; c["kd_x"] = g_runtime.ctrl.kd_x;
    c["kp_y"] = g_runtime.ctrl.kp_y; c["ki_y"] = g_runtime.ctrl.ki_y; c["kd_y"] = g_runtime.ctrl.kd_y;
    c["out_min_rad"] = g_runtime.ctrl.out_min_rad;
    c["out_max_rad"] = g_runtime.ctrl.out_max_rad;
    c["deriv_lpf_alpha"] = g_runtime.ctrl.deriv_lpf_alpha;
    auto s = doc["state"].to<JsonObject>();
    s["frames_out_of_bounds"] = g_runtime.state.frames_out_of_bounds;
    s["frames_no_ball"]       = g_runtime.state.frames_no_ball;
    s["decay_per_frame"]      = g_runtime.state.decay_per_frame;
    s["decay_cap_frames"]     = g_runtime.state.decay_cap_frames;
    s["fault_radius_norm"]    = g_runtime.state.fault_radius_norm;
    s["frames_recover"]       = g_runtime.state.frames_recover;
    return doc;
}
```

注意：`rc_save_to_fs` 里调 `rc_to_json` 会再次 `LOCK` — 同一 mutex 不可重入。改为：
- `rc_save_to_fs` 先 `rc_to_json()` 再 `LOCK` 写 g_saved
- 或拆 internal helper `to_json_locked` 假定调用者已持锁

实现选后者：

```cpp
static JsonDocument to_json_locked() {
    JsonDocument doc;
    /* 同上 body，不抢锁 */
    return doc;
}
JsonDocument rc_to_json() { LOCK; return to_json_locked(); }
bool rc_save_to_fs() {
    JsonDocument doc;
    { LOCK; doc = to_json_locked(); }
    String out; serializeJson(doc, out);
    bool ok = fs_write_string("/config.json", out);
    if (ok) { LOCK; g_saved = g_runtime; }
    return ok;
}
```

- [ ] **Step 3: 编译 + 测试**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add lib/runtime_config/runtime_config.cpp test/test_runtime_config/test_runtime_config.cpp
git commit -m "feat(rc): implement set/save/reset/revert/is_dirty/to_json with re-entrancy-safe locks"
```

---

### Task 8: state.h 重命名 CALIBRATE → WARMUP

**Files:**
- Modify: `lib/state/state.h`
- Modify: `lib/state/state.cpp`
- Modify: `src/tasks.cpp`
- Modify: `test/test_state/test_state.cpp`
- Modify: `README.md`

- [ ] **Step 1: grep 确认引用范围**

Run: `grep -rn "CALIBRATE" src lib test README.md`
Expected: 看到 `state.h:5`, `state.cpp:9,12,19-22`, `tasks.cpp` 若有, `test_state/...`, `README.md` 若有。

- [ ] **Step 2: 同时改这些位置**

- `lib/state/state.h` line 5: `CALIBRATE` → `WARMUP`
- `lib/state/state.cpp` line 9: `case SystemState::CALIBRATE` → `WARMUP`
- `lib/state/state.cpp` line 12: `return "CALIBRATE"` → `return "WARMUP"`
- `lib/state/state.cpp` line 19-22: 两处 `SystemState::CALIBRATE` → `WARMUP`
- `src/tasks.cpp`: 如果有 `CALIBRATE` 引用一并改（grep 结果指引）
- `test/test_state/test_state.cpp`: **完整 rename**：
  - 函数名 `test_init_to_calibrate_on_ball_found` → `test_init_to_warmup_on_ball_found`
  - 函数名 `test_calibrate_to_balance_on_ball` → `test_warmup_to_balance_on_ball`
  - 函数内所有 `SystemState::CALIBRATE` → `SystemState::WARMUP`
  - main 函数里 `RUN_TEST(test_init_to_calibrate_on_ball_found)` → `RUN_TEST(test_init_to_warmup_on_ball_found)`
  - main 函数里 `RUN_TEST(test_calibrate_to_balance_on_ball)` → `RUN_TEST(test_warmup_to_balance_on_ball)`
- `README.md`: 状态机示意中 `CALIBRATE` → `WARMUP`

- [ ] **Step 3: 确认 panel_status.htm 无 `'CALIBRATE'` 字符串**

Run: `grep -n "CALIBRATE" data/panel_status.htm`
Expected: 无匹配。若有，更新 JS 判断。

- [ ] **Step 4: 编译验证**

Run: `pio run -e esp32cam`
Expected: 无未定义符号错。

- [ ] **Step 5: 提交**

```bash
git add lib/state/ src/tasks.cpp test/test_state/ README.md data/panel_status.htm
git commit -m "refactor(state): rename CALIBRATE -> WARMUP (clearer semantic; frees CALIBRATION for PR 2)"
```

---

### Task 9: control + tasks 改读 rc snapshot 取代宏

**Files:**
- Modify: `lib/control/control.cpp`
- Modify: `src/tasks.cpp`

- [ ] **Step 1: grep 找所有可调宏引用**

Run: `grep -rn "CTRL_KP\|CTRL_KI\|CTRL_KD\|CTRL_OUT\|CTRL_DERIV\|GEOM_R\|GEOM_L\|GEOM_THETA\|STATE_FRAMES\|STATE_DECAY\|STATE_FAULT" lib/control src/tasks.cpp`

- [ ] **Step 2: 改 `src/tasks.cpp` task_control_entry**

把当前：

```cpp
PID pid_x(CTRL_KP_X, CTRL_KI_X, CTRL_KD_X,
          CTRL_OUT_MIN_RAD, CTRL_OUT_MAX_RAD, CTRL_DERIV_LPF_ALPHA);
PID pid_y(...);
```

改为：

```cpp
config_t cfg = rc_get_snapshot();
PID pid_x(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x,
          cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad, cfg.ctrl.deriv_lpf_alpha);
PID pid_y(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y,
          cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad, cfg.ctrl.deriv_lpf_alpha);
```

并在循环开头每帧加：

```cpp
cfg = rc_get_snapshot();
// PID 参数热更:
pid_x.set_gains(cfg.ctrl.kp_x, cfg.ctrl.ki_x, cfg.ctrl.kd_x);
pid_y.set_gains(cfg.ctrl.kp_y, cfg.ctrl.ki_y, cfg.ctrl.kd_y);
pid_x.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);
pid_y.set_limits(cfg.ctrl.out_min_rad, cfg.ctrl.out_max_rad);
```

- [ ] **Step 3: PID 类加 set_gains/set_limits（lib/control/control.{h,cpp}）**

```cpp
// control.h
class PID {
public:
    // ... existing
    void set_gains(double kp, double ki, double kd);
    void set_limits(double out_min, double out_max);
};

// control.cpp
void PID::set_gains(double kp, double ki, double kd) { kp_=kp; ki_=ki; kd_=kd; }
void PID::set_limits(double mn, double mx) { out_min_=mn; out_max_=mx; }
```

- [ ] **Step 4: 反解算改读 rc.geom**

`control_inverse_kinematics` 函数当前用 `GEOM_*` 宏。改签名接受 `const config_t&`，或在内部调 `rc_get_snapshot()`（前者更可测）。

```cpp
// control.h
void control_inverse_kinematics(double alpha_x, double alpha_y,
                                const config_t& cfg, double out_angles[3]);
```

调用方在 task_control_entry 用本帧已有的 cfg 调即可。

- [ ] **Step 5: state 阈值同样改**

`state_transition` 函数当前用 `STATE_*` 宏。新版接受 `const config_t&` 或在调用处用 runtime 值。

```cpp
SystemState state_transition(SystemState current, const StateInput& in, const config_t& cfg);
```

调用方在 task_control_entry 把 cfg 传入。

也要传 `cfg.state.fault_radius_norm` 给球出界判定，把原来：

```cpp
bool in_bounds = (pos_use.x_norm^2 + pos_use.y_norm^2) < STATE_FAULT_RADIUS_NORM^2;
```

改成读 cfg。

- [ ] **Step 6: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 7: 提交**

```bash
git add lib/control/ lib/state/ src/tasks.cpp
git commit -m "feat(control,state): consume runtime_config snapshot instead of compile-time macros"
```

---

### Task 10: main.cpp 调 rc_init()

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1: 在 setup() 里 fs_mount() 之后无条件调 rc_init()**

```cpp
if (!fs_mount()) {
    Serial.println("LittleFS mount FAILED (non-fatal); config defaults only");
} else {
    Serial.printf("LittleFS OK, used=%u total=%u\n", fs_used(), fs_total());
}
// 无条件调用 — fs 挂载失败时 rc_init 会走默认路径（fs_exists 返回 false）
// 不调会让 g_runtime / g_saved 保持零初始化，控制循环读到 0 值，PID 失效
rc_init();
```

注意：`rc_init` 内部 `fs_exists("/config.json")` 在 fs 未挂载时会返回 false → 直接走默认路径 + 尝试写盘（失败但不致命）。这是宽松回退最后一道防线。

- [ ] **Step 2: 加 include**

```cpp
#include "runtime_config.h"
```

- [ ] **Step 3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 4: 提交**

```bash
git add src/main.cpp
git commit -m "feat(main): bootstrap runtime_config in setup()"
```

---

### Task 11: web_api.cpp 加 /api/config 4 个端点

**Files:**
- Modify: `src/web_api.cpp`

- [ ] **Step 1: 加 handler 函数（紧贴现有 handle_api_* 风格）**

```cpp
// --- 运行时配置 API ---
static void handle_api_config_get(WebServer& server) {
    JsonDocument doc = rc_to_json();
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_patch(WebServer& server) {
    String body = server.arg("plain");
    JsonDocument doc;
    if (deserializeJson(doc, body) || !doc.is<JsonObject>()) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad json\"}");
        return;
    }
    rc_set_from_json(doc.as<JsonObject>());
    JsonDocument resp;
    resp["ok"] = true;
    resp["dirty"] = rc_is_dirty();
    String out; serializeJson(resp, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_save(WebServer& server) {
    if (!rc_save_to_fs()) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"fs write failed\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_config_reset(WebServer& server) {
    rc_reset_to_defaults();
    JsonDocument resp;
    resp["ok"] = true;
    resp["dirty"] = rc_is_dirty();
    String out; serializeJson(resp, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_revert(WebServer& server) {
    rc_revert_to_saved();
    server.send(200, "application/json", "{\"ok\":true,\"dirty\":false}");
}
```

- [ ] **Step 2: 在 `web_api_register` 末尾注册**

```cpp
server.on("/api/config", HTTP_GET,  [&server](){ handle_api_config_get(server); });
server.on("/api/config", HTTP_POST, [&server](){ handle_api_config_patch(server); });
server.on("/api/config/save",   HTTP_POST, [&server](){ handle_api_config_save(server); });
server.on("/api/config/reset",  HTTP_POST, [&server](){ handle_api_config_reset(server); });
server.on("/api/config/revert", HTTP_POST, [&server](){ handle_api_config_revert(server); });
```

- [ ] **Step 3: 加 include**

```cpp
#include "runtime_config.h"
```

- [ ] **Step 4: 编译验证**

Run: `pio run -e esp32cam`
Expected: 通过。

- [ ] **Step 5: 烧到设备 + curl 验证（如硬件可用）**

```bash
pio run -e esp32cam -t upload
# 等启动
curl http://192.168.1.10/api/config | python -m json.tool
curl -X POST http://192.168.1.10/api/config -H 'Content-Type: application/json' -d '{"ctrl":{"kp_x":7.7}}'
curl http://192.168.1.10/api/config | python -m json.tool  # 应看到 kp_x=7.7
curl -X POST http://192.168.1.10/api/config/save
# 重启
curl http://192.168.1.10/api/config  # 应仍是 7.7
curl -X POST http://192.168.1.10/api/config/reset
```

- [ ] **Step 6: 提交**

```bash
git add src/web_api.cpp
git commit -m "feat(api): add /api/config GET/POST and /save /reset /revert endpoints"
```

---

### Task 12: index.html nav 加「设置」按钮

**Files:**
- Modify: `data/index.html`

- [ ] **Step 1: 修改 nav**

在 `<button onclick="switchPanel('panel_sysinfo',this)">系统信息</button>` 后加：

```html
<button onclick="switchPanel('panel_settings',this)">设置</button>
```

- [ ] **Step 2: 提交**

```bash
git add data/index.html
git commit -m "feat(web): add 设置 button to nav"
```

---

### Task 13: panel_settings.htm 骨架 + 三 tab + dirty + 顶条

**Files:**
- Create: `data/panel_settings.htm`

- [ ] **Step 1: 写完整文件**

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">

<div class="settings-root">
  <div class="settings-topbar">
    <div class="tab-buttons">
      <button class="tab-btn active" data-tab="mech">机械参数</button>
      <button class="tab-btn" data-tab="pid">PID 调试</button>
      <button class="tab-btn" data-tab="sys">系统设置</button>
    </div>
    <div class="topbar-right">
      <span id="dirty-badge" class="hidden">● 未保存改动</span>
      <button id="btn-save"   class="btn btn-green" disabled>保存到设备</button>
      <button id="btn-revert" class="btn"           disabled>重置为已保存</button>
    </div>
  </div>

  <!-- 机械 tab（PR 2 填充） -->
  <div class="tab-pane" data-pane="mech">
    <p class="placeholder">PR 2 实现：4 项 GEOM 参数 + 校准模式</p>
  </div>

  <!-- PID tab（PR 2 填充） -->
  <div class="tab-pane hidden" data-pane="pid">
    <p class="placeholder">PR 2 实现：9 项 CTRL 参数 + 三图曲线 + 暂停 + 窗口切换 + 复位积分</p>
  </div>

  <!-- 系统 tab —— PR 1 完整 -->
  <div class="tab-pane hidden" data-pane="sys">
    <h3>状态机阈值</h3>
    <table class="cfg-table">
      <tr><th>出界判 fault 帧数</th>
          <td><input type="number" step="1" data-path="state.frames_out_of_bounds"></td>
          <td class="range">(1–60)</td></tr>
      <tr><th>无球判 NO_BALL 帧数</th>
          <td><input type="number" step="1" data-path="state.frames_no_ball"></td>
          <td class="range">(1–60)</td></tr>
      <tr><th>无球时历史衰减系数</th>
          <td><input type="number" step="0.01" data-path="state.decay_per_frame"></td>
          <td class="range">(0–1)</td></tr>
      <tr><th>历史衰减最长帧数</th>
          <td><input type="number" step="1" data-path="state.decay_cap_frames"></td>
          <td class="range">(0–30)</td></tr>
      <tr><th>出界半径阈值（归一化）</th>
          <td><input type="number" step="0.01" data-path="state.fault_radius_norm"></td>
          <td class="range">(1.0–2.0)</td></tr>
      <tr><th>恢复需稳定帧数</th>
          <td><input type="number" step="1" data-path="state.frames_recover"></td>
          <td class="range">(1–30)</td></tr>
    </table>

    <h3>操作</h3>
    <div class="action-row">
      <button id="btn-reset"  class="btn btn-danger">恢复出厂默认</button>
      <button id="btn-reboot" class="btn">重启设备</button>
    </div>
    <div class="action-row">
      <button id="btn-export" class="btn" disabled title="等待文件下载组件合并">导出 config.json</button>
      <button id="btn-import" class="btn" disabled title="等待文件下载组件合并">导入 config.json</button>
    </div>
  </div>
</div>

<script>
let baseline = null;
let workingCopy = null;
let dirty = false;

function $(sel, root) { return (root || document).querySelector(sel); }
function $$(sel, root) { return Array.from((root || document).querySelectorAll(sel)); }

function getPath(obj, path) {
    return path.split('.').reduce((o, k) => o && o[k] !== undefined ? o[k] : undefined, obj);
}
function setPath(obj, path, val) {
    const keys = path.split('.');
    const last = keys.pop();
    let cur = obj;
    keys.forEach(k => { if (!cur[k]) cur[k] = {}; cur = cur[k]; });
    cur[last] = val;
}
function deepEqual(a, b) { return JSON.stringify(a) === JSON.stringify(b); }

function loadConfig() {
    fetch('/api/config').then(r => r.json()).then(cfg => {
        baseline = cfg;
        workingCopy = JSON.parse(JSON.stringify(cfg));
        fillForm();
        setDirty(false);
    });
}

function fillForm() {
    $$('[data-path]').forEach(el => {
        const v = getPath(workingCopy, el.dataset.path);
        if (v !== undefined) el.value = v;
    });
}

function setDirty(d) {
    dirty = d;
    $('#dirty-badge').classList.toggle('hidden', !d);
    $('#btn-save').disabled   = !d;
    $('#btn-revert').disabled = !d;
}

let patchTimer = null;
function schedulePatch(path, val) {
    setPath(workingCopy, path, val);
    setDirty(!deepEqual(workingCopy, baseline));
    clearTimeout(patchTimer);
    patchTimer = setTimeout(() => {
        const patch = {};
        setPath(patch, path, val);
        fetch('/api/config', {
            method: 'POST',
            headers: {'Content-Type':'application/json'},
            body: JSON.stringify(patch)
        }).then(r => r.json()).then(resp => {
            // 后端可能 clamp，重新拉一次同步显示
            fetch('/api/config').then(r => r.json()).then(cfg => {
                workingCopy = cfg;
                fillForm();
                setDirty(!deepEqual(workingCopy, baseline));
            });
        });
    }, 250);
}

// tab 切换
$$('.tab-btn').forEach(btn => {
    btn.onclick = () => {
        $$('.tab-btn').forEach(b => b.classList.remove('active'));
        btn.classList.add('active');
        const target = btn.dataset.tab;
        $$('.tab-pane').forEach(p => p.classList.toggle('hidden', p.dataset.pane !== target));
    };
});

// 字段输入
$$('[data-path]').forEach(el => {
    el.addEventListener('change', () => {
        let v = el.value;
        if (el.type === 'number') {
            v = parseFloat(v);
            if (!Number.isFinite(v)) {           // 防 NaN / Infinity 发到后端
                el.value = getPath(workingCopy, el.dataset.path);  // 还原
                return;
            }
        }
        schedulePatch(el.dataset.path, v);
    });
});

// 顶条按钮
$('#btn-save').onclick = () => {
    fetch('/api/config/save', {method:'POST'}).then(r => r.json()).then(j => {
        if (j.ok) { baseline = JSON.parse(JSON.stringify(workingCopy)); setDirty(false); }
    });
};
$('#btn-revert').onclick = () => {
    fetch('/api/config/revert', {method:'POST'}).then(() => loadConfig());
};

// 系统 tab 按钮
$('#btn-reset').onclick = () => {
    if (!confirm('恢复出厂默认？')) return;
    fetch('/api/config/reset', {method:'POST'}).then(() => fetch('/api/config'))
        .then(r => r.json()).then(cfg => {
            workingCopy = cfg;
            fillForm();
            setDirty(!deepEqual(workingCopy, baseline));
        });
};
$('#btn-reboot').onclick = () => {
    if (!confirm('确认重启？')) return;
    fetch('/api/ota/reboot', {method:'POST'});
};

loadConfig();
</script>
```

- [ ] **Step 2: 烧 LittleFS + 浏览器验证**

Run: `pio run -e esp32cam -t uploadfs` (after `pio run -e esp32cam -t upload`)
打开 http://192.168.1.10/，点 [设置] 按钮 → 三 tab 可切，系统 tab 显示 6 字段（值来自 /api/config），改一个字段 → dirty 徽章亮 → [保存到设备] 应可点。

- [ ] **Step 3: 提交**

```bash
git add data/panel_settings.htm
git commit -m "feat(web): add panel_settings.htm with 3-tab skeleton, dirty tracking, system tab"
```

---

### Task 14: style.css 加 tab/徽章/按钮样式

**Files:**
- Modify: `data/style.css`

- [ ] **Step 1: 末尾追加（参考现有 .panel .btn 风格）**

```css
/* === 设置页 === */
.settings-root { padding: 12px; }
.settings-topbar {
    position: sticky; top: 0; background: #fff; border-bottom: 1px solid #ddd;
    display: flex; justify-content: space-between; align-items: center;
    padding: 8px 0; margin-bottom: 12px; z-index: 10;
}
.tab-buttons { display: flex; gap: 4px; }
.tab-btn {
    padding: 6px 14px; background: #eee; border: 1px solid #ccc;
    border-radius: 4px 4px 0 0; cursor: pointer; font-size: 13px;
}
.tab-btn.active { background: #4a90e2; color: #fff; border-color: #4a90e2; }
.tab-pane { padding: 8px 0; }
.tab-pane.hidden { display: none; }

.topbar-right { display: flex; align-items: center; gap: 8px; }
#dirty-badge {
    color: #e67e22; font-weight: bold; font-size: 13px;
    padding: 4px 8px; background: #fff5e6; border-radius: 4px;
}
#dirty-badge.hidden { display: none; }

.cfg-table { width: 100%; border-collapse: collapse; margin-bottom: 16px; }
.cfg-table th { text-align: left; padding: 6px 12px; font-weight: normal; color: #555; }
.cfg-table td { padding: 4px 8px; }
.cfg-table input[type=number] { width: 100px; padding: 4px 6px; font-family: monospace; }
.cfg-table .range { color: #999; font-size: 12px; }

.action-row { display: flex; gap: 8px; margin-bottom: 12px; }
.placeholder { color: #888; font-style: italic; padding: 24px; text-align: center; background: #fafafa; border-radius: 4px; }
```

- [ ] **Step 2: 烧 LittleFS + 浏览器视觉确认**

Run: `pio run -e esp32cam -t uploadfs`
打开 http://192.168.1.10/ → [设置] → 视觉应该合理（tab 高亮、徽章橙色、按钮对齐）。

- [ ] **Step 3: 提交**

```bash
git add data/style.css
git commit -m "feat(web): styles for settings tabs, dirty badge, cfg tables"
```

---

### Task 15: 设备级集成测试（验收清单）

**Files:** 无新文件，跑 spec §7.2 PR 1 验收清单。

- [ ] **Step 1: 全新 LittleFS 启动测试**

```bash
# 擦 fs（注意：会丢现有 config）
pio run -e esp32cam -t erase
# 烧固件，不烧 fs
pio run -e esp32cam -t upload
# 串口监控
pio device monitor
```

Expected 串口输出：`[config] bootstrapped defaults to /config.json` 或 fs 挂载失败 + 默认注入。打开 /设置 → 系统 tab 显示默认值。

- [ ] **Step 2: 改 state 字段验证立即生效**

让球在板边界附近，把 `frames_out_of_bounds` 改 5 → fault 触发更快；改 30 → 更慢。物理可观察。

- [ ] **Step 3: 改值跨重连验证内存保留**

改值（不保存）→ 关浏览器 → 重新打开 → 字段应保留改动（来自 /api/config 拉取的 runtime）。

- [ ] **Step 4: 保存 + 重启**

[保存到设备] → 串口看到 fs 写入日志 → 软重启 → 改动持久。

- [ ] **Step 5: 重置为已保存**

改一个未保存的值 → [重置为已保存] → 应回到上次保存的值。

- [ ] **Step 6: 损坏 JSON 回退**

```bash
# 通过文件管理 tab 上传一个损坏 json 覆盖 /config.json
echo "{not valid" > config.json
# 上传 config.json 到 /
# 重启
```

Expected: 串口 `[config] parse failed (...) backed up to .broken, restored defaults`；`/config.json.broken` 文件出现在文件管理。

- [ ] **Step 7: 恢复出厂默认**

[恢复出厂默认] → runtime 全部回 baked-in → dirty 徽章亮（saved 还是上次保存的非默认）。

- [ ] **Step 8: 记录结果到 PR 描述**

把上述 7 条结果（pass/fail + 串口截选）粘到 PR description。

- [ ] **Step 9: 准备 PR**

```bash
git push origin feature/tuning
gh pr create --title "feat: tuning page PR 1 — runtime config + system tab" \
             --body-file <(cat <<EOF
Implements PR 1 of docs/superpowers/specs/2026-06-07-tuning-page-design.md

- runtime_config module with thread-safe runtime/saved views
- 5 new /api/config* endpoints  
- panel_settings.htm with 3-tab scaffold and full system tab
- CALIBRATE → WARMUP rename (frees CALIBRATION for PR 2)
- Acceptance checklist results: <paste from Step 8>

PR 2 will add mechanical tab (with calibration) and PID tab (with charts).
EOF
)
```

---

## PR 1 完成定义

- [ ] 全部 14 task commit 链路完整
- [ ] `pio run -e esp32cam` 编译通过
- [ ] 设备级集成测试 7 条全部 pass（Task 15）
- [ ] panel_settings.htm 在浏览器可正常打开，三 tab 可切，系统 tab 6 字段可改并持久化
- [ ] CALIBRATE 全代码库无残留（`grep -rn "CALIBRATE" src lib data test` 应为空）
- [ ] PR 描述含验收清单结果
