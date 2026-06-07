# 状态页 FPS 显示 + 设置页相机分辨率 — 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 Web 状态页新增「相机 FPS」与「分辨率」显示，在设置页系统 tab 新增相机分辨率下拉（QVGA / QQVGA，重启生效），后端通过 `config_t.camera.frame_size` 字段持久化。

**Architecture:** 后端两改动互不耦合 — `task_camera_entry` 加 1Hz 滑动窗口计 fps（`volatile` 全局量供 `/api/status` 读）；`config_t` 加 `camera` 子结构存储分辨率字符串，`camera_init()` 改签名按字符串重选 `FRAMESIZE_*` 并重分配 PSRAM 双缓冲。前端复用现有 `data-path` 机制 + 状态表格模板。

**Tech Stack:** ESP32 Arduino + FreeRTOS、PlatformIO 6.1.18、Unity (native test)、LittleFS、ArduinoJson v7。

**Spec:** `docs/superpowers/specs/2026-06-08-status-fps-and-camera-resolution-design.md`

**Project caveats:**
- `pio test -e native` 在本机因 g++ 不在 PATH 报 pre-existing 错误（不影响本计划的"写测试"步骤；验证以 `pio run -e esp32cam` 编译为主；如未来 native test 通了再补跑）。
- 通信走 WiFi OTA（`upload_port = 192.168.1.10`），烧录用 `pio run -t upload --upload-port 192.168.1.10`。

---

## File Structure

| 文件 | 操作 | 责任 |
|---|---|---|
| `lib/runtime_config/runtime_config.h` | 修改 | `config_t` 加 `camera` 子结构 |
| `lib/runtime_config/runtime_config.cpp` | 修改 | 默认值、白名单、JSON 同步 |
| `src/camera.h` | 修改 | 新签名 `camera_init(const char*)`、getter、`frame_size_str_to_enum` 公开 |
| `src/camera.cpp` | 重构 | 按 fs 重分配 PSRAM、缓存 w/h |
| `src/config.h` | 修改 | 删除 3 个相机宏 |
| `src/main.cpp` | 修改 | 传 `cfg.camera.frame_size` 给 `camera_init` |
| `src/tasks.h` | 修改 | 声明 `extern volatile unsigned g_fps` |
| `src/tasks.cpp` | 修改 | `task_camera_entry` 加 1Hz 窗口 |
| `src/web_api.cpp` | 修改 | `/api/status` 响应加 `fps` + `resolution` |
| `data/panel_status.htm` | 修改 | 表格加 2 行 + JS 写值 |
| `data/panel_settings.htm` | 修改 | sys tab 加 `camera-table` |
| `test/test_runtime_config/test_runtime_config.cpp` | 修改 | 4 个 camera 字段用例 |
| `test/test_camera_helpers/test_camera_helpers.cpp` | 新增 | `frame_size_str_to_enum` 用例 |

---

## Task 1: 扩展 `config_t` 加 `camera.frame_size` 字段（TDD）

**Files:**
- Modify: `lib/runtime_config/runtime_config.h:5-28`
- Modify: `lib/runtime_config/runtime_config.cpp:6-25, 119-141, 146-164, 167-193`
- Test: `test/test_runtime_config/test_runtime_config.cpp`

- [ ] **Step 1.1: 在 `config_t` 加 `camera` 子结构**

打开 `lib/runtime_config/runtime_config.h`, 在 `state` 子结构后加:

```cpp
    struct {
        const char* frame_size;   // "QVGA" (320×240) 或 "QQVGA" (160×120)
    } camera;
```

打开 `lib/runtime_config/runtime_config.cpp`, 在 `R_FRAMES_RC` 之后加白名单声明:

```cpp
static const char* VALID_FRAME_SIZES[] = {"QVGA", "QQVGA"};
static bool is_valid_frame_size(const char* s) {
    if (!s) return false;
    for (auto v : VALID_FRAME_SIZES) if (strcmp(s, v) == 0) return true;
    return false;
}
```

- [ ] **Step 1.2: 写 4 个失败测试**

打开 `test/test_runtime_config/test_runtime_config.cpp`, 在文件顶部加 `#include <cstring>`, 然后在 `int main(...)` 之前、`test_rc_to_json_completeness` 之后加 4 个测试:

