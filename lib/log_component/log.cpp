// log.cpp - ESP32 实现
// 整个文件在 ESP32 env 编译,PIO_UNIT_TESTING 不定义时生效

#ifndef PIO_UNIT_TESTING

#include "log.h"
#include "config.h"
#include "fs_manager.h"
#include "tasks.h"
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
        g_ring[(g_ring_head + g_ring_used + i) % LOG_BUFFER_SIZE] = line[i];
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
