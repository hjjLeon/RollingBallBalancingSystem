#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

struct config_t {
    struct {
        double r_plate_mm;
        double r_arm_mm;
        double l_link_mm;
        double theta0_deg;
    } geom;

    struct {
        double kp_x, ki_x, kd_x;
        double kp_y, ki_y, kd_y;
        double out_min_rad, out_max_rad;
        double deriv_lpf_alpha;
    } ctrl;

    struct {
        uint32_t frames_out_of_bounds;
        uint32_t frames_no_ball;
        double   decay_per_frame;
        uint32_t decay_cap_frames;
        double   fault_radius_norm;
        uint32_t frames_recover;
    } state;
};

// 静态方法式 helper：从 config.h 宏生成默认 config_t（也供测试用）
config_t baked_in_from_macros();

// 把 JSON 对象里存在的字段 clamp 后写到 cfg（供 rc_set_from_json 和测试用）
void apply_json_to_config(const JsonObject& j, config_t& cfg);

// 启动调用，加载 /config.json 或注入默认
void rc_init();

// 一次性拷贝快照（thread-safe）
config_t rc_get_snapshot();

// 增量 patch：JSON 对象中存在的字段写 runtime（clamp），缺失字段不动
bool rc_set_from_json(const JsonObject& patch);

// 持久化 runtime → /config.json
bool rc_save_to_fs();

// runtime ← baked-in 默认（不写盘）
bool rc_reset_to_defaults();

// runtime ← g_saved（丢弃未保存改动，不写盘）
bool rc_revert_to_saved();

// runtime != g_saved
bool rc_is_dirty();

// 完整序列化（用于 GET /api/config）
JsonDocument rc_to_json();
