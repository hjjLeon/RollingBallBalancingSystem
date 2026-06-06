# 文件系统 & OTA 固件更新 — 设计文档

## 1. 概述

为 ESP32-CAM 滚球平衡系统增加：
- **LittleFS 文件系统**：存储 Web 静态资源、配置文件、日志
- **Web 文件管理器**：浏览器上传/下载/删除文件
- **OTA 固件更新**：Web 上传 .bin + 手动确认重启
- **ArduinoOTA**：开发阶段无线烧录
- **SPA Web 界面**：独立 HTML 文件替代硬编码字符串，视频按需加载

## 2. Flash 分区

使用 PlatformIO 标准 `min_spiffs.csv` OTA 分区表（4MB Flash），在 `platformio.ini` 中配置 `board_build.partitions = min_spiffs.csv`：

| 分区 | 大小 | 用途 |
|------|------|------|
| Bootloader | ~4KB | 固化 |
| OTA app0 | ~1.2MB | 当前运行固件 |
| OTA app1 | ~1.2MB | 更新目标固件 |
| spiffs (LittleFS) | ~1MB | 文件系统 |
| NVS | ~24KB | WiFi 凭证等系统数据 |

ESP32 内置特性（不写代码）：
- app0/app1 双分区自动切换
- 新固件连续 7 次重启失败 → bootloader 自动回滚旧分区

## 3. 文件结构

```
data/                     ← PlatformIO uploadfs 烧录目录
├── index.html            ← SPA 容器（iframe 切换）
├── panel_status.htm      ← 状态面板（含按需视频流）
├── panel_files.htm       ← 文件管理面板
├── panel_ota.htm         ← OTA 固件更新面板
└── style.css             ← 共用样式

src/
├── main.cpp              ← 修改：新增 LittleFS 挂载
├── config.h              ← 修改：新增加载任务参数
├── web_stream.cpp/.h     ← 修改：注册新路由，服务 SPA 页面
├── web_api.cpp/.h        ← 新增：文件管理 API + OTA API
├── fs_manager.cpp/.h     ← 新增：LittleFS 封装
└── ota_manager.cpp/.h    ← 新增：OTA 业务逻辑
```

## 4. 路由设计

所有路由共用端口 80 的 WebServer 实例：

| 路由 | 方法 | 用途 |
|------|------|------|
| `/` | GET | index.html SPA 容器 |
| `/panel_status` | GET | 状态面板 |
| `/panel_files` | GET | 文件管理面板 |
| `/panel_ota` | GET | 固件更新面板 |
| `/style.css` | GET | 共用样式 |
| `/stream` | GET | MJPEG 视频流（不变） |
| `/api/status` | GET | JSON 状态数据 |
| `/api/fs/list` | GET | 文件列表 |
| `/api/fs/upload` | POST | 文件上传（multipart） |
| `/api/fs/delete?f=` | DELETE | 删除文件 |
| `/api/ota/update` | POST | 固件上传（binary） |
| `/api/ota/reboot` | POST | 确认重启 |

ArduinoOTA: 端口 3232（独立于 WebServer）

**静态文件 Content-Type 映射：** `.html`/`.htm` → `text/html`，`.css` → `text/css`，`.js` → `application/javascript`

**DELETE 兼容：** 若 ESP32 WebServer 库不支持 DELETE 方法（需实测），降级为 `POST /api/fs/delete`（body: `{"f":"name"}`）

## 5. SPA 前端

### 5.1 页面结构

`index.html` 提供导航栏 + iframe 容器：
- 顶部按钮：状态 | 文件管理 | 固件更新
- 点击按钮切换 `<iframe>` src 分别加载 `panel_status.htm` / `panel_files.htm` / `panel_ota.htm`
- 默认显示"状态"面板

### 5.2 状态面板 & 视频流

`panel_status.htm`：
- 每秒 `fetch /api/status` 获取 JSON 状态数据，更新 DOM
- 默认不加载视频流（节能）
- "开启视频"按钮 → 动态创建 `<img src="/stream">`
- "关闭视频"按钮 → 移除 `<img>`，停止拉流
- 视频关闭时只发轻量 API 请求（~100 字节），极大降低算力消耗

### 5.3 文件管理面板

- 页面加载时 fetch `/api/fs/list` 渲染文件表格（名称 / 大小 / 操作）
- 上传：`<input type="file">` + POST `/api/fs/upload`
- 删除：确认后 fetch DELETE `/api/fs/delete?f=xxx`
- 同名文件覆盖，前端提示确认

