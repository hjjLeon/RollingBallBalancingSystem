# 系统信息 Tab 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 SPA Web 界面新增第 4 个导航 tab「系统信息」，展示固件版本/CPU/内存/Flash/文件系统/网络/运行时长。

**Architecture:** 后端新增单一 API 端点 `/api/sysinfo`（JSON），前端新增 `panel_sysinfo.htm`（卡片式布局 + fetch），通过 iframe 嵌入现有 SPA。CPU 使用率通过 FreeRTOS idle hook 反算。遵循现有代码模式：静态路由 → LittleFS 文件服务，API 路由 → ArduinoJson 序列化。

**Tech Stack:** ESP32 Arduino SDK、ArduinoJson v7、LittleFS、Vanilla JS + CSS Grid

---

## 文件结构

| 文件 | 职责 |
|------|------|
| `src/config.h` | 新增 `FW_VERSION` 版本宏 — 真理之源 |
| `src/web_api.cpp` | 新增 `handle_api_sysinfo()` 处理器 + idle hook 回调 — 系统信息收集与 JSON 序列化 |
| `src/web_stream.cpp` | 新增 `/panel_sysinfo` 页面路由 + `/api/sysinfo` API 路由 — 路由注册 |
| `data/panel_sysinfo.htm` *(新)* | 系统信息面板 — 卡片式布局 + fetch + DOM 渲染 |
| `data/index.html` | 导航栏新增第 4 个按钮 — SPA 容器 |
| `data/style.css` | 新增 `.info-grid` + `.info-card` + `.info-table` 样式 — 视觉层 |

`src/web_api.h` 无需修改（`web_api_register(server)` 签名不变）。

---

### Task 1: 添加固件版本号宏

**Files:**
- Modify: `src/config.h`

- [ ] **Step 1: 在 config.h 末尾添加 FW_VERSION**

在 `#define API_PATH_MAX 128` 之后添加：

```cpp
// === 固件版本 ===
#define FW_VERSION "1.0.0"  // 每次发布手动递增
```

- [ ] **Step 2: 提交**

```bash
git add src/config.h
git commit -m "feat: add FW_VERSION macro to config.h"
```

---

### Task 2: 实现 /api/sysinfo 处理器

**Files:**
- Modify: `src/web_api.cpp`

此任务为核心后端变更，在现有 `web_api.cpp` 中新增：
1. 系统信息收集函数 `collect_sysinfo(JsonDocument& doc)`
2. HTTP 处理器 `handle_api_sysinfo(WebServer& server)`
3. 路由注册 `server.on("/api/sysinfo", ...)`

- [ ] **Step 1: 在 web_api.cpp 顶部添加需要的 include**

在现有 `#include "config.h"` 之后添加：

```cpp
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_timer.h>
#include <WiFi.h>
```

- [ ] **Step 2: 在 web_api.cpp 匿名命名空间中添加 CPU idle hook 与辅助函数**

在文件顶部（`// --- 状态 API ---` 注释之前）添加：

