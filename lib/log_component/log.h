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
