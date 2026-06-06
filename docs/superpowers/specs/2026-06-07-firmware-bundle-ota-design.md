# 固件 + 前端 单文件 OTA 升级（Web OTA 打包机制） — 设计文档

- **状态：** 待用户审阅
- **日期：** 2026-06-07
- **作者：** Leon（脑暴协作产出）
- **范围：** 仅"Web OTA 单文件升级"（其他两个候选目标不在本次范围）

## 1. 目标

允许用户通过 Web OTA 面板 **上传一个 `.bin` 文件** 同时完成：
1. 固件（application）分区升级
2. 前端文件（LittleFS）分区升级

把现在"编译 → `pio run -t uploadfs` 烧前端 → `pio run -t upload` 烧固件"的两步流程，合并为开发侧的"编译 → 一个 .bin 产物 → 一条上传命令"。

## 2. 范围与非目标

### 在范围内

- 主机端（PC）Python 脚本：编译后自动合并 `firmware.bin` + `littlefs.bin` 为打包文件
- 设备端（ESP32）解析打包文件、写入两个 OTA 分区
- 保留向后兼容：旧版无包头的 `.bin` 仍能以"单固件"模式升级
- 单元测试（native）与手动端到端验证

### 不在范围内

- 签名/HMAC 验签（仅 CRC32，下一阶段再考虑）
- 自动 OTA / 远程拉取升级（用户始终手动上传）
- 增量 / 差分升级（每次整包重传）
- 量产分区表调整（保持现有 `min_spiffs.csv`）

## 3. 架构总览

```
┌─────────────────────────────────────────────────────────────┐
│  开发者终端: pio run -e esp32cam                            │
└──────────────────────────┬──────────────────────────────────┘
                           ▼
┌─────────────────────────────────────────────────────────────┐
│  PlatformIO 构建流程                                         │
│   1. 编译 C++ → firmware.bin                                │
│   2. 编译 data/ → littlefs.bin                              │
└──────────────────────────┬──────────────────────────────────┘
                           ▼  (post hook 触发)
┌─────────────────────────────────────────────────────────────┐
│  tools/bundle_firmware.py (extra_scripts)                   │
│   • 读 firmware.bin + littlefs.bin                          │
│   • 写自定义包头 (魔数/版本/偏移/长度/CRC32)                │
│   • 输出 firmware_bundled.bin                               │
└──────────────────────────┬──────────────────────────────────┘
                           ▼
┌─────────────────────────────────────────────────────────────┐
│  产物: .pio/build/esp32cam/firmware_bundled.bin             │
│  (可被 pio run -t upload 用 espota 推送到设备)              │
└──────────────────────────┬──────────────────────────────────┘
                           ▼ (设备端)
┌─────────────────────────────────────────────────────────────┐
│  设备 Web OTA 流程:                                          │
│   1. POST /api/ota/update (multipart .bin)                  │
│   2. 设备识别包头: 若魔数匹配 → 进入"分块写入"模式           │
│      • 写固件块到 firmware OTA 分区                          │
│      • 写 littlefs 块到 littlefs 分区 (Update 类扩展)        │
│   3. 校验通过 → 用户点重启 → reboot                         │
└─────────────────────────────────────────────────────────────┘
```

## 4. 包头格式

28 字节定长包头（`#pragma pack(1)` 紧凑布局）：

```c
// lib/bundle_format/bundle_format.h
#define BUNDLE_MAGIC    0xC0DEFACEu   // 识别"这是打包文件"。字段按主机字节序存储；
                                      // 当前打包/解析均在 ESP32 (小端) 与主机 x86 (小端) 上，
                                      // 因此两端按相同方式 memcmp 即可。跨架构时需改为显式大端。
#define BUNDLE_VERSION  1u            // 包格式版本

typedef struct __attribute__((packed)) {
    uint32_t magic;       // = BUNDLE_MAGIC
    uint8_t  version;     // = BUNDLE_VERSION
    uint8_t  reserved[3]; // 对齐/未来扩展
    uint32_t fw_offset;   // 固件块起始偏移 (相对包头, = 28)
    uint32_t fw_size;     // 固件块长度 (字节)
    uint32_t fs_offset;   // littlefs 块起始偏移 (相对包头)
    uint32_t fs_size;     // littlefs 块长度 (字节)
    uint32_t crc32;       // 整包 CRC32 (含包头后所有字节)
} bundle_header_t;        // sizeof = 28
```