```cpp
void test_baked_in_camera_default_is_qvga() {
    config_t d = baked_in_from_macros();
    TEST_ASSERT_NOT_NULL(d.camera.frame_size);
    TEST_ASSERT_EQUAL_STRING("QVGA", d.camera.frame_size);
}

void test_apply_json_camera_frame_size_valid() {
    config_t cfg = baked_in_from_macros();
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":\"QQVGA\"}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    TEST_ASSERT_EQUAL_STRING("QQVGA", cfg.camera.frame_size);
}

void test_apply_json_camera_frame_size_invalid_string_ignored() {
    config_t cfg = baked_in_from_macros();
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":\"FOO\"}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    TEST_ASSERT_EQUAL_STRING("QVGA", cfg.camera.frame_size);  // 保持 baked-in 默认
}

void test_apply_json_camera_frame_size_wrong_type_ignored() {
    config_t cfg = baked_in_from_macros();
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":42}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    TEST_ASSERT_EQUAL_STRING("QVGA", cfg.camera.frame_size);
}
```

在 `int main` 的 `RUN_TEST` 列表后加:

```cpp
    RUN_TEST(test_baked_in_camera_default_is_qvga);
    RUN_TEST(test_apply_json_camera_frame_size_valid);
    RUN_TEST(test_apply_json_camera_frame_size_invalid_string_ignored);
    RUN_TEST(test_apply_json_camera_frame_size_wrong_type_ignored);
```

- [ ] **Step 1.3: 跑测试确认 RED**

Run: `pio test -e native -f test_runtime_config`（如失败：g++ PATH 问题，按 caveat 跳过编译验证，跳到 1.4）
Expected: `test_baked_in_camera_default_is_qvga` FAIL（`frame_size` 是 nullptr 引起 `TEST_ASSERT_NOT_NULL` 失败）。其他测试因类似原因 FAIL。

- [ ] **Step 1.4: 实现 — 默认值 + JSON 应用 + 序列化**

打开 `lib/runtime_config/runtime_config.cpp`:

(a) `baked_in_from_macros()` 函数体末尾、`return d;` 之前加:
```cpp
    d.camera.frame_size = "QVGA";
```

(b) `apply_json_to_config()` 函数体末尾、`}` 之前加:
```cpp
    if (auto c = j["camera"].as<JsonObject>()) {
        if (c["frame_size"].is<const char*>()) {
            const char* v = c["frame_size"].as<const char*>();
            if (is_valid_frame_size(v)) cfg.camera.frame_size = v;
        }
    }
```

(c) `to_json_locked()` 函数体末尾、`return doc;` 之前加:
```cpp
    auto c = doc["camera"].to<JsonObject>();
    c["frame_size"] = g_runtime.camera.frame_size;
```

- [ ] **Step 1.5: 跑测试确认 GREEN**

Run: `pio test -e native -f test_runtime_config`（PATH 问题跳过时，目测代码 + 等同 1.4 逻辑对照 1.2 用例确认）
Expected: 4 个新测试 PASS；现有 11 个测试仍 PASS（无 regression）

- [ ] **Step 1.6: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add lib/runtime_config/ test/test_runtime_config/
git -c core.autocrlf=false commit -m "feat(config): add camera.frame_size (QVGA/QQVGA whitelist)

- config_t gains camera sub-struct with frame_size string field
- Default QVGA from baked-in
- apply_json_to_config validates against {QVGA, QQVGA} whitelist;
  unknown value or wrong type is silently ignored
- to_json_locked emits camera.frame_size
- 4 new Unity tests cover default, valid, invalid-string, wrong-type
"
```

---

## Task 2: `camera.cpp` 加 `frame_size_str_to_enum` 公开 helper（TDD）

**Files:**
- Modify: `src/camera.h:27-33`
- Modify: `src/camera.cpp:10-48`
- Test: `test/test_camera_helpers/test_camera_helpers.cpp`（新建）

- [ ] **Step 2.1: 在 `camera.h` 声明新函数**

打开 `src/camera.h`, 在 `int camera_init();` 之前加:

```cpp
// 把字符串映射为 esp_camera framesize_t；未知值回退 FRAMESIZE_QVGA
framesize_t frame_size_str_to_enum(const char* s);
```

注: `framesize_t` 来自 `<esp_camera.h>`, 头文件已 include。

- [ ] **Step 2.2: 写失败测试**

创建 `test/test_camera_helpers/test_camera_helpers.cpp`:

```cpp
#include <unity.h>
#include "camera.h"

void setUp(void) {}
void tearDown(void) {}

