# 文件系统 & OTA 固件更新 — 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 ESP32-CAM 滚球平衡系统增加 LittleFS 文件系统、Web 文件管理器、OTA 固件更新（Web + ArduinoOTA）和 SPA 前端界面。

**Architecture:** 新增 lib/fs_manager 模块封装 LittleFS 操作（支持 native/POSIX 双后端用于测试），新增 src/web_api 处理 RESTful JSON API（状态/文件/OTA），扩展 src/web_stream 提供静态文件服务和路由注册，前端用独立 HTML 文件存储在 data/ 目录通过 uploadfs 烧录。

**Tech Stack:** PlatformIO + Arduino + ESP32 Arduino Core, LittleFS, ArduinoOTA, Update, WebServer, Unity test framework

---

### Task 1: platformio.ini — OTA 分区 + 依赖 + uploadfs

**Files:**
- Modify: `platformio.ini`

- [ ] **Step 1: 修改 platformio.ini 配置**

将 `platformio.ini` 的 `[env:esp32cam]` 部分改为：

```ini
[env:esp32cam]
platform = espressif32 @ 6.12.0
board = esp32cam
framework = arduino
monitor_speed = 115200
upload_port = COM5
upload_speed = 921600
board_build.partitions = min_spiffs.csv
board_build.filesystem = littlefs
build_flags =
    -DCORE_DEBUG_LEVEL=3
    -Isrc
    -DWIFI_SSID=\"Pepsicola\"
    -DWIFI_PASS=\"2ZHLMCL1HBLSQT\"
lib_deps =
    arduino-libraries/ArduinoOTA @ ^1.1.1
platform_packages = platformio/toolchain-gccmingw32@^1.50100.0

[env:native]
platform = native
test_framework = unity
build_flags = -std=c++17 -Isrc -DPIO_UNIT_TESTING
platform_packages = platformio/toolchain-gccmingw32@^1.50100.0
extra_scripts =
    pre:test/native_fs_setup.py
```

- [ ] **Step 2: 提交**

```bash
git add platformio.ini
git commit -m "chore: add OTA partition + LittleFS + ArduinoOTA config"
```

---

### Task 2: fs_manager 模块（TDD）

**Files:**
- Create: `lib/fs_manager/fs_manager.h`
- Create: `lib/fs_manager/fs_manager.cpp`
- Create: `test/test_fs_manager/test_fs_manager.cpp`
- Create: `test/native_fs_setup.py`

- [ ] **Step 1: 编写失败测试（fs_manager 不存在）**

创建 `test/test_fs_manager/test_fs_manager.cpp`：

```cpp
#include <unity.h>
#include "fs_manager.h"

void setUp(void) {}
void tearDown(void) {}

void test_fs_mount_creates_dir(void) {
    bool ok = fs_mount();
    TEST_ASSERT_TRUE(ok);
}

void test_fs_write_and_read(void) {
    const char* data = "hello esp32";
    bool ok = fs_write("/test.txt", (const uint8_t*)data, 11);
    TEST_ASSERT_TRUE(ok);

    String content = fs_read("/test.txt");
    TEST_ASSERT_EQUAL_STRING("hello esp32", content.c_str());
}

void test_fs_exists(void) {
    TEST_ASSERT_TRUE(fs_exists("/test.txt"));
    TEST_ASSERT_FALSE(fs_exists("/no_such_file.txt"));
}

void test_fs_list(void) {
    fs_write("/a.txt", (const uint8_t*)"a", 1);
    fs_write("/b.txt", (const uint8_t*)"bb", 2);

    std::vector<FsEntry> files;
    bool ok = fs_list(files);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_TRUE(files.size() >= 2);
}

void test_fs_delete(void) {
    bool ok = fs_delete("/test.txt");
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_FALSE(fs_exists("/test.txt"));
}

void test_fs_size_reporting(void) {
    size_t used = fs_used();
    size_t total = fs_total();
    TEST_ASSERT_TRUE(total > 0);
    TEST_ASSERT_TRUE(used <= total);
}

void test_fs_write_cleanup(void) {
    // Clean up test files
    fs_delete("/a.txt");
    fs_delete("/b.txt");
    fs_delete("/test.txt");
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_fs_mount_creates_dir);
    RUN_TEST(test_fs_write_and_read);
    RUN_TEST(test_fs_exists);
    RUN_TEST(test_fs_list);
    RUN_TEST(test_fs_delete);
    RUN_TEST(test_fs_size_reporting);
    RUN_TEST(test_fs_write_cleanup);
    return UNITY_END();
}
```

