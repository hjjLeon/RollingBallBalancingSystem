# 系统信息 Tab — 设计文档

## 1. 概述

为 ESP32-CAM 滚球平衡系统 Web 界面新增第 4 个导航 tab：「系统信息」。展示固件版本、CPU、内存、Flash、文件系统、网络、运行时长等静态/慢变化信息。前端遵循现有 SPA 模式（iframe + fetch JSON），后端新增单一 API 端点 `/api/sysinfo`。

## 2. 架构与数据流

```
index.html
  nav: [状态] [文件管理] [固件更新] [系统信息]  ← 新增按钮
  <iframe src="/panel_sysinfo">                   ← 新增路由

panel_sysinfo.htm                                  ← 新增文件
  fetch /api/sysinfo → 渲染信息卡片
  不轮询；切换 tab 时 iframe 重新加载即重新 fetch
  手动「刷新」按钮重新 fetch

GET /api/sysinfo                                    ← 新增端点
  返回 JSON：{ version, built, cpu, mem, flash, fs, net, uptime }
  数据来源：ESP SDK API + fs_manager + config.h
```

### 文件变更清单

| 文件 | 操作 | 说明 |
|------|------|------|
| `src/config.h` | 修改 | 新增 `FW_VERSION` 宏 |
| `src/web_api.cpp` | 修改 | 新增 `handle_api_sysinfo()` |
| `src/web_stream.cpp` | 修改 | 新增 `/panel_sysinfo` 页面路由 + `/api/sysinfo` API 路由 |
| `data/panel_sysinfo.htm` | **新增** | 系统信息面板 |
| `data/index.html` | 修改 | 导航栏增加第 4 个按钮 |

`src/web_api.h` 接口无需变化（`web_api_register(server)` 签名不变）。

## 3. API 设计

### `GET /api/sysinfo`

**响应 JSON：**

```json
{
  "version": "1.0.0",
  "built": "Jun  7 2026 14:30:00",
  "cpu": {
    "model": "ESP32-D0WDQ6",
    "cores": 2,
    "freq_mhz": 240,
    "usage_pct": 35
  },
  "mem": {
    "heap_free": 180000,
    "heap_total": 300000,
    "psram_free": 2097152,
    "psram_total": 4194304
  },
  "flash": {
    "size_mb": 4,
    "speed_mhz": 80,
    "mode": "QIO"
  },
  "fs": {
    "used_kb": 48,
    "total_kb": 960
  },
  "net": {
    "ssid": "MyWiFi",
    "ip": "192.168.1.100",
    "mac": "AA:BB:CC:DD:EE:FF",
    "rssi": -42
  },
  "uptime": "0d 2h 15m 33s"
}
```

### 字段说明

| 字段 | 说明 | 特殊情况 |
|------|------|----------|
| `version` | 手工版本号（`config.h` 中 `FW_VERSION` 宏） | 始终有值 |
| `built` | 编译时间（`__DATE__` + `__TIME__`） | 始终有值 |
| `cpu.usage_pct` | 整体 CPU 使用率百分比（通过 idle task 占比反算） | 首次调用时为 `null`，后续正常 |
| `mem.psram_*` | PSRAM 空闲/总计 | 无 PSRAM 时值为 0，前端隐藏 PSRAM 卡片 |
| `net.ssid` / `net.ip` / `net.rssi` | WiFi 信息 | WiFi 未连接时返回 `null`，前端显示"未连接" |
| `uptime` | 运行时长，格式 `"Xd Xh Xm Xs"`，<1 天不显示天数部分 | 始终有值 |

### 数据来源

| 字段 | ESP SDK API |
|------|-------------|
| `cpu.model` | `esp_chip_info_t.model` |
| `cpu.cores` | `esp_chip_info_t.cores` |
| `cpu.freq_mhz` | `getCpuFrequencyMhz()` |
| `cpu.usage_pct` | 周期性采样 idle task 运行计数反算 |
| `mem.heap_*` | `ESP.getFreeHeap()` / `ESP.getHeapSize()` |
| `mem.psram_*` | `ESP.getFreePsram()` / `ESP.getPsramSize()` |
| `flash.size_mb` | `ESP.getFlashChipSize()` / `(1024*1024)` |
| `flash.speed_mhz` | `ESP.getFlashChipSpeed()` / `(1000*1000)` |
| `flash.mode` | `ESP.getFlashChipMode()` — 枚举转为字符串 (`QIO`/`QOUT`/`DIO`/`DOUT`) |
| `fs.*` | `fs_used()` / `fs_total()` (已封装) |
| `net.*` | `WiFi.SSID()` / `WiFi.localIP()` / `WiFi.macAddress()` / `WiFi.RSSI()` |
| `uptime` | `millis()` 格式化为可读字符串 |

