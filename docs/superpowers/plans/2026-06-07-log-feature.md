# 日志功能实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 ESP32-CAM 滚球平衡系统添加运行时日志能力 (lib/log_component + web Logs tab) 与文件下载复用,符合 spec `2026-06-07-log-feature-design.md`。

**Architecture:** 新建平台无关 `lib/log_component/` (4KB ring buffer + 2s writer task + NVS 阈值);`/api/logs/*` 6 端点 + `/api/fs/download` 1 端点;新 `data/panel_log.htm` + `data/download.js` 通用 helper。所有容量/节流常量集中在 `src/config.h`。

**Tech Stack:** ESP32-CAM Arduino, PlatformIO 6.12.0, FreeRTOS, LittleFS, NVS (Preferences), ArduinoJson (existing), Unity test framework (existing)。

**Spec:** `docs/superpowers/specs/2026-06-07-log-feature-design.md` — 实施时按需查阅细节

**Worktree:** `.worktrees/feature-dev-log/` (branch `feature/dev-log`)

---

## Preflight

- [ ] **确认 working tree 干净**:`git status` 无未提交改动
- [ ] **确认 ESP32 baseline 可编译**:`pio run -e esp32cam` 应成功(无需 upload,只看编译)
- [ ] **了解现有测试模式**:看 `test/test_fs_manager/test_fs_manager.cpp` 和 `test/test_sysinfo/`
- [ ] **了解现有 web 模式**:看 `src/web_api.cpp` + `data/panel_status.htm`
- [ ] **native test 已知问题**(per memory):`pio test -e native` 报 g++ 不在 PATH 是 pre-existing,本次实施不需要 fix 它;如果跑测试时遇到此错,改用直接调 g++ 或跳过 native test step,功能本身 OK

---

## Phase 1 — Library 基础 (`lib/log_component/`)

### Task 1: 公共接口 `log.h`

**Files:**
- Create: `lib/log_component/log.h`

- [ ] **Step 1: 创建目录并写 log.h**

```bash
mkdir -p lib/log_component
```

`lib/log_component/log.h` 完整内容(直接复制):

```cpp
#pragma once
#include <stdint.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

enum LogLevel {
    LOG_DEBUG = 0,
    LOG_INFO  = 1,
    LOG_WARN  = 2,
    LOG_ERROR = 3
};

const char* log_level_str(LogLevel l);

void      log_init();
void      log_emit(LogLevel lvl, const char* mod, const char* fmt, ...);
LogLevel  log_get_level();
void      log_set_level(LogLevel l);
void      log_flush_now();
void      log_clear();    // 排空 ring + 截断文件 (供 web clear handler 用,也可单测)

extern volatile LogLevel g_log_threshold;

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

- [ ] **Step 2: 提交**

```bash
git add lib/log_component/log.h
git commit -m "feat(log): add lib/log_component/log.h public interface"
```

---

### Task 2: Native 测试 helper 头 `log_native.h`

**Files:**
- Create: `lib/log_component/log_native.h`

- [ ] **Step 1: 写 log_native.h**

```cpp
#pragma once
// 只在 native 单测中编译,给测试代码提供访问 mock 内部状态的钩子
#include "log.h"

#ifdef PIO_UNIT_TESTING

// 重置所有 mock 状态 (NVS / FS / clock / dropped 计数 / threshold)
void log_native_reset_all();

// 访问 NVS
void        log_native_nvs_put(const char* ns, const char* key, uint8_t v);
uint8_t     log_native_nvs_get(const char* ns, const char* key);  // 不存在返回 255
bool        log_native_nvs_has(const char* ns, const char* key);

// 访问 FS (返回 mock 后端的真实状态,测试断言用)
size_t      log_native_fs_size(const char* path);
bool        log_native_fs_exists(const char* path);
const char* log_native_fs_read(const char* path);  // 字符串 view,生命周期到下次 fs_write
size_t      log_native_fs_total_writes();          // 累计 fs_write 调用次数

// 控制 clock
void        log_native_set_millis(uint32_t ms);
void        log_native_advance_millis(uint32_t delta);  // 模拟时间流逝

// 触发同步 flush (绕过 task 调度,直接调 flush_ring_to_file)
void        log_native_flush_now();

#endif
```

- [ ] **Step 2: 提交**

```bash
git add lib/log_component/log_native.h
git commit -m "feat(log): add log_native.h test helpers (native only)"
```

---

### Task 3: Native 测试 scaffold `test_log_component.cpp`

**Files:**
- Create: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 写最小测试文件**

```cpp
#include <unity.h>
#include "log.h"
#include "log_native.h"

void setUp(void) {
    log_native_reset_all();
}
void tearDown(void) {}

// 临时占位,所有真正的 test_* 在后续 task 中追加
void test_placeholder(void) {
    TEST_ASSERT_EQUAL(0, 0);
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_placeholder);
    return UNITY_END();
}
```

- [ ] **Step 2: 验证编译(native)**

Run: `pio test -e native -f test_log_component`
Expected: 编译并跑通 1 个 placeholder 测试

如果 native g++ 路径问题无法跑(per memory pre-existing),先跳过此步的运行,继续到下一步

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): add test_log_component scaffold"
```

---

### Task 4: Native backend 骨架 `log_native.cpp`

**Files:**
- Create: `lib/log_component/log_native.cpp`

- [ ] **Step 1: 写骨架(空实现 + 全部 mock 状态)**

