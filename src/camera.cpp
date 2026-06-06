#include "camera.h"
#include <esp_system.h>
#include <cstring>
#include <esp32-hal-psram.h>

// 双帧 PSRAM 缓冲（各 320×240×2 = 153600 字节）
static uint8_t* fb_buf[2] = {nullptr, nullptr};
static volatile int latest_slot = 0;  // 0 或 1

int camera_init() {
    // 配置 OV2640
    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_4;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_RGB565;
    config.frame_size = FRAMESIZE_QVGA;  // 320×240
    config.jpeg_quality = 12;
    config.fb_count = 1;  // 我们自己管双缓冲
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return -1;

    // 分配两个 PSRAM 缓冲
    for (int i = 0; i < 2; i++) {
        fb_buf[i] = (uint8_t*)ps_malloc(CAMERA_FRAME_WIDTH * CAMERA_FRAME_HEIGHT * 2);
        if (!fb_buf[i]) return -2;  // PSRAM 分配失败
    }
    return 0;
}

int camera_capture(int* out_slot) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) return -1;
    // 把 fb 数据拷贝到 PSRAM 缓冲
    int slot = latest_slot ^ 1;  // 写入非最新的一边
    size_t bytes = CAMERA_FRAME_WIDTH * CAMERA_FRAME_HEIGHT * 2;
    memcpy(fb_buf[slot], fb->buf, bytes);
    latest_slot = slot;
    esp_camera_fb_return(fb);
    *out_slot = slot;
    return 0;
}

const uint16_t* camera_get_latest(int* out_w, int* out_h) {
    if (out_w) *out_w = CAMERA_FRAME_WIDTH;
    if (out_h) *out_h = CAMERA_FRAME_HEIGHT;
    return (const uint16_t*)fb_buf[latest_slot];
}

void camera_release(int slot) {
    (void)slot;  // PSRAM 缓冲不需要显式释放
}