```cpp
// === CPU 使用率跟踪（idle hook 方式） ===
static volatile unsigned long idle_tick_core0 = 0;
static volatile unsigned long idle_tick_core1 = 0;

static bool IRAM_ATTR idle_hook_core0(void) {
    idle_tick_core0++;
    return true;  // true = 继续调用默认 idle hook
}

static bool IRAM_ATTR idle_hook_core1(void) {
    idle_tick_core1++;
    return true;
}

static unsigned long last_wall_ticks = 0;
static unsigned long last_idle_sum = 0;

// 返回 0–100 的 CPU 使用率百分比；首次调用返回 -1
static int calc_cpu_usage_pct() {
    TickType_t now = xTaskGetTickCount();
    unsigned long wall_delta = 0;
    if (now > last_wall_ticks) {
        wall_delta = now - last_wall_ticks;
    }
    last_wall_ticks = now;

    unsigned long idle_sum = idle_tick_core0 + idle_tick_core1;
    unsigned long idle_delta = 0;
    if (idle_sum > last_idle_sum) {
        idle_delta = idle_sum - last_idle_sum;
    }
    last_idle_sum = idle_sum;

    // 双核：wall_delta * 2 个 tick，idle 占比 = idle_delta / (wall_delta * 2)
    if (wall_delta == 0) return -1;  // 首次调用 / 两次调用间距太短
    unsigned long total_slots = wall_delta * 2;
    if (idle_delta > total_slots) idle_delta = total_slots;  // 防溢出
    return (int)(100 - (idle_delta * 100 / total_slots));
}

// uptime 格式化: millis() → "Xd Xh Xm Xs"
static String format_uptime() {
    unsigned long sec = millis() / 1000;
    unsigned long days = sec / 86400;
    sec %= 86400;
    unsigned long hours = sec / 3600;
    sec %= 3600;
    unsigned long mins = sec / 60;
    sec %= 60;
    char buf[32];
    if (days > 0) {
        snprintf(buf, sizeof(buf), "%lud %luh %lum %lus", days, hours, mins, sec);
    } else {
        snprintf(buf, sizeof(buf), "%luh %lum %lus", hours, mins, sec);
    }
    return String(buf);
}

// Flash mode 枚举 → 字符串
static const char* flash_mode_str() {
    FlashMode_t m = ESP.getFlashChipMode();
    switch (m) {
        case FM_QIO:       return "QIO";
        case FM_QOUT:      return "QOUT";
        case FM_DIO:       return "DIO";
        case FM_DOUT:      return "DOUT";
        case FM_FAST_READ: return "FAST_READ";
        case FM_SLOW_READ: return "SLOW_READ";
        default:           return "UNKNOWN";
    }
}
```

- [ ] **Step 3: 添加 collect_sysinfo 函数**

在 `handle_api_status` 之前添加。注意 idle hooks 在首次调用时一次性注册，后续调用不再重复注册：

```cpp
// --- 系统信息收集（纯数据 → JSON，不依赖 WebServer）---
static bool idle_hooks_registered = false;

static void collect_sysinfo(JsonDocument& doc) {
    // 一次性注册 idle hooks（用于 CPU 使用率采样）
    if (!idle_hooks_registered) {
        esp_register_freertos_idle_hook_for_cpu(idle_hook_core0, 0);
        esp_register_freertos_idle_hook_for_cpu(idle_hook_core1, 1);
        idle_hooks_registered = true;
    }

    // 固件
    doc["version"] = FW_VERSION;
    doc["built"] = __DATE__ " " __TIME__;

    // CPU
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    JsonObject cpu = doc["cpu"].to<JsonObject>();
    cpu["model"] = (chip.model == CHIP_ESP32) ? "ESP32" :
                   (chip.model == CHIP_ESP32S2) ? "ESP32-S2" :
                   (chip.model == CHIP_ESP32S3) ? "ESP32-S3" :
                   (chip.model == CHIP_ESP32C3) ? "ESP32-C3" :
                   (chip.model == CHIP_ESP32C2) ? "ESP32-C2" :
                   (chip.model == CHIP_ESP32C6) ? "ESP32-C6" :
                   (chip.model == CHIP_ESP32H2) ? "ESP32-H2" : "ESP32-?";
    cpu["cores"] = chip.cores;
    cpu["freq_mhz"] = getCpuFrequencyMhz();
    int usage = calc_cpu_usage_pct();
    if (usage >= 0) {
        cpu["usage_pct"] = usage;
    } else {
        cpu["usage_pct"] = nullptr;  // JSON null — 首次调用
    }

    // 内存
    JsonObject mem = doc["mem"].to<JsonObject>();
    mem["heap_free"] = ESP.getFreeHeap();
    mem["heap_total"] = ESP.getHeapSize();
    mem["psram_free"] = ESP.getFreePsram();
    mem["psram_total"] = ESP.getPsramSize();

    // Flash
    JsonObject flash = doc["flash"].to<JsonObject>();
    flash["size_mb"] = (int)(ESP.getFlashChipSize() / (1024 * 1024));
    flash["speed_mhz"] = (int)(ESP.getFlashChipSpeed() / (1000 * 1000));
    flash["mode"] = flash_mode_str();

    // 文件系统
    JsonObject fs = doc["fs"].to<JsonObject>();
    fs["used_kb"] = (int)(fs_used() / 1024);
    fs["total_kb"] = (int)(fs_total() / 1024);

    // 网络
    JsonObject net = doc["net"].to<JsonObject>();
    if (WiFi.status() == WL_CONNECTED) {
        net["ssid"] = WiFi.SSID();
        net["ip"] = WiFi.localIP().toString();
        net["mac"] = WiFi.macAddress();
        net["rssi"] = WiFi.RSSI();
    } else {
        net["ssid"] = nullptr;
        net["ip"] = nullptr;
        net["mac"] = WiFi.macAddress();  // MAC 始终可用
        net["rssi"] = nullptr;
    }

    // 运行时长
    doc["uptime"] = format_uptime();
}
```