void test_frame_size_str_qvga() {
    TEST_ASSERT_EQUAL(FRAMESIZE_QVGA, frame_size_str_to_enum("QVGA"));
}
void test_frame_size_str_qqvga() {
    TEST_ASSERT_EQUAL(FRAMESIZE_QQVGA, frame_size_str_to_enum("QQVGA"));
}
void test_frame_size_str_unknown_falls_back_qvga() {
    TEST_ASSERT_EQUAL(FRAMESIZE_QVGA, frame_size_str_to_enum("FOO"));
    TEST_ASSERT_EQUAL(FRAMESIZE_QVGA, frame_size_str_to_enum(nullptr));
    TEST_ASSERT_EQUAL(FRAMESIZE_QVGA, frame_size_str_to_enum(""));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_frame_size_str_qvga);
    RUN_TEST(test_frame_size_str_qqvga);
    RUN_TEST(test_frame_size_str_unknown_falls_back_qvga);
    return UNITY_END();
}
```

- [ ] **Step 2.3: 跑测试确认 RED**

Run: `pio test -e native -f test_camera_helpers`
Expected: 3 个测试全部 FAIL（undefined reference to `frame_size_str_to_enum`）

- [ ] **Step 2.4: 在 `camera.cpp` 实现**

打开 `src/camera.cpp`, 在 `int camera_init()` 之前加:

```cpp
framesize_t frame_size_str_to_enum(const char* s) {
    if (s && strcmp(s, "QQVGA") == 0) return FRAMESIZE_QQVGA;
    return FRAMESIZE_QVGA;   // 默认/未知值/空
}
```

(需 `#include <cstring>` — 文件已 include)

- [ ] **Step 2.5: 跑测试确认 GREEN**

Run: `pio test -e native -f test_camera_helpers`
Expected: 3 个测试 PASS

- [ ] **Step 2.6: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add src/camera.h src/camera.cpp test/test_camera_helpers/
git -c core.autocrlf=false commit -m "feat(camera): expose frame_size_str_to_enum helper

Maps {QVGA, QQVGA} strings to esp_camera framesize_t enum.
Unknown / null / empty falls back to QVGA.
"
```

---

## Task 3: 重构 `camera_init` 接受 frame_size 字符串 + 加 getter + 删宏

**Files:**
- Modify: `src/camera.h:27-33`
- Modify: `src/camera.cpp:6-67`
- Modify: `src/config.h:18-21`

- [ ] **Step 3.1: 改 `camera_init` 签名 + 加 getter 声明**

打开 `src/camera.h`:

(a) 把 `int camera_init();` 改为:
```cpp
int camera_init(const char* frame_size);
```

(b) 在 `camera_release` 之后、`#ifdef __cplusplus` 之前加 3 个 getter:
```cpp
// 当前生效的尺寸/格式(由 camera_init 设定)
int camera_get_width();
int camera_get_height();
pixformat_t camera_get_pixel_format();
```

- [ ] **Step 3.2: 重写 `camera.cpp` 内部**

打开 `src/camera.cpp`:

(a) 把 `static volatile int latest_slot` 后面加:
```cpp
static int g_width  = 0;
static int g_height = 0;
```

(b) 完整重写 `camera_init`:

```cpp
int camera_init(const char* frame_size) {
    framesize_t fs = frame_size_str_to_enum(frame_size);
    int w = (fs == FRAMESIZE_QQVGA) ? 160 : 320;
    int h = (fs == FRAMESIZE_QQVGA) ? 120 : 240;

    camera_config_t config;
    memset(&config, 0, sizeof(config));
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
    config.frame_size = fs;
    config.jpeg_quality = 12;
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return -1;
    // 注: esp_camera_init 已应用 config.frame_size

    int bytes = w * h * 2;
    for (int i = 0; i < 2; i++) {
        fb_buf[i] = (uint8_t*)ps_malloc(bytes);
        if (!fb_buf[i]) return -2;
    }
    g_width  = w;
    g_height = h;
    return 0;
}
```

(c) `camera_capture` 内的 `size_t bytes = ...` 改为:
```cpp
    size_t bytes = g_width * g_height * 2;
```

(d) `camera_get_latest` 改为:
```cpp
const uint16_t* camera_get_latest(int* out_w, int* out_h) {
    if (out_w) *out_w = g_width;
    if (out_h) *out_h = g_height;
    return (const uint16_t*)fb_buf[latest_slot];
}
```

(e) 文件末尾加 getter 实现:
```cpp
int camera_get_width()        { return g_width; }
int camera_get_height()       { return g_height; }
pixformat_t camera_get_pixel_format() { return PIXFORMAT_RGB565; }
```

