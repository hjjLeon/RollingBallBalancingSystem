# 状态页 FPS 显示 + 设置页相机分辨率 — 设计文档

## 1. 概述

为 Web 界面增加两个**互相独立**的小功能：

1. **状态页显示当前相机出帧率** — 在 `panel_status.htm` 表格新增「相机 FPS」一行（数据由 ESP32 端 task_camera_entry 滑动窗口统计）。
2. **设置页（系统 tab）增加相机分辨率选项** — 让用户可在 QVGA (320×240) 和 QQVGA (160×120) 之间切换，**需重启生效**；同时状态页加一行「分辨率」用于确认重启后配置已生效。

核心设计决策：

- **服务端测 FPS**：1Hz 滑动窗口在 `task_camera_entry` 累加，结果通过 `volatile` 全局量供 `/api/status` 读取。避免新增端点、避免客户端算 fps（轮询间隔 1s 与窗口同频，足够）。
- **分辨率存进 `config_t.camera.frame_size`**：与现有 19 个字段同等待遇，UI 直接复用 `data-path` 机制 + dirty/save/revert。
- **重启生效**：相机初始化按 `cfg.camera.frame_size` 决定 `FRAMESIZE_*` 和 PSRAM 双缓冲大小；运行中不支持热切（避免 vision/控制循环/MJPEG 流三方 w/h 不同步的复杂度）。
- **删除编译期 `CAMERA_FRAME_WIDTH/HEIGHT/PIXEL_FORMAT` 宏**：改用 `camera.h` 暴露的 getter 函数。相机是动态尺寸，这些宏已无意义。
- **宽松回退**：`config.json` 里 `camera.frame_size` 字段缺失/类型错/值不在白名单 → 忽略该字段、沿用 baked-in 默认 `"QVGA"`。

## 2. 架构

```
┌────────────────────────────────────────────────────────────────┐
│ 浏览器                                                          │
│  index.html                                                     │
│   └─ iframe → panel_status.htm  ←  新增 2 行 (FPS, 分辨率)        │
│   └─ iframe → panel_settings.htm ← sys tab 新增 <select>        │
└────────────────────────────────────────────────────────────────┘
                       │ HTTP (WebServer)
                       ▼
┌────────────────────────────────────────────────────────────────┐
│ ESP32 后端                                                      │
│                                                                  │
│  tasks.cpp task_camera_entry 改:                                │
│   • 1Hz 滑动窗口累加 fps (volatile g_fps)                       │
│                                                                  │
│  lib/runtime_config/runtime_config.{h,cpp} 改:                   │
│   • config_t 新增子结构 camera { const char* frame_size; }        │
│   • 白名单 {"QVGA","QQVGA"}; 不在白名单 → 忽略                   │
│   • baked_in_from_macros 默认 "QVGA"                            │
│   • to_json_locked() / apply_json_to_config() 同步扩展           │
│                                                                  │
│  src/camera.{h,cpp} 重构:                                       │
│   • int camera_init(const char* frame_size)                     │
│   • 缓存当前 w/h (g_width, g_height), 替代宏                     │
│   • 暴露 int camera_get_width() / camera_get_height() /           │
│             camera_get_pixel_format() getter                    │
│   • PSRAM 双缓冲按当前 w/h × 2 字节重分配                        │
│                                                                  │
│  src/main.cpp 改:                                                │
│   • rc_init() 之后: camera_init(cfg.camera.frame_size)          │
│                                                                  │
│  src/web_api.cpp handle_api_status 改:                          │
│   • 响应新增 fps (int) + resolution (string)                     │
│                                                                  │
│  src/web_stream.cpp + src/tasks.cpp 改:                          │
│   • 引用 CAMERA_FRAME_WIDTH/HEIGHT 宏处改用 getter                │
│                                                                  │
│  data/panel_status.htm 改:                                      │
│   • 表格插 2 行 + updateStatus 写值                              │
│                                                                  │
│  data/panel_settings.htm 改:                                    │
│   • sys tab 「相机」表 + <select data-path="camera.frame_size">   │
└────────────────────────────────────────────────────────────────┘
```

### 文件变更清单

| 文件 | 操作 | 说明 |
|---|---|---|
| `src/config.h` | 修改 | 删除 `CAMERA_FRAME_WIDTH/HEIGHT/PIXEL_FORMAT` 三个宏 |
| `src/camera.h` | 修改 | 新增 `camera_init(const char*)` 签名 + 3 个 getter；保留 `camera_get_latest(out_w, out_h)` |
| `src/camera.cpp` | 重构 | 删宏引用、加 `g_width/g_height` 缓存、按 fs 重新分配 PSRAM 缓冲 |
| `src/main.cpp` | 修改 | `camera_init(cfg.camera.frame_size)` |
| `src/tasks.cpp` | 修改 | task_camera_entry 增 1Hz fps 滑动窗口 + `volatile g_fps` |
| `src/web_api.cpp` | 修改 | `/api/status` 响应加 `fps` + `resolution` |
| `src/web_stream.cpp` | 修改 | 引用宏处改 getter |
| `lib/runtime_config/runtime_config.h` | 修改 | `config_t` 加 `camera` 子结构 |
| `lib/runtime_config/runtime_config.cpp` | 修改 | 默认值 + 白名单 + JSON 序列化/反序列化同步 |
| `data/panel_status.htm` | 修改 | 表格插 2 行 + JS 写值 |
| `data/panel_settings.htm` | 修改 | sys tab 插「相机」表 + select |
| `test/native/test_runtime_config.cpp` | 修改 | 增 4 个 camera 字段相关用例 |

