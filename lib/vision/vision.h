#pragma once
#include <cstdint>

struct BallPos {
    double x_norm;  // [-1, 1]，板中心 = 0
    double y_norm;  // [-1, 1]
    int area;       // 像素数
};

// 在 RGB565 帧中找球。返回 true 表示找到。
// v1 算法待 M3 末尾实验定，先放占位。
bool vision_find_ball(const uint16_t* rgb565, int w, int h, BallPos* out);
