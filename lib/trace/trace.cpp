#include "trace.h"
#include <string.h>

#ifdef PIO_UNIT_TESTING
  #include <mutex>
  static std::mutex mtx;
  #define LOCK std::lock_guard<std::mutex> _l(mtx)
#else
  #include <freertos/FreeRTOS.h>
  #include <freertos/semphr.h>
  static SemaphoreHandle_t mtx = nullptr;
  struct ScopedLock { ScopedLock(){ if (mtx) xSemaphoreTake(mtx, portMAX_DELAY); } ~ScopedLock(){ if (mtx) xSemaphoreGive(mtx); } };
  #define LOCK ScopedLock _l
#endif

static constexpr size_t TRACE_CAP = 900;
static trace_sample_t ring[TRACE_CAP];
static uint32_t head = 0;       // 下一个写入下标
static uint32_t total = 0;      // 累计写入数（单调）

void trace_init() {
#ifndef PIO_UNIT_TESTING
    if (!mtx) mtx = xSemaphoreCreateMutex();
#endif
    LOCK; head = 0; total = 0;
    memset(ring, 0, sizeof(ring));
}

void trace_push(const trace_sample_t& s) {
    LOCK;
    ring[head] = s;
    head = (head + 1) % TRACE_CAP;
    total++;
}

size_t trace_dump_recent(uint32_t n, trace_sample_t out[]) {
    LOCK;
    if (n > total) n = total;
    if (n > TRACE_CAP) n = TRACE_CAP;
    // 起点 = head - n（环形）
    uint32_t start = (head + TRACE_CAP - n) % TRACE_CAP;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = ring[(start + i) % TRACE_CAP];
    }
    return n;
}
