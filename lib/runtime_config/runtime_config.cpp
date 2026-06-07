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

void rc_init() {
#ifndef PIO_UNIT_TESTING
    if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
#endif

    config_t defaults = baked_in_from_macros();

    if (!fs_exists("/config.json")) {
        { LOCK; g_runtime = defaults; g_saved = defaults; }
        rc_save_to_fs();
        Serial.println("[config] bootstrapped defaults to /config.json");
        return;
    }
    // TODO: Task 5/6/7 — 加载与回退
}
config_t rc_get_snapshot() { LOCK; return g_runtime; }
bool rc_set_from_json(const JsonObject&) { return false; /* TODO Task 7 */ }
bool rc_save_to_fs() { return false; /* TODO Task 7 */ }
bool rc_reset_to_defaults() { return false; /* TODO Task 7 */ }
bool rc_revert_to_saved() { return false; /* TODO Task 7 */ }
bool rc_is_dirty() { return false; /* TODO Task 7 */ }
JsonDocument rc_to_json() { return JsonDocument(); /* TODO Task 7 */ }

// === Task 3: baked-in 默认值映射 ===
// 从 src/config.h 宏派生 config_t，作为 runtime 初始化的"源真值"
// 全部 19 字段（4 GEOM + 9 CTRL + 6 STATE）必须填齐
config_t baked_in_from_macros() {
    config_t d{};
    d.geom.r_plate_mm = GEOM_R_PLATE;
    d.geom.r_arm_mm   = GEOM_R_ARM;
    d.geom.l_link_mm  = GEOM_L_LINK;
    d.geom.theta0_deg = GEOM_THETA0;
    d.ctrl.kp_x = CTRL_KP_X; d.ctrl.ki_x = CTRL_KI_X; d.ctrl.kd_x = CTRL_KD_X;
    d.ctrl.kp_y = CTRL_KP_Y; d.ctrl.ki_y = CTRL_KI_Y; d.ctrl.kd_y = CTRL_KD_Y;
    d.ctrl.out_min_rad = CTRL_OUT_MIN_RAD;
    d.ctrl.out_max_rad = CTRL_OUT_MAX_RAD;
    d.ctrl.deriv_lpf_alpha = CTRL_DERIV_LPF_ALPHA;
    d.state.frames_out_of_bounds = STATE_FRAMES_OUT_OF_BOUNDS;
    d.state.frames_no_ball = STATE_FRAMES_NO_BALL;
    d.state.decay_per_frame = STATE_DECAY_PER_FRAME;
    d.state.decay_cap_frames = STATE_DECAY_CAP_FRAMES;
    d.state.fault_radius_norm = STATE_FAULT_RADIUS_NORM;
    d.state.frames_recover = STATE_FRAMES_RECOVER;
    return d;
}