## 3. 数据层

### 3.1 `config_t` 新结构

```cpp
struct config_t {
    // ... 现有 geom / ctrl / state 不动 ...
    struct {
        const char* frame_size;   // "QVGA" (320×240) 或 "QQVGA" (160×120)
    } camera;
};
```

- 字符串而非枚举：JSON 友好（`{"camera":{"frame_size":"QQVGA"}}`），前端 `<select value="...">` 直接绑，省整数↔字符串映射。
- 共 4 子结构、20 字段（旧 19 + 1）。

### 3.2 合法值白名单

```cpp
static const char* VALID_FRAME_SIZES[] = {"QVGA", "QQVGA"};
static const int    FRAME_BYTES[]      = {320*240*2, 160*120*2};
```

（替代现有 `range_d` / `range_u` 表，因为字符串无法用 min/max 表达。）

### 3.3 `baked_in_from_macros()` 扩展

```cpp
d.camera.frame_size = "QVGA";   // 旧设备第一次启动的默认值
```

### 3.4 `apply_json_to_config()` 扩展

```cpp
if (auto c = j["camera"].as<JsonObject>()) {
    if (c["frame_size"].is<const char*>()) {
        const char* v = c["frame_size"].as<const char*>();
        if (is_valid_frame_size(v)) cfg.camera.frame_size = v;
        // 缺字段/类型错/非法值 → 全部忽略，cfg 保持不变
    }
}
```

### 3.5 `to_json_locked()` 扩展

```cpp
auto c = doc["camera"].to<JsonObject>();
c["frame_size"] = g_runtime.camera.frame_size;
```

### 3.6 `/config.json` 完整 Schema (v1)

```json
{
  "version": 1,
  "geom":   { ... 4 字段 ... },
  "ctrl":   { ... 9 字段 ... },
  "state":  { ... 6 字段 ... },
  "camera": { "frame_size": "QVGA" }
}
```

`version` 保持 1（新字段是可选向前兼容的——旧 JSON 缺 `camera` 时启动时填默认 QVGA）。不升 `version` 号。

## 4. 行为层

### 4.1 FPS 测量（task_camera_entry）

```cpp
volatile unsigned g_fps = 0;     // 供 /api/status 读

void task_camera_entry(void* arg) {
    static unsigned long window_start_ms = 0;
    static unsigned      window_count    = 0;
    window_start_ms = millis();

    const TickType_t period = pdMS_TO_TICKS(1000 / CTRL_PERIOD_HZ);
    TickType_t last = xTaskGetTickCount();
    while (true) {
        int slot;
        camera_capture(&slot);
        window_count++;

        if (millis() - window_start_ms >= 1000) {
            g_fps = window_count;
            window_count    = 0;
            window_start_ms = millis();
        }

        xSemaphoreGive(sem_frame_ready);
        vTaskDelayUntil(&last, period);
    }
}
```

- 1Hz 窗口边界整秒刷新（精确度 ±33ms，对人眼无感）
- `g_fps` 用 `volatile` 即可（4 字节 atomic on ESP32），不必加 mutex
- 启动后第 1 个 1s 窗口内 `/api/status` 返回 0；不视为错误

### 4.2 `camera_init(const char* frame_size)`

