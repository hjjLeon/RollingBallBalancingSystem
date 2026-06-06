#include "vision.h"

bool vision_find_ball(const uint16_t* rgb565, int w, int h, BallPos* out) {
    // 默认阈值（调到 config.h）
    constexpr int THRESH = 80;  // 0-255
    long sum_x = 0, sum_y = 0, count = 0;
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            uint16_t p = rgb565[py * w + px];
            int r5 = (p >> 11) & 0x1F;
            int g6 = (p >> 5) & 0x3F;
            int b5 = p & 0x1F;
            int lum = (r5 << 3) + (g6 << 2) + (b5 << 3);
            if (lum < THRESH * 4) {
                sum_x += px; sum_y += py; count++;
            }
        }
    }
    if (count < 20) {  // 最少 20 像素，避免噪声
        return false;
    }
    out->x_norm = (double(sum_x) / count - w/2.0) / (w/2.0);
    out->y_norm = (double(sum_y) / count - h/2.0) / (h/2.0);
    out->area = count;
    return true;
}