### 整包布局

```
偏移 0       :  bundle_header_t (28 字节)
偏移 28      :  firmware.bin 原始字节 (fw_size 字节)
偏移 28+fw   :  littlefs.bin 原始字节 (fs_size 字节)
总大小       :  28 + fw_size + fs_size
```

### CRC32 算法

- 标准 IEEE 802.3 CRC32（zlib/PNG 同款，多项式 0xEDB88320）
- 计算范围：仅 `fw + fs` 两块拼接（**不含 28 字节包头**）
- 因此头里的 `crc32` 字段不影响计算值，填什么都不会让计算结果改变

## 5. 组件分解

| 文件 | 角色 | 依赖 |
|------|------|------|
| `tools/bundle_firmware.py` | 打包脚本（Python），PlatformIO post hook | `mklittlefs` (PlatformIO 自带) |
| `lib/bundle_format/bundle_format.h` | 包头结构体 + 魔数 + CRC32 函数声明 | `<stdint.h>` |
| `lib/bundle_format/bundle_format.cpp` | `bundle_parse()`、`bundle_verify_crc32()` 实现 | 同上 |
| `test/test_bundle_format/` | native 单元测试（Unity） | `bundle_format` |
| `src/web_api.cpp` | 扩展 `handle_api_ota_update` 处理逻辑 | `bundle_format`, `Update`, `LittleFS` |
| `src/config.h` | 新增 `BUNDLE_MAGIC` 常量（`#include "bundle_format.h"` 后即生效） | — |
| `data/panel_ota.htm` | **不动**（前端无需改） | — |
| `platformio.ini` | 新增 `extra_scripts = post:tools/bundle_firmware.py` 到 `[env:esp32cam]` | — |

## 6. 数据流与错误处理

### 主机端（打包脚本）

| 阶段 | 失败处理 |
|------|----------|
| `firmware.bin` 不存在 | 非零退出码 + 错误消息，PIO 构建标 FAILED |
| `littlefs.bin` 不存在 | 同上（注意：需要先触发 `pio run -t buildfs` 或类似机制生成它） |
| 写输出文件失败 | 同上 |
| CRC32 校验（写完再读） | 不匹配 → 删除产物 + 退出码 1 |

**注意：** 当前 PlatformIO 默认不会生成 `littlefs.bin` 中间产物；脚本需要主动调用 `mklittlefs` 重新构建。详见 §7 集成方式。

### 设备端（OTA 处理）

`handle_api_ota_update` 新逻辑（伪代码）：

```cpp
if (upload.status == UPLOAD_FILE_START) {
    g_is_bundle = false;
    g_ota_ok = false;
    g_header_buf_pos = 0;
    g_header_buf.fill(0);
}

// 包头累积阶段
if (g_header_buf_pos < sizeof(bundle_header_t)) {
    int take = min(upload.currentSize, sizeof(bundle_header_t) - g_header_buf_pos);
    memcpy(g_header_buf + g_header_buf_pos, upload.buf, take);
    g_header_buf_pos += take;
    if (g_header_buf_pos == sizeof(bundle_header_t)) {
        bundle_header_t h;
        memcpy(&h, g_header_buf, sizeof(h));
        if (h.magic == BUNDLE_MAGIC && h.version == BUNDLE_VERSION) {
            g_is_bundle = true;
            if (!Update.begin(UPDATE_SIZE_UNKNOWN)) { /* error */ }
        } else {
            g_is_bundle = false;
            if (!Update.begin()) { /* error */ }
            Update.write(g_header_buf, sizeof(bundle_header_t));
        }
    }
    return;
}

// 包头已收齐, 分块写入
if (g_is_bundle) {
    // 当前 chunk 可能横跨 fw/fs 边界
    if (within_firmware_region(g_bytes_written)) {
        Update.write(...fw region...);
    } else {
        // 写入 littlefs 分区
        esp_partition_t* fs_part = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
        esp_partition_write(fs_part, ...);
    }
} else {
    Update.write(upload.buf, upload.currentSize);
}

if (upload.status == UPLOAD_FILE_END) {
    if (g_is_bundle) {
        // 1. 校验 fs 区 CRC32
        // 2. Update.end(true) 提交固件
        // 3. esp_partition_erase_range + esp_partition_write 提交 littlefs
    } else {
        Update.end(true);
    }
    g_ota_ok = true;
}
```

