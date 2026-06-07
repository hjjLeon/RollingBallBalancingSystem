#include "runtime_config.h"
#include "config.h"
#include "fs_manager.h"

#ifdef PIO_UNIT_TESTING
  #include <mutex>
  static std::mutex g_mtx;
  #define LOCK   std::lock_guard<std::mutex> _l(g_mtx)
#else
  #include <freertos/FreeRTOS.h>
  #include <freertos/semphr.h>
  static SemaphoreHandle_t g_mtx = nullptr;
  static inline void lock()   { if (g_mtx) xSemaphoreTake(g_mtx, portMAX_DELAY); }
  static inline void unlock() { if (g_mtx) xSemaphoreGive(g_mtx); }
  struct ScopedLock { ScopedLock(){lock();} ~ScopedLock(){unlock();} };
  #define LOCK ScopedLock _l
#endif

static config_t g_runtime;
static config_t g_saved;

void rc_init() { /* TODO Task 4 */ }
config_t rc_get_snapshot() { LOCK; return g_runtime; }
bool rc_set_from_json(const JsonObject&) { return false; /* TODO Task 7 */ }
bool rc_save_to_fs() { return false; /* TODO Task 7 */ }
bool rc_reset_to_defaults() { return false; /* TODO Task 7 */ }
bool rc_revert_to_saved() { return false; /* TODO Task 7 */ }
bool rc_is_dirty() { return false; /* TODO Task 7 */ }
JsonDocument rc_to_json() { return JsonDocument(); /* TODO Task 7 */ }
