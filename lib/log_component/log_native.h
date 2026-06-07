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