错误码统一格式：`{"ok":false,"error":"<中文消息>"}` 与现有风格一致。

## 7. PlatformIO 集成方式

`platformio.ini` `[env:esp32cam]` 新增：

```ini
extra_scripts = post:tools/bundle_firmware.py
```

`tools/bundle_firmware.py` 行为：
- `Import("env")` 接收 SCons 环境
- 在 `pio run` 主构建完成后（`post:` 阶段）执行
- 调用 `env.Execute("pio run -e esp32cam -t buildfs")` 生成 `littlefs.bin`
- 读取 `firmware.bin` 和 `littlefs.bin`
- 计算 CRC32，拼接包头，输出 `firmware_bundled.bin`
- 打印：`✅ Bundled firmware: <path> (<size> bytes)`

脚本同时支持独立运行（无 `Import` 时走 argparse），便于 CI/release 流程：

```bash
python tools/bundle_firmware.py \
  --firmware .pio/build/esp32cam/firmware.bin \
  --littlefs .pio/build/esp32cam/littlefs.bin \
  --output .pio/build/esp32cam/firmware_bundled.bin
```

## 8. 测试策略

| 测试 | 类型 | 覆盖点 |
|------|------|--------|
| `test_bundle_format_parse_valid` | native | 构造一个 28 字节头，断言字段正确解析 |
| `test_bundle_format_crc32_match` | native | 用真实字节流算 CRC，验证与脚本输出端格式一致 |
| `test_bundle_format_magic_mismatch` | native | 喂入非打包 .bin，断言识别为"非包" |
| `test_bundle_format_size_overflow` | native | 头声明 fs_size 越界 → 拒绝解析 |
| `test_bundle_format_version_unsupported` | native | version=99 → 拒绝 |
| Python 脚本单元测试（`tests/test_bundle_script.py`） | pytest | 模拟两个 .bin 跑脚本，断言产物可被 native C 端解析 |
| 端到端 | 手动 | 编译 → 推送到设备 → 浏览器上传 → 重启后验证前端是新版本 |

native 测试运行命令（与项目其它测试一致）：

```bash
pio test -e native -f test_bundle_format
```

## 9. 关键边界与限制

- **不重做现有 OTA API**：`/api/ota/update` 仍然唯一入口，前端面板不需改
- **保留向后兼容**：旧版单 `.bin`（无包头）依然能用，固件走 `else` 分支
- **包文件大小上限** = `OTA_MAX_FW_SIZE` (1.5MB) + LittleFS 分区大小（由 `min_spiffs.csv` 决定，约为 1MB）
- **不引入新依赖**：CRC32 用 zlib/标准库计算；ESP32 内置 `esp_partition_*` API
- **不修改分区表**：`min_spiffs.csv` 保持不变

## 10. 后续可演进（本次不做）

- 签名（HMAC-SHA256）替代裸 CRC32
- 差分升级（按文件级别）
- 自动 OTA（设备定时检查 GitHub Releases）
- Web 端进度条显示两个区块分别进度
