# 日志组件 + Web Logs Tab + 文件下载复用 — 设计文档

## 1. 概述

为 ESP32-CAM 滚球平衡系统新增运行时日志能力,让业务模块能按级别（DEBUG/INFO/WARN/ERROR）输出持久化诊断信息,并在 web 界面查看、下载、清空。同时给「文件管理」面板补上文件下载按钮,下载基础设施与日志下载共用。

**解决的问题**:
- 现状:`task_debug_entry` 只把 StateSnapshot 按 5Hz 打到 Serial,业务模块无统一日志接口,web 端无任何诊断信息入口。
- 文件管理:有 list/upload/delete,缺 download。

**核心约束**:
- ESP32-CAM 4MB Flash,LittleFS 分区 ≤ 1MB,运行时 RAM ~300KB
- 多 FreeRTOS task 并发调用
- 已有 lib/fs_manager 提供平台无关 FS 抽象(可 native 单测)

## 2. 决策记录(brainstorming 产出)

| # | 维度 | 决定 | 替代考虑 |
|---|------|------|----------|
| 1 | 存储 | 单文件 `/log.txt`,64KB 上限,截断覆盖(rewind 算法) | 轮转 3 文件 / 按天分片 / RAM 环形 |
| 2 | 格式 | 纯文本 `[t=1234ms] [LEVEL] [module] msg` | JSON-lines / 极简 2 级 |
| 3 | 级别 | 4 级 (DEBUG/INFO/WARN/ERROR) | 5 级加 FATAL / 仅 2 级 |
| 4 | 阈值 | 运行期可调,存 NVS,重启保留 | 编译期 const,改阈值需重烧 |
| 5 | Flush | RAM ring buffer(4KB) + 2s 定时 fsync(独立 task) | 写穿透(每行 fsync) / 仅满才落盘 / 分级 flush |
| 6 | 调用上下文 | 仅 task 上下文(mutex 保护) | ISR 变种 / 宏自动判上下文 |
| 7 | 现有 debug 任务 | 保持不变(task_debug_entry 仍 5Hz 打 Serial) | 改用 log 组件 / 完全删 |
| 8 | Web 视图 | 全文 `<pre>` + 刷新/下载/清空 + 可选 2s 轮询 | 分页 / 级别过滤下拉 / 静态不轮询 |
| 9 | 下载复用 | 新建 `data/download.js` 提供 `triggerDownload({url, filename})`,logs tab 和 file manager 共用 | 各 panel 重复实现 / 合并到 file_ops.js |
| 10 | 阈值存储 | ESP32 Preferences NVS,namespace `"log"`,key `"level"` | 仅 RAM,重启回默认 |
| 11 | 代码结构 | 新建 `lib/log_component/`(遵循 lib/fs_manager 模式,可 native 单测) | 放 src/ 下,跟 debug.h/cpp 一样不可测 |

## 3. 架构与数据流

### 3.1 总览

```
[任意业务模块]  LOG_INFO("camera", "frame %d", n)  ──┐
[任意业务模块]  LOG_WARN("fs", "write retry")      ──┤
[任意业务模块]  LOG_ERROR("ota", "chunk timeout")  ──┘
                       │  (task 上下文,宏内短路)
                       ▼
            ┌───────────────────────┐
            │  log_component        │
            │                       │
            │  volatile threshold   │ ←── NVS 加载,web 可改
            │  ring buffer (4KB)    │     (portMUX 临界区)
            │  overflow counter     │
            └──────────┬────────────┘
                       │  (log_writer_task,每 2s 唤醒)
                       ▼
            ┌───────────────────────┐
            │  LittleFS /log.txt    │
            │  ≤ LOG_FILE_MAX_SIZE  │
            │  64KB rewind 截断覆盖 │
            └──────────┬────────────┘
                       │  HTTP 读
                       ▼
[Web 浏览器] /panel_log (iframe)
   ├─ GET  /api/logs/content        全文 → <pre>
   ├─ GET  /api/logs/download       → triggerDownload()
   ├─ POST /api/logs/clear          → 截断 /log.txt
   ├─ GET  /api/logs/level          → 当前阈值
   ├─ POST /api/logs/level          → 改阈值 + 落 NVS
   └─ GET/POST  (轮询切换由前端 setInterval 控制)

[Web 浏览器] /panel_files (iframe)
   └─ GET  /api/fs/download?f=xxx   → triggerDownload()  ← 复用同一 helper
```

### 3.2 文件清单