- [ ] **Step 4: 添加 handle_api_sysinfo HTTP 处理器**

在 `handle_api_status` 之后添加：

```cpp
// --- 系统信息 API ---
static void handle_api_sysinfo(WebServer& server) {
    JsonDocument doc;
    collect_sysinfo(doc);

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}
```

- [ ] **Step 5: 在 web_api_register 中注册路由**

在 `web_api_register()` 函数内，`server.on("/api/status", ...)` 之后添加：

```cpp
    server.on("/api/sysinfo", HTTP_GET, [&server]() {
        handle_api_sysinfo(server);
    });
```

- [ ] **Step 6: 提交**

```bash
git add src/web_api.cpp
git commit -m "feat: add /api/sysinfo endpoint (CPU/mem/flash/fs/net/uptime)"
```

---

### Task 3: 注册页面路由与 API 路由

**Files:**
- Modify: `src/web_stream.cpp`

- [ ] **Step 1: 添加 /panel_sysinfo 页面路由**

在 `handle_panel_ota` 之后、`handle_style` 之前添加：

```cpp
static void handle_panel_sysinfo() {
    serve_static_file("/panel_sysinfo.htm");
}
```

- [ ] **Step 2: 在 web_stream_start 中注册路由**

在 `server.on("/panel_ota", ...)` 之后、`server.on("/style.css", ...)` 之前添加：

```cpp
    server.on("/panel_sysinfo", handle_panel_sysinfo);
```

注意：`/api/sysinfo` 已在 Task 2 的 `web_api_register()` 中注册，无需在此重复。

- [ ] **Step 3: 提交**

```bash
git add src/web_stream.cpp
git commit -m "feat: register /panel_sysinfo route"
```

---

### Task 4: 创建 panel_sysinfo.htm 前端面板

**Files:**
- Create: `data/panel_sysinfo.htm`

- [ ] **Step 1: 创建完整文件**

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<div class="panel">
<h2>系统信息</h2>

