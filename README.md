# Rolling Ball Balancing System

ESP32-CAM 滚球平衡控制系统 —— 机器视觉 + PID 控制 + 三舵机并联机构，将台球稳定在平台中心。

## 硬件

- **MCU:** AI Thinker ESP32-CAM (240MHz, 320KB SRAM, 4MB PSRAM, 4MB Flash)
- **相机:** OV2640 (RGB565 320×240)
- **舵机:** 3× 伺服电机（并联平台机构）
- **供电:** 5V/3A 外部适配器

## 快速开始

```bash
# 安装依赖（首次）
pio pkg install

# 编译
pio run -e esp32cam

# 烧录固件（默认 WiFi OTA，设备需已连接 WiFi）
pio run -e esp32cam -t upload

# USB 串口烧录（替代方式）
pio run -e esp32cam -t upload --upload-port COM5

# 烧录前端文件到 LittleFS
pio run -e esp32cam -t uploadfs

# 查看串口日志
pio device monitor -e esp32cam
```

## 上传方式

### WiFi OTA（默认）

`upload_port` 已设为 `192.168.1.10`，`upload_protocol = espota`。编译后执行 `pio run -e esp32cam -t upload` 即可无线烧录。

**条件：** 设备已连接 WiFi，且本机与设备在同一局域网。若设备 IP 变更，修改 `platformio.ini` 中的 `upload_port`。

### USB 串口（备用）

```bash
pio run -e esp32cam -t upload --upload-port COM5
```

PlatformIO 会自动检测 `COM5` 为串口并切换回 `esptool` 协议。

### Web OTA（浏览器）

浏览器打开 `http://<IP>/` → 固件更新面板，上传 `.bin` 文件后手动确认重启。

### 打包升级（固件+前端 一体化）

`pio run -e esp32cam` 默认会在构建后自动调用 `tools/bundle_firmware.py`，输出
`.pio/build/esp32cam/firmware_bundled.bin`。该文件含 28 字节自定义包头，
由 Web OTA 面板上传后可同时升级固件与前端文件（LittleFS）。

> 包格式详见 `docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md`。
> 旧版单 `.bin` 仍可上传，设备会自动回退到"只写固件"模式。

### ArduinoOTA（平台命令行）

```bash
python tools/espota.py -d -r -i <ESP32_IP> -I <本机IP> -f .pio/build/esp32cam/firmware.bin
```

## 测试

```bash
# 运行全部单元测试（native 环境）
pio test -e native

# 运行指定测试
pio test -e native -f test_fs_manager
```

## Web 界面

浏览器访问 `http://<IP>/`，SPA 界面包含四个面板：

| 面板 | 路由 | 功能 |
|------|------|------|
| 状态 | `/panel_status` | 实时平衡数据 + 按需 MJPEG 视频流 |
| 系统信息 | `/panel_sysinfo` | 固件版本、CPU/内存/Flash/文件系统/网络状态 |
| 文件管理 | `/panel_files` | LittleFS 文件浏览器（上传/下载/删除） |
| 固件更新 | `/panel_ota` | Web OTA 固件上传 + 手动确认重启 |
| 日志 | `/panel_log` | 运行时日志查看/下载/清空 + 级别切换 |

## HTTP API

所有 API 返回 `Content-Type: application/json`。

### 系统状态

```
GET /api/status
→ {"state":"BALANCE","x":0.012,"y":-0.034,"ax":-0.150,"ay":0.088,"s0":76.5,"s1":140.2,"s2":79.8}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| state | string | 状态机状态: INIT / CALIBRATE / BALANCE / FAULT / NO_BALL |
| x, y | float | 球归一化坐标 (-1.0 ~ 1.0) |
| ax, ay | float | 平台倾角 (rad) |
| s0, s1, s2 | float | 舵机角度 (度) |

### 系统信息

```
GET /api/sysinfo
→ {"version":"1.0.0","built":"Jun 7 2026","cpu":{"model":"ESP32","cores":2,"freq_mhz":240,"usage_pct":18},...}
```

完整字段见 `/panel_sysinfo` 页面。

### 文件管理

```
GET /api/fs/list
→ [{"name":"index.html","size":1234}, {"name":"style.css","size":5678}]

POST /api/fs/upload
Content-Type: multipart/form-data  (field: "file")
→ {"ok":true}

POST /api/fs/delete
Content-Type: multipart/form-data  (field: "f" = 文件名)
→ {"ok":true}
```

### 日志

```
GET  /api/logs/content
→ text/plain 全文

GET  /api/logs/download
→ application/octet-stream (Content-Disposition: attachment; filename="log.txt")

POST /api/logs/clear
→ {"ok":true}

GET  /api/logs/level
→ {"level":"INFO","value":1}

POST /api/logs/level
Content-Type: application/json
Body: {"level":"DEBUG"}
→ {"ok":true,"level":"DEBUG"}
```

### 文件下载

```
GET  /api/fs/download?f=<name>
→ 文件内容(浏览器保存为 <name>)
```

### OTA 固件更新

```
POST /api/ota/update
Content-Type: application/octet-stream
Body: <firmware.bin binary>
→ {"ok":true,"message":"固件已就绪，等待重启"}

POST /api/ota/reboot
→ {"ok":true}  (设备 1 秒后重启)
```

### MJPEG 视频流

```
GET /stream
Content-Type: multipart/x-mixed-replace; boundary=FRAME
```

## 项目结构

```
├── data/                  # 前端静态文件（uploadfs 烧录到 LittleFS）
│   ├── index.html         # SPA 容器
│   ├── panel_status.htm   # 状态面板
│   ├── panel_sysinfo.htm  # 系统信息面板
│   ├── panel_files.htm    # 文件管理面板
│   ├── panel_ota.htm      # 固件更新面板
│   ├── panel_log.htm      # 日志面板
│   ├── download.js        # 通用文件下载 helper
│   └── style.css          # 共用样式
├── lib/                   # 平台无关模块（均支持 native 测试）
│   ├── fs_manager/        # LittleFS 封装（native POSIX 后端 + ESP32 LittleFS 后端）
│   ├── servo_driver/      # 舵机驱动
│   ├── vision/            # 球位置视觉检测
│   ├── control/           # PID 控制器 + 逆运动学
│   ├── state/             # 状态机
│   └── log_component/     # 运行时日志 (ring + writer + NVS)
├── src/                   # ESP32 应用层
│   ├── main.cpp           # 入口（挂载 LittleFS、创建 FreeRTOS 任务）
│   ├── tasks.h/cpp        # FreeRTOS 任务定义
│   ├── camera.h/cpp       # OV2640 相机初始化 + 帧捕获
│   ├── debug.h/cpp        # 状态快照 + 串口输出
│   ├── web_stream.h/cpp   # Web 服务器（静态文件 + MJPEG 流 + ArduinoOTA）
│   ├── web_api.h/cpp      # RESTful JSON API（状态/文件/OTA/系统信息）
│   └── config.h           # 全部配置常量（引脚/PWM/几何/控制/状态机/FS/OTA）
├── test/                  # 单元测试（Unity 框架，native 环境）
│   └── test_*/            # 每个模块一个测试目录
├── docs/superpowers/      # 设计文档 + 实现计划
└── platformio.ini         # PlatformIO 配置
```