### 5.4 OTA 更新面板

- 上传：`<input type="file" accept=".bin">` + POST `/api/ota/update`
- 上传进度反馈（服务端流式写入时前端显示进度条，或简化为"上传中..."状态）
- 成功后显示"固件已就绪" + "立即重启"按钮
- 用户点击"立即重启" → POST `/api/ota/reboot` → 设备重启

## 6. API 协议

### 6.1 文件列表

```
GET /api/fs/list
Response: [{"name":"index.html","size":2048}, ...]
```

### 6.2 文件上传

```
POST /api/fs/upload
Content-Type: multipart/form-data (field name: "file")
Response: {"ok":true}
Error: {"ok":false,"error":"写入失败"}
507: {"ok":false,"error":"空间不足"}
```

### 6.3 文件删除

```
DELETE /api/fs/delete?f=filename.html
Response: {"ok":true}
404: {"ok":false,"error":"文件不存在"}
```

### 6.4 状态查询

```
GET /api/status
Response: {"state":"BALANCE","x":0.123,"y":-0.045,"ax":0.001,"ay":0.002,"s0":90.0,"s1":88.5,"s2":91.2}
```

### 6.5 OTA 上传

```
POST /api/ota/update
Content-Type: application/octet-stream
Body: <firmware.bin binary> (前端用 FileReader 读文件后 fetch 发 raw binary)
Response: {"ok":true,"message":"固件已就绪，等待重启"}
Error: {"ok":false,"error":"校验失败"}
```

### 6.6 OTA 重启

```
POST /api/ota/reboot
Response: {"ok":true}
→ 1s 后 ESP.restart()
```

## 7. OTA 流程

```
1. 用户通过 Web 页面选择 .bin 文件
2. POST /api/ota/update，前端发二进制内容
3. 服务端调用 Update.begin() → Update.write() 流式写入 → Update.end()
4. 写入校验通过 → 返回 {"ok":true}
5. 前端显示"固件已就绪" + "立即重启"按钮
6. 用户点击 → POST /api/ota/reboot → 1s 后 ESP.restart()
7. Bootloader 检测新分区 → 切换运行
8. 若新固件连续重启 7 次 → bootloader 自动回滚 A 分区
```

`Update` 库是 Arduino 框架自带，内置 MD5 校验。我们只实现 HTTP 上传 → 喂给 `Update` API 这一层。

## 8. LittleFS 封装

```cpp
// fs_manager.h
bool fs_mount();                          // 挂载，首次自动格式化
bool fs_list(JsonArray& arr);             // 文件列表
bool fs_read(const char* path, String&);  // 读文件
bool fs_write(const char* path, const uint8_t* data, size_t len); // 写文件
bool fs_delete(const char* path);         // 删除文件
bool fs_exists(const char* path);         // 检查存在
size_t fs_used();                         // 已用空间
size_t fs_total();                        // 总空间
```

## 9. 错误处理

| 场景 | 行为 |
|------|------|
| 首次启动无分区 | `LittleFS.begin(true)` 自动格式化 |
| Flash 写满 | 返回 507 + "空间不足" |
| 文件不存在 | 返回 404 |
| 同名文件上传 | 覆盖旧文件（前端提示） |
| OTA 上传中断/CRC 错 | `Update.end()` 返回 false，返回 400 |
| OTA 上传中掉电 | Bootloader 检测分区标记无效，回滚 A 分区 |
| 新固件启动失败 | ESP32 自动回滚（7 次重启阈值） |
| WiFi 断连 | Web 不可用，不影响 control task |
| 内存不足 | 流式读写，不缓存大文件 |

## 10. 测试策略

### PC 端单元测试（native, Unity）
- `fs_manager`: 文件列表/读写/删除（用真实文件系统模拟）
- `ota_manager`: 流程状态机测试（不涉及真实 flash 写入）

### ESP32 端集成测试
- `uploadfs` 烧录 → 浏览器访问 SPA → 导航切换面板
- 文件上传/下载/删除
- MJPEG 视频按需加载/关闭
- OTA 固件上传（同版本 .bin 验证写入成功 → 重启按钮响应）

### 不做的测试
- OTA 真实刷写自动化测试（涉及 flash 写入，风险高，手动验证即可）
- ArduinoOTA 自动化测试（依赖外部工具）