- [ ] **Step 2: 编写原生测试脚本（准备临时目录）**

创建 `test/native_fs_setup.py`：

```python
import os
Import("env")

def prepare_fs_test_dir(*args, **kwargs):
    test_dir = os.path.join(os.getcwd(), ".pio", "native_fs_test")
    os.makedirs(test_dir, exist_ok=True)
    print(f"[native_fs_setup] test dir: {test_dir}")

env.AddPreAction("test", prepare_fs_test_dir)
```

- [ ] **Step 3: 运行测试，确认失败**

```bash
pio test -e native -f test_fs_manager
```
Expected: 编译失败（fs_manager.h 不存在，FsEntry 未定义）

- [ ] **Step 4: 编写 fs_manager 头文件**

创建 `lib/fs_manager/fs_manager.h`：

```cpp
#pragma once
#include <Arduino.h>
#include <vector>

struct FsEntry {
    String name;
    size_t size;
};

bool fs_mount();
bool fs_list(std::vector<FsEntry>& out);
String fs_read(const char* path);
bool fs_write(const char* path, const uint8_t* data, size_t len);
bool fs_delete(const char* path);
bool fs_exists(const char* path);
size_t fs_used();
size_t fs_total();
```

- [ ] **Step 5: 编写 fs_manager 实现**

创建 `lib/fs_manager/fs_manager.cpp`：

```cpp
#include "fs_manager.h"

#ifdef PIO_UNIT_TESTING
// Native backend: POSIX file I/O
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <dirent.h>

static const char* NATIVE_FS_ROOT = ".pio/native_fs_test";

bool fs_mount() {
    // ensure dir exists (created by native_fs_setup.py)
    struct stat st;
    return stat(NATIVE_FS_ROOT, &st) == 0;
}

static String make_path(const char* path) {
    String p = NATIVE_FS_ROOT;
    p += path;
    return p;
}

bool fs_list(std::vector<FsEntry>& out) {
    out.clear();
    DIR* d = opendir(NATIVE_FS_ROOT);
    if (!d) return false;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        String full = NATIVE_FS_ROOT;
        full += "/";
        full += e->d_name;
        struct stat st;
        if (stat(full.c_str(), &st) != 0) continue;
        FsEntry entry;
        entry.name = e->d_name;
        entry.size = st.st_size;
        out.push_back(entry);
    }
    closedir(d);
    return true;
}

String fs_read(const char* path) {
    String full = make_path(path);
    FILE* f = fopen(full.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    size_t sz = ftell(f);
    rewind(f);
    String out;
    out.reserve(sz);
    char buf[256];
    while (sz > 0) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        out.concat(buf, n);
        sz -= n;
    }
    fclose(f);
    return out;
}

bool fs_write(const char* path, const uint8_t* data, size_t len) {
    String full = make_path(path);
    FILE* f = fopen(full.c_str(), "wb");
    if (!f) return false;
    size_t written = fwrite(data, 1, len, f);
    fclose(f);
    return written == len;
}

bool fs_delete(const char* path) {
    String full = make_path(path);
    return remove(full.c_str()) == 0;
}

bool fs_exists(const char* path) {
    String full = make_path(path);
    struct stat st;
    return stat(full.c_str(), &st) == 0;
}

size_t fs_used() {
    // rough: sum file sizes
    std::vector<FsEntry> files;
    if (!fs_list(files)) return 0;
    size_t s = 0;
    for (auto& f : files) s += f.size;
    return s;
}

size_t fs_total() {
    return 1024 * 1024;  // 1MB placeholder for native
}

#else
// ESP32 backend: LittleFS
#include <LittleFS.h>

bool fs_mount() {
    if (!LittleFS.begin(true)) {
        log_e("LittleFS mount failed");
        return false;
    }
    return true;
}

bool fs_list(std::vector<FsEntry>& out) {
    out.clear();
    File root = LittleFS.open("/");
    if (!root || !root.isDirectory()) return false;
    File f = root.openNextFile();
    while (f) {
        FsEntry entry;
        entry.name = f.name();
        if (entry.name.startsWith("/")) entry.name = entry.name.substring(1);
        entry.size = f.size();
        out.push_back(entry);
        f = root.openNextFile();
    }
    return true;
}

String fs_read(const char* path) {
    File f = LittleFS.open(path, "r");
    if (!f) return "";
    String out = f.readString();
    f.close();
    return out;
}

bool fs_write(const char* path, const uint8_t* data, size_t len) {
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    size_t written = f.write(data, len);
    f.close();
    return written == len;
}

bool fs_delete(const char* path) {
    return LittleFS.remove(path);
}

bool fs_exists(const char* path) {
    return LittleFS.exists(path);
}

size_t fs_used() {
    return LittleFS.usedBytes();
}

size_t fs_total() {
    return LittleFS.totalBytes();
}
#endif
```