**新增**:
| 文件 | 行数预估 | 作用 |
|------|----------|------|
| `lib/log_component/log.h` | ~30 | 公共接口 |
| `lib/log_component/log.cpp` | ~200 | ESP32 实现 |
| `lib/log_component/log_native.h` | ~25 | native 后端接口 |
| `lib/log_component/log_native.cpp` | ~100 | native stub(PC 单测) |
| `test/test_log_component/main.cpp` | ~30 | Unity 入口 |
| `test/test_log_component/test_*.cpp` | ~10 个 case | 单元测试 |
| `test/test_log_component/mock_native.hpp` | ~50 | mock NVS/FS/clock |
| `data/panel_log.htm` | ~120 | Logs tab 页面 |
| `data/download.js` | ~25 | 通用下载 helper |

**修改**:
| 文件 | 变更 |
|------|------|
| `src/main.cpp` | `setup()` 中 `log_init()` 放在 `xTaskCreate` 之前 |
| `src/tasks.h` | 加 `void task_log_entry(void* arg);` 声明 |
| `src/tasks.cpp` | 加 `task_log_entry` 实现(vTaskDelay + flush) |
| `src/web_api.cpp` | 新增 6 个 `/api/logs/*` + 1 个 `/api/fs/download` 端点 |
| `src/web_stream.cpp` | 新增 `/panel_log` + `/download.js` 静态路由;`web_api_register` 多调一次 |
| `src/config.h` | 新增 10 个 `LOG_*` 配置常量 (宏定义,详见 §5 完整列表) |
| `data/index.html` | nav 第 5 个 tab 按钮 |
| `data/panel_files.htm` | 引入 `download.js`,每行加「下载」按钮 |

**不动**:
- `lib/fs_manager/*`(复用)
- `data/upload.js`(已存在)
- `task_debug_entry` / `src/debug.*`(按决策 7 保持原样)

## 4. C++ 组件 — `lib/log_component/`

### 4.1 公共接口 (`log.h`)

```cpp
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum LogLevel {
    LOG_DEBUG = 0,
    LOG_INFO  = 1,
    LOG_WARN  = 2,
    LOG_ERROR = 3
};

const char* log_level_str(LogLevel l);  // "DEBUG"/"INFO"/"WARN"/"ERROR"

void      log_init();                              // 读 NVS, 启动 writer task
void      log_emit(LogLevel lvl, const char* mod, const char* fmt, ...);
LogLevel  log_get_level();
void      log_set_level(LogLevel l);               // 改内存 + 异步落 NVS
void      log_flush_now();                         // 立即 flush,留给 OTA 前清场

// 宏直接读,单条 load 指令
extern volatile LogLevel g_log_threshold;
// 注:若实现期编译器/平台支持,实现者可改用 std::atomic<LogLevel>,代码可读性更好。
// 本 spec 选 volatile 是为与现有 snapshot 的 portMUX 风格保持一致。

#ifdef __cplusplus
}
#endif

// === 宏层短路:level < threshold 时不格式化、不持锁 ===
#define LOG_EMIT(lvl, mod, ...) do { \
    if ((lvl) >= g_log_threshold) log_emit((lvl), (mod), __VA_ARGS__); \
} while(0)
#define LOG_DEBUG(mod, ...) LOG_EMIT(LOG_DEBUG, mod, __VA_ARGS__)
#define LOG_INFO(mod, ...)  LOG_EMIT(LOG_INFO,  mod, __VA_ARGS__)
#define LOG_WARN(mod, ...)  LOG_EMIT(LOG_WARN,  mod, __VA_ARGS__)
#define LOG_ERROR(mod, ...) LOG_EMIT(LOG_ERROR, mod, __VA_ARGS__)
```

### 4.2 内部状态 (`log.cpp`)

| 变量 | 类型 | 用途 |
|------|------|------|
| `g_log_threshold` | `volatile LogLevel` | 宏直接读,set_level 改写;初值 `log_init()` 从 NVS 加载 |
| `g_ring` | `char[LOG_BUFFER_SIZE]` (4KB) | 循环缓冲,存待 flush 的行 |
| `g_ring_head` | `size_t` | 写指针 |
| `g_ring_used` | `size_t` | 已用字节 |
| `g_ring_mux` | `portMUX_TYPE` | 保护 ring 的自旋锁(写入 < 10µs) |
| `g_dropped_lines` | `uint32_t` | 溢出计数；每跨过 100 的倍数,flush 时在文件尾追加一行 `[WARN] [log] dropped N lines`,由 `g_dropped_reported` 跟踪上次报告点 |
| `g_dropped_reported` | `uint32_t` | 上次报告 drop 计数,差值 ≥ 100 时追加警告并前进 |
| `g_nvs_pending` | `bool` | set_level 时设,writer flush 时统一落 NVS |
| `g_nvs_pending_value` | `LogLevel` | 待落盘值 |
| `g_flush_notify` | `TaskHandle_t` | writer task 句柄,`log_flush_now()` 用 `xTaskNotifyGive` 唤醒 |
| `g_log_disabled` | `bool` | FS 没挂/创建失败时置 true,log_emit 直接 return |
| `g_log_initialized` | `bool` | 幂等保护,`log_init()` 重复调直接 return |