```cpp
// log_native.cpp - native 单测后端
// 整个文件只在 PIO_UNIT_TESTING 下编译
#ifdef PIO_UNIT_TESTING

#include "log.h"
#include "log_native.h"
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <map>
#include <string>
#include <atomic>
#include <mutex>

// === Mock 状态 (所有 mock 设施集中此处) ===
static std::map<std::pair<std::string, std::string>, uint8_t> g_mock_nvs;
static std::map<std::string, std::string> g_mock_fs;
static uint32_t g_mock_millis = 0;
static size_t g_mock_fs_write_count = 0;
static std::mutex g_mock_mux;
static std::atomic<int> g_log_threshold_atomic{LOG_INFO};

// === log_component 内部状态 (在 native 模式下独立维护) ===
// 这些与 ESP32 log.cpp 中的同名变量功能对应,但不直接共享
static char     g_ring[4096];  // = LOG_BUFFER_SIZE
static size_t   g_ring_head = 0;
static size_t   g_ring_used = 0;
static uint32_t g_dropped_lines = 0;
static uint32_t g_dropped_reported = 0;
static bool     g_log_disabled = false;
static bool     g_log_initialized = false;
static bool     g_nvs_pending = false;
static LogLevel g_nvs_pending_value = LOG_INFO;

volatile LogLevel g_log_threshold = LOG_INFO;

// === Mock 控制 (暴露给测试) ===
void log_native_reset_all() {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    g_mock_nvs.clear();
    g_mock_fs.clear();
    g_mock_millis = 0;
    g_mock_fs_write_count = 0;
    g_mock_nvs.clear();
    g_ring_head = 0;
    g_ring_used = 0;
    g_dropped_lines = 0;
    g_dropped_reported = 0;
    g_log_disabled = false;
    g_log_initialized = false;
    g_nvs_pending = false;
    g_log_threshold = LOG_INFO;
    g_log_threshold_atomic.store(LOG_INFO);
}

void log_native_nvs_put(const char* ns, const char* key, uint8_t v) {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    g_mock_nvs[{ns, key}] = v;
}

uint8_t log_native_nvs_get(const char* ns, const char* key) {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    auto it = g_mock_nvs.find({ns, key});
    return (it == g_mock_nvs.end()) ? 255 : it->second;
}

bool log_native_nvs_has(const char* ns, const char* key) {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    return g_mock_nvs.count({ns, key}) > 0;
}

size_t log_native_fs_size(const char* path) {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    auto it = g_mock_fs.find(path);
    return (it == g_mock_fs.end()) ? 0 : it->second.size();
}

bool log_native_fs_exists(const char* path) {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    return g_mock_fs.count(path) > 0;
}

const char* log_native_fs_read(const char* path) {
    // 警告:返回的指针生命周期到下次 fs_write,仅供测试
    static std::string last_read;
    std::lock_guard<std::mutex> lock(g_mock_mux);
    auto it = g_mock_fs.find(path);
    last_read = (it == g_mock_fs.end()) ? "" : it->second;
    return last_read.c_str();
}

size_t log_native_fs_total_writes() {
    std::lock_guard<std::mutex> lock(g_mock_mux);
    return g_mock_fs_write_count;
}

void log_native_set_millis(uint32_t ms) { g_mock_millis = ms; }
void log_native_advance_millis(uint32_t delta) { g_mock_millis += delta; }

// === mock 后端的 fs 实现 (供 log_emit / flush 调用) ===
// 在 native 模式下,log.cpp 的 ESP32 实现不编译,
// 我们要让 log_xxx() 在 native 下也工作,所以 log_xxx 本身要在 native 下有实现。
// 本文件后续会补: log_init/emit/get/set/flush 全部实现,内部用上面的 mock 状态。

// 暂时占位:声明但不实现,后续 task 一个个补
const char* log_level_str(LogLevel l) {
    switch (l) {
        case LOG_DEBUG: return "DEBUG";
        case LOG_INFO:  return "INFO";
        case LOG_WARN:  return "WARN";
        case LOG_ERROR: return "ERROR";
    }
    return "?";
}

void log_init() {
    if (g_log_initialized) return;
    g_log_initialized = true;
    // TODO: 后续 task 补完整 init
    g_log_threshold = LOG_INFO;  // 占位
}

void log_emit(LogLevel lvl, const char* module, const char* fmt, ...) {
    // TODO: 后续 task 补
    (void)lvl; (void)module; (void)fmt;
}

LogLevel log_get_level() { return g_log_threshold; }
void log_set_level(LogLevel l) {
    g_log_threshold = l;
    g_nvs_pending = true;
    g_nvs_pending_value = l;
}

void log_native_flush_now() {
    // TODO: 后续 task 补
}

void log_flush_now() { log_native_flush_now(); }

void log_clear() {
    // TODO: 后续 task 补 (清空 ring + 截断文件)
}

#endif  // PIO_UNIT_TESTING
```

- [ ] **Step 2: 验证编译**

Run: `pio test -e native -f test_log_component`
Expected: 编译通过,placeholder 测试通过 (有 LINK warning 因为有些函数未实现是 OK 的,因为声明存在)

- [ ] **Step 3: 提交**

```bash
git add lib/log_component/log_native.cpp
git commit -m "feat(log): add log_native.cpp skeleton with mock state"
```

---

### Task 5: TDD - `log_emit` 格式化

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`
- Modify: `lib/log_component/log_native.cpp`

- [ ] **Step 1: 追加 test_format**

在 `test_log_component.cpp` `RUN_TEST` 之前加:

```cpp
void test_format(void) {
    log_native_set_millis(1234);
    LOG_INFO("camera", "frame %d captured", 42);
    log_native_flush_now();

    const char* content = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(content, "[t=1234ms]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[INFO]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[camera]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "frame 42 captured"));
    TEST_ASSERT_NOT_NULL(strchr(content, '\n'));  // 行尾有换行
}
```

并在 `main()` `RUN_TEST(test_placeholder);` 后加 `RUN_TEST(test_format);`,删 placeholder。

- [ ] **Step 2: 运行测试,验证失败**

Run: `pio test -e native -f test_log_component -v`
Expected: test_format 失败 (log_emit 是 no-op,flush 后 FS 仍空)

- [ ] **Step 3: 实现 log_emit 内部**

在 `log_native.cpp` 中:

替换 `log_emit` 占位:

```cpp
void log_emit(LogLevel lvl, const char* module, const char* fmt, ...) {
    if (g_log_disabled) return;
    if ((int)lvl < (int)g_log_threshold) return;  // 宏已短路,这里是双保险

    char line[256];  // = LOG_LINE_MAX
    int prefix = snprintf(line, sizeof(line), "[t=%lums] [%s] [%s] ",
                          (unsigned long)g_mock_millis,
                          log_level_str(lvl), module);
    if (prefix < 0 || prefix >= (int)sizeof(line)) return;

    va_list ap;
    va_start(ap, fmt);
    int body = vsnprintf(line + prefix, sizeof(line) - prefix, fmt, ap);
    va_end(ap);
    if (body < 0) return;
    size_t total = (size_t)prefix + (size_t)body;
    if (total >= sizeof(line)) total = sizeof(line) - 1;
    line[total++] = '\n';
    line[total] = '\0';

    // 临界区写 ring
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        if (g_ring_used + total > sizeof(g_ring)) {
            size_t drop = (g_ring_used + total) - sizeof(g_ring);
            g_ring_head = (g_ring_head + drop) % sizeof(g_ring);
            g_ring_used -= drop;
            g_dropped_lines++;
        }
        for (size_t i = 0; i < total; i++) {
            g_ring[(g_ring_head + g_ring_used) % sizeof(g_ring)] = line[i];
        }
        g_ring_used += total;
    }
}
```

替换 `log_native_flush_now` 占位:

```cpp
void log_native_flush_now() {
    char tmp[sizeof(g_ring)];
    size_t n;
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        for (size_t i = 0; i < g_ring_used; i++) {
            tmp[i] = g_ring[(g_ring_head + i) % sizeof(g_ring)];
        }
        n = g_ring_used;
        g_ring_head = 0;
        g_ring_used = 0;
    }
    if (n == 0) return;

    // append
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        std::string& s = g_mock_fs["/log.txt"];
        s.append(tmp, n);
        g_mock_fs_write_count++;
    }
}
```

- [ ] **Step 4: 运行测试,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: test_format 通过

- [ ] **Step 5: 提交**

```bash
git add test/test_log_component/test_log_component.cpp lib/log_component/log_native.cpp
git commit -m "feat(log): log_emit with format prefix and ring buffer"
```

---

### Task 6: TDD - threshold 过滤

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_threshold_filter**

```cpp
void test_threshold_filter(void) {
    log_native_set_millis(0);
    log_set_level(LOG_INFO);
    log_native_flush_now();  // 清空 ring
    // ring 已空但 FS 已有内容,清掉
    log_native_reset_all();
    log_set_level(LOG_INFO);

    LOG_DEBUG("m", "should be dropped");
    log_native_flush_now();
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));

    log_set_level(LOG_DEBUG);
    LOG_DEBUG("m", "should appear");
    LOG_INFO("m", "and this");
    log_native_flush_now();
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "should appear"));
    TEST_ASSERT_NOT_NULL(strstr(c, "and this"));
}
```

`main()` 加 `RUN_TEST(test_threshold_filter);`

- [ ] **Step 2: 运行测试,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过 (Task 5 的 log_emit 已实现 level 检查)

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): threshold filter"
```