- [ ] **Step 3.3: 删 `config.h` 里的 3 个相机宏**

打开 `src/config.h`, 删:
```cpp
// === 硬件：相机 ===
#define CAMERA_FRAME_WIDTH  320
#define CAMERA_FRAME_HEIGHT 240
#define CAMERA_PIXEL_FORMAT RGB565
```

注: 这 3 个宏在整个项目里**只在 `camera.cpp` 内部使用**(已确认 grep),删除对其它文件无影响。

- [ ] **Step 3.4: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译成功(因为 `main.cpp` 还没改 `camera_init()` 签名,会先报签名不匹配 — 报也正常,Task 4 会修)

如报 `undefined reference to g_width/g_height` 之类 → 漏步骤,回 3.2。

- [ ] **Step 3.5: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add src/camera.h src/camera.cpp src/config.h
git -c core.autocrlf=false commit -m "refactor(camera): camera_init takes frame_size, drop compile-time macros

- camera_init signature now takes const char* frame_size
- Reallocates PSRAM double buffers based on chosen framesize
- Caches w/h in g_width/g_height statics; camera_get_latest uses them
- Exposes camera_get_width/height/pixel_format() getters in header
- Removes CAMERA_FRAME_WIDTH/HEIGHT/PIXEL_FORMAT from config.h
  (they were only referenced inside camera.cpp, now obsolete)
"
```

---

## Task 4: `main.cpp` 把 `cfg.camera.frame_size` 传给 `camera_init`

**Files:**
- Modify: `src/main.cpp`（camera_init 调用点）

- [ ] **Step 4.1: 找到调用点**

打开 `src/main.cpp`, 找到 `camera_init();` 调用。

- [ ] **Step 4.2: 改为传 frame_size**

```cpp
// 旧: camera_init();
// 新:
config_t cfg_boot = rc_get_snapshot();
if (camera_init(cfg_boot.camera.frame_size) != 0) {
    Serial.println("[main] camera_init failed, halting");
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
}
```

注: 顶头应已有 `rc_init()` 调用,确认它在 `camera_init` 之前。如不是,调整顺序(但通常已经是这个顺序)。

- [ ] **Step 4.3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译成功

- [ ] **Step 4.4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add src/main.cpp
git -c core.autocrlf=false commit -m "feat(main): pass cfg.camera.frame_size to camera_init

Reads the resolution setting from runtime config and forwards to camera_init.
Falls back to QVGA on init failure (existing failure path, just logged clearly).
"
```

---

## Task 5: `task_camera_entry` 加 1Hz FPS 滑动窗口

**Files:**
- Modify: `src/tasks.h`
- Modify: `src/tasks.cpp:16-33`

- [ ] **Step 5.1: 在 `tasks.h` 声明全局量**

打开 `src/tasks.h`, 在 `extern SemaphoreHandle_t sem_frame_ready;` 之后加:

```cpp
// 1Hz 滑动窗口测得的相机实际出帧率 (volatile, 4-byte atomic on ESP32)
extern volatile unsigned g_fps;
```

- [ ] **Step 5.2: 在 `tasks.cpp` 定义并实现窗口**

打开 `src/tasks.cpp`:

(a) 在 `SemaphoreHandle_t sem_frame_ready = nullptr;` 之后加:
```cpp
volatile unsigned g_fps = 0;   // 1Hz 刷新
```

(b) 重写 `task_camera_entry`:

```cpp
void task_camera_entry(void* arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000 / CTRL_PERIOD_HZ);
    TickType_t last = xTaskGetTickCount();

    unsigned long window_start_ms = millis();
    unsigned      window_count    = 0;

    while (true) {
        int slot;
        camera_capture(&slot);
        window_count++;

        unsigned long now = millis();
        if (now - window_start_ms >= 1000) {
            g_fps = window_count;
            window_count    = 0;
            window_start_ms = now;
        }

        xSemaphoreGive(sem_frame_ready);
        vTaskDelayUntil(&last, period);
    }
}
```

- [ ] **Step 5.3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译成功

- [ ] **Step 5.4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add src/tasks.h src/tasks.cpp
git -c core.autocrlf=false commit -m "feat(tasks): measure camera FPS via 1Hz sliding window