### 4.3 Writer Task

在 `log_init()` 末尾创建:

```cpp
xTaskCreate(task_log_entry, "log", LOG_TASK_STACK, nullptr, LOG_TASK_PRIO, &g_log_flush_task);
```

`task_log_entry`(`src/tasks.cpp` 或 `lib/log_component/log.cpp` 内,选 lib):

```cpp
void task_log_entry(void* arg) {
    (void)arg;
    while (true) {
        // 等 2s,或被 log_flush_now 唤醒
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LOG_FLUSH_MS));
        flush_ring_to_file();
    }
}
```

栈 `LOG_TASK_STACK=2048`,优先级 `LOG_TASK_PRIO=1`,与 web/debug 任务同。

### 4.4 Flush 算法(4 步)

```cpp
void flush_ring_to_file() {
    // 1. drain ring 到临时缓冲 (临界区,只 memcpy)
    char tmp[LOG_BUFFER_SIZE];
    size_t n;
    taskENTER_CRITICAL(&g_ring_mux);
    n = drain_ring(tmp, sizeof(tmp));
    taskEXIT_CRITICAL(&g_ring_mux);
    if (n == 0 && !g_nvs_pending) return;

    // 2. 写 NVS (如需)
    if (g_nvs_pending) {
        nvs_write_level(g_nvs_pending_value);
        g_nvs_pending = false;
    }

    // 3. 兜底:文件被外部删 → 重建
    if (!fs_exists(LOG_FILE_PATH)) {
        fs_write(LOG_FILE_PATH, (const uint8_t*)"", 0);
    }

    // 4. 追加 + 截断
    File f = LittleFS.open(LOG_FILE_PATH, "a");
    if (!f) { Serial.println("[log] open failed, dropping"); return; }
    f.write(tmp, n);
    f.close();

    size_t sz = fs_size(LOG_FILE_PATH);
    if (sz > LOG_FILE_MAX_SIZE) {
        // rewind: 保留最后 (MAX - n) 字节 + 新写入
        size_t keep = LOG_FILE_MAX_SIZE - n;
        size_t skip = sz - keep;
        File r = LittleFS.open(LOG_FILE_PATH, "r");
        r.seek(skip);
        char* tail = (char*)malloc(keep);
        if (!tail) { r.close(); return; }
        r.read(tail, keep);
        r.close();
        File w = LittleFS.open(LOG_FILE_PATH, "w");  // truncate
        w.write(tail, keep);
        w.write(tmp, n);
        w.close();
        free(tail);
    }

    // 5. dropped 警告:每跨过 100 的倍数,文件尾追加一行
    //    写到文件不写回 ring(避免递归溢出),可见于下次 view
    while (g_dropped_lines >= g_dropped_reported + 100) {
        g_dropped_reported += 100;
        char warn[96];
        int wn = snprintf(warn, sizeof(warn),
                          "[t=%lums] [WARN] [log] dropped %u lines since startup\n",
                          (unsigned long)millis(),
                          (unsigned)(g_dropped_reported));
        if (wn > 0) {
            File w = LittleFS.open(LOG_FILE_PATH, "a");
            if (w) { w.write(warn, wn); w.close(); }
        }
    }
}
```

### 4.5 NVS 处理

- 读:`Preferences p; p.begin(LOG_NVS_NAMESPACE, true); uint8_t v = p.getUChar(LOG_NVS_KEY_LEVEL, 255);` 返回 255 → 视为无效,用 `LOG_LEVEL_DEFAULT`
- 写:`p.begin(LOG_NVS_NAMESPACE, false); p.putUChar(LOG_NVS_KEY_LEVEL, (uint8_t)v); p.end();`
- **不在调用方 task 里写 NVS** — `log_set_level` 只设 `g_nvs_pending`,writer task 在下次 flush 时统一落盘,避免业务 task 被 5-30ms NVS 写阻塞

### 4.6 文件缺失自动创建

`log_init()` 流程(伪代码):

```cpp
void log_init() {
    if (g_log_initialized) return;
    g_log_initialized = true;

    if (!fs_mount()) {
        Serial.println("[log] FS not mounted, log disabled");
        g_log_disabled = true;
        return;
    }

    if (!fs_exists(LOG_FILE_PATH)) {
        if (!fs_write(LOG_FILE_PATH, (const uint8_t*)"", 0)) {
            Serial.println("[log] cannot create " LOG_FILE_PATH ", log disabled");
            g_log_disabled = true;
            return;
        }
        Serial.println("[log] created " LOG_FILE_PATH);
    }

    g_log_threshold = nvs_read_level_or(LOG_LEVEL_DEFAULT);
    xTaskCreate(task_log_entry, "log", LOG_TASK_STACK, nullptr, LOG_TASK_PRIO, &g_log_flush_task);
    Serial.printf("[log] init OK, threshold=%s\n", log_level_str(g_log_threshold));
}
```