```cpp
int camera_init(const char* frame_size) {
    framesize_t fs;
    int w, h;
    if (strcmp(frame_size, "QQVGA") == 0) { fs = FRAMESIZE_QQVGA; w=160; h=120; }
    else                                  { fs = FRAMESIZE_QVGA;  w=320; h=240; }
    // 默认/未知值 → QVGA,沿用宽松回退

    camera_config_t config = { ... };
    config.frame_size = fs;
    // 其它字段不动

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return -1;

    // 双保险:set_framesize 会重新配置 sensor 输出尺寸
    sensor_t* s = esp_camera_sensor_get();
    s->set_framesize(s, fs);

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

### 4.3 getter

```cpp
// camera.h
int camera_get_width();        // 缓存的当前 w
int camera_get_height();       // 缓存的当前 h
pixformat_t camera_get_pixel_format();  // 当前固定 PIXFORMAT_RGB565
```

### 4.4 `camera_get_latest(out_w, out_h)`

```cpp
const uint16_t* camera_get_latest(int* out_w, int* out_h) {
    if (out_w) *out_w = g_width;
    if (out_h) *out_h = g_height;
    return (const uint16_t*)fb_buf[latest_slot];
}
```

### 4.5 `main.cpp` 启动顺序

```cpp
rc_init();   // 必须先于 camera_init,后者要读 cfg.camera.frame_size
...
config_t cfg = rc_get_snapshot();
if (camera_init(cfg.camera.frame_size) != 0) {
    Serial.println("[main] camera_init failed, halting");
    while (true) vTaskDelay(1000);
}
```

### 4.6 `/api/status` 响应

```json
{
  "state": "BALANCE",
  "x": 0.123, "y": -0.045,
  "ax": 0.002, "ay": -0.001,
  "s0": 89.7, "s1": 90.2, "s2": 90.0,
  "fps": 29,
  "resolution": "QVGA"
}
```

### 4.7 前端 — `panel_status.htm`

表格（紧跟 `state` badge 后、原 `X` 之前）插 2 行：

```html
<tr><th>相机 FPS</th>    <td id="fps">--</td></tr>
<tr><th>分辨率</th>      <td id="res">--</td></tr>
```

JS 增：

```js
document.getElementById('fps').textContent = (typeof s.fps === 'number') ? s.fps : '--';
document.getElementById('res').textContent = s.resolution || '--';
```

### 4.8 前端 — `panel_settings.htm` sys tab

在「状态机阈值」`<table>` 之前插：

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

- 复用 `data-path` 机制 → 自动走 `schedulePatch()` 250ms 防抖 + dirty 状态
- 「需重启生效」写在范围列，沿用现有 `td.range` 灰色提示样式
- 不需额外 JS

## 5. 错误处理

| 场景 | 行为 |
|---|---|
| `config.json` 缺 `camera.frame_size` 字段 | 走 baked-in 默认 `"QVGA"`；启动正常 |
| `camera.frame_size` 类型错（如 42 / null） | `apply_json_to_config` 忽略，不写 cfg |
| `camera.frame_size` 值不在白名单 | `apply_json_to_config` 忽略，不写 cfg；Serial 打 `[config] camera.frame_size invalid, fallback` |
| `camera_init` PSRAM 分配失败 | 返回 -2；`main.cpp` 打 `[main] camera_init failed, halting` 并死循环（沿用现有失败行为） |
| `camera_init` esp_camera_init 失败 | 返回 -1；同上 |
| `task_camera_entry` 第 1 个 1s 窗口未满 | `g_fps = 0`；前端不视为错误 |
| 前端收到旧固件响应（无 `fps`/`resolution` 字段） | 显示 `--` |

## 6. 测试

### 6.1 单元测试 (`test/native/test_runtime_config.cpp` 扩展)

```cpp
TEST_CASE("apply_json_to_config: camera.frame_size valid") {
    config_t cfg{};
    cfg.camera.frame_size = "QVGA";   // 起手默认
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":\"QQVGA\"}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    CHECK(strcmp(cfg.camera.frame_size, "QQVGA") == 0);
}

TEST_CASE("apply_json_to_config: camera.frame_size invalid → ignored") {
    config_t cfg{};
    cfg.camera.frame_size = "QVGA";
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":\"FOO\"}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    CHECK(strcmp(cfg.camera.frame_size, "QVGA") == 0);   // 保持原值
}

TEST_CASE("apply_json_to_config: camera.frame_size wrong type → ignored") {
    config_t cfg{};
    cfg.camera.frame_size = "QVGA";
    StaticJsonDocument<128> doc;
    deserializeJson(doc, "{\"camera\":{\"frame_size\":42}}");
    apply_json_to_config(doc.as<JsonObject>(), cfg);
    CHECK(strcmp(cfg.camera.frame_size, "QVGA") == 0);
}

TEST_CASE("to_json_locked contains camera.frame_size") {
    rc_reset_to_defaults();
    JsonDocument doc = rc_to_json();
    CHECK(doc["camera"]["frame_size"].as<const char*>() != nullptr);
    CHECK(strcmp(doc["camera"]["frame_size"].as<const char*>(), "QVGA") == 0);
}
```

### 6.2 集成验证（手动）

1. 写 `{"camera":{"frame_size":"QQVGA"}}` 到 `/config.json`（OTA 上传或串口命令），重启
2. 串口确认 `[main] camera_init OK (160x120)`
3. 浏览器 `/api/status` 看 `resolution: "QQVGA"`,`fps: ~30`
4. 打开 MJPEG 流 → 画面明显缩小（160×120）
5. 设置页 dropdown 切回 QVGA → 点 [保存到设备] → dirty 徽章消失
6. 点 [重启设备] → 验证重启后 `resolution: "QVGA"`,MJPEG 画面恢复 320×240

## 7. 不在范围内（YAGNI）

- ❌ 运行时热切分辨率（不重启）
- ❌ QVGA / QQVGA 以外的尺寸（VGA/SVGA/UXGA 等）
- ❌ FPS 抖动可视化（瞬时值/平滑）
- ❌ QQVGA 下 vision HSV 阈值/最小像素数 (`VISION_MIN_PIXELS`) 的自动重调（后续单独任务）
- ❌ 不同分辨率下 JPEG 质量参数独立设置
- ❌ `camera.frame_size` 之外的相机参数（亮度/对比度/翻转等）
- ❌ `config.json` `version` 升级（v1 向前兼容新可选字段够用）