- [ ] **Step 6: 运行测试，确认通过**

```bash
pio test -e native -f test_fs_manager
```
Expected: 7 tests PASS

- [ ] **Step 7: 提交**

```bash
git add lib/fs_manager/ test/test_fs_manager/ test/native_fs_setup.py
git commit -m "feat: add fs_manager module (LittleFS wrapper, native+PICO backend)"
```

---

### Task 3: config.h 新增常量

**Files:**
- Modify: `src/config.h`

- [ ] **Step 1: 添加新常量**

在 `src/config.h` 末尾追加：

```cpp
// === 文件系统 ===
#define FS_MAX_FILENAME_LEN 64
#define FS_MAX_FILE_SIZE    (512 * 1024)  // 512KB 单文件上限

// === OTA ===
#define OTA_MAX_FW_SIZE     (1500 * 1024) // 1.5MB 固件上限
#define OTA_REBOOT_DELAY_MS 1000          // 确认后重启延时

// === 文件管理 API ===
#define API_PATH_MAX 128
```

- [ ] **Step 2: 提交**

```bash
git add src/config.h
git commit -m "chore: add FS/OTA constants to config.h"
```

---

### Task 4: web_api 模块 — 状态 / 文件 / OTA API

**Files:**
- Create: `src/web_api.h`
- Create: `src/web_api.cpp`

- [ ] **Step 1: 编写 web_api 头文件**

创建 `src/web_api.h`：

```cpp
#pragma once
#include <WebServer.h>

void web_api_register(WebServer& server);
```

- [ ] **Step 2: 编写 web_api 实现**

创建 `src/web_api.cpp`：