- g_fps global (volatile unsigned) updated once per second
- task_camera_entry increments window_count each successful capture
- Reflects real capture rate, not target rate (drops show as <30)
"
```

---

## Task 6: `/api/status` 响应加 `fps` + `resolution`

**Files:**
- Modify: `src/web_api.cpp:198-213`

- [ ] **Step 6.1: 找到 `handle_api_status`**

打开 `src/web_api.cpp`, 找到:
```cpp
static void handle_api_status(WebServer& server) {
    StateSnapshot s = snapshot_get();
    JsonDocument doc;
    doc["state"] = state_name(s.state);
    doc["x"] = s.x_norm;
    doc["y"] = s.y_norm;
    doc["ax"] = s.alpha_x;
    doc["ay"] = s.alpha_y;
    doc["s0"] = s.angles_deg[0];
    doc["s1"] = s.angles_deg[1];
    doc["s2"] = s.angles_deg[2];
    ...
```

- [ ] **Step 6.2: 加 `fps` 和 `resolution` 字段**

```cpp
static void handle_api_status(WebServer& server) {
    StateSnapshot s = snapshot_get();
    config_t cfg = rc_get_snapshot();
    JsonDocument doc;
    doc["state"] = state_name(s.state);
    doc["x"] = s.x_norm;
    doc["y"] = s.y_norm;
    doc["ax"] = s.alpha_x;
    doc["ay"] = s.alpha_y;
    doc["s0"] = s.angles_deg[0];
    doc["s1"] = s.angles_deg[1];
    doc["s2"] = s.angles_deg[2];
    doc["fps"] = g_fps;
    doc["resolution"] = cfg.camera.frame_size;

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}
```

注: 顶部应已有 `#include "runtime_config.h"` 和 `#include "tasks.h"` 的引用 — 如缺,从 `src/main.cpp`/`src/tasks.cpp` 头部复制 include 行。

- [ ] **Step 6.3: 编译验证**

Run: `pio run -e esp32cam`
Expected: 编译成功

- [ ] **Step 6.4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add src/web_api.cpp
git -c core.autocrlf=false commit -m "feat(api): /api/status exposes fps and resolution

- fps: int, real camera capture rate from task_camera_entry 1Hz window
- resolution: string {QVGA, QQVGA} from runtime config
- Both fields safe to omit on parse in older clients (-- fallback)
"
```

---

## Task 7: 前端 `panel_status.htm` 加 2 行表格

**Files:**
- Modify: `data/panel_status.htm`

- [ ] **Step 7.1: 找到表格**

打开 `data/panel_status.htm`, 找到现有 `<table>` 块(在 `<div class="status-row">` 之后):

```html
<table>
    <tr><th>X (归一化)</th><td id="x">--</td></tr>
    ...
```

- [ ] **Step 7.2: 在第一个 `<tr><th>X` 之前插 2 行**

```html
<tr><th>相机 FPS</th>    <td id="fps">--</td></tr>
<tr><th>分辨率</th>      <td id="res">--</td></tr>
```

- [ ] **Step 7.3: 在 `updateStatus` 里加写值**

找到:
```js
        document.getElementById('s2').textContent = s.s2.toFixed(1) + '°';
    });
}
```

在它之前加:
```js
        document.getElementById('fps').textContent = (typeof s.fps === 'number') ? s.fps : '--';
        document.getElementById('res').textContent = s.resolution || '--';
```

- [ ] **Step 7.4: 视觉核对**

打开 `data/panel_status.htm` 确认改动:
- 表格第 1、2 行是「相机 FPS」「分辨率」
- JS 里 `s.fps` / `s.resolution` 正确处理缺失/类型错

- [ ] **Step 7.5: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add data/panel_status.htm
git -c core.autocrlf=false commit -m "feat(web): status page shows camera FPS and resolution

- Two new table rows: 相机 FPS, 分辨率
- 1Hz updateStatus writes values; -- fallback if missing
"
```

---

## Task 8: 前端 `panel_settings.htm` sys tab 加 camera-table

**Files:**
- Modify: `data/panel_settings.htm:130-152`

- [ ] **Step 8.1: 找到 sys tab 的「状态机阈值」表**

打开 `data/panel_settings.htm`, 找到 `<div class="tab-pane hidden" data-pane="sys">` 和它里面的 `<h3>状态机阈值</h3>` + `<table class="cfg-table">`。

- [ ] **Step 8.2: 在「状态机阈值」`<h3>` 之前插新表**