### 4.7 log_emit 内部

```cpp
void log_emit(LogLevel lvl, const char* module, const char* fmt, ...) {
    if (g_log_disabled) return;

    char line[LOG_LINE_MAX];
    int prefix = snprintf(line, sizeof(line), "[t=%lums] [%s] [%s] ",
                          (unsigned long)millis(), log_level_str(lvl), module);
    if (prefix < 0 || prefix >= (int)sizeof(line)) return;

    va_list ap;
    va_start(ap, fmt);
    int body = vsnprintf(line + prefix, sizeof(line) - prefix, fmt, ap);
    va_end(ap);
    if (body < 0) return;
    size_t total = (size_t)prefix + (size_t)body;
    if (total >= sizeof(line)) total = sizeof(line) - 1;  // 截断
    if (total < sizeof(line) - 1) { line[total++] = '\n'; line[total] = '\0'; }

    // 临界区写入 ring,溢出则丢老
    taskENTER_CRITICAL(&g_ring_mux);
    if (g_ring_used + total > LOG_BUFFER_SIZE) {
        size_t drop = (g_ring_used + total) - LOG_BUFFER_SIZE;
        g_ring_head = (g_ring_head + drop) % LOG_BUFFER_SIZE;
        g_ring_used -= drop;
        g_dropped_lines++;
        // 警告不写回 ring (避免递归溢出);由 flush_ring_to_file §4.4 步骤 5
        // 在文件尾追加
    }
    for (size_t i = 0; i < total; i++) {
        g_ring[(g_ring_head + g_ring_used) % LOG_BUFFER_SIZE] = line[i];
    }
    g_ring_used += total;
    taskEXIT_CRITICAL(&g_ring_mux);
}
```

### 4.8 Native 后端 (`log_native.h/cpp`)

`log_native.h` 与 `log.h` 同接口。`log_native.cpp` 在 `PIO_UNIT_TESTING` 下编译:

- `millis()` → `mock_clock::now_ms()`
- `LittleFS.open/write/...` → `mock_fs::instance()`(内存 map)
- `Preferences` → `mock_nvs::instance()`(内存 map)
- `xTaskCreate` → 注册 `g_log_flush_task = nullptr`,测试手动调 `log_flush_now()` 走同步路径
- **native 测试只覆盖同步路径** (`log_flush_now()` → `flush_ring_to_file()`)。FreeRTOS 计时器驱动的 2s 自动 flush 不在 native 模拟,在 ESP32 集成 smoke 步骤 1 中通过 Serial 输出验证。
- `portMUX_TYPE` → `std::mutex`(PC 上等价)
- `taskENTER/EXIT_CRITICAL` → `std::lock_guard<std::mutex>`

PlatformIO LDF 只在 `[env:native]` 编译 `log_native.cpp`,ESP32 build 选 `log.cpp`。

## 5. 配置常量 (`src/config.h` 新增段)

```cpp
// === 日志组件 ===
// 所有容量/节流常量集中在这里,组件内部不出现裸数字
#define LOG_FILE_PATH        "/log.txt"   // 文件路径
#define LOG_FILE_NAME        "log.txt"    // 下载时浏览器看到的文件名
#define LOG_FILE_MAX_SIZE    (64 * 1024)  // 文件上限;触发 rewind 截断覆盖
#define LOG_BUFFER_SIZE      (4 * 1024)   // ring buffer;够装 1-2s 流量
#define LOG_LINE_MAX         256          // 单行 snprintf 上限 (含 prefix)
#define LOG_FLUSH_MS         2000         // writer task 周期
#define LOG_TASK_STACK       2048         // writer task 栈
#define LOG_TASK_PRIO        1            // 与 web/debug 同
#define LOG_LEVEL_DEFAULT    LOG_INFO     // NVS 无值时 fallback
#define LOG_NVS_NAMESPACE    "log"        // Preferences namespace
#define LOG_NVS_KEY_LEVEL    "level"      // 阈值 key
```

要改容量/节流只动这一处。`log.cpp` / `log.h` / `web_api.cpp` 都 `#include "config.h"` 后引用宏。

## 6. Web API 端点

`src/web_api.cpp` 新增 6 个 + 1 个文件下载,`web_api_register(server)` 末尾注册:

| 方法 | 路径 | 请求体/查询 | 响应 | 说明 |
|------|------|------------|------|------|
| GET  | `/api/logs/content` | — | `text/plain` 全文 | 文件不存在 → 404 `{"error":"no log file"}` |
| GET  | `/api/logs/download` | — | `application/octet-stream` + `Content-Disposition: attachment; filename="log.txt"` | 浏览器保存为 `log.txt` |
| POST | `/api/logs/clear` | — | `{ok:true}` | 截断文件到 0 字节(`LittleFS.open(path,"w")`) |
| GET  | `/api/logs/level` | — | `{level:"INFO", value:1}` | |
| POST | `/api/logs/level` | body `{level:"DEBUG"}` 或 `?level=DEBUG` | `{ok:true, level:"DEBUG"}` / 400 `{error:"bad level"}` | 白名单 4 个字符串 |
| GET  | `/api/fs/download?f=<name>` | — | `application/octet-stream` + filename=`name` | **新**,文件管理用 |

### 6.1 handler 关键实现

```cpp
static void handle_api_logs_content(WebServer& server) {
    if (!fs_exists(LOG_FILE_PATH)) {
        server.send(404, "application/json", "{\"error\":\"no log file\"}");
        return;
    }
    String body = fs_read(LOG_FILE_PATH);
    server.send(200, "text/plain", body);
}

static void handle_api_logs_download(WebServer& server) {
    if (!fs_exists(LOG_FILE_PATH)) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"no log file\"}");
        return;
    }
    String body = fs_read(LOG_FILE_PATH);
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"" LOG_FILE_NAME "\"");
    server.send(200, "application/octet-stream", body);
}

static void handle_api_logs_clear(WebServer& server) {
    // 顺序保证 (避免与 writer task 竞态):
    //   1. log_flush_now() 排空 ring 里所有待写行 — 同步等当前 flush 完成
    //   2. delete + create 空文件
    //   3. flush_now 返回后,writer task 仍可能被 2s 定时器唤醒追加行 —
    //      这是"用户清空后又有新行追加"的正常行为,非竞态
    //   race 窗口:flush_now 返回到 fs_delete 之间 writer 写的新行会被清掉 —
    //     这是用户期望的(clear 就是清空)
    log_flush_now();
    if (fs_exists(LOG_FILE_PATH)) fs_delete(LOG_FILE_PATH);
    fs_write(LOG_FILE_PATH, (const uint8_t*)"", 0);
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_logs_level_get(WebServer& server) {
    LogLevel l = log_get_level();
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"level\":\"%s\",\"value\":%d}", log_level_str(l), (int)l);
    server.send(200, "application/json", buf);
}

static void handle_api_logs_level_post(WebServer& server) {
    String lvl = server.arg("level");  // 支持 query 或 form field
    if (lvl.length() == 0 && server.hasArg("plain")) {
        // 解析 JSON body
        StaticJsonDocument<64> doc;
        if (deserializeJson(doc, server.arg("plain"))) {
            server.send(400, "application/json", "{\"error\":\"bad json\"}");
            return;
        }
        lvl = doc["level"].as<String>();
    }
    LogLevel new_lvl;
    if      (lvl == "DEBUG") new_lvl = LOG_DEBUG;
    else if (lvl == "INFO")  new_lvl = LOG_INFO;
    else if (lvl == "WARN")  new_lvl = LOG_WARN;
    else if (lvl == "ERROR") new_lvl = LOG_ERROR;
    else { server.send(400, "application/json", "{\"error\":\"bad level\"}"); return; }
    log_set_level(new_lvl);
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"level\":\"%s\"}", log_level_str(new_lvl));
    server.send(200, "application/json", buf);
}

static void handle_api_fs_download(WebServer& server) {
    String fname = server.arg("f");
    if (fname.length() == 0 || fname.indexOf('/') >= 0 || fname.indexOf("..") >= 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad filename\"}");
        return;
    }
    String path = "/" + fname;
    if (!fs_exists(path.c_str())) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    String body = fs_read(path.c_str());
    server.sendHeader("Content-Disposition", "attachment; filename=\"" + fname + "\"");
    server.send(200, "application/octet-stream", body);
}
```

### 6.2 路由注册

`src/web_stream.cpp` 静态文件路由段:

```cpp
server.on("/panel_log", handle_panel_log);
server.on("/download.js", handle_download_js);
```

`web_api_register` 末尾追加:

```cpp
server.on("/api/logs/content", HTTP_GET, [&]() { handle_api_logs_content(server); });
server.on("/api/logs/download", HTTP_GET, [&]() { handle_api_logs_download(server); });
server.on("/api/logs/clear", HTTP_POST, [&]() { handle_api_logs_clear(server); });
server.on("/api/logs/level", HTTP_GET, [&]() { handle_api_logs_level_get(server); });
server.on("/api/logs/level", HTTP_POST, [&]() { handle_api_logs_level_post(server); });
server.on("/api/fs/download", HTTP_GET, [&]() { handle_api_fs_download(server); });
```

## 7. 前端

### 7.1 `data/panel_log.htm`

布局:

```
级别 [INFO ▼]   ☑ 自动刷新(2s)
[刷新] [下载] [清空]    状态: 已加载 12.3 KB

┌──────────────────────────────────────────┐
│ [t=  1234ms] [INFO ] [camera] 帧捕获成功   │
│ [t=  1234ms] [INFO ] [control] PID 更新   │
│ [t=  1234ms] [WARN ] [fs    ] 写入重试     │
│ [t=  1234ms] [ERROR] [ota   ] chunk timeout│
│ ... (auto-scroll 到最底)                   │
│                                          │
└──────────────────────────────────────────┘
```

关键 JS:

```js
var preEl, sizeEl, autoTimer = null;

function refreshContent() {
    fetch('/api/logs/content').then(function(r) {
        if (!r.ok) { sizeEl.textContent = '无日志文件'; preEl.textContent = ''; return null; }
        return r.text();
    }).then(function(t) {
        if (t === null) return;
        var nearBottom = (preEl.scrollTop + preEl.clientHeight + 50 >= preEl.scrollHeight);
        preEl.textContent = t;
        // 字符计 ≈ 字节数(UTF-8 字符多数为 ASCII 日志行);显示给用户作体感参考
        sizeEl.textContent = '已加载 ' + (t.length / 1024).toFixed(1) + ' KB';
        if (nearBottom) preEl.scrollTop = preEl.scrollHeight;
    }).catch(function() { sizeEl.textContent = '刷新失败'; });
}

function setAutoRefresh(on) {
    if (autoTimer) { clearInterval(autoTimer); autoTimer = null; }
    if (on) autoTimer = setInterval(refreshContent, 2000);
}

function clearLogs() {
    if (!confirm('确认清空所有日志?此操作不可撤销。')) return;
    fetch('/api/logs/clear', { method: 'POST' }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) { preEl.textContent = ''; sizeEl.textContent = '已加载 0 KB'; }
        else alert('清空失败: ' + j.error);
    });
}

function changeLevel(v) {
    fetch('/api/logs/level', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ level: v })
    }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) flashMsg('已保存: ' + j.level);
        else alert('失败: ' + j.error);
    });
}

function loadLevel() {
    fetch('/api/logs/level').then(function(r) { return r.json(); }).then(function(j) {
        document.getElementById('level-sel').value = j.level;
    });
}

// init
loadLevel();
refreshContent();
```

CSS (追加到 `data/style.css`):

```css
.log-pre {
    font-family: "Cascadia Code", "Fira Code", monospace;
    font-size: 12px;
    line-height: 1.4;
    background: #0d0d1a;
    border: 1px solid #0f3460;
    border-radius: 4px;
    padding: 12px;
    height: calc(100vh - 240px);
    overflow: auto;
    white-space: pre;
    color: #e0e0e0;
    margin-top: 12px;
}
.log-toolbar { display: flex; gap: 12px; align-items: center; flex-wrap: wrap; margin-bottom: 8px; }
.log-status { color: #888; font-size: 13px; margin-left: auto; }
```

### 7.2 `data/download.js` (新)

```js
// === 通用文件下载触发器 ===
// 用法:
//   triggerDownload({ url: '/api/logs/download', filename: 'log.txt' });
//   triggerDownload({ url: '/api/fs/download?f=index.html', filename: 'index.html' });
// 浏览器原生 <a download> + 同源 URL;零依赖;小文件秒下;大文件浏览器自己流式。
(function (global) {
    'use strict';
    function triggerDownload(opts) {
        if (!opts || !opts.url) throw new Error('triggerDownload: url required');
        var a = document.createElement('a');
        a.href = opts.url;
        a.download = opts.filename || '';
        a.style.display = 'none';
        document.body.appendChild(a);
        a.click();
        document.body.removeChild(a);
    }
    global.triggerDownload = triggerDownload;
}(window));
```

### 7.3 `data/index.html` (改)

nav 第 5 个按钮:

```html
<button onclick="switchPanel('panel_log',this)">日志</button>
```

### 7.4 `data/panel_files.htm` (改)

`<head>` 引入 download.js(已有 upload.js,追加):

```html
<script src="/upload.js"></script>
<script src="/download.js"></script>
```

行操作列从 1 个按钮变 2 个:

```js
// 改 loadFiles() 里的模板
tbody.innerHTML += '<tr><td>' + f.name + '</td><td>' + size + '</td><td>' +
    '<button class="btn" onclick="triggerDownload({url:\'/api/fs/download?f=' + encodeURIComponent(f.name) + '\', filename:\'' + f.name + '\'})">下载</button>' +
    '<button class="btn btn-danger" onclick="deleteFile(\'' + f.name + '\')">删除</button>' +
    '</tr>';
```

## 8. 错误处理矩阵