```cpp
#include "web_api.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "fs_manager.h"
#include "state.h"
#include "debug.h"
#include "config.h"
#include <Update.h>

// --- 状态 API ---
static void handle_api_status(WebServer& server) {
    StateSnapshot s = snapshot_get();
    StaticJsonDocument<256> doc;
    doc["state"] = state_name(s.state);
    doc["x"] = s.x_norm;
    doc["y"] = s.y_norm;
    doc["ax"] = s.alpha_x;
    doc["ay"] = s.alpha_y;
    doc["s0"] = s.angles_deg[0];
    doc["s1"] = s.angles_deg[1];
    doc["s2"] = s.angles_deg[2];

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 文件列表 API ---
static void handle_api_fs_list(WebServer& server) {
    std::vector<FsEntry> files;
    if (!fs_list(files)) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"读取失败\"}");
        return;
    }
    DynamicJsonDocument doc(files.size() * 128 + 64);
    JsonArray arr = doc.to<JsonArray>();
    for (auto& f : files) {
        JsonObject o = arr.createNestedObject();
        o["name"] = f.name;
        o["size"] = f.size;
    }
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 文件上传 API ---
// 直接使用 LittleFS File API 流式写入（分块追加）
// WebServer 以 chunked 方式调用 upload handler

static File g_upload_file;
static bool g_upload_ok = true;

static void handle_api_fs_upload(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        String path = "/" + upload.filename;
        if (path.length() > FS_MAX_FILENAME_LEN + 1) {
            g_upload_ok = false;
            return;
        }
        if (upload.totalSize > FS_MAX_FILE_SIZE) {
            g_upload_ok = false;
            return;
        }
        g_upload_file = LittleFS.open(path, "w");
        g_upload_ok = (bool)g_upload_file;
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (g_upload_file && g_upload_ok) {
            size_t n = g_upload_file.write(upload.buf, upload.currentSize);
            if (n != upload.currentSize) g_upload_ok = false;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (g_upload_file) g_upload_file.close();
        if (!g_upload_ok) {
            server.send(507, "application/json", "{\"ok\":false,\"error\":\"写入失败\"}");
        } else {
            server.send(200, "application/json", "{\"ok\":true}");
        }
    }
}

// --- 文件删除 API ---
static void handle_api_fs_delete(WebServer& server) {
    String fname = server.arg("f");
    if (fname.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"缺少参数f\"}");
        return;
    }
    String path = "/" + fname;
    if (!fs_exists(path.c_str())) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"文件不存在\"}");
        return;
    }
    if (!fs_delete(path.c_str())) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"删除失败\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

// --- OTA 上传 API ---
static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        if (upload.totalSize > OTA_MAX_FW_SIZE) {
            server.send(400, "application/json", "{\"ok\":false,\"error\":\"固件过大\"}");
            return;
        }
        if (!Update.begin(upload.totalSize)) {
            server.send(500, "application/json", "{\"ok\":false,\"error\":\"OTA初始化失败\"}");
            return;
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            server.send(500, "application/json", "{\"ok\":false,\"error\":\"写入失败\"}");
            return;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!Update.end(true)) {
            server.send(400, "application/json", "{\"ok\":false,\"error\":\"校验失败\"}");
            return;
        }
        server.send(200, "application/json", "{\"ok\":true,\"message\":\"固件已就绪，等待重启\"}");
    }
}

// --- OTA 重启 API ---
static void handle_api_ota_reboot(WebServer& server) {
    server.send(200, "application/json", "{\"ok\":true}");
    delay(OTA_REBOOT_DELAY_MS);
    ESP.restart();
}

// --- 统一注册 ---
void web_api_register(WebServer& server) {
    server.on("/api/status", HTTP_GET, [&server]() {
        handle_api_status(server);
    });
    server.on("/api/fs/list", HTTP_GET, [&server]() {
        handle_api_fs_list(server);
    });
    server.on("/api/fs/upload", HTTP_POST, [&server]() {
        server.send(200, "application/json", "{\"ok\":true}");
    }, [&server]() {
        handle_api_fs_upload(server);
    });
    server.on("/api/fs/delete", HTTP_POST, [&server]() {
        handle_api_fs_delete(server);
    });
    server.on("/api/ota/update", HTTP_POST, [&server]() {
        server.send(200, "application/json", "{\"ok\":true}");
    }, [&server]() {
        handle_api_ota_update(server);
    });
    server.on("/api/ota/reboot", HTTP_POST, [&server]() {
        handle_api_ota_reboot(server);
    });
}
```

- [ ] **Step 3: 提交**

```bash
git add src/web_api.h src/web_api.cpp
git commit -m "feat: add web_api module (status/fs/ota JSON endpoints)"
```

---

### Task 5: web_stream 改造 — 静态文件服务 + 路由 + OTA 句柄迁移

**Files:**
- Modify: `src/web_stream.cpp`
- Modify: `src/web_stream.h`

- [ ] **Step 1: 查看当前 web_stream.h**

确认头文件内容，评估是否需要修改声明。

当前 `web_stream.h`:
```cpp
#pragma once
void web_stream_start();
void web_stream_stop();
void web_stream_loop();
```

不需要改头文件声明，路由注册在 `web_stream_start()` 内部完成。

- [ ] **Step 2: 改造 web_stream.cpp**

重写 `src/web_stream.cpp`：