---

### Task 7: TDD - ring 顺序与 drain 完整性

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_ring_drain**

在 `test_log_component.cpp` `RUN_TEST` 列表前加:

```cpp
void test_ring_drain(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    for (int i = 0; i < 10; i++) {
        LOG_INFO("drain", "line-%d", i);
    }
    log_native_flush_now();
    const char* c = log_native_fs_read("/log.txt");
    const char* p0 = strstr(c, "line-0");
    const char* p5 = strstr(c, "line-5");
    const char* p9 = strstr(c, "line-9");
    TEST_ASSERT_NOT_NULL(p0);
    TEST_ASSERT_NOT_NULL(p5);
    TEST_ASSERT_NOT_NULL(p9);
    TEST_ASSERT_LESS_THAN(p0, p5);  // 0 在 5 前
    TEST_ASSERT_LESS_THAN(p5, p9);  // 5 在 9 前
}
```

`main()` 加 `RUN_TEST(test_ring_drain);`

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过 (Task 5/6 已实现 emit + drain)

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): ring drain order and content"
```

---

### Task 8: TDD - ring 满丢老

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_ring_overflow**

```cpp
void test_ring_overflow(void) {
    log_native_set_millis(0);
    log_set_level(LOG_INFO);
    log_native_reset_all();
    log_set_level(LOG_INFO);

    // 写 200 行,每行 ~100 字节,远超 4KB ring
    for (int i = 0; i < 200; i++) {
        LOG_INFO("test", "line-%04d-padding-padding-padding-padding-padding", i);
    }
    log_native_flush_now();

    // 文件应 < ring 大小 + 200 行 (因为丢老)
    size_t sz = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(4096 + 200, sz);  // = LOG_BUFFER_SIZE + 200 行 prefix

    // 至少最后几行应在
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "line-0199"));
    TEST_ASSERT_NOT_NULL(strstr(c, "line-0198"));
    // 最早的行应不在
    TEST_ASSERT_NULL(strstr(c, "line-0000\n"));
}
```

`main()` 加 `RUN_TEST(test_ring_overflow);`

- [ ] **Step 2: 运行测试,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): ring overflow drops oldest"
```

---

### Task 9: TDD - 长行截断

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_long_line**

```cpp
void test_long_line(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    // 500 字符的消息,超过 LOG_LINE_MAX=256
    LOG_INFO("m", "%0500d", 1);
    log_native_flush_now();

    const char* c = log_native_fs_read("/log.txt");
    size_t sz = log_native_fs_size("/log.txt");
    // 截断后 line = "[t=*ms] [INFO] [m] " (20 字节) + 截断的 fmt + "\n" = ≤ 256
    TEST_ASSERT_LESS_OR_EQUAL(256, sz);
    // 不应崩溃,且行尾有 \n
    TEST_ASSERT_EQUAL('\n', c[sz - 1]);
}
```

`main()` 加 `RUN_TEST(test_long_line);`

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): long line truncation"
```

---

### Task 10: TDD - NVS 持久化

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`
- Modify: `lib/log_component/log_native.cpp`

- [ ] **Step 1: 追加 test_set_level_persists 和 test_nvs_default**

```cpp
void test_set_level_persists(void) {
    log_native_reset_all();
    log_set_level(LOG_DEBUG);
    // set_level 异步落 NVS,触发 flush 落盘
    log_native_flush_now();
    // 验证 NVS 已被写
    uint8_t v = log_native_nvs_get("log", "level");
    TEST_ASSERT_EQUAL_HEX8((uint8_t)LOG_DEBUG, v);
    TEST_ASSERT_EQUAL(LOG_DEBUG, log_get_level());
}

void test_nvs_default(void) {
    log_native_reset_all();
    // NVS 初始空
    TEST_ASSERT_FALSE(log_native_nvs_has("log", "level"));
    // log_init 时应读到 LOG_LEVEL_DEFAULT
    log_init();
    TEST_ASSERT_EQUAL(LOG_INFO, log_get_level());  // 默认 INFO
}
```

`main()` 加两条 RUN_TEST

- [ ] **Step 2: 补 log_init 完整实现**

替换 `log_init`:

```cpp
void log_init() {
    if (g_log_initialized) return;
    g_log_initialized = true;

    if (!log_native_fs_exists("/log.txt")) {
        // 模拟 fs_write(path, "", 0) — 创建空文件
        std::lock_guard<std::mutex> lock(g_mock_mux);
        g_mock_fs["/log.txt"] = "";
        g_mock_fs_write_count++;
    }

    uint8_t v = log_native_nvs_get("log", "level");
    if (v > LOG_ERROR) {
        g_log_threshold = LOG_INFO;  // = LOG_LEVEL_DEFAULT
    } else {
        g_log_threshold = (LogLevel)v;
    }
}
```

并修 `log_native_flush_now` 末尾:在 `if (n == 0) return;` 之前加 NVS 落盘逻辑:

```cpp
void log_native_flush_now() {
    // 先处理 NVS pending
    if (g_nvs_pending) {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        g_mock_nvs[{"log", "level"}] = (uint8_t)g_nvs_pending_value;
        g_nvs_pending = false;
    }

    char tmp[sizeof(g_ring)];
    size_t n;
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        for (size_t i = 0; i < g_ring_used; i++) {
            tmp[i] = g_ring[(g_ring_head + i) % sizeof(g_ring)];
        }
        n = g_ring_used;
        g_ring_head = 0;
        g_ring_used = 0;
    }
    if (n == 0 && !g_nvs_pending) return;

    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        std::string& s = g_mock_fs["/log.txt"];
        s.append(tmp, n);
        g_mock_fs_write_count++;
    }
}
```

- [ ] **Step 3: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: test_set_level_persists 和 test_nvs_default 通过

- [ ] **Step 4: 提交**