<div class="info-grid">
    <!-- 固件卡片 -->
    <div class="info-card">
        <div class="info-card-title">固件</div>
        <table class="info-table">
            <tr><td>版本</td><td id="sys-version">--</td></tr>
            <tr><td>编译时间</td><td id="sys-built">--</td></tr>
            <tr><td>运行时长</td><td id="sys-uptime">--</td></tr>
        </table>
    </div>

    <!-- CPU 卡片 -->
    <div class="info-card">
        <div class="info-card-title">CPU</div>
        <table class="info-table">
            <tr><td>型号</td><td id="sys-cpu-model">--</td></tr>
            <tr><td>核心</td><td id="sys-cpu-cores">--</td></tr>
            <tr><td>频率</td><td id="sys-cpu-freq">--</td></tr>
            <tr><td>使用率</td><td id="sys-cpu-usage">--</td></tr>
        </table>
    </div>

    <!-- 网络卡片 -->
    <div class="info-card" id="net-card">
        <div class="info-card-title">网络</div>
        <table class="info-table">
            <tr><td>SSID</td><td id="sys-net-ssid">--</td></tr>
            <tr><td>IP</td><td id="sys-net-ip">--</td></tr>
            <tr><td>MAC</td><td id="sys-net-mac">--</td></tr>
            <tr><td>RSSI</td><td id="sys-net-rssi">--</td></tr>
        </table>
    </div>

    <!-- 内存卡片 -->
    <div class="info-card">
        <div class="info-card-title">内存</div>
        <table class="info-table">
            <tr><td>Heap 空闲</td><td id="sys-mem-heap-free">--</td></tr>
            <tr><td>Heap 总计</td><td id="sys-mem-heap-total">--</td></tr>
        </table>
        <table class="info-table" id="psram-table" style="display:none">
            <tr><td>PSRAM 空闲</td><td id="sys-mem-psram-free">--</td></tr>
            <tr><td>PSRAM 总计</td><td id="sys-mem-psram-total">--</td></tr>
        </table>
    </div>

    <!-- Flash / 文件系统卡片 -->
    <div class="info-card">
        <div class="info-card-title">Flash & 文件系统</div>
        <table class="info-table">
            <tr><td>Flash 大小</td><td id="sys-flash-size">--</td></tr>
            <tr><td>Flash 速度</td><td id="sys-flash-speed">--</td></tr>
            <tr><td>Flash 模式</td><td id="sys-flash-mode">--</td></tr>
            <tr><td>LittleFS 已用</td><td id="sys-fs-used">--</td></tr>
            <tr><td>LittleFS 总计</td><td id="sys-fs-total">--</td></tr>
        </table>
    </div>
</div>

<div class="sysinfo-actions">
    <button class="btn" id="refresh-btn" onclick="loadSysinfo()">刷新</button>
    <span id="refresh-msg"></span>
</div>

<script>
function formatSize(kb) {
    if (kb === null || kb === undefined) return '--';
    if (kb >= 1024) { return (kb / 1024).toFixed(1) + ' MB'; }
    return kb + ' KB';
}

function loadSysinfo() {
    var msg = document.getElementById('refresh-msg');
    msg.textContent = '加载中...';
    var btn = document.getElementById('refresh-btn');
    btn.disabled = true;

    fetch('/api/sysinfo').then(function(r) { return r.json(); }).then(function(s) {
        // 固件
        document.getElementById('sys-version').textContent = s.version || '--';
        document.getElementById('sys-built').textContent = s.built || '--';
        document.getElementById('sys-uptime').textContent = s.uptime || '--';

        // CPU
        document.getElementById('sys-cpu-model').textContent = s.cpu.model || '--';
        document.getElementById('sys-cpu-cores').textContent = s.cpu.cores != null ? s.cpu.cores : '--';
        document.getElementById('sys-cpu-freq').textContent = s.cpu.freq_mhz != null ? s.cpu.freq_mhz + ' MHz' : '--';
        var usage = s.cpu.usage_pct;
        document.getElementById('sys-cpu-usage').textContent = (usage != null) ? usage + '%' : '--';

        // 网络
        var ssid = s.net.ssid;
        var ip = s.net.ip;
        var rssi = s.net.rssi;
        if (ssid != null) {
            document.getElementById('sys-net-ssid').textContent = ssid;
            document.getElementById('sys-net-ip').textContent = ip;
            document.getElementById('sys-net-rssi').textContent = rssi + ' dBm';
        } else {
            document.getElementById('sys-net-ssid').textContent = '未连接';
            document.getElementById('sys-net-ip').textContent = '--';
            document.getElementById('sys-net-rssi').textContent = '--';
        }
        document.getElementById('sys-net-mac').textContent = s.net.mac || '--';

        // 内存
        document.getElementById('sys-mem-heap-free').textContent = formatSize(s.mem.heap_free / 1024);
        document.getElementById('sys-mem-heap-total').textContent = formatSize(s.mem.heap_total / 1024);
        if (s.mem.psram_total > 0) {
            document.getElementById('psram-table').style.display = '';
            document.getElementById('sys-mem-psram-free').textContent = formatSize(s.mem.psram_free / 1024);
            document.getElementById('sys-mem-psram-total').textContent = formatSize(s.mem.psram_total / 1024);
        } else {
            document.getElementById('psram-table').style.display = 'none';
        }

        // Flash & FS
        document.getElementById('sys-flash-size').textContent = s.flash.size_mb + ' MB';
        document.getElementById('sys-flash-speed').textContent = s.flash.speed_mhz + ' MHz';
        document.getElementById('sys-flash-mode').textContent = s.flash.mode;
        document.getElementById('sys-fs-used').textContent = formatSize(s.fs.used_kb);
        document.getElementById('sys-fs-total').textContent = formatSize(s.fs.total_kb);

        msg.textContent = '';
    }).catch(function() {
        msg.textContent = '加载失败';
    }).finally(function() {
        btn.disabled = false;
    });
}

