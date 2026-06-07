#include "runtime_config.h"
#include "config.h"
#include "fs_manager.h"
#include <cstring>

// === 合法范围表（见 spec §3.5）===
struct range_d { double min, max; };
struct range_u { uint32_t min, max; };

static constexpr range_d R_R_PLATE   = {10, 200};
static constexpr range_d R_R_ARM     = {1, 50};
static constexpr range_d R_L_LINK    = {5, 100};
static constexpr range_d R_THETA0    = {60, 120};
static constexpr range_d R_KP        = {0, 50};
static constexpr range_d R_KI        = {0, 10};
static constexpr range_d R_KD        = {0, 5};
static constexpr range_d R_OUT_RAD   = {-0.5, 0.5};
static constexpr range_d R_LPF       = {0, 1};
static constexpr range_u R_FRAMES_OB = {1, 60};
static constexpr range_u R_FRAMES_NB = {1, 60};
static constexpr range_d R_DECAY_PF  = {0, 1};
static constexpr range_u R_DECAY_CF  = {0, 30};
static constexpr range_d R_FAULT_R   = {1.0, 2.0};
static constexpr range_u R_FRAMES_RC = {1, 30};

template<typename T> static T clamp_(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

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

    String raw = fs_read("/config.json");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, raw);
    if (err) {
        fs_rename("/config.json", "/config.json.broken");
        { LOCK; g_runtime = defaults; g_saved = defaults; }
        rc_save_to_fs();
        Serial.printf("[config] parse failed (%s), backed up to .broken, restored defaults\n", err.c_str());
        return;
    }

    int ver = doc["version"] | 1;   // 缺失 → 1
    if (ver > 1) Serial.printf("[config] version %d > 1, parsing as v1\n", ver);

    config_t merged = defaults;
    apply_json_to_config(doc.as<JsonObject>(), merged);
    { LOCK; g_runtime = merged; g_saved = merged; }
}
config_t rc_get_snapshot() { LOCK; return g_runtime; }

// 前向声明：避免 rc_save_to_fs / rc_to_json 在定义点之前引用
static JsonDocument to_json_locked();

bool rc_set_from_json(const JsonObject& patch) {
    LOCK;
    apply_json_to_config(patch, g_runtime);
    return true;
}

bool rc_save_to_fs() {
    JsonDocument doc;
    { LOCK; doc = to_json_locked(); }
    String out;
    serializeJson(doc, out);
    bool ok = fs_write_string("/config.json", out);
    if (ok) { LOCK; g_saved = g_runtime; }
    return ok;
}

bool rc_reset_to_defaults() {
    LOCK; g_runtime = baked_in_from_macros();
    return true;
}

bool rc_revert_to_saved() {
    LOCK; g_runtime = g_saved;
    return true;
}

bool rc_is_dirty() {
    LOCK;
    // 简单字节级 memcmp 即可，因为 struct 是 POD
    return memcmp(&g_runtime, &g_saved, sizeof(config_t)) != 0;
}

JsonDocument rc_to_json() {
    LOCK;
    return to_json_locked();
}

// 内部 helper：假定调用者已持锁，不抢锁（避免 rc_save_to_fs → to_json 时的重入死锁）
static JsonDocument to_json_locked() {
    JsonDocument doc;
    doc["version"] = 1;
    auto g = doc["geom"].to<JsonObject>();
    g["r_plate_mm"] = g_runtime.geom.r_plate_mm;
    g["r_arm_mm"]   = g_runtime.geom.r_arm_mm;
    g["l_link_mm"]  = g_runtime.geom.l_link_mm;
    g["theta0_deg"] = g_runtime.geom.theta0_deg;
    auto c = doc["ctrl"].to<JsonObject>();
    c["kp_x"] = g_runtime.ctrl.kp_x; c["ki_x"] = g_runtime.ctrl.ki_x; c["kd_x"] = g_runtime.ctrl.kd_x;
    c["kp_y"] = g_runtime.ctrl.kp_y; c["ki_y"] = g_runtime.ctrl.ki_y; c["kd_y"] = g_runtime.ctrl.kd_y;
    c["out_min_rad"] = g_runtime.ctrl.out_min_rad;
    c["out_max_rad"] = g_runtime.ctrl.out_max_rad;
    c["deriv_lpf_alpha"] = g_runtime.ctrl.deriv_lpf_alpha;
    auto s = doc["state"].to<JsonObject>();
    s["frames_out_of_bounds"] = g_runtime.state.frames_out_of_bounds;
    s["frames_no_ball"]       = g_runtime.state.frames_no_ball;
    s["decay_per_frame"]      = g_runtime.state.decay_per_frame;
    s["decay_cap_frames"]     = g_runtime.state.decay_cap_frames;
    s["fault_radius_norm"]    = g_runtime.state.fault_radius_norm;
    s["frames_recover"]       = g_runtime.state.frames_recover;
    return doc;
}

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