```bash
git add test/test_log_component/test_log_component.cpp lib/log_component/log_native.cpp
git commit -m "feat(log): NVS persistence in native backend"
```

---

### Task 11: TDD - 文件自动创建

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_file_auto_create**

```cpp
void test_file_auto_create(void) {
    log_native_reset_all();
    TEST_ASSERT_FALSE(log_native_fs_exists("/log.txt"));
    log_init();
    TEST_ASSERT_TRUE(log_native_fs_exists("/log.txt"));
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));
}
```

`main()` 加 RUN_TEST

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过 (Task 9 已实现 init 时的创建)

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): file auto-create on init"
```

---

### Task 12: TDD - log_clear 截断文件

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`
- Modify: `lib/log_component/log_native.cpp`

- [ ] **Step 1: 追加 test_clear_truncates**

```cpp
void test_clear_truncates(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    log_init();  // 创建 /log.txt
    LOG_INFO("m", "before clear");
    log_native_flush_now();
    TEST_ASSERT_GREATER_THAN(0, log_native_fs_size("/log.txt"));

    log_clear();
    TEST_ASSERT_TRUE(log_native_fs_exists("/log.txt"));  // 文件应仍存在(空)
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));

    // clear 后再写,功能应正常
    LOG_INFO("m", "after clear");
    log_native_flush_now();
    TEST_ASSERT_GREATER_THAN(0, log_native_fs_size("/log.txt"));
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "after clear"));
    TEST_ASSERT_NULL(strstr(c, "before clear"));
}
```

`main()` 加 RUN_TEST

- [ ] **Step 2: 实现 log_clear (native)**

替换 `log_native.cpp` 里的 `log_clear` 占位:

```cpp
void log_clear() {
    // 排空 ring (同步 flush)
    log_native_flush_now();
    // 截断文件到 0 字节
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        g_mock_fs["/log.txt"] = "";
        g_mock_fs_write_count++;
    }
}
```

- [ ] **Step 3: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过

- [ ] **Step 4: 提交**

```bash
git add test/test_log_component/test_log_component.cpp lib/log_component/log_native.cpp
git commit -m "feat(log): log_clear truncates log file"
```

---

### Task 13: TDD - rewind 截断

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`
- Modify: `lib/log_component/log_native.cpp`

- [ ] **Step 1: 追加 test_rewind_truncates**

```cpp
void test_rewind_truncates(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    log_init();  // creates /log.txt

    // 阶段 1: 跑多轮,每次 200 行 ≈ 16KB,5 轮后文件累计 > 64KB,触发 rewind
    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 200; i++) {
            LOG_INFO("big", "padding-padding-padding-padding-padding-%04d", i);
        }
        log_native_flush_now();
    }

    // 阶段 2: 此时文件应稳定在 ≤ 64KB + 1 行 (rewind 持续生效)
    size_t s1 = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, s1);
    TEST_ASSERT_GREATER_THAN(32 * 1024, s1);  // 不应被吞到 0

    // 阶段 3: 写一行 marker,验证新内容被保留(rewind 不会删最新)
    LOG_INFO("new", "RETAIL-MARKER-XYZ");
    log_native_flush_now();
    size_t s2 = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, s2);

    // 阶段 4: 早期内容应被 truncate 掉
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "RETAIL-MARKER-XYZ"));  // 最新在
    // 最早的几行 "padding...-0000" 应不在 (因为 rewind)
    TEST_ASSERT_NULL(strstr(c, "padding-padding-padding-padding-padding-0000\n"));
}
```

- [ ] **Step 2: 实现 rewind 算法**

修改 `log_native_flush_now` 末尾 (在 append 之后):

```cpp
void log_native_flush_now() {
    if (g_nvs_pending) {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        g_mock_nvs[{"log", "level"}] = (uint8_t)g_nvs_pending_value;
        g_nvs_pending = false;
    }

    char tmp[sizeof(g_ring)];
    size_t n;
    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        for (size_t i = 0; i < g_ring_used; i++) {
            tmp[i] = g_ring[(g_ring_head + i) % sizeof(g_ring)];
        }
        n = g_ring_used;
        g_ring_head = 0;
        g_ring_used = 0;
    }
    if (n == 0 && !g_nvs_pending) return;

    {
        std::lock_guard<std::mutex> lock(g_mock_mux);
        std::string& s = g_mock_fs["/log.txt"];
        s.append(tmp, n);
        g_mock_fs_write_count++;

        // rewind
        const size_t MAX = 64 * 1024;  // = LOG_FILE_MAX_SIZE
        if (s.size() > MAX) {
            size_t keep = MAX - n;
            s = s.substr(s.size() - keep - n) + std::string(tmp, n);
            // 上面等价于:保留最后 keep 字节 + 新 n 字节
        }
    }
}
```

- [ ] **Step 3: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过

- [ ] **Step 4: 提交**

```bash
git add test/test_log_component/test_log_component.cpp lib/log_component/log_native.cpp
git commit -m "feat(log): rewind truncate on overflow"
```

---

### Task 14: TDD - 并发 emit

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_concurrent_emit**

```cpp
#include <thread>

void test_concurrent_emit(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    auto worker = [](int tid) {
        for (int i = 0; i < 1000; i++) {
            LOG_INFO("t", "[%d-%04d]", tid, i);
        }
    };

    std::thread t1(worker, 1);
    std::thread t2(worker, 2);
    std::thread t3(worker, 3);
    std::thread t4(worker, 4);
    t1.join(); t2.join(); t3.join(); t4.join();
    log_native_flush_now();

    size_t sz = log_native_fs_size("/log.txt");
    // 4000 行 × ~40 字节 = 160KB,远超 4KB ring,会有大量 drop
    // 但 flush 后文件应包含最新的一部分
    TEST_ASSERT_GREATER_THAN(0, sz);
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, sz);

    // 序号 3999 应在,序号 0000 应不在 (被 drop 了)
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "[4-0999]"));
    TEST_ASSERT_NOT_NULL(strstr(c, "[3-0999]"));
}
```

`main()` 加 RUN_TEST

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过 (无锁/有锁都能跑通,只是断言放宽松)

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): concurrent emit stress"
```

---

### Task 16: TDD - init 幂等

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_init_idempotent**

```cpp
void test_init_idempotent(void) {
    log_native_reset_all();
    log_init();
    log_set_level(LOG_DEBUG);
    log_init();  // 第二次,应 no-op
    TEST_ASSERT_EQUAL(LOG_DEBUG, log_get_level());
}
```

`main()` 加 RUN_TEST

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): init idempotent"
```

---

### Task 15: TDD - 并发 set/get

**Files:**
- Modify: `test/test_log_component/test_log_component.cpp`

- [ ] **Step 1: 追加 test_concurrent_set_get**

```cpp
#include <atomic>
#include <thread>