```html
<h3>相机</h3>
<table class="cfg-table" id="camera-table">
    <tr><th>分辨率</th>
        <td>
          <select data-path="camera.frame_size">
            <option value="QVGA">QVGA (320×240)</option>
            <option value="QQVGA">QQVGA (160×120)</option>
          </select>
        </td>
        <td class="range">需重启生效</td>
    </tr>
</table>
```

- [ ] **Step 8.3: 视觉核对**

打开 `data/panel_settings.htm` 确认:
- sys tab 现在顶部是「相机」表,下面是「状态机阈值」表
- `<select>` 用了 `data-path="camera.frame_size"`,与现有 4 字段同模式

- [ ] **Step 8.4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem"
git add data/panel_settings.htm
git -c core.autocrlf=false commit -m "feat(web): settings sys tab adds camera resolution select

- New 相机 table with <select> bound to camera.frame_size
- Reuses existing data-path + schedulePatch() mechanism (no extra JS)
- '需重启生效' shown in range column for clarity
"
```

---

## Task 9: 端到端集成验证

**Files:** (无 — 仅验证)

- [ ] **Step 9.1: 完整编译**

Run: `pio run -e esp32cam`
Expected: 编译成功, 无 warning（除 esp32 库本身）

- [ ] **Step 9.2: OTA 烧录**

Run: `pio run -t upload --upload-port 192.168.1.10`
Expected: 上传成功,设备自动重启

- [ ] **Step 9.3: 串口核对（首次启动，QVGA 默认）**

Run: 串口 monitor (PlatformIO 监视器或串口工具)
Expected:
- 启动 2s 内**没有** `CAMERA INIT FAILED` 字样（`camera_init` 失败才会打这条）
- 大约 1s 后开始看到 task_debug_entry 的 5Hz 状态行(`1234 BALANCE x=...` 之类)
- 没有 reboot loop（说明 `vTaskDelay` 死循环分支没进入）

- [ ] **Step 9.4: 浏览器核对 fps / resolution**

打开 `http://192.168.1.10/panel_status`, 等待 2s。
Expected: 
- 看到「相机 FPS」数字跳动,稳定在 ~30
- 看到「分辨率」= `QVGA`

- [ ] **Step 9.5: API 核对**

```bash
curl http://192.168.1.10/api/status | python -m json.tool
```
Expected: 看到 `"fps": 30` (或 29), `"resolution": "QVGA"`

- [ ] **Step 9.6: MJPEG 流核对（QVGA）**

打开 `http://192.168.1.10/panel_status` 点「开启视频」。
Expected: 视频流画面是 320×240 大小(QVGA)

- [ ] **Step 9.7: 切换 QQVGA + 重启**

(a) 打开 `http://192.168.1.10/panel_settings`,切到「系统」tab
(b) 选「QQVGA (160×120)」
(c) 点「保存到设备」 — dirty 徽章消失
(d) 点「重启设备」,确认重启提示
Expected: 设备重启

- [ ] **Step 9.8: 验证 QQVGA 生效**

(a) 串口看是否启动正常
(b) `curl /api/status` 看 `resolution: "QQVGA"`
(c) 打开 MJPEG 流看画面明显缩小(160×120)
(d) fps 仍应是 ~30 (因为是 control rate 驱动,不是 sensor rate)

- [ ] **Step 9.9: 切回 QVGA**

重复 9.7 但选 QVGA,验证可逆。

- [ ] **Step 9.10: 提交验证记录（可选）**

如有意外发现,作为新提交;否则无需提交。

---

## Done Criteria

- [ ] 9 个 git 提交,每个独立可编译可回滚
- [ ] `pio run -e esp32cam` 通过
- [ ] 状态页显示 fps(~30)和 resolution
- [ ] 设置页 dropdown 可改,保存重启后生效
- [ ] QVGA ↔ QQVGA 切换无异常,MJPEG 画面大小对应变化
- [ ] 非法值（手改 /config.json 写 `"FOO"`）→ 设备仍正常启动,默认 QVGA

## YAGNI 边界（实施时**不**做）

- ❌ 运行时热切分辨率（重启是 spec 明确决定）
- ❌ QVGA / QQVGA 之外的尺寸
- ❌ FPS 抖动可视化（瞬时值/平滑）
- ❌ QQVGA 下 `VISION_MIN_PIXELS` 重调
- ❌ 不同分辨率下 JPEG 质量参数独立设置
- ❌ `config.json` `version` 升级（v1 向前兼容新可选字段够用）
- ❌ 旧 PSRAM 缓冲在 `camera_init` 失败时的 free（开机只 init 一次,BSS 自动清零）
