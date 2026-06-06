#include <unity.h>
#include <cstring>
#include <cmath>
#include "vision.h"

void setUp(void) {}
void tearDown(void) {}

// 构造 "亮背景 + 中心暗点" 帧
void make_synth_frame(uint16_t* frame, int w, int h, int cx, int cy, int radius) {
    uint16_t bg = 0xC618;  // 灰白
    for (int i = 0; i < w * h; i++) frame[i] = bg;
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            if (dx*dx + dy*dy <= radius*radius) {
                int x = cx + dx, y = cy + dy;
                if (x >= 0 && x < w && y >= 0 && y < h) {
                    frame[y*w + x] = 0x0000;  // 黑
                }
            }
        }
    }
}

void test_vision_finds_ball_at_center(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    make_synth_frame(frame, W, H, 160, 120, 5);

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.0, pos.x_norm);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.0, pos.y_norm);
}

void test_vision_finds_ball_off_center(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    make_synth_frame(frame, W, H, 200, 150, 5);
    // (200, 150) → (200-160)/160=0.25, (150-120)/120=0.25

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.25, pos.x_norm);
    TEST_ASSERT_FLOAT_WITHIN(0.05, 0.25, pos.y_norm);
}

void test_vision_empty_frame_returns_false(void) {
    constexpr int W = 320, H = 240;
    static uint16_t frame[W * H];
    // 纯亮背景，无暗点
    for (int i = 0; i < W * H; i++) frame[i] = 0xC618;

    BallPos pos;
    bool found = vision_find_ball(frame, W, H, &pos);
    TEST_ASSERT_FALSE(found);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_vision_finds_ball_at_center);
    RUN_TEST(test_vision_finds_ball_off_center);
    RUN_TEST(test_vision_empty_frame_returns_false);
    return UNITY_END();
}