```cpp
#include "web_stream.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "img_converters.h"
#include "camera.h"
#include "debug.h"
#include "state.h"
#include "fs_manager.h"
#include "web_api.h"

static WebServer server(80);

#ifndef WIFI_SSID
#define WIFI_SSID "your-ssid"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "your-pass"
#endif

// --- 静态文件服务 ---
static String get_content_type(const String& path) {
    if (path.endsWith(".htm") || path.endsWith(".html")) return "text/html";
    if (path.endsWith(".css")) return "text/css";
    if (path.endsWith(".js")) return "application/javascript";
    return "text/plain";
}

static void serve_static_file(const char* path) {
    if (!fs_exists(path)) {
        server.send(404, "text/plain", "Not Found");
        return;
    }
    String content = fs_read(path);
    server.send(200, get_content_type(path), content);
}

// --- 页面路由 ---
static void handle_root() {
    serve_static_file("/index.html");
}

static void handle_panel_status() {
    serve_static_file("/panel_status.htm");
}

static void handle_panel_files() {
    serve_static_file("/panel_files.htm");
}

static void handle_panel_ota() {
    serve_static_file("/panel_ota.htm");
}

static void handle_style() {
    serve_static_file("/style.css");
}

// --- MJPEG 流（保持现有实现） ---
static size_t jpg_write_cb(void* arg, size_t index, const void* data, size_t len) {
    (void)index;
    WiFiClient* client = (WiFiClient*)arg;
    client->write((const uint8_t*)data, len);
    return len;
}

static void handle_stream() {
    WiFiClient client = server.client();

    server.sendContent("HTTP/1.1 200 OK\r\n");
    server.sendContent("Content-Type: multipart/x-mixed-replace; boundary=FRAME\r\n");
    server.sendContent("Access-Control-Allow-Origin: *\r\n\r\n");

    while (client.connected()) {
        int w, h;
        const uint16_t* buf = camera_get_latest(&w, &h);
        if (!buf) {
            delay(10);
            continue;
        }

        server.sendContent("--FRAME\r\nContent-Type: image/jpeg\r\n\r\n");
        fmt2jpg_cb((uint8_t*)buf, w * h * 2, w, h, PIXFORMAT_RGB565, 50,
                   jpg_write_cb, &client);
        server.sendContent("\r\n");

        delay(33);
    }
}

// --- 启动/停止 ---
void web_stream_start() {
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.println("WiFi connecting...");
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries++ < 40) {
        delay(500);
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("WiFi FAILED");
        return;
    }
    Serial.print("WiFi OK, IP: ");
    Serial.println(WiFi.localIP());

    // 静态页面路由
    server.on("/", handle_root);
    server.on("/panel_status", handle_panel_status);
    server.on("/panel_files", handle_panel_files);
    server.on("/panel_ota", handle_panel_ota);
    server.on("/style.css", handle_style);
    server.on("/stream", handle_stream);

    // API 路由
    web_api_register(server);

    server.begin();
    Serial.println("Web server started (static files from LittleFS)");
}

void web_stream_stop() {
    server.stop();
    WiFi.disconnect();
}

void web_stream_loop() {
    server.handleClient();
}
```

- [ ] **Step 3: 提交**

```bash
git add src/web_stream.cpp src/web_stream.h
git commit -m "refactor: web_stream serves static files from LittleFS, registers API routes"
```

---

### Task 6: main.cpp 集成 — LittleFS 挂载 + ArduinoOTA

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1: 查看当前 main.cpp**

已确认内容（见前文）。需要：
1. `#include "fs_manager.h"`
2. `#include <ArduinoOTA.h>`
3. `setup()` 中 `fs_mount()` 先于 `web_stream_start()`
4. `setup()` 末尾初始化 ArduinoOTA

- [ ] **Step 2: 修改 main.cpp**

将 `src/main.cpp` 改为：