## 4. CPU 使用率实现

ESP32 无内置"CPU 占用率"API，通过 FreeRTOS idle task 运行计数反算：

- 在 `web_api.cpp` 中维护两个静态变量记录上一次采样的空闲计数和总运行计数
- 每次调用 `/api/sysinfo` 时计算两次采样之间的 idle 占比，用 `1.0 - idle_ratio` 得到 CPU 使用率
- 首次调用因无历史数据返回 0（前端可显示 `--`）
- 使用 `xTaskGetIdleTaskHandleForCore(0)` 和 `xTaskGetIdleTaskHandleForCore(1)` 获取两个核心的 idle task 句柄，通过 `ulTaskGetIdleRunTimeCounter()` 求和

## 5. 前端设计

### 5.1 布局

卡片式分组，使用 CSS Grid 响应式布局：

```
┌──────────────────────────────────────────┐
│  系统信息                                 │
│                                          │
│  ┌─ 固件 ──────────────────────────────┐ │
│  │ 版本      1.0.0                     │ │
│  │ 编译时间  2026-06-07 14:30:00       │ │
│  │ 运行时长  0d 2h 15m 33s             │ │
│  └─────────────────────────────────────┘ │
│                                          │
│  ┌─ CPU ───────────────────┐ ┌ 网络 ──┐ │
│  │ 型号  ESP32-D0WDQ6      │ │ SSID   │ │
│  │ 核心  2                 │ │ IP     │ │
│  │ 频率  240 MHz           │ │ MAC    │ │
│  │ 使用率 35%              │ │ RSSI   │ │
│  └─────────────────────────┘ └────────┘ │
│                                          │
│  ┌─ 内存 ──────────────┐ ┌ Flash/FS ───┐ │
│  │ Heap  180 / 300 KB  │ │ Flash 4MB   │ │
│  │ PSRAM 2.0 / 4.0 MB  │ │ LittleFS    │ │
│  └─────────────────────┘ │ 48 / 960 KB │ │
│                          └─────────────┘ │
│  [刷新]                                   │
└──────────────────────────────────────────┘
```

### 5.2 交互

- 页面加载时 `fetch('/api/sysinfo')` 渲染所有卡片
- 「刷新」按钮手动重新 fetch
- **不自动轮询**（系统信息是慢变量）
- 切换回系统信息 tab 时 iframe 重新加载，自动获取最新值

### 5.3 特殊处理

- PSRAM 卡片：`psram_total === 0` 时整个卡片 `display: none`
- 网络卡片：`ssid === null` 时显示"WiFi 未连接"，IP/RSSI 行隐藏
- CPU 使用率首次为 0 时显示 `--`

### 5.4 CSS

- 复用 `style.css` 中的基础样式（body, .btn, h2, table, .panel）
- 新增 `.info-grid`（CSS Grid 响应式布局）、`.info-card`（卡片容器）样式

## 6. 路由变更

`web_stream.cpp` 中新增两条路由：

| 路由 | 方法 | 用途 |
|------|------|------|
| `/panel_sysinfo` | GET | 返回 `panel_sysinfo.htm` 静态页面 |
| `/api/sysinfo` | GET | 返回系统信息 JSON |

`index.html` 导航栏新增第 4 个按钮 `<button onclick="switchPanel('panel_sysinfo',this)">系统信息</button>`。

## 7. config.h 变更

新增一行：

```cpp
#define FW_VERSION "1.0.0"  // 每次发布手动递增
```

## 8. 错误处理

| 场景 | 行为 |
|------|------|
| `esp_chip_info()` 失败 | 不可能（SDK 始终返回） |
| `WiFi.status() != WL_CONNECTED` | `net.ssid`/`net.ip`/`net.rssi` 返回 `null` |
| 无 PSRAM | `psram_*` 返回 0 |
| `fs_used()`/`fs_total()` 失败 | 返回 0，前端显示 `--` |
| CPU 使用率首次采样 | 返回 `null`，前端显示 `--` |

## 9. 测试策略

### PC 端单元测试（native，Unity）
- `web_api handle_api_sysinfo()` 的 JSON 序列化测试（mock ESP API 调用）
- 边界值测试：无 PSRAM、WiFi 未连接、首次 CPU 采样

### ESP32 端集成测试
- `uploadfs` 烧录 → 浏览器访问 → 切换到「系统信息」tab
- 验证所有卡片正确渲染
- 断开/重连 WiFi 验证网络卡片更新
- 验证「刷新」按钮功能
- 对比 `platformio run -t size` 确认固件大小无明显增加
