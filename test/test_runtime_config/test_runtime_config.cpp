#include <unity.h>
#include "runtime_config.h"
#include "config.h"
#include "fs_manager.h"

extern config_t baked_in_from_macros();  // 暴露供测试

void setUp(void) {
    // 确保每个测试起始 LittleFS 没有 /config.json
    fs_delete("/config.json");
    fs_delete("/config.json.broken");
}

void tearDown(void) {}

void test_baked_in_matches_macros() {
    config_t d = baked_in_from_macros();
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, d.geom.r_plate_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_ARM,   d.geom.r_arm_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_L_LINK,  d.geom.l_link_mm);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_THETA0,  d.geom.theta0_deg);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X,    d.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KI_X,    d.ctrl.ki_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KD_X,    d.ctrl.kd_x);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_OUT_MIN_RAD, d.ctrl.out_min_rad);
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_DERIV_LPF_ALPHA, d.ctrl.deriv_lpf_alpha);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_OUT_OF_BOUNDS, d.state.frames_out_of_bounds);
    TEST_ASSERT_EQUAL_UINT32(STATE_FRAMES_NO_BALL, d.state.frames_no_ball);
    TEST_ASSERT_EQUAL_DOUBLE(STATE_DECAY_PER_FRAME, d.state.decay_per_frame);
}

void test_rc_init_bootstraps_when_missing() {
    // setUp 前应有 hook 把 LittleFS 模拟为 "没有 /config.json"
    // （借 fs_manager native stub；如需新增，把任务挂到 fs_manager 一并改）
    rc_init();
    config_t s = rc_get_snapshot();
    // 应等于 baked-in
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);
    // TODO Task 7: 落盘断言 — 等 rc_save_to_fs 实装后再加
    // TEST_ASSERT_TRUE(fs_exists("/config.json"));
}

void test_merge_clamps_out_of_range() {
    JsonDocument doc;
    doc["ctrl"]["kp_x"] = 99.0;       // > 50
    doc["geom"]["theta0_deg"] = 200.0;  // > 120 (用 .0 强制 double，is<double>() 才为真)
    config_t out = baked_in_from_macros();
    apply_json_to_config(doc.as<JsonObject>(), out);   // 暴露给测试
    TEST_ASSERT_EQUAL_DOUBLE(50.0, out.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(120.0, out.geom.theta0_deg);
}

void test_rc_init_loads_well_formed() {
    fs_write_string("/config.json", "{\"ctrl\":{\"kp_x\":12.5}}");
    rc_init();
    config_t s = rc_get_snapshot();
    TEST_ASSERT_EQUAL_DOUBLE(12.5, s.ctrl.kp_x);
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);  // 未提及字段 → 默认
}

void test_rc_init_handles_corrupt_json() {
    fs_write_string("/config.json", "{not valid json");
    rc_init();
    TEST_ASSERT_TRUE(fs_exists("/config.json.broken"));
    config_t s = rc_get_snapshot();
    TEST_ASSERT_EQUAL_DOUBLE(GEOM_R_PLATE, s.geom.r_plate_mm);  // 默认
}

void test_rc_init_treats_missing_version_as_v1() {
    // 不带 version 字段，应正常加载
    fs_write_string("/config.json", "{\"ctrl\":{\"ki_x\":0.3}}");
    rc_init();
    TEST_ASSERT_EQUAL_DOUBLE(0.3, rc_get_snapshot().ctrl.ki_x);
}

void test_rc_set_then_save_roundtrip() {
    rc_init();
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    TEST_ASSERT_EQUAL_DOUBLE(7.7, rc_get_snapshot().ctrl.kp_x);
    TEST_ASSERT_TRUE(rc_is_dirty());
    rc_save_to_fs();
    TEST_ASSERT_FALSE(rc_is_dirty());
    // 重新 load
    rc_init();
    TEST_ASSERT_EQUAL_DOUBLE(7.7, rc_get_snapshot().ctrl.kp_x);
}

void test_rc_revert_drops_unsaved() {
    rc_init();
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    rc_revert_to_saved();
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X, rc_get_snapshot().ctrl.kp_x);
    TEST_ASSERT_FALSE(rc_is_dirty());
}

void test_rc_reset_to_defaults_marks_dirty() {
    rc_init();
    rc_reset_to_defaults();
    // runtime 是默认，saved 仍是 saved（启动后等于 defaults，所以这里 dirty=false）
    // 改成：保存 saved 为非默认，再 reset，验证 dirty
    JsonDocument patch; patch["ctrl"]["kp_x"] = 7.7;
    rc_set_from_json(patch.as<JsonObject>());
    rc_save_to_fs();
    rc_reset_to_defaults();
    TEST_ASSERT_TRUE(rc_is_dirty());
    TEST_ASSERT_EQUAL_DOUBLE(CTRL_KP_X, rc_get_snapshot().ctrl.kp_x);
}

void test_rc_to_json_completeness() {
    rc_init();
    JsonDocument doc = rc_to_json();
    TEST_ASSERT_EQUAL_INT(1, doc["version"].as<int>());
    TEST_ASSERT_TRUE(doc["geom"]["r_plate_mm"].is<double>());
    TEST_ASSERT_TRUE(doc["ctrl"]["kp_x"].is<double>());
    TEST_ASSERT_TRUE(doc["state"]["frames_out_of_bounds"].is<uint32_t>());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_baked_in_matches_macros);
    RUN_TEST(test_rc_init_bootstraps_when_missing);
    RUN_TEST(test_merge_clamps_out_of_range);
    RUN_TEST(test_rc_init_loads_well_formed);
    RUN_TEST(test_rc_init_handles_corrupt_json);
    RUN_TEST(test_rc_init_treats_missing_version_as_v1);
    RUN_TEST(test_rc_set_then_save_roundtrip);
    RUN_TEST(test_rc_revert_drops_unsaved);
    RUN_TEST(test_rc_reset_to_defaults_marks_dirty);
    RUN_TEST(test_rc_to_json_completeness);
    return UNITY_END();
}