```cpp
#ifdef PIO_UNIT_TESTING
void setup() {}
void loop() {}
#else
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <esp_task_wdt.h>
#include <ArduinoOTA.h>
#include "servo_driver.h"
#include "camera.h"
#include "tasks.h"
#include "config.h"
#include "fs_manager.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M8: filesystem + OTA boot");

    if (!fs_mount()) {
        Serial.println("LittleFS mount FAILED (non-fatal)");
    } else {
        Serial.printf("LittleFS OK, used=%u total=%u\n", fs_used(), fs_total());
    }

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

    esp_task_wdt_init(10, true);
    esp_task_wdt_add(nullptr);

    // ArduinoOTA 开发用无线烧录
    ArduinoOTA.begin();
    Serial.println("ArduinoOTA ready");

    Serial.println("tasks created, control loop running");
}

void loop() {
    esp_task_wdt_reset();
    ArduinoOTA.handle();
    delay(10);
}
#endif
```

- [ ] **Step 3: 提交**

```bash
git add src/main.cpp
git commit -m "feat: mount LittleFS on boot, init ArduinoOTA in main loop"
```

---

### Task 7: SPA 前端文件

**Files:**
- Create: `data/index.html`
- Create: `data/panel_status.htm`
- Create: `data/panel_files.htm`
- Create: `data/panel_ota.htm`
- Create: `data/style.css`

- [ ] **Step 1: 创建共用样式**

创建 `data/style.css`：

```css
* { box-sizing: border-box; margin: 0; padding: 0; }
body { font-family: system-ui, sans-serif; background: #1a1a2e; color: #e0e0e0; padding: 16px; }

nav { display: flex; gap: 8px; margin-bottom: 16px; flex-wrap: wrap; }
nav button {
    padding: 10px 20px; border: none; border-radius: 6px;
    background: #16213e; color: #e0e0e0; font-size: 16px; cursor: pointer;
}
nav button.active { background: #0f3460; color: #fff; font-weight: bold; }

iframe { width: 100%; height: calc(100vh - 100px); border: 1px solid #0f3460; border-radius: 6px; background: #16213e; }

.panel { padding: 16px; }
h2 { margin-bottom: 12px; color: #e94560; }
table { width: 100%; border-collapse: collapse; margin-bottom: 16px; }
th, td { padding: 8px 12px; text-align: left; border-bottom: 1px solid #0f3460; }
th { color: #e94560; }

.btn {
    display: inline-block; padding: 8px 16px; border: none; border-radius: 4px;
    background: #0f3460; color: #fff; cursor: pointer; font-size: 14px; margin-right: 8px;
}
.btn:hover { background: #1a4a8a; }
.btn-danger { background: #e94560; }
.btn-danger:hover { background: #ff6b81; }
.btn-green { background: #2ecc71; color: #000; }
.btn-green:hover { background: #27ae60; }

.status-row { display: flex; gap: 12px; align-items: center; margin-bottom: 8px; }
.status-badge { padding: 4px 10px; border-radius: 4px; font-size: 13px; font-weight: bold; }
.badge-balance { background: #2ecc71; color: #000; }
.badge-fault { background: #e94560; }
.badge-other { background: #f39c12; color: #000; }

#video-stream { display: none; margin-top: 12px; }
#video-stream.show { display: block; }
#video-stream img { max-width: 100%; border-radius: 6px; border: 1px solid #0f3460; }

.upload-zone { margin: 12px 0; }
input[type="file"] { margin-right: 8px; color: #e0e0e0; }

#ota-status { margin: 12px 0; padding: 12px; border-radius: 6px; background: #16213e; display: none; }
#ota-status.show { display: block; }
```

- [ ] **Step 2: 创建 SPA 容器**

创建 `data/index.html`：

```html
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Ball-on-Plate v1.2</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<nav>
    <button class="active" onclick="switchPanel('panel_status',this)">状态</button>
    <button onclick="switchPanel('panel_files',this)">文件管理</button>
    <button onclick="switchPanel('panel_ota',this)">固件更新</button>
</nav>
<iframe id="content" src="/panel_status"></iframe>
<script>
function switchPanel(name, btn) {
    document.querySelectorAll('nav button').forEach(function(b) {
        b.classList.remove('active');
    });
    btn.classList.add('active');
    document.getElementById('content').src = '/' + name;
}
</script>
</body>
</html>
```

- [ ] **Step 3: 创建状态面板**