// 初次加载
loadSysinfo();
</script>
</div>
```

- [ ] **Step 2: 提交**

```bash
git add data/panel_sysinfo.htm
git commit -m "feat: add panel_sysinfo.htm frontend with card layout"
```

---

### Task 5: 更新导航栏

**Files:**
- Modify: `data/index.html`

- [ ] **Step 1: 添加第 4 个导航按钮**

在「固件更新」按钮之后、`</nav>` 之前添加新按钮：

```html
    <button onclick="switchPanel('panel_sysinfo',this)">系统信息</button>
```

修改后的 `<nav>` 为：

```html
<nav>
    <button class="active" onclick="switchPanel('panel_status',this)">状态</button>
    <button onclick="switchPanel('panel_files',this)">文件管理</button>
    <button onclick="switchPanel('panel_ota',this)">固件更新</button>
    <button onclick="switchPanel('panel_sysinfo',this)">系统信息</button>
</nav>
```

- [ ] **Step 2: 提交**

```bash
git add data/index.html
git commit -m "feat: add system info nav button"
```

---

### Task 6: 添加 CSS 样式

**Files:**
- Modify: `data/style.css`

- [ ] **Step 1: 在 style.css 末尾添加新样式**

```css
/* === 系统信息卡片布局 === */
.info-grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(280px, 1fr));
    gap: 12px;
    margin-bottom: 16px;
}

.info-card {
    background: #1a1a2e;
    border: 1px solid #0f3460;
    border-radius: 6px;
    padding: 12px;
}

.info-card-title {
    color: #e94560;
    font-weight: bold;
    font-size: 14px;
    margin-bottom: 8px;
    padding-bottom: 4px;
    border-bottom: 1px solid #0f3460;
}

.info-table {
    width: 100%;
    border-collapse: collapse;
}

.info-table td {
    padding: 3px 6px;
    font-size: 13px;
    border-bottom: none;
}

.info-table td:first-child {
    color: #888;
    width: 45%;
}

.info-table td:last-child {
    color: #e0e0e0;
    text-align: right;
    font-family: "Cascadia Code", "Fira Code", monospace;
}

.sysinfo-actions {
    display: flex;
    align-items: center;
    gap: 8px;
}

#refresh-msg {
    font-size: 13px;
    color: #888;
}
```

- [ ] **Step 2: 提交**

```bash
git add data/style.css
git commit -m "feat: add info-card grid styles for system info panel"
```

---

### Task 7: 原生单元测试（sysinfo JSON 结构验证）

**Files:**
- Create: `test/test_sysinfo/test_sysinfo.cpp`

由于 `web_api.cpp` 中的 `collect_sysinfo` 依赖 ESP SDK API（`esp_chip_info`, `ESP.getFreeHeap`, `WiFi` 等），在 native 模式下无法直接调用。测试策略为：提取可测试的纯逻辑（format_uptime、flash_mode_str、calc_cpu_usage_pct），其余通过 ESP32 集成测试验证。

- [ ] **Step 1: 将纯逻辑函数提取到头文件或测试用 copy**

`format_uptime()` 的纯逻辑可独立测试。在测试文件中复制实现，验证格式化输出：

```cpp
#include <unity.h>
#include <cstring>
#include <cstdio>

