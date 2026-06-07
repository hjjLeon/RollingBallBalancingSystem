#pragma once
#include <stdint.h>
#include <stddef.h>

struct trace_sample_t {
    uint32_t t_ms;
    uint8_t  state;
    float    x_norm, y_norm;
    float    alpha_x, alpha_y;
    float    s0_deg, s1_deg, s2_deg;
};

// 启动调用（main.cpp setup 里）
void trace_init();

// 控制循环里调，30Hz
void trace_push(const trace_sample_t& s);

// API handler 里调；最多 n 个最近样本按时间正序拷到 out；返回实际拷贝数
size_t trace_dump_recent(uint32_t n, trace_sample_t out[]);