创建 `data/panel_status.htm`：

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<div class="panel">
<h2>系统状态</h2>
<div class="status-row">
    <span>状态：</span><span id="state" class="status-badge badge-other">--</span>
</div>
<table>
    <tr><th>X (归一化)</th><td id="x">--</td></tr>
    <tr><th>Y (归一化)</th><td id="y">--</td></tr>
    <tr><th>Alpha X (rad)</th><td id="ax">--</td></tr>
    <tr><th>Alpha Y (rad)</th><td id="ay">--</td></tr>
    <tr><th>舵机 0</th><td id="s0">--</td></tr>
    <tr><th>舵机 1</th><td id="s1">--</td></tr>
    <tr><th>舵机 2</th><td id="s2">--</td></tr>
</table>
<div id="stream-toggle">
    <button class="btn btn-green" id="stream-on" onclick="startStream()">开启视频</button>
    <button class="btn btn-danger" id="stream-off" style="display:none" onclick="stopStream()">关闭视频</button>
</div>
<div id="video-stream"><img id="stream-img" src="" alt="MJPEG"></div>
<script>
function updateStatus() {
    fetch('/api/status').then(function(r) { return r.json(); }).then(function(s) {
        document.getElementById('state').textContent = s.state;
        var badge = document.getElementById('state');
        badge.className = 'status-badge ' + (s.state === 'BALANCE' ? 'badge-balance' : s.state === 'FAULT' ? 'badge-fault' : 'badge-other');
        document.getElementById('x').textContent = s.x.toFixed(3);
        document.getElementById('y').textContent = s.y.toFixed(3);
        document.getElementById('ax').textContent = s.ax.toFixed(4);
        document.getElementById('ay').textContent = s.ay.toFixed(4);
        document.getElementById('s0').textContent = s.s0.toFixed(1) + '°';
        document.getElementById('s1').textContent = s.s1.toFixed(1) + '°';
        document.getElementById('s2').textContent = s.s2.toFixed(1) + '°';
    });
}
function startStream() {
    document.getElementById('video-stream').classList.add('show');
    document.getElementById('stream-img').src = '/stream';
    document.getElementById('stream-on').style.display = 'none';
    document.getElementById('stream-off').style.display = 'inline-block';
}
function stopStream() {
    document.getElementById('video-stream').classList.remove('show');
    document.getElementById('stream-img').src = '';
    document.getElementById('stream-on').style.display = 'inline-block';
    document.getElementById('stream-off').style.display = 'none';
}
setInterval(updateStatus, 1000);
updateStatus();
</script>
</div>
```

- [ ] **Step 4: 创建文件管理面板**

创建 `data/panel_files.htm`：

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<div class="panel">
<h2>文件管理</h2>
<div class="upload-zone">
    <input type="file" id="file-input">
    <button class="btn" onclick="uploadFile()">上传</button>
    <span id="upload-msg"></span>
</div>
<table>
    <thead><tr><th>文件名</th><th>大小</th><th>操作</th></tr></thead>
    <tbody id="file-list"></tbody>
</table>
<script>
function loadFiles() {
    fetch('/api/fs/list').then(function(r) { return r.json(); }).then(function(files) {
        var tbody = document.getElementById('file-list');
        tbody.innerHTML = '';
        files.forEach(function(f) {
            var size = f.size < 1024 ? f.size + ' B' : (f.size / 1024).toFixed(1) + ' KB';
            tbody.innerHTML += '<tr><td>' + f.name + '</td><td>' + size +
                '</td><td><button class="btn btn-danger" onclick="deleteFile(\'' + f.name + '\')">删除</button></td></tr>';
        });
    });
}
function uploadFile() {
    var input = document.getElementById('file-input');
    if (!input.files.length) return;
    var form = new FormData();
    form.append('file', input.files[0]);
    var msg = document.getElementById('upload-msg');
    msg.textContent = '上传中...';
    fetch('/api/fs/upload', { method: 'POST', body: form }).then(function(r) { return r.json(); }).then(function(j) {
        msg.textContent = j.ok ? '上传成功' : ('错误: ' + j.error);
        if (j.ok) { input.value = ''; loadFiles(); }
    });
}
function deleteFile(name) {
    if (!confirm('删除 ' + name + '？')) return;
    var form = new FormData();
    form.append('f', name);
    fetch('/api/fs/delete', { method: 'POST', body: form }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) loadFiles();
        else alert('删除失败: ' + j.error);
    });
}
loadFiles();
</script>
</div>
```

