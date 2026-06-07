# feat: tuning page PR 2 — mechanical(calibration) + PID(charts)

Implements PR 2 of [docs/superpowers/specs/2026-06-07-tuning-page-design.md](../specs/2026-06-07-tuning-page-design.md)

## 摘要

- **后端**：trace ring buffer (`lib/trace/`)、CALIBRATION 状态自循环 + 心跳超时、5 个新 API 端点
- **前端**：机械 tab（4 GEOM 字段 + 完整校准模式）+ PID tab（9 CTRL 字段 + 三 uPlot 实时曲线 + 暂停 + 窗口切换 + 复位积分）
- **依赖**：uPlot v1.6.30 vendor 到 `data/lib/`

## 改动文件

### 新增
- `lib/trace/trace.{h,cpp}` — 900 样本 ring buffer，模块私有 mutex（ESP32 / native 双模式）
- `test/native/test_trace.cpp` — 4 单测（push/dump/wrap/clamp）
- `test/native/test_state_calibration.cpp` — 2 单测（CALIBRATION 自循环 + state_name）
- `data/lib/uPlot.iife.min.js` + `uPlot.min.css` — uPlot v1.6.30

### 修改
- `lib/state/state.{h,cpp}` — enum 加 CALIBRATION；state_transition 顶部加吸收态旁路
- `lib/control/control.{h,cpp}` — PID::reset_i_only()（只清积分，保留 D 状态）
- `src/web_api.{h,cpp}` — 5 endpoint（/api/trace, /api/calibrate/enter|exit, /api/servo/test, /api/pid/reset_i）+ 2 volatile extern 心跳变量
- `src/tasks.cpp` — 控制循环重构：g_state 单次读、pos_use/ax/ay/angles 上提、CALIBRATION 分支、心跳超时检查、reset_i flag 处理、trace_push（跳过 INIT）
- `src/main.cpp` — setup() 调 trace_init()
- `data/panel_settings.htm` — 机械 tab + PID tab 完整替换
- `data/style.css` — 校准/曲线样式

## Commit 链路（13 个）

| # | Hash | 描述 |
|---|------|------|
| 1 | `2c47d25` | feat(trace): add ring buffer module |
| 2 | `5a1e778` | test(trace): cover push/dump/wrap/clamp behavior |
| 3 | `644d342` | feat(state): add CALIBRATION enum |
| 4 | `4f046d8` | test(state): CALIBRATION self-loop + state_name |
| 5 | `40c5229` | feat(pid): add reset_i_only |
| 6 | `9de0408` | feat(api): trace/calibrate/servo/pid endpoints + heartbeat |
| 6.1 | `aed6b4e` | fix(api): volatile on heartbeat globals + clearer stub deletion |
| 7 | `2850043` | feat(tasks): trace_push + CALIBRATION branch + heartbeat timeout + reset_i |
| 8 | `1cb05ad` | feat(deps): vendor uPlot v1.6.30 |
| 9 | `20bff74` | feat(web): mechanical tab + calibration mode |
| 10 | `3664d91` | feat(web): PID tab + 3 uPlot charts + window/pause/reset_i |
| 11 | `57b6755` | feat(web): styles for calibration/charts |

## 关键设计决策

1. **trace ring buffer**：30Hz push × 30s = 900 样本，PSRAM 分配 32KB（DRAM 放不下 32KB `static buf[900]`，ps_malloc 走外部 SPIRAM 解决）
2. **CALIBRATION 状态**：吸收态 + 心跳超时自动退出（`max(hb*2, 5000)` 硬下限 5s 防客户端 hb=0 假死）
3. **g_state 单次读**：控制循环每帧 `SystemState cur = g_state;` 一次抓取（4 字节 atomic on ESP32 Xtensa）
4. **心跳变量 volatile**：web 任务写、control 任务读，跨 FreeRTOS 任务，加 volatile 防止编译器优化
5. **trace_push 跳过 INIT**：INIT 状态无意义噪声，WARMUP/BALANCE/FAULT/NO_BALL/CALIBRATION 都推
6. **uPlot 30Hz 数据 1Hz 拉取**：前端 `traceBuf` 缓存 + 时间窗口裁剪（1.1× 留 buffer），避免频繁网络/重绘

## 构建状态

- `pio run -e esp32cam` → SUCCESS
- RAM: 30.2% (99068/327680)
- Flash: 51.6% (1014581/1966080)
- Native 测试：env broken (g++ 不在 PATH, pre-existing)，直接用 g++ 编译运行 trace + state CALIBRATION 测试均通过

## 验收清单（需在设备上跑）

参见 `docs/superpowers/plans/2026-06-07-tuning-pr2-mech-pid.md` Task 12（11 条），PR 描述待验收后填入结果。

## 后续 PR（deferred）

- 导出/导入 config.json（待文件下载组件合并）

## 风险与回滚

- **新增全局**：`g_last_calib_heartbeat_ms` / `g_last_calib_hb_value_ms` / `g_reset_i_pending` / `pid_reset_i_request()`——回滚：revert commit 6/6.1/7
- **状态机扩展**：CALIBRATION 加入 enum 末尾（5→6）——已有 switch (state_name) 已覆盖；state_transition 用顶部 bypass 故不需新 case
- **前端 HTML/JS 重写**：panel_settings.htm 从 182 行扩到 466 行；mech/sys tab 与 PR 1 handler 保留，仅 pid tab 占位被替换