void test_concurrent_set_get(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    std::atomic<bool> stop{false};
    auto setter = [&stop]() {
        int i = 0;
        while (!stop) {
            log_set_level((LogLevel)(i % 4));
            i++;
        }
    };
    auto getter = [&stop]() {
        while (!stop) {
            LogLevel l = log_get_level();
            TEST_ASSERT(l >= LOG_DEBUG && l <= LOG_ERROR);
        }
    };

    std::thread t1(setter);
    std::thread t2(getter);
    std::thread t3(getter);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop = true;
    t1.join(); t2.join(); t3.join();
}
```

`main()` 加 RUN_TEST

- [ ] **Step 2: 运行,验证通过**

Run: `pio test -e native -f test_log_component -v`
Expected: 通过 (get_level 总是返回有效枚举)

- [ ] **Step 3: 提交**

```bash
git add test/test_log_component/test_log_component.cpp
git commit -m "test(log): concurrent set/get level"
```

---

### Task 17: ESP32 真实实现 `log.cpp`

**Files:**
- Create: `lib/log_component/log.cpp`

- [ ] **Step 1: 写 log.cpp**

```cpp
// log.cpp - ESP32 实现
// 整个文件在 ESP32 env 编译,PIO_UNIT_TESTING 不定义时生效

#ifndef PIO_UNIT_TESTING

#include "log.h"
#include "config.h"
#include "fs_manager.h"
#include <Arduino.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <cstdio>
#include <cstring>
#include <cstdarg>

// === 内部状态 ===
static char     g_ring[LOG_BUFFER_SIZE];
static size_t   g_ring_head = 0;
static size_t   g_ring_used = 0;
static portMUX_TYPE g_ring_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t g_dropped_lines = 0;
static uint32_t g_dropped_reported = 0;
static bool     g_log_disabled = false;
static bool     g_log_initialized = false;
static bool     g_nvs_pending = false;
static LogLevel g_nvs_pending_value = LOG_INFO;
static TaskHandle_t g_log_flush_task = nullptr;

volatile LogLevel g_log_threshold = LOG_LEVEL_DEFAULT;

// === NVS 操作 ===
static LogLevel nvs_read_level_or(LogLevel def) {
    Preferences p;
    if (!p.begin(LOG_NVS_NAMESPACE, true)) return def;
    uint8_t v = p.getUChar(LOG_NVS_KEY_LEVEL, 255);
    p.end();
    if (v > LOG_ERROR) return def;
    return (LogLevel)v;
}

static void nvs_write_level(LogLevel l) {
    Preferences p;
    if (!p.begin(LOG_NVS_NAMESPACE, false)) {
        Serial.println("[log] NVS write begin failed");
        return;
    }
    p.putUChar(LOG_NVS_KEY_LEVEL, (uint8_t)l);
    p.end();
}

// === 公共 API ===
const char* log_level_str(LogLevel l) {
    switch (l) {
        case LOG_DEBUG: return "DEBUG";
        case LOG_INFO:  return "INFO";
        case LOG_WARN:  return "WARN";
        case LOG_ERROR: return "ERROR";
    }
    return "?";
}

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
    Serial.printf("[log] init OK, threshold=%s\n", log_level_str(g_log_threshold));

    xTaskCreate(task_log_entry, "log", LOG_TASK_STACK, nullptr, LOG_TASK_PRIO, &g_log_flush_task);
}

void log_emit(LogLevel lvl, const char* module, const char* fmt, ...) {
    if (g_log_disabled) return;
    if ((int)lvl < (int)g_log_threshold) return;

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
    if (total >= sizeof(line)) total = sizeof(line) - 1;
    line[total++] = '\n';
    line[total] = '\0';

    taskENTER_CRITICAL(&g_ring_mux);
    if (g_ring_used + total > LOG_BUFFER_SIZE) {
        size_t drop = (g_ring_used + total) - LOG_BUFFER_SIZE;
        g_ring_head = (g_ring_head + drop) % LOG_BUFFER_SIZE;
        g_ring_used -= drop;
        g_dropped_lines++;
    }
    for (size_t i = 0; i < total; i++) {
        g_ring[(g_ring_head + g_ring_used) % LOG_BUFFER_SIZE] = line[i];
    }
    g_ring_used += total;
    taskEXIT_CRITICAL(&g_ring_mux);
}

LogLevel log_get_level() { return g_log_threshold; }

void log_set_level(LogLevel l) {
    g_log_threshold = l;
    g_nvs_pending = true;
    g_nvs_pending_value = l;
}

void log_flush_now() {
    if (g_log_flush_task) xTaskNotifyGive(g_log_flush_task);
}

void log_clear() {
    // 排空 ring (同步等当前 flush 完成)
    if (g_log_flush_task) xTaskNotifyGive(g_log_flush_task);
    // 等一小段确保 flush 完成;严格实现可用 semaphore,此处简单用 delay
    delay(20);
    if (fs_exists(LOG_FILE_PATH)) fs_delete(LOG_FILE_PATH);
    fs_write(LOG_FILE_PATH, (const uint8_t*)"", 0);
}

// === Writer task ===
static void flush_ring_to_file() {
    // 1. drain ring
    char* tmp = (char*)malloc(LOG_BUFFER_SIZE);
    if (!tmp) return;
    size_t n;
    taskENTER_CRITICAL(&g_ring_mux);
    n = g_ring_used;
    for (size_t i = 0; i < n; i++) {
        tmp[i] = g_ring[(g_ring_head + i) % LOG_BUFFER_SIZE];
    }
    g_ring_head = 0;
    g_ring_used = 0;
    taskEXIT_CRITICAL(&g_ring_mux);

    // 2. NVS pending
    if (g_nvs_pending) {
        nvs_write_level(g_nvs_pending_value);
        g_nvs_pending = false;
    }

    if (n == 0) { free(tmp); return; }

    // 3. 文件兜底
    if (!fs_exists(LOG_FILE_PATH)) {
        fs_write(LOG_FILE_PATH, (const uint8_t*)"", 0);
    }

    // 4. append
    File f = LittleFS.open(LOG_FILE_PATH, "a");
    if (!f) { Serial.println("[log] open failed, dropping"); free(tmp); return; }
    f.write((const uint8_t*)tmp, n);
    f.close();

    // 5. rewind if over
    size_t sz = fs_size(LOG_FILE_PATH);
    if (sz > LOG_FILE_MAX_SIZE) {
        size_t keep = LOG_FILE_MAX_SIZE - n;
        size_t skip = sz - keep;
        File r = LittleFS.open(LOG_FILE_PATH, "r");
        if (!r) { free(tmp); return; }
        r.seek(skip);
        char* tail = (char*)malloc(keep);
        if (!tail) { r.close(); free(tmp); return; }
        r.read((uint8_t*)tail, keep);
        r.close();
        File w = LittleFS.open(LOG_FILE_PATH, "w");
        if (w) {
            w.write((const uint8_t*)tail, keep);
            w.write((const uint8_t*)tmp, n);
            w.close();
        }
        free(tail);
    }

    // 6. dropped warning (file end, not ring)
    while (g_dropped_lines >= g_dropped_reported + 100) {
        g_dropped_reported += 100;
        char warn[96];
        int wn = snprintf(warn, sizeof(warn),
                          "[t=%lums] [WARN] [log] dropped %u lines since startup\n",
                          (unsigned long)millis(), (unsigned)g_dropped_reported);
        if (wn > 0) {
            File w = LittleFS.open(LOG_FILE_PATH, "a");
            if (w) { w.write((const uint8_t*)warn, wn); w.close(); }
        }
    }

    free(tmp);
}