- [ ] **Step 5: 创建 OTA 固件更新面板**

创建 `data/panel_ota.htm`：

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<div class="panel">
<h2>固件更新</h2>
<div class="upload-zone">
    <input type="file" id="fw-input" accept=".bin">
    <button class="btn" onclick="uploadFirmware()">上传固件</button>
    <span id="fw-msg"></span>
</div>
<div id="ota-status">
    <span id="ota-msg"></span>
    <button class="btn btn-green" id="reboot-btn" style="display:none" onclick="reboot()">立即重启</button>
</div>
<p style="margin-top:12px;font-size:13px;opacity:0.6">
    上传 .bin 固件文件，校验通过后手动确认重启。若新固件启动失败，ESP32 会自动回滚。
</p>
<script>
function uploadFirmware() {
    var input = document.getElementById('fw-input');
    if (!input.files.length) return;
    var file = input.files[0];
    if (!file.name.endsWith('.bin')) { alert('请选择 .bin 固件文件'); return; }

    var msg = document.getElementById('fw-msg');
    msg.textContent = '上传中...';

    var reader = new FileReader();
    reader.onload = function() {
        fetch('/api/ota/update', {
            method: 'POST',
            headers: { 'Content-Type': 'application/octet-stream' },
            body: reader.result
        }).then(function(r) { return r.json(); }).then(function(j) {
            var box = document.getElementById('ota-status');
            var otaMsg = document.getElementById('ota-msg');
            var btn = document.getElementById('reboot-btn');
            box.classList.add('show');
            if (j.ok) {
                otaMsg.textContent = j.message;
                btn.style.display = 'inline-block';
                msg.textContent = '上传完成';
            } else {
                otaMsg.textContent = '失败: ' + j.error;
                btn.style.display = 'none';
                msg.textContent = '上传失败';
            }
        }).catch(function() {
            document.getElementById('fw-msg').textContent = '网络错误';
        });
    };
    reader.readAsArrayBuffer(file);
}
function reboot() {
    if (!confirm('确定重启设备？')) return;
    fetch('/api/ota/reboot', { method: 'POST' }).then(function() {
        document.getElementById('ota-msg').textContent = '设备正在重启...';
        document.getElementById('reboot-btn').style.display = 'none';
    });
}
</script>
</div>
```

- [ ] **Step 6: 提交**

```bash
git add data/
git commit -m "feat: add SPA frontend (status/files/ota panels + style)"
```

---

### Task 8: ESP32 端集成构建验证

**Files:** 无修改，仅验证

- [ ] **Step 1: 编译 esp32cam target**

```bash
pio run -e esp32cam
```
Expected: 编译成功（SUCCESS），无错误。

- [ ] **Step 2: 编译并上传文件系统**

```bash
pio run -e esp32cam -t uploadfs
```
Expected: LittleFS 镜像创建并烧录成功。（需设备连接 COM5）

- [ ] **Step 3: 手动集成验证清单**

设备启动后：
1. Serial 输出 "LittleFS OK, used=... total=..."
2. Serial 输出 "ArduinoOTA ready"
3. 浏览器访问 `http://<IP>/` → 显示 SPA 导航
4. "状态" 面板显示 JSON 数据，每秒刷新
5. "开启视频" → MJPEG 流加载，"关闭视频" → 停止
6. "文件管理" → 文件列表显示 index.html 等，上传/删除正常
7. "固件更新" → 上传 .bin → 显示"固件已就绪" → 点重启 → 设备重启
8. PlatformIO `upload_port = <IP>` 通过 ArduinoOTA 无线烧录

- [ ] **Step 4: 提交（如有微调）**

```bash
git add -A
git commit -m "chore: ESP32 integration verified"
```