| 类别 | 场景 | 行为 | 备注 |
|------|------|------|------|
| **编译** | `LOG_*` 宏缺 fmt 参 | GCC `##__VA_ARGS__` 自动吃空；编不过说明用错 | 文档注明至少 1 个 fmt |
| **运行** | `log_init()` FS 未挂 | Serial 打印,置 `g_log_disabled=true` | log_emit 后续 no-op |
| **运行** | `log_init()` 文件创建失败 | Serial 打印原因,置 disabled | 同上 |
| **运行** | `log_emit` ring 已满 | 丢老 + `g_dropped_lines++` | 每 100 次溢出插一行 `[WARN] [log] dropped 100 lines` |
| **运行** | flush open 失败 | Serial 打印,丢该批 | 下次重试 |
| **运行** | flush 写完后文件被外部删 | `fs_exists` 兜底重建 | 已被外部删场景 |
| **NVS** | 读失败 / 首启无值 | 用 `LOG_LEVEL_DEFAULT` | |
| **NVS** | 写失败 | Serial 打印,内存阈值仍生效 | 阈值"看似存了但重启丢" |
| **并发** | 多 task 同时 log_emit | 临界区保护 | 持锁 < 10µs |
| **Web** | content 文件不存在 | 404 + `{"error":"no log file"}` | pre 显空 |
| **Web** | level body 缺字段 | 400 + `{"error":"missing level"}` | |
| **Web** | level 字符串无效 | 400 + `{"error":"bad level"}` | 白名单 |
| **Web** | fs/download 文件名含 `/` 或 `..` | 400 + `{"error":"bad filename"}` | 路径穿越 |
| **Web** | fs/download 文件不存在 | 404 + `{"error":"not found"}` | |
| **Web** | 客户端断网 | fetch 抛错接住,显"刷新失败" | 轮询到恢复自动重连 |

## 9. 关键不变式(写代码时保住)

```
1. log_emit() 持锁时间 < 10µs (只 memcpy, 不 I/O)
2. flush 期间不持 ring mutex (drain → unlock → 写文件)
3. 写文件失败不 panic,下次 flush 重试
4. 阈值变更 (log_set_level) 永不在持锁状态调
5. log_init() 幂等 (重复调不重建 task, 不重读 NVS)
6. /log.txt 体积永远 ≤ LOG_FILE_MAX_SIZE + LOG_BUFFER_SIZE (一次 flush 极限)
7. web handler 不调 log_emit (避免 web task 反向依赖 ring mutex)
```

第 6 条 64KB + 4KB 极限 = 68KB 短暂超,下次 flush rewind 立即纠正,可接受。

## 10. 测试策略

### 10.1 native 单元测试 (`test/test_log_component/`)

照 `test/test_fs_manager/` 模式,每个 case 一个 `test_*.cpp`,主入口 `main.cpp` 用 Unity。

| 测试 | 验证 |
|------|------|
| `test_threshold_filter.cpp` | threshold=INFO 时,LOG_DEBUG 调用 → ring 仍空;LOG_INFO/LOG_WARN 调用 → ring 增长 |
| `test_ring_drain.cpp` | 写 10 条 → drain → 顺序正确、内容完整 |
| `test_ring_overflow.cpp` | 写满 ring + 1 行 → 老行被覆盖,新行在尾;`g_dropped_lines` 正确 |
| `test_format.cpp` | `LOG_INFO("cam","frame %d",42)` 输出形如 `[t=*ms] [INFO] [cam] frame 42\n` |
| `test_long_line.cpp` | fmt 输出 > LOG_LINE_MAX → snprintf 截断但不溢出 |
| `test_set_level_persists.cpp` | `log_set_level(LOG_DEBUG)` → mock NVS 被调,传入 DEBUG;`log_get_level()` 返回 DEBUG |
| `test_nvs_default.cpp` | mock NVS 读失败 → `log_get_level()` = `LOG_LEVEL_DEFAULT` |
| `test_file_auto_create.cpp` | `log_init()` 时文件不存在 → 自动创建空文件 |
| `test_clear_truncates.cpp` | `log_clear()` 模拟 → 文件大小 = 0 |
| `test_concurrent_emit.cpp` | 4 线程各 log 1000 行 → 最终文件总行数 ≤ 4000;`g_dropped_lines ≥ 0`(可能非零,正常);按写入序号 0..3999 排序后是 0..N 的连续前缀(允许部分被 drop 覆盖);无重复序号 |
| `test_concurrent_set_get.cpp` | 1 线程 set_level,1 线程 get_level → 无死锁,get 总是 4 个枚举值之一 |
| `test_rewind_truncates.cpp` | 写超 64KB → flush 后文件 ≤ 64KB,内容是最新的 |
| `test_init_idempotent.cpp` | `log_init()` 调两次不崩不重建 task |

mock 设施(`test_log_component/mock_native.hpp`):
- `mock_nvs::put/get/clear`
- `mock_fs::write/read/exists/delete/size` (基于 `std::map<std::string, std::string>`)
- `mock_clock::set_millis(uint32_t)` 让测试可控时间(无需 sleep)

