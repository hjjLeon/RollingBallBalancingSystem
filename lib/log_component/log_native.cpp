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
            g_ring[(g_ring_head + g_ring_used + i) % sizeof(g_ring)] = line[i];
        }
        g_ring_used += total;
    }
}

LogLevel log_get_level() { return g_log_threshold; }
void log_set_level(LogLevel l) {
    g_log_threshold = l;
    g_nvs_pending = true;
    g_nvs_pending_value = l;
}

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

        // rewind: 保留最后 MAX 字节(已包含本次 append 的 n 字节)
        const size_t MAX = 64 * 1024;  // = LOG_FILE_MAX_SIZE
        if (s.size() > MAX) {
            s = s.substr(s.size() - MAX);
        }
    }
}

void log_flush_now() { log_native_flush_now(); }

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

#endif  // PIO_UNIT_TESTING