// 把 JSON 对象里存在的字段 clamp 后写到 cfg；缺失字段不动；类型错忽略
void apply_json_to_config(const JsonObject& j, config_t& cfg) {
    if (auto g = j["geom"].as<JsonObject>()) {
        if (g["r_plate_mm"].is<double>()) cfg.geom.r_plate_mm = clamp_<double>(g["r_plate_mm"], R_R_PLATE.min, R_R_PLATE.max);
        if (g["r_arm_mm"].is<double>())   cfg.geom.r_arm_mm   = clamp_<double>(g["r_arm_mm"], R_R_ARM.min, R_R_ARM.max);
        if (g["l_link_mm"].is<double>())  cfg.geom.l_link_mm  = clamp_<double>(g["l_link_mm"], R_L_LINK.min, R_L_LINK.max);
        if (g["theta0_deg"].is<double>()) cfg.geom.theta0_deg = clamp_<double>(g["theta0_deg"], R_THETA0.min, R_THETA0.max);
    }
    if (auto c = j["ctrl"].as<JsonObject>()) {
        if (c["kp_x"].is<double>()) cfg.ctrl.kp_x = clamp_<double>(c["kp_x"], R_KP.min, R_KP.max);
        if (c["ki_x"].is<double>()) cfg.ctrl.ki_x = clamp_<double>(c["ki_x"], R_KI.min, R_KI.max);
        if (c["kd_x"].is<double>()) cfg.ctrl.kd_x = clamp_<double>(c["kd_x"], R_KD.min, R_KD.max);
        if (c["kp_y"].is<double>()) cfg.ctrl.kp_y = clamp_<double>(c["kp_y"], R_KP.min, R_KP.max);
        if (c["ki_y"].is<double>()) cfg.ctrl.ki_y = clamp_<double>(c["ki_y"], R_KI.min, R_KI.max);
        if (c["kd_y"].is<double>()) cfg.ctrl.kd_y = clamp_<double>(c["kd_y"], R_KD.min, R_KD.max);
        if (c["out_min_rad"].is<double>()) cfg.ctrl.out_min_rad = clamp_<double>(c["out_min_rad"], R_OUT_RAD.min, R_OUT_RAD.max);
        if (c["out_max_rad"].is<double>()) cfg.ctrl.out_max_rad = clamp_<double>(c["out_max_rad"], R_OUT_RAD.min, R_OUT_RAD.max);
        if (c["deriv_lpf_alpha"].is<double>()) cfg.ctrl.deriv_lpf_alpha = clamp_<double>(c["deriv_lpf_alpha"], R_LPF.min, R_LPF.max);
    }
    if (auto s = j["state"].as<JsonObject>()) {
        if (s["frames_out_of_bounds"].is<uint32_t>()) cfg.state.frames_out_of_bounds = clamp_<uint32_t>(s["frames_out_of_bounds"], R_FRAMES_OB.min, R_FRAMES_OB.max);
        if (s["frames_no_ball"].is<uint32_t>()) cfg.state.frames_no_ball = clamp_<uint32_t>(s["frames_no_ball"], R_FRAMES_NB.min, R_FRAMES_NB.max);
        if (s["decay_per_frame"].is<double>()) cfg.state.decay_per_frame = clamp_<double>(s["decay_per_frame"], R_DECAY_PF.min, R_DECAY_PF.max);
        if (s["decay_cap_frames"].is<uint32_t>()) cfg.state.decay_cap_frames = clamp_<uint32_t>(s["decay_cap_frames"], R_DECAY_CF.min, R_DECAY_CF.max);
        if (s["fault_radius_norm"].is<double>()) cfg.state.fault_radius_norm = clamp_<double>(s["fault_radius_norm"], R_FAULT_R.min, R_FAULT_R.max);
        if (s["frames_recover"].is<uint32_t>()) cfg.state.frames_recover = clamp_<uint32_t>(s["frames_recover"], R_FRAMES_RC.min, R_FRAMES_RC.max);
    }
}