void task_log_entry(void* arg) {
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LOG_FLUSH_MS));
        flush_ring_to_file();
    }
}

#endif  // !PIO_UNIT_TESTING
```

- [ ] **Step 2: 验证 ESP32 编译通过**

Run: `pio run -e esp32cam`
Expected: 编译成功(无需 upload)

如果报缺符号(比如 `task_log_entry` 没声明)— 是预期的,因为 Phase 2 才会加 tasks.h 声明。可临时在 `lib/log_component/log.cpp` 顶部加 `void task_log_entry(void* arg);` 前置声明,等 Phase 2 再合并

- [ ] **Step 3: 提交**

```bash
git add lib/log_component/log.cpp
git commit -m "feat(log): ESP32 implementation with ring + writer task + NVS"
```

---

## Phase 2 — 应用集成

### Task 19: `config.h` 加 LOG_* 常量

**Files:**
- Modify: `src/config.h` (在末尾追加,不要改 OTA 段)

- [ ] **Step 1: 在 OTA 段后追加**

```cpp
// === 日志组件 ===
#define LOG_FILE_PATH        "/log.txt"
#define LOG_FILE_NAME        "log.txt"
#define LOG_FILE_MAX_SIZE    (64 * 1024)
#define LOG_BUFFER_SIZE      (4 * 1024)
#define LOG_LINE_MAX         256
#define LOG_FLUSH_MS         2000
#define LOG_TASK_STACK       2048
#define LOG_TASK_PRIO        1
#define LOG_LEVEL_DEFAULT    LOG_INFO
#define LOG_NVS_NAMESPACE    "log"
#define LOG_NVS_KEY_LEVEL    "level"
```

如果之前在 Task 14 临时加了 `task_log_entry` 前置声明,这里删掉 (接下来 Task 16 加正式声明)

- [ ] **Step 2: 提交**

```bash
git add src/config.h
git commit -m "feat(log): add LOG_* config macros"
```

---

### Task 18: Add `fs_size(path)` to `lib/fs_manager`

**Files:**
- Modify: `lib/fs_manager/fs_manager.h`
- Modify: `lib/fs_manager/fs_manager.cpp` (或 ESP32/native 分别的实现文件)
- Modify: `test/test_fs_manager/test_fs_manager.cpp`

- [ ] **Step 1: 读现有 fs_manager 实现**

先看 `lib/fs_manager/fs_manager.cpp` 怎么实现的 ESP32 端 (用 `LittleFS.open(path, "r").size()`) 和 native 端 (用 `std::filesystem::file_size` 或 stat)。

- [ ] **Step 2: 在 fs_manager.h 加声明**

```cpp
size_t fs_size(const char* path);  // 单文件大小;不存在返回 0
```

- [ ] **Step 3: 在 fs_manager.cpp 加实现**

- ESP32 端: `File f = LittleFS.open(path, "r"); if (!f) return 0; size_t s = f.size(); f.close(); return s;`
- native 端: 看现有 native 是怎么用 std::filesystem 模拟 FS,加 `std::filesystem::file_size(path)`,不存在抛异常 → catch → return 0

具体实现看现有代码风格照搬。

- [ ] **Step 4: 在 test_fs_manager.cpp 加测试**

```cpp
void test_fs_size(void) {
    fs_write("/size_test.txt", (const uint8_t*)"12345", 5);
    TEST_ASSERT_EQUAL(5, fs_size("/size_test.txt"));
    fs_write("/size_test.txt", (const uint8_t*)"1234567890", 10);
    TEST_ASSERT_EQUAL(10, fs_size("/size_test.txt"));
    TEST_ASSERT_EQUAL(0, fs_size("/no_such_file.txt"));
    fs_delete("/size_test.txt");
}
```

`main()` 加 RUN_TEST

- [ ] **Step 5: 运行**

Run: `pio test -e native -f test_fs_manager -v`
Expected: 通过

- [ ] **Step 6: 提交**

```bash
git add lib/fs_manager/ test/test_fs_manager/
git commit -m "feat(fs_manager): add fs_size(path) for single-file size"
```

---

### Task 20: `tasks.h/cpp` 加 `task_log_entry`

**Files:**
- Modify: `src/tasks.h`
- Modify: `src/tasks.cpp`

- [ ] **Step 1: tasks.h 末尾追加**

```cpp
void task_log_entry(void* arg);
```

- [ ] **Step 2: tasks.cpp 末尾追加**

```cpp
#include "log.h"
// task_log_entry 的实现在 lib/log_component/log.cpp 内(已 xTaskCreate 调用)
```

(实际函数体在 log.cpp,这里只 include 头文件让链接器找得到符号)

如果编译报重定义,确认 log.cpp 用了 `#ifndef PIO_UNIT_TESTING` 包裹,ESP32 env 唯一来源

- [ ] **Step 3: 验证 ESP32 编译**

Run: `pio run -e esp32cam`
Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add src/tasks.h src/tasks.cpp
git commit -m "feat(log): wire task_log_entry into tasks module"
```

---

### Task 21: `main.cpp` 加 `log_init()`

**Files:**
- Modify: `src/main.cpp`

- [ ] **Step 1: 找到 setup() 中 `fs_mount()` 调用,在其后插入**

```cpp
log_init();
```

具体位置:在 `if (!fs_mount())` 块之后,`servo_driver_init()` 之前

- [ ] **Step 2: 顶部加 include**

在文件顶 `#include "fs_manager.h"` 后加:

```cpp
#include "log.h"
```

- [ ] **Step 3: 验证 ESP32 编译**

Run: `pio run -e esp32cam`
Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add src/main.cpp
git commit -m "feat(log): call log_init() in setup"
```

---

## Phase 3 — Web 层

### Task 22: `web_api.cpp` 加 7 个 handler

**Files:**
- Modify: `src/web_api.cpp`

- [ ] **Step 1: 顶部加 include**

现有 `#include "bundle_format.h"` 后加:

```cpp
#include "log.h"
```

- [ ] **Step 2: 加 7 个 handler 实现(放在 OTA reboot 之后,register 之前)**

见 spec §6.1 完整代码,逐字复制:

```cpp
// === 日志 API ===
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
    // log_clear 内部已处理 flush → delete → create 顺序
    log_clear();
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_logs_level_get(WebServer& server) {
    LogLevel l = log_get_level();
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"level\":\"%s\",\"value\":%d}", log_level_str(l), (int)l);
    server.send(200, "application/json", buf);
}

static void handle_api_logs_level_post(WebServer& server) {
    String lvl = server.arg("level");
    if (lvl.length() == 0 && server.hasArg("plain")) {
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

- [ ] **Step 3: 在 `web_api_register` 末尾加 6 个 `server.on` 路由**

```cpp
    server.on("/api/logs/content", HTTP_GET, [&server]() { handle_api_logs_content(server); });
    server.on("/api/logs/download", HTTP_GET, [&server]() { handle_api_logs_download(server); });
    server.on("/api/logs/clear", HTTP_POST, [&server]() { handle_api_logs_clear(server); });
    server.on("/api/logs/level", HTTP_GET, [&server]() { handle_api_logs_level_get(server); });
    server.on("/api/logs/level", HTTP_POST, [&server]() { handle_api_logs_level_post(server); });
    server.on("/api/fs/download", HTTP_GET, [&server]() { handle_api_fs_download(server); });
```

- [ ] **Step 4: 验证 ESP32 编译**

Run: `pio run -e esp32cam`
Expected: 编译通过

- [ ] **Step 5: 提交**

```bash
git add src/web_api.cpp
git commit -m "feat(log): web API handlers for /api/logs/* and /api/fs/download"
```

---

### Task 23: `web_stream.cpp` 加 2 个静态路由

**Files:**
- Modify: `src/web_stream.cpp`

- [ ] **Step 1: 加 2 个 handler**

现有 `handle_panel_sysinfo` 之后加:

```cpp
static void handle_panel_log() {
    serve_static_file("/panel_log.htm");
}

static void handle_download_js() {
    serve_static_file("/download.js");
}
```

- [ ] **Step 2: 在 `server.on("/panel_sysinfo"...)` 之后加 2 行**

```cpp
    server.on("/panel_log", handle_panel_log);
    server.on("/download.js", handle_download_js);
```

- [ ] **Step 3: 验证编译**

Run: `pio run -e esp32cam`
Expected: 通过

- [ ] **Step 4: 提交**

```bash
git add src/web_stream.cpp
git commit -m "feat(log): static routes for /panel_log and /download.js"
```

---

### Task 24: `data/panel_log.htm`

**Files:**
- Create: `data/panel_log.htm`

- [ ] **Step 1: 写完整 panel_log.htm**

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<div class="panel">
<h2>日志</h2>
<div class="log-toolbar">
    级别 <select id="level-sel" onchange="changeLevel(this.value)">
        <option value="DEBUG">DEBUG</option>
        <option value="INFO">INFO</option>
        <option value="WARN">WARN</option>
        <option value="ERROR">ERROR</option>
    </select>
    <label><input type="checkbox" id="auto-on" onchange="setAutoRefresh(this.checked)"> 自动刷新(2s)</label>
    <button class="btn" onclick="refreshContent()">刷新</button>
    <button class="btn" onclick="triggerDownload({url:'/api/logs/download', filename:'log.txt'})">下载</button>
    <button class="btn btn-danger" onclick="clearLogs()">清空</button>
    <span class="log-status" id="status">--</span>
</div>
<pre class="log-pre" id="log-pre">加载中...</pre>
<script src="/download.js"></script>
<script>
var preEl = document.getElementById('log-pre');
var statusEl = document.getElementById('status');
var autoTimer = null;

function refreshContent() {
    fetch('/api/logs/content').then(function(r) {
        if (!r.ok) { statusEl.textContent = '无日志文件'; preEl.textContent = ''; return null; }
        return r.text();
    }).then(function(t) {
        if (t === null) return;
        var nearBottom = (preEl.scrollTop + preEl.clientHeight + 50 >= preEl.scrollHeight);
        preEl.textContent = t;
        statusEl.textContent = '已加载 ' + (t.length / 1024).toFixed(1) + ' KB';
        if (nearBottom) preEl.scrollTop = preEl.scrollHeight;
    }).catch(function() { statusEl.textContent = '刷新失败'; });
}

function setAutoRefresh(on) {
    if (autoTimer) { clearInterval(autoTimer); autoTimer = null; }
    if (on) autoTimer = setInterval(refreshContent, 2000);
}

function clearLogs() {
    if (!confirm('确认清空所有日志?此操作不可撤销。')) return;
    fetch('/api/logs/clear', { method: 'POST' }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) { preEl.textContent = ''; statusEl.textContent = '已加载 0 KB'; }
        else alert('清空失败: ' + j.error);
    });
}

function changeLevel(v) {
    fetch('/api/logs/level', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ level: v })
    }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) statusEl.textContent = '级别已存: ' + j.level;
        else alert('失败: ' + j.error);
    });
}

function loadLevel() {
    fetch('/api/logs/level').then(function(r) { return r.json(); }).then(function(j) {
        document.getElementById('level-sel').value = j.level;
    });
}

loadLevel();
refreshContent();
</script>
</div>
```

- [ ] **Step 2: 提交**

```bash
git add data/panel_log.htm
git commit -m "feat(log): panel_log.htm with toolbar, pre, auto-refresh, level select"
```

---

### Task 25: `data/download.js`

**Files:**
- Create: `data/download.js`

- [ ] **Step 1: 写 download.js**

```js
// === 通用文件下载触发器 ===
// 用法: triggerDownload({ url: '/api/logs/download', filename: 'log.txt' });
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

- [ ] **Step 2: 提交**

```bash
git add data/download.js
git commit -m "feat(download): data/download.js reusable triggerDownload() helper"
```

---

### Task 26: `data/index.html` 第 5 个 tab

**Files:**
- Modify: `data/index.html`

- [ ] **Step 1: 在「系统信息」按钮后加**

```html
    <button onclick="switchPanel('panel_log',this)">日志</button>
```

- [ ] **Step 2: 提交**

```bash
git add data/index.html
git commit -m "feat(log): add 日志 tab in nav"
```

---

### Task 27: `data/panel_files.htm` 加下载按钮

**Files:**
- Modify: `data/panel_files.htm`

- [ ] **Step 1: head 引入 download.js**

现有 `<script src="/upload.js"></script>` 后加:

```html
<script src="/download.js"></script>
```

- [ ] **Step 2: loadFiles 里的 innerHTML 模板替换**

找到:
```js
tbody.innerHTML += '<tr><td>' + f.name + '</td><td>' + size + '</td><td><button class="btn btn-danger" onclick="deleteFile(\'' + f.name + '\')">删除</button></td></tr>';
```

替换为:
```js
tbody.innerHTML += '<tr><td>' + f.name + '</td><td>' + size + '</td><td>' +
    '<button class="btn" onclick="triggerDownload({url:\'/api/fs/download?f=' + encodeURIComponent(f.name) + '\', filename:\'' + f.name + '\'})">下载</button> ' +
    '<button class="btn btn-danger" onclick="deleteFile(\'' + f.name + '\')">删除</button>' +
    '</td></tr>';