### 10.2 ESP32 集成 smoke(手动)

```bash
pio run -e esp32cam -t upload && pio run -e esp32cam -t uploadfs
```

1. 冒烟:Serial 看到 `[log] created /log.txt` 或 `loaded /log.txt`
2. 写入:触发 boot log + web 请求若干
3. web 查看:点「日志」tab,内容出现;开「自动刷新」,刷 OTA/web 请求,新行追加到底
4. 下载:点「下载」,浏览器保存 `log.txt`,内容与页面一致
5. 清空:点「清空」,确认对话框,确认后 pre 变空
6. 级别变更:下拉选 DEBUG,提示"已保存";改临时代码打 DEBUG,新行立刻出现;重启,级别仍是 DEBUG
7. 文件管理下载:切到「文件管理」,对 `style.css` 点「下载」,浏览器保存;`index.html` 同理
8. rewind 验证(可选):临时代码狂打日志,等 2s,web 上看 pre 大小稳定 ~64KB,内容是最新的

第 1、3、4、5、6 必过;7、8 nice-to-have。

### 10.3 性能基线

- **写吞吐**: log_emit 持锁 < 10µs,业务 task 几乎无感
- **flush 占用**: 2s 一次,单次 ~5-20ms 写 LittleFS;不阻塞 web
- **web 拉取**: 64KB 文本在局域网 < 100ms 返回

## 11. 未来扩展(YAGNI 列表,本次不做)

- ❌ ISR 上下文 `log_emit_from_isr()` 变种
- ❌ 日志轮转 3 文件 / 按天分片
- ❌ web 端级别过滤下拉 / 关键字搜索
- ❌ 压缩下载(gzip)
- ❌ 远程 syslog 推送
- ❌ 多个 log 命名空间(目前所有模块共用 1 个 namespace)

## 12. 风险与回退

| 风险 | 触发条件 | 回退方案 |
|------|----------|----------|
| NVS 写失败造成 OOM 累加 | ESP32 NVS partition 满(罕见,flash 写满前就 OOM 了) | catch + Serial 警告,内存阈值仍生效,用户重启用 `esptool erase_nvs` 恢复 |
| rewind 期间 free 失败 | 极端 RAM 压力 | 直接 return,下次 flush 重试;文件暂时超 64KB,下次再纠 |
| 写穿触发 web handler 死锁 | 未来某天 web handler 调 log_emit | 写代码纪律 `web handler 不调 log_emit`;code review 检查 |
| FS 满 | 已有文件 + log + 上传大文件 | log_file 已 rewind 控 ≤ 64KB,FS 满主因是其他上传;`fs_used` API 已在 sysinfo |
| 5Hz 状态信息打 log 把文件刷爆 | 如果未来 task_debug_entry 改用 log | 当前决策 7 是 keep separate;若违反,64KB rewind 保证不爆 FS,但历史只剩最新 64KB,无 crash 风险 |

## 13. Definition of Done

实施完成必须全部满足:

1. **native 单测全部 pass** — `test/test_log_component/` 至少 12 个 case (阈值过滤 / ring drain / overflow / format / long_line / set_level 持久化 / NVS 默认 / 文件自动创建 / clear 截断 / 并发 emit / 并发 set_get / rewind 截断 / init 幂等)
2. **ESP32 集成 smoke 关键步 pass** — §10.2 步骤 1 (冒烟) / 3 (查看) / 4 (下载) / 5 (清空) / 6 (级别变更) 必过
3. **代码预算** — `src/web_api.cpp` 增量 < 8KB;`lib/log_component/log.cpp` < 6KB;面板 HTML < 4KB;`download.js` < 1KB
4. **编译清洁** — `pio run -e esp32cam` 无 warning (现已有 -Werror 等价纪律);固件 Flash 增量 < 30KB
5. **不变式保住** — §9 全部 7 条
6. **文档更新** — `README.md` 增 1 节: web API 表格加 6 个 logs 端点 + 1 个 fs/download;新加「日志组件使用示例」段落(展示业务模块怎么 `LOG_INFO(...)`)

---

**附录 — 关键文件位置速查**

- 新 lib: `lib/log_component/{log.h, log.cpp, log_native.h, log_native.cpp}`
- 新测试: `test/test_log_component/`
- 新前端: `data/panel_log.htm`, `data/download.js`
- 改 `src/config.h` 第 X 行起(具体位置由实现时定)
- 改 `src/main.cpp` setup 段
- 改 `src/tasks.h`/`.cpp` 加 `task_log_entry`
- 改 `src/web_api.cpp` 末尾 + `src/web_stream.cpp` 静态路由段
- 改 `data/index.html` nav、`data/panel_files.htm` 引入 + 行模板