// 从 web_api.cpp 提取的纯逻辑副本（用于测试）
static String format_uptime_test(unsigned long total_sec) {
    unsigned long sec = total_sec;
    unsigned long days = sec / 86400;
    sec %= 86400;
    unsigned long hours = sec / 3600;
    sec %= 3600;
    unsigned long mins = sec / 60;
    sec %= 60;
    char buf[32];
    if (days > 0) {
        snprintf(buf, sizeof(buf), "%lud %luh %lum %lus", days, hours, mins, sec);
    } else {
        snprintf(buf, sizeof(buf), "%luh %lum %lus", hours, mins, sec);
    }
    return String(buf);
}

void setUp(void) {}
void tearDown(void) {}

void test_uptime_seconds_only(void) {
    String r = format_uptime_test(33);
    TEST_ASSERT_EQUAL_STRING("0h 0m 33s", r.c_str());
}

void test_uptime_hours_minutes(void) {
    String r = format_uptime_test(3723);  // 1h 2m 3s
    TEST_ASSERT_EQUAL_STRING("1h 2m 3s", r.c_str());
}

void test_uptime_with_days(void) {
    String r = format_uptime_test(90061);  // 1d 1h 1m 1s
    TEST_ASSERT_EQUAL_STRING("1d 1h 1m 1s", r.c_str());
}

void test_uptime_zero(void) {
    String r = format_uptime_test(0);
    TEST_ASSERT_EQUAL_STRING("0h 0m 0s", r.c_str());
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_uptime_seconds_only);
    RUN_TEST(test_uptime_hours_minutes);
    RUN_TEST(test_uptime_with_days);
    RUN_TEST(test_uptime_zero);
    return UNITY_END();
}
```

- [ ] **Step 2: 运行测试验证**

```bash
pio test -e native -f test_sysinfo
```

预期：4 个 test pass。

- [ ] **Step 3: 提交**

```bash
git add test/test_sysinfo/test_sysinfo.cpp
git commit -m "test: add uptime formatting unit tests"
```

---

### Task 8: 构建与集成验证

- [ ] **Step 1: 编译固件检查无错误**

```bash
pio run -e esp32cam
```

预期：编译成功，无警告。

- [ ] **Step 2: 上传文件系统 + 固件（可选，需连接 ESP32）**

```bash
pio run -e esp32cam -t uploadfs
pio run -e esp32cam -t upload
```

- [ ] **Step 3: 浏览器访问验证**

访问 `http://<ESP32-IP>`，切换到「系统信息」tab，验证：
- 所有 5 个卡片正确渲染
- 固件版本显示 `1.0.0`
- CPU 信息正确（型号/核心/频率）
- 内存数值合理
- Flash 大小/模式显示正确
- LittleFS 使用率合理
- 网络信息显示正确
- 「刷新」按钮功能正常
- 首次切换回 tab 时数据自动更新

- [ ] **Step 4: 提交（如有小改动）**

```bash
git add -A
git commit -m "chore: integration verification tweaks"
```

---

## 测试要点汇总

| 测试场景 | 验证方式 |
|----------|----------|
| uptime 格式化 | native 单元测试 (Task 7) |
| JSON 结构完整 | ESP32 集成测试 (Task 8) |
| PSRAM 隐藏 | 无 PSRAM 的 ESP32 上验证，或检查当前 ESP32-CAM（无反 PSRAM 则 `psram_total=0`） |
| WiFi 未连接 | 断开 WiFi 后刷新 tab，验证网络卡片显示"未连接" |
| CPU 使用率首次为 null | 重启后首次访问 tab，验证显示 `--` |
| CSS Grid 响应式 | 缩小浏览器窗口验证卡片自动换行 |
| 固件大小 | `pio run -t size` 确认系统信息功能增加的代码量合理（<5KB） |

---

## 回滚计划

所有改动局限在以下范围，如需回滚：
1. `git revert HEAD~8..HEAD`（回滚本次分支全部 commit）
2. 或逐 commit revert：Task 8 → Task 1 逆序
3. 前端文件（`data/` 下）通过 `uploadfs` 重烧旧版本即可覆盖