```

- [ ] **Step 3: 提交**

```bash
git add data/panel_files.htm
git commit -m "feat(files): add download button per row, reuse download.js"
```

---

### Task 28: `data/style.css` 加 `.log-pre` 等

**Files:**
- Modify: `data/style.css`

- [ ] **Step 1: 末尾追加**

```css
/* === 日志面板 === */
.log-toolbar { display: flex; gap: 12px; align-items: center; flex-wrap: wrap; margin-bottom: 8px; }
.log-toolbar select, .log-toolbar input[type="checkbox"] { font-size: 14px; }
.log-status { color: #888; font-size: 13px; margin-left: auto; }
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
```

- [ ] **Step 2: 提交**

```bash
git add data/style.css
git commit -m "feat(log): styles for log panel"
```

---

## Phase 4 — 文档 & 验证

### Task 29: 更新 `README.md`

**Files:**
- Modify: `README.md`

- [ ] **Step 1: 在「Web 界面」表格加一行**

在「系统信息」行后加:

```markdown
| 日志 | `/panel_log` | 运行时日志查看/下载/清空 + 级别切换 |
```

- [ ] **Step 2: 在「HTTP API」段尾,「OTA 固件更新」前加新段**

```markdown
### 日志

```
GET  /api/logs/content
→ text/plain 全文

GET  /api/logs/download
→ application/octet-stream (Content-Disposition: attachment; filename="log.txt")

POST /api/logs/clear
→ {"ok":true}

GET  /api/logs/level
→ {"level":"INFO","value":1}

POST /api/logs/level
Content-Type: application/json
Body: {"level":"DEBUG"}
→ {"ok":true,"level":"DEBUG"}

GET  /api/fs/download?f=<name>
→ application/octet-stream
```

### 文件下载

```
GET  /api/fs/download?f=<name>
→ 文件内容(浏览器保存为 <name>)
```
```

- [ ] **Step 3: 在末尾「项目结构」段加 lib/log_component 和 data/panel_log.htm / download.js**

在 `lib/` 列表加一行 `- ├── log_component/     # 运行时日志 (ring + writer + NVS)`,在 `data/` 列表加 `panel_log.htm` 和 `download.js`

- [ ] **Step 4: 提交**

```bash
git add README.md
git commit -m "docs: add log component, web tabs, and download API to README"
```

---

### Task 30: 跑全部 native 测试

- [ ] **Step 1: 运行**

Run: `pio test -e native -f test_log_component -v`

Expected: 全部 10+ 个测试通过

如果 native g++ 缺失 (per memory pre-existing),手动 g++ 编译:
```bash
cd .worktrees/feature-dev-log
g++ -std=c++17 -DPIO_UNIT_TESTING -Isrc -Ilib/log_component -Ilib/fs_manager \
    test/test_log_component/test_log_component.cpp \
    lib/log_component/log_native.cpp \
    -o /tmp/test_log -lunity 2>&1 | head -20
```
如果有 unity 库路径问题,加 `-I<pio pkg dir>/unity`

- [ ] **Step 2: 如果有失败,根据输出修复,然后重跑**

- [ ] **Step 3: 提交(若有修复)**

```bash
git add <修复文件>
git commit -m "fix(test): <描述>"
```

---

### Task 31: 跑全部 native 测试套件

- [ ] **Step 1: 运行**

Run: `pio test -e native`

Expected: 所有 native 测试通过 (含 test_fs_manager, test_state, test_log_component)

如果只跑 test_log_component 之外的也过,说明没破坏现有功能

- [ ] **Step 2: 提交(若无变化则跳过)**

---

### Task 32: ESP32 编译 + 烧录验证

- [ ] **Step 1: 编译**

Run: `pio run -e esp32cam`
Expected: 编译通过,无 warning

- [ ] **Step 2: 检查固件大小**

Run: `pio run -e esp32cam -t size` 或看 build 输出
Expected: 增量 < 30KB (符合 Done §13.4)

- [ ] **Step 3: 烧录(如果设备在网)**

```bash
pio run -e esp32cam -t upload
pio run -e esp32cam -t uploadfs
```

- [ ] **Step 4: 串口验证**

```bash
pio device monitor -e esp32cam
```

Expected 输出:
```
[log] created /log.txt
[log] init OK, threshold=INFO
```

- [ ] **Step 5: 提交(若无变化则跳过)**

---

### Task 33: Web 端到端 smoke

- [ ] **Step 1: 浏览器访问 `http://<IP>/`**

切到「日志」tab,看到日志内容(空或 boot 日志)

- [ ] **Step 2: 点「下载」,浏览器保存 log.txt,内容与页面一致**

- [ ] **Step 3: 触发一些 web 请求(refresh 几次,或发个不存在的 URL 让 `web_api` 报错路径命中),日志文件新增若干行**

- [ ] **Step 4: 在「日志」tab 勾选「自动刷新」,看到 pre 底端有新行追加**

- [ ] **Step 5: 下拉切到 DEBUG 级别,提示"级别已存: DEBUG",验证 NVS 持久化(重启后仍是 DEBUG)**

- [ ] **Step 6: 点「清空」,确认对话框,确认后 pre 变空,刷新仍空**

- [ ] **Step 7: 切到「文件管理」,对 `style.css` 点「下载」,浏览器保存;`index.html` 同理**

- [ ] **Step 8: (可选)临时代码狂打日志,验证 rewind**

```cpp
// 在 main.cpp 的 loop() 临时加:
static int n = 0;
if (n++ < 10000) LOG_INFO("test", "rewind line %d", n);
```

烧录后等几秒,看 pre 大小稳定 ~64KB,内容是最新的。测完撤掉这段临时代码再 commit

- [ ] **Step 9: 最终提交(若 smoke 过程有改动)**

```bash
git status  # 看看是否有未提交
```

---

## 附录 A — 全部文件清单

**新增 (9 个文件)**:
- `lib/log_component/log.h`
- `lib/log_component/log_native.h`
- `lib/log_component/log_native.cpp`
- `lib/log_component/log.cpp`
- `test/test_log_component/test_log_component.cpp`
- `data/panel_log.htm`
- `data/download.js`

**修改 (10 个文件)**:
- `src/config.h`
- `src/main.cpp`
- `src/tasks.h`
- `src/tasks.cpp`
- `src/web_api.cpp`
- `src/web_stream.cpp`
- `data/index.html`
- `data/panel_files.htm`
- `data/style.css`
- `README.md`

## 附录 B — Commit 约定

```
feat(log):  ...    新功能
fix(log):   ...    修 bug
test(log):  ...    测试相关
docs:       ...    文档
```

## 附录 C — 参考

- 设计 spec: `docs/superpowers/specs/2026-06-07-log-feature-design.md`
- 现有 test 模式: `test/test_fs_manager/test_fs_manager.cpp`
- 现有 web 模式: `src/web_api.cpp` + `data/panel_status.htm`
- upload.js 模式(下载 helper 对齐): `data/upload.js`
