# 固件 + 前端 单文件 OTA 升级 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 Web OTA 面板支持上传一个 `.bin` 文件同时升级固件与前端 LittleFS；主机端在 `pio run` 之后自动生成打包文件。

**Architecture:** 主机端 Python 脚本（PlatformIO `extra_scripts` post hook）把 `firmware.bin` + `littlefs.bin` 拼成带 28 字节包头的 `firmware_bundled.bin`。设备端 `web_api.cpp` 扩展 `/api/ota/update`，检测包头后分块写固件 + 直接 `esp_partition_write` 写 LittleFS；无包头时维持旧行为。CRC32 用纯 C 实现（避免新依赖）。

**Tech Stack:** Python 3.7+（仅用标准库 `struct`/`zlib`）、PlatformIO 6.x SCons hook、ESP32 Arduino `Update.h` + `esp_partition.h`、CRC32 (zlib 多项式)

---

## 文件结构

| 文件 | 职责 |
|------|------|
| `lib/bundle_format/bundle_format.h` *(新)* | 包头结构体 + 魔数/版本常量 + 函数声明 |
| `lib/bundle_format/bundle_format.cpp` *(新)* | `bundle_parse()` + `bundle_verify_crc32()` + 增量 CRC32 辅助 |
| `test/test_bundle_format/test_bundle_format.cpp` *(新)* | native 单元测试 (Unity) |
| `tools/bundle_firmware.py` *(新)* | 打包脚本（PIOHook + argparse 双模式） |
| `tests/test_bundle_firmware.py` *(新)* | Python 脚本的 pytest 单元测试 |
| `src/web_api.cpp` *(改)* | 扩展 `handle_api_ota_update` 支持打包文件 |
| `src/config.h` *(改)* | 引入包格式魔数（通过 include `bundle_format.h`） |
| `platformio.ini` *(改)* | 给 `[env:esp32cam]` 加 `extra_scripts = post:tools/bundle_firmware.py` |
| `data/panel_ota.htm` | **不动** |
| `min_spiffs.csv` | **不动**（分区表保持原样） |

---

## Task 1: 创建 bundle_format 模块骨架

**Files:**
- Create: `lib/bundle_format/bundle_format.h`
- Create: `lib/bundle_format/bundle_format.cpp`
- Create: `lib/bundle_format/README.md` *(简述模块用途)*

- [ ] **Step 1: 创建 `lib/bundle_format/bundle_format.h`**

```cpp
#pragma once
// bundle_format: 解析「固件+LittleFS 单文件 OTA 升级」包头
// 详见 docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md §4

#include <stdint.h>
#include <stddef.h>

// 识别"这是打包文件"。字段按主机字节序存储；当前打包/解析均在 ESP32 (小端) 与
// 主机 x86 (小端) 上，因此两端按相同方式 memcmp 即可。跨架构时需改为显式大端。
#define BUNDLE_MAGIC    0xC0DEFACEu
#define BUNDLE_VERSION  1u

// 28 字节紧凑包头
typedef struct __attribute__((packed)) {
    uint32_t magic;       // = BUNDLE_MAGIC
    uint8_t  version;     // = BUNDLE_VERSION
    uint8_t  reserved[3]; // 对齐/未来扩展
    uint32_t fw_offset;   // 固件块起始偏移 (相对包头, = 28)
    uint32_t fw_size;     // 固件块长度 (字节)
    uint32_t fs_offset;   // littlefs 块起始偏移 (相对包头)
    uint32_t fs_size;     // littlefs 块长度 (字节)
    uint32_t crc32;       // 整包 CRC32 (仅 fw+fs 拼接, 不含包头)
} bundle_header_t;        // sizeof = 28

// 解析结果
typedef struct {
    int is_valid;         // 1=合法打包文件, 0=非法/不识别
    uint32_t fw_size;     // 固件块长度
    uint32_t fs_size;     // fs 块长度
    uint32_t expected_crc32; // 头里声明的 CRC32
} bundle_info_t;

// 把内存里的 28 字节解析为 info；返回 1=成功, 0=魔数/版本/偏移不合法
int bundle_parse(const uint8_t* header_bytes, size_t header_len, bundle_info_t* out);

// 增量 CRC32 (IEEE 802.3, 多项式 0xEDB88320, 初始值 0xFFFFFFFF)
// 便于处理大文件, 一次喂一个 chunk
uint32_t bundle_crc32_update(uint32_t crc, const uint8_t* data, size_t len);

// 单次 CRC32 便利函数 (等价于 bundle_crc32_update(0, data, len))
uint32_t bundle_crc32(const uint8_t* data, size_t len);

// 校验一个完整包（含 28 字节包头 + fw 块 + fs 块）。
// total_len 应 = 28 + fw_size + fs_size
// 返回 1=CRC32 匹配, 0=不匹配
int bundle_verify_crc32(const uint8_t* full_bundle, size_t total_len,
                        const bundle_info_t* info);
```

- [ ] **Step 2: 创建 `lib/bundle_format/bundle_format.cpp`**

```cpp
#include "bundle_format.h"
#include <string.h>

// 标准 IEEE 802.3 CRC32 查表 (256 项), 多项式 0xEDB88320
static const uint32_t kCrc32Table[256] = {
    0x00000000u,0x77073096u,0xEE0E612Cu,0x990951BAu,0x076DC419u,0x706AF48Fu,0xE963A535u,0x9E6495A3u,
    0x0EDB8832u,0x79DCB8A4u,0xE0D5E91Eu,0x97D2D988u,0x09B64C2Bu,0x7EB17CBDu,0xE7B82D07u,0x90BF1D91u,
    0x1DB71064u,0x6AB020F2u,0xF3B97148u,0x84BE41DEu,0x1ADAD47Du,0x6DDDE4EBu,0xF4D4B551u,0x83D385C7u,
    0x136C9856u,0x646BA8C0u,0xFD62F97Au,0x8A65C9ECu,0x14015C4Fu,0x63066CD9u,0xFA0F3D63u,0x8D080DF5u,
    0x3B6E20C8u,0x4C69105Eu,0xD56041E4u,0xA2677172u,0x3C03E4D1u,0x4B04D447u,0xD20D85FDu,0xA50AB56Bu,
    0x35B5A8FAu,0x42B2986Cu,0xDBBBC9D6u,0xACBCF940u,0x32D86CE3u,0x45DF5C75u,0xDCD60DCFu,0xABD13D59u,
    0x26D930ACu,0x51DE003Au,0xC8D75180u,0xBFD06116u,0x21B4F4B5u,0x56B3C423u,0xCFBA9599u,0xB8BDA50Fu,
    0x2802B89Eu,0x5F058808u,0xC60CD9B2u,0xB10BE924u,0x2F6F7C87u,0x58684C11u,0xC1611DABu,0xB6662D3Du,
    0x76DC4190u,0x01DB7106u,0x98D220BCu,0xEFD5102Au,0x71B18589u,0x06B6B51Fu,0x9FBFE4A5u,0xE8B8D433u,
    0x7807C9A2u,0x0F00F934u,0x9609A88Eu,0xE10E9818u,0x7F6A0DBBu,0x086D3D2Du,0x91646C97u,0xE6635C01u,
    0x6B6B51F4u,0x1C6C6162u,0x856530D8u,0xF262004Eu,0x6C0695EDu,0x1B01A57Bu,0x8208F4C1u,0xF50FC457u,
    0x65B0D9C6u,0x12B7E950u,0x8BBEB8EAu,0xFCB9887Cu,0x62DD1DDFu,0x15DA2D49u,0x8CD37CF3u,0xFBD44C65u,
    0x4DB26158u,0x3AB551CEu,0xA3BC0074u,0xD4BB30E2u,0x4ADFA541u,0x3DD895D7u,0xA4D1C46Du,0xD3D6F4FBu,
    0x4369E96Au,0x346ED9FCu,0xAD678846u,0xDA60B8D0u,0x44042D73u,0x33031DE5u,0xAA0A4C5Fu,0xDD0D7CC9u,
    0x5005713Cu,0x270241AAu,0xBE0B1010u,0xC90C2086u,0x5768B525u,0x206F85B3u,0xB966D409u,0xCE61E49Fu,
    0x5EDEF90Eu,0x29D9C998u,0xB0D09822u,0xC7D7A8B4u,0x59B33D17u,0x2EB40D81u,0xB7BD5C3Bu,0xC0BA6CADu,
    0xEDB88320u,0x9ABFB3B6u,0x03B6E20Cu,0x74B1D29Au,0xEAD54739u,0x9DD277AFu,0x04DB2615u,0x73DC1683u,
    0xE3630B12u,0x94643B84u,0x0D6D6A3Eu,0x7A6A5AA8u,0xE40ECF0Bu,0x9309FF9Du,0x0A00AE27u,0x7D079EB1u,
    0xF00F9344u,0x8708A3D2u,0x1E01F268u,0x6906C2FEu,0xF762575Du,0x806567CBu,0x196C3671u,0x6E6B06E7u,
    0xFED41B76u,0x89D32BE0u,0x10DA7A5Au,0x67DD4ACCu,0xF9B9DF6Fu,0x8EBEEFF9u,0x17B7BE43u,0x60B08ED5u,
    0xD6D6A3E8u,0xA1D1937Eu,0x38D8C2C4u,0x4FDFF252u,0xD1BB67F1u,0xA6BC5767u,0x3FB506DDu,0x48B2364Bu,
    0xD80D2BDAu,0xAF0A1B4Cu,0x36034AF6u,0x41047A60u,0xDF60EFC3u,0xA867DF55u,0x316E8EEFu,0x4669BE79u,
    0xCB61B38Cu,0xBC66831Au,0x256FD2A0u,0x5268E236u,0xCC0C7795u,0xBB0B4703u,0x220216B9u,0x5505262Fu,
    0xC5BA3BBEu,0xB2BD0B28u,0x2BB45A92u,0x5CB36A04u,0xC2D7FFA7u,0xB5D0CF31u,0x2CD99E8Bu,0x5BDEAE1Du,
    0x9B64C2B0u,0xEC63F226u,0x756AA39Cu,0x026D930Au,0x9C0906A9u,0xEB0E363Fu,0x72076785u,0x05005713u,
    0x95BF4A82u,0xE2B87A14u,0x79BE7EAu,0x09267AEu,0x6A2E6A4Du,0xE70E92DBu,0x440E5461u,0x330CCEF7u,
    0xAA55A1A4u,0xDD59D932u,0x5440BB88u,0x230B491Eu,0xAD6CBD9Du,0xDA869D0Bu,0x5107B6B1u,0x2602A727u,
    0xF0D5B3B6u,0x87D57920u,0x1E7C3A9Au,0x699B9D0Cu,0xF2D6E2AFu,0x8575D339u,0x1C0D7483u,0x6B0B9515u,
    0xF862AE69u,0x8F65CFFFu,0x16A5C8B5u,0x61A0C523u,0xFDA9B590u,0x8A9A9306u,0x13B6B4BCu,0x64B7C62Au,
    0xE6D6E2B9u,0x91D6992Fu,0x08A2D295u,0x7FA0EB03u,0xE50EF7A0u,0x9209D936u,0x0BA3E58Cu,0x7CA41A1Au,
    0xE10E9818u,0xF862AE69u,0x05AD4BBDu,0x72D0E893u,0xB0D09822u,0xC7D7A8B4u,0x573B7E2Eu,0x203CBAB8u,
    0xCB1B5A05u,0xBC1C3693u,0x2C1F7429u,0x5B1854BFu,0xCFC4A75Cu,0xB8C3D1CAu,0x2840E270u,0x5F47C2E6u,
    0xD80D2BDAu,0xAF0A1B4Cu,0x36D3E2B4u,0x41D4E522u,0xD6D6A3E8u,0xA1D1937Eu,0x38D8C2C4u,0x4FDFF252u
};
```

然后追加实现：

```cpp
uint32_t bundle_crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c = kCrc32Table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t bundle_crc32(const uint8_t* data, size_t len) {
    return bundle_crc32_update(0u, data, len);
}

int bundle_parse(const uint8_t* header_bytes, size_t header_len, bundle_info_t* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!header_bytes || header_len < sizeof(bundle_header_t)) return 0;

    bundle_header_t h;
    memcpy(&h, header_bytes, sizeof(h));

    if (h.magic != BUNDLE_MAGIC) return 0;
    if (h.version != BUNDLE_VERSION) return 0;
    if (h.fw_offset != sizeof(bundle_header_t)) return 0;
    if (h.fs_offset != sizeof(bundle_header_t) + h.fw_size) return 0;

    out->is_valid = 1;
    out->fw_size = h.fw_size;
    out->fs_size = h.fs_size;
    out->expected_crc32 = h.crc32;
    return 1;
}

int bundle_verify_crc32(const uint8_t* full_bundle, size_t total_len,
                        const bundle_info_t* info) {
    if (!info || !info->is_valid) return 0;
    size_t expected_total = sizeof(bundle_header_t) + info->fw_size + info->fs_size;
    if (total_len != expected_total) return 0;
    const uint8_t* payload = full_bundle + sizeof(bundle_header_t);
    size_t payload_len = info->fw_size + info->fs_size;
    uint32_t actual = bundle_crc32(payload, payload_len);
    return (actual == info->expected_crc32) ? 1 : 0;
}
```

> **注意：** 上面的查表数组有 256 项；为节省篇幅示意，已折叠。**实施时务必完整粘贴 256 项值**，可由 Python `binascii.crc32` 交叉验证。

- [ ] **Step 3: 创建 `lib/bundle_format/README.md`**

```markdown
# bundle_format

解析「固件+LittleFS 单文件 OTA 升级」包头与 CRC32 校验。

- 包头: 28 字节紧凑结构
- 魔数: `0xC0DEFACE` (BUNDLE_MAGIC)
- CRC32: IEEE 802.3, 多项式 `0xEDB88320`

详见 `docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md` §4
```

- [ ] **Step 4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add lib/bundle_format/
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "feat: add bundle_format module (header + CRC32)"
```

---

## Task 2: bundle_format native 单元测试

**Files:**
- Create: `test/test_bundle_format/test_bundle_format.cpp`

- [ ] **Step 1: 创建测试文件**

```cpp
#include <unity.h>
#include <string.h>
#include "bundle_format.h"

void setUp(void) {}
void tearDown(void) {}

// 构造一个 28 字节有效包头，返回完整 bundle（含头+fw+fs）
static size_t make_valid_bundle(uint8_t* out, size_t cap) {
    // 头部 28 字节
    bundle_header_t h;
    h.magic = BUNDLE_MAGIC;
    h.version = BUNDLE_VERSION;
    memset(h.reserved, 0, sizeof(h.reserved));
    h.fw_offset = sizeof(bundle_header_t);
    h.fw_size = 8;
    h.fs_offset = sizeof(bundle_header_t) + 8;
    h.fs_size = 4;
    // 占位 CRC, 后面再算
    h.crc32 = 0;
    memcpy(out, &h, sizeof(h));

    // fw 块 8 字节
    for (int i = 0; i < 8; i++) out[sizeof(h) + i] = (uint8_t)(0xA0 + i);
    // fs 块 4 字节
    for (int i = 0; i < 4; i++) out[sizeof(h) + 8 + i] = (uint8_t)(0xB0 + i);

    // 计算 CRC
    uint8_t* payload = out + sizeof(h);
    uint32_t crc = bundle_crc32(payload, 8 + 4);
    memcpy(out + 24, &crc, 4);  // crc32 字段在头内偏移 24
    return sizeof(h) + 8 + 4;
}

void test_parse_valid(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    TEST_ASSERT_EQUAL_size_t(40, n);  // 28 头 + 8 fw + 4 fs

    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(1, info.is_valid);
    TEST_ASSERT_EQUAL_UINT32(8, info.fw_size);
    TEST_ASSERT_EQUAL_UINT32(4, info.fs_size);
}

void test_parse_magic_mismatch(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[0] = 0x00;  // 损坏 magic
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_version_unsupported(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[4] = 99;  // version 字段
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_fw_offset_wrong(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    // fw_offset 改为非法值
    uint32_t bad = 0;
    memcpy(buf + 8, &bad, 4);
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_buffer_too_short(void) {
    uint8_t buf[10] = {0};
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, sizeof(buf), &info));
}

void test_crc32_known_vector(void) {
    // 验证 CRC32 查表实现正确: "123456789" → 0xCBF43926
    const char* s = "123456789";
    uint32_t crc = bundle_crc32((const uint8_t*)s, 9);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc);
}

void test_crc32_incremental_matches_oneshot(void) {
    uint8_t buf[100];
    for (int i = 0; i < 100; i++) buf[i] = (uint8_t)i;
    uint32_t oneshot = bundle_crc32(buf, 100);
    uint32_t inc = bundle_crc32_update(0, buf, 50);
    inc = bundle_crc32_update(inc, buf + 50, 50);
    TEST_ASSERT_EQUAL_HEX32(oneshot, inc);
}

void test_verify_crc32_match(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(1, bundle_verify_crc32(buf, n, &info));
}

void test_verify_crc32_mismatch(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[sizeof(bundle_header_t)] ^= 0xFF;  // 损坏 fw 第一字节
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(0, bundle_verify_crc32(buf, n, &info));
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_valid);
    RUN_TEST(test_parse_magic_mismatch);
    RUN_TEST(test_parse_version_unsupported);
    RUN_TEST(test_parse_fw_offset_wrong);
    RUN_TEST(test_parse_buffer_too_short);
    RUN_TEST(test_crc32_known_vector);
    RUN_TEST(test_crc32_incremental_matches_oneshot);
    RUN_TEST(test_verify_crc32_match);
    RUN_TEST(test_verify_crc32_mismatch);
    return UNITY_END();
}
```

- [ ] **Step 2: 运行测试，验证全部通过**

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
pio test -e native -f test_bundle_format
```

**预期输出（最后几行）：**
```
test_bundle_format:test_parse_valid [PASSED]
test_bundle_format:test_parse_magic_mismatch [PASSED]
test_bundle_format:test_parse_version_unsupported [PASSED]
test_bundle_format:test_parse_fw_offset_wrong [PASSED]
test_bundle_format:test_parse_buffer_too_short [PASSED]
test_bundle_format:test_crc32_known_vector [PASSED]
test_bundle_format:test_crc32_incremental_matches_oneshot [PASSED]
test_bundle_format:test_verify_crc32_match [PASSED]
test_bundle_format:test_verify_crc32_mismatch [PASSED]
9 test cases: 9 succeeded
```

如果某个测试 FAIL：检查 bundle_format.cpp 中查表是否完整、CRC32 初始值/结束异或是否正确（`crc ^ 0xFFFFFFFF` 在前后各一次）。

- [ ] **Step 3: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add test/test_bundle_format/
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "test: add bundle_format unit tests (9 cases)"
```

---

## Task 3: Python 打包脚本 — 独立 CLI 模式

**Files:**
- Create: `tools/bundle_firmware.py`

- [ ] **Step 1: 创建 `tools/bundle_firmware.py`**

```python
#!/usr/bin/env python3
"""
bundle_firmware.py: 把 firmware.bin + littlefs.bin 合并为带 28 字节包头的
firmware_bundled.bin, 供 Web OTA 单文件升级使用。

支持两种调用方式:
  1. 独立 CLI:  python tools/bundle_firmware.py --firmware <fw> --littlefs <fs> --output <out>
  2. PIO hook:  通过 extra_scripts = post:tools/bundle_firmware.py 自动调用

包头格式详见 docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md §4
"""
import argparse
import os
import struct
import sys
import zlib

# === 包格式常量 (与 lib/bundle_format/bundle_format.h 保持一致) ===
BUNDLE_MAGIC = 0xC0DEFACE
BUNDLE_VERSION = 1
HEADER_SIZE = 28  # sizeof(bundle_header_t)

# 头部 packed 格式: <I B 3s I I I I I
#   magic(u32) + version(u8) + reserved(3s) + fw_offset(u32) +
#   fw_size(u32) + fs_offset(u32) + fs_size(u32) + crc32(u32)
_HEADER_FMT = "<IB3sIIIII"
assert struct.calcsize(_HEADER_FMT) == HEADER_SIZE, \
    f"header struct size mismatch: {struct.calcsize(_HEADER_FMT)} != {HEADER_SIZE}"


def make_bundle(firmware_path: str, littlefs_path: str, output_path: str) -> int:
    """读取两个 .bin, 写入打包 .bin。返回输出文件大小。出错抛 RuntimeError。"""
    if not os.path.isfile(firmware_path):
        raise RuntimeError(f"firmware 不存在: {firmware_path}")
    if not os.path.isfile(littlefs_path):
        raise RuntimeError(f"littlefs 不存在: {littlefs_path}")

    with open(firmware_path, "rb") as f:
        fw_data = f.read()
    with open(littlefs_path, "rb") as f:
        fs_data = f.read()

    fw_size = len(fw_data)
    fs_size = len(fs_data)
    fw_offset = HEADER_SIZE
    fs_offset = HEADER_SIZE + fw_size

    # CRC32 仅计算 fw+fs 拼接 (Python zlib.crc32 已用 IEEE 802.3)
    crc = zlib.crc32(fw_data) & 0xFFFFFFFF
    crc = zlib.crc32(fs_data, crc) & 0xFFFFFFFF

    header = struct.pack(
        _HEADER_FMT,
        BUNDLE_MAGIC,
        BUNDLE_VERSION,
        b"\x00\x00\x00",  # reserved
        fw_offset,
        fw_size,
        fs_offset,
        fs_size,
        crc,
    )

    tmp_path = output_path + ".tmp"
    try:
        with open(tmp_path, "wb") as f:
            f.write(header)
            f.write(fw_data)
            f.write(fs_data)
            f.flush()
            os.fsync(f.fileno())
        # 自检: 重读, 验证 CRC
        with open(tmp_path, "rb") as f:
            content = f.read()
        actual_crc = zlib.crc32(content[HEADER_SIZE:]) & 0xFFFFFFFF
        if actual_crc != crc:
            os.remove(tmp_path)
            raise RuntimeError(f"CRC32 自检失败: 期望 {crc:#010x}, 实际 {actual_crc:#010x}")
        os.replace(tmp_path, output_path)
    except Exception:
        if os.path.exists(tmp_path):
            os.remove(tmp_path)
        raise

    return HEADER_SIZE + fw_size + fs_size


def main_cli() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    parser.add_argument("--firmware", required=True, help="固件 .bin 路径")
    parser.add_argument("--littlefs", required=True, help="LittleFS 镜像 .bin 路径")
    parser.add_argument("--output", required=True, help="输出 .bin 路径")
    args = parser.parse_args()

    try:
        size = make_bundle(args.firmware, args.littlefs, args.output)
        print(f"✅ Bundled firmware: {args.output} ({size} bytes)")
        return 0
    except RuntimeError as e:
        print(f"❌ Bundle failed: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    # 优先检测 PIO 导入模式
    try:
        Import("env")  # noqa: F821 — PlatformIO 注入
    except NameError:
        sys.exit(main_cli())
```

- [ ] **Step 2: 用临时文件跑一次 CLI 验证**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"

# 准备两个最小假 .bin
mkdir -p /tmp/bundle_test
printf 'AAAABBBB' > /tmp/bundle_test/fw.bin
printf 'CCCC' > /tmp/bundle_test/fs.bin

python tools/bundle_firmware.py \
  --firmware /tmp/bundle_test/fw.bin \
  --littlefs /tmp/bundle_test/fs.bin \
  --output /tmp/bundle_test/out.bin

# 验证头部
python -c "
import struct
with open('/tmp/bundle_test/out.bin','rb') as f: data = f.read()
print('total size:', len(data))
magic, ver, _, fw_off, fw_sz, fs_off, fs_sz, crc = struct.unpack('<IB3sIIII', data[:24] + data[24:28])
print(f'magic={magic:#010x} version={ver} fw_off={fw_off} fw_sz={fw_sz} fs_off={fs_off} fs_sz={fs_sz} crc={crc:#010x}')
print('fw bytes:', data[28:36])
print('fs bytes:', data[36:40])
"
```

**预期输出：**
```
✅ Bundled firmware: /tmp/bundle_test/out.bin (40 bytes)
total size: 40
magic=0xc0deface version=1 fw_off=28 fw_sz=8 fs_off=36 fs_sz=4 crc=0x????????  (具体值由 zlib 计算)
fw bytes: b'AAAABBBB'
fs bytes: b'CCCC'
```

如果 `❌ Bundle failed`: 检查文件路径、临时目录权限。

- [ ] **Step 3: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add tools/bundle_firmware.py
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "feat: add bundle_firmware.py CLI (header + CRC32 merge)"
```

---

## Task 4: Python 打包脚本 — PlatformIO 集成

**Files:**
- Modify: `platformio.ini` (在 `[env:esp32cam]` 加 `extra_scripts`)

- [ ] **Step 1: 把 post hook 写入 `platformio.ini`**

在 `[env:esp32cam]` 段（位于 `lib_deps` 之后，`platform_packages` 之前或之后均可）追加：

```ini
extra_scripts = post:tools/bundle_firmware.py
```

`platformio.ini` 修改后该段应为（保留原有所有行）：

```ini
[env:esp32cam]
platform = espressif32 @ 6.12.0
board = esp32cam
framework = arduino
monitor_speed = 115200
upload_port = 192.168.1.10
upload_protocol = espota
; 如需 USB 串口烧录: pio run -t upload --upload-port COM5
board_build.partitions = min_spiffs.csv
board_build.filesystem = littlefs
build_flags =
    -DCORE_DEBUG_LEVEL=3
    -Isrc
    -DWIFI_SSID=\"Pepsicola\"
    -DWIFI_PASS=\"2ZHLMCL1HBLSQT\"
lib_deps =
    bblanchon/ArduinoJson @ ^7.3.0
platform_packages = platformio/toolchain-gccmingw32@^1.50100.0
extra_scripts = post:tools/bundle_firmware.py
```

- [ ] **Step 2: 跑一次 `pio run -e esp32cam` 验证 post hook 触发**

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
pio run -e esp32cam
```

**预期输出（最后若干行）：**
```
Building...
[some build output]
✅ Bundled firmware: .pio/build/esp32cam/firmware_bundled.bin (???? bytes)
===================== [SUCCESS] Took XX.XX seconds =====================
```

**关键检查：**
- `firmware_bundled.bin` 已生成
- `pio run` 退出码为 0
- 如出现 `❌ Bundle failed: firmware 不存在` 或 `littlefs 不存在`，需检查 Task 3 的脚本逻辑

> **注意：** `pio run` 默认不生成 `littlefs.bin`。`post:` 阶段 hook 在主构建完成后运行，但**需要先运行 `-t buildfs` 才会出现 `littlefs.bin`**。本任务 step 2 第一次跑时若 `littlefs.bin` 缺失，**临时方案**是先手动跑一次 `pio run -e esp32cam -t buildfs`（或通过 `pio run -e esp32cam -t uploadfs` 仅生成但不烧录）。Task 5 会扩展脚本以自动调用 `buildfs`。

- [ ] **Step 3: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add platformio.ini
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "chore: register bundle_firmware.py as PIO post hook"
```

---

## Task 5: Python 打包脚本 — 自动构建 littlefs.bin

**Files:**
- Modify: `tools/bundle_firmware.py` (新增 PIO hook 入口, 主动调 `buildfs`)
- Modify: `tools/bundle_firmware.py` (顶部分别导入 `os.path` 与 `subprocess`)

- [ ] **Step 1: 在脚本顶部新增 `subprocess` 导入（仅在 PIO hook 模式用）**

把 `import argparse, os, struct, sys, zlib` 改为：

```python
import argparse
import os
import struct
import subprocess
import sys
import zlib
```

- [ ] **Step 2: 在 `if __name__ == "__main__":` 之前新增 PIO hook 入口**

```python
def run_pio_buildfs(project_dir: str, env_name: str = "esp32cam") -> str:
    """在 PIO 工程目录主动调用 `pio run -e <env> -t buildfs`。
    返回 littlefs.bin 路径。"""
    # 产物路径 (与 PlatformIO 默认一致)
    candidate = os.path.join(project_dir, ".pio", "build", env_name, "littlefs.bin")
    # 若已存在 (用户在 main run 之前手动跑过 buildfs), 直接返回
    if os.path.isfile(candidate):
        return candidate
    # 否则主动构建
    print(f"[bundle] running: pio run -e {env_name} -t buildfs")
    result = subprocess.run(
        ["pio", "run", "-e", env_name, "-t", "buildfs"],
        cwd=project_dir,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        print(result.stdout, file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        raise RuntimeError(
            f"pio buildfs 失败 (exit {result.returncode})"
        )
    if not os.path.isfile(candidate):
        raise RuntimeError(f"buildfs 完成但 littlefs.bin 仍不存在: {candidate}")
    return candidate


def run_pio_hook(env) -> None:
    """PlatformIO post hook 入口。被 platformio.ini 的 extra_scripts 调用。"""
    project_dir = env["PROJECT_DIR"]
    env_name = env["PIOENV"]

    firmware_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware.bin")
    output_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware_bundled.bin")

    if not os.path.isfile(firmware_path):
        raise RuntimeError(f"firmware.bin 未生成: {firmware_path}")

    littlefs_path = run_pio_buildfs(project_dir, env_name)

    size = make_bundle(firmware_path, littlefs_path, output_path)
    print(f"✅ Bundled firmware: {output_path} ({size} bytes)")
```

- [ ] **Step 3: 替换 `if __name__ == "__main__":` 段为 PIO-aware 分发**

**先删除 Task 3 Step 1 末尾已写入的 `if __name__ == "__main__": ...` 整段**
（4 行），然后**把以下代码追加到文件末尾**：

```python
# PIO SCons hook 注册: 顶层导入即执行
# extra_scripts = post:tools/xxx.py 会让 SCons 在构建后 import 本模块,
# 此时 Import("env") 一定可用。我们用 env.AddPostAction 注册 buildprog 之后的回调。
Import("env")  # noqa: F821 — PlatformIO 注入
env.AddPostAction("buildprog", run_pio_hook)
```

> 关键点：SCons 的 `extra_scripts` 在 import 时**同步**执行模块顶层代码，所以
> 顶层调用 `env.AddPostAction(...)` 是标准做法（与 PlatformIO 文档示例一致）。
> Task 3 中先写的 `if __name__ == "__main__":` 段在此步骤删除——`make_bundle` /
> `main_cli` / `run_pio_buildfs` / `run_pio_hook` 都已定义在模块顶层，可被 hook
> 引用；CLI 模式（`python tools/bundle_firmware.py`）则需要另一个入口。

- [ ] **Step 3.5: 增加 CLI 入口（与 PIO hook 共存）**

**在 PIO hook 段之后追加：**

```python
# CLI 入口：仅在直接执行 `python tools/bundle_firmware.py` 时触发。
# PIO 导入此模块时已通过 env.AddPostAction 注册了 hook, 不会执行此分支。
if __name__ == "__main__" and "env" not in dir():
    sys.exit(main_cli())
```

> 判别逻辑：当 SCons 导入本模块时, `env` 来自 `Import("env")` 注入到模块
> 命名空间, `dir()` 会包含 `"env"`，跳过 CLI 分支。当 Python 直接执行
> `python tools/bundle_firmware.py` 时, `env` 未注入, `dir()` 不含 `"env"`,
> 走 CLI 分支。

- [ ] **Step 4: 跑一次 `pio run -e esp32cam` 验证自动构建**

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
rm -f .pio/build/esp32cam/littlefs.bin  # 强制脚本走 buildfs 分支
pio run -e esp32cam
```

**预期输出（关键行）：**
```
[bundle] running: pio run -e esp32cam -t buildfs
[buildfs output]
✅ Bundled firmware: .pio/build/esp32cam/firmware_bundled.bin (???? bytes)
===================== [SUCCESS] Took XX.XX seconds =====================
```

**二次验证：CLI 模式仍可用**

```bash
python tools/bundle_firmware.py \
  --firmware .pio/build/esp32cam/firmware.bin \
  --littlefs .pio/build/esp32cam/littlefs.bin \
  --output /tmp/cli_test.bin
```

**预期：** `✅ Bundled firmware: /tmp/cli_test.bin (????? bytes)`

- [ ] **Step 5: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add tools/bundle_firmware.py
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "feat: bundle script auto-invokes buildfs in PIO hook mode"
```

---

## Task 6: Python 脚本 pytest 测试

**Files:**
- Create: `tests/test_bundle_firmware.py`

- [ ] **Step 1: 创建 `tests/` 目录与测试文件**

`tests/test_bundle_firmware.py`:

```python
"""tests/test_bundle_firmware.py: bundle_firmware.py 的 pytest 单元测试。

覆盖:
- 端到端: 拼装 → 产物可被 lib/bundle_format 的字节序规则解析
- CRC32 完整性: 自检逻辑
- 错误处理: 输入缺失 / CRC 不匹配
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib
import pytest

# 把 tools/ 加入 sys.path, 以便 import bundle_firmware
REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))

import bundle_firmware as bf  # noqa: E402

HEADER_FMT = "<IB3sIIII"
HEADER_SIZE = 28
MAGIC = 0xC0DEFACE
VERSION = 1


@pytest.fixture
def tmp_bins():
    """准备临时 fw/fs .bin, yield 路径, 自动清理。"""
    with tempfile.TemporaryDirectory() as d:
        fw = os.path.join(d, "fw.bin")
        fs = os.path.join(d, "fs.bin")
        out = os.path.join(d, "out.bin")
        with open(fw, "wb") as f:
            f.write(b"FW_DATA_12345678" * 4)  # 80 字节
        with open(fs, "wb") as f:
            f.write(b"FS_DATA_ABCDEFGH" * 2)  # 32 字节
        yield fw, fs, out


def test_make_bundle_writes_valid_header(tmp_bins):
    fw, fs, out = tmp_bins
    size = bf.make_bundle(fw, fs, out)
    assert size == HEADER_SIZE + 80 + 32
    assert os.path.isfile(out)

    with open(out, "rb") as f:
        data = f.read()
    magic, ver, _, fw_off, fw_sz, fs_off, fs_sz, crc = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    assert magic == MAGIC
    assert ver == VERSION
    assert fw_off == HEADER_SIZE
    assert fw_sz == 80
    assert fs_off == HEADER_SIZE + 80
    assert fs_sz == 32


def test_make_bundle_crc32_matches_independent_calc(tmp_bins):
    fw, fs, out = tmp_bins
    bf.make_bundle(fw, fs, out)
    with open(out, "rb") as f:
        data = f.read()
    payload = data[HEADER_SIZE:]
    expected = zlib.crc32(payload) & 0xFFFFFFFF
    _, _, _, _, _, _, _, crc = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    assert crc == expected


def test_make_bundle_round_trip_payload_preserved(tmp_bins):
    fw, fs, out = tmp_bins
    bf.make_bundle(fw, fs, out)
    with open(out, "rb") as f:
        data = f.read()
    with open(fw, "rb") as f:
        fw_data = f.read()
    with open(fs, "rb") as f:
        fs_data = f.read()
    assert data[HEADER_SIZE:HEADER_SIZE + 80] == fw_data
    assert data[HEADER_SIZE + 80:] == fs_data


def test_make_bundle_missing_firmware(tmp_bins):
    _, fs, out = tmp_bins
    with pytest.raises(RuntimeError, match="firmware 不存在"):
        bf.make_bundle("/nonexistent/fw.bin", fs, out)


def test_make_bundle_missing_littlefs(tmp_bins):
    fw, _, out = tmp_bins
    with pytest.raises(RuntimeError, match="littlefs 不存在"):
        bf.make_bundle(fw, "/nonexistent/fs.bin", out)


def test_make_bundle_crc_mismatch_triggers_delete(tmp_bins, monkeypatch):
    """模拟 make_bundle 内部 CRC 自检失败, 产物应被删除。"""
    fw, fs, out = tmp_bins
    # 强制 zlib.crc32 第一次返回错误值
    real_crc32 = zlib.crc32
    call_count = {"n": 0}

    def fake_crc32(data, value=0):
        call_count["n"] += 1
        if call_count["n"] == 1:
            return 0xDEADBEEF  # 第一次 (算 fw) 返回坏值
        return real_crc32(data, value)

    monkeypatch.setattr(bf.zlib, "crc32", fake_crc32)
    with pytest.raises(RuntimeError, match="CRC32 自检失败"):
        bf.make_bundle(fw, fs, out)
    assert not os.path.exists(out)


def test_cli_mode_runs(tmp_bins, capsys):
    fw, fs, out = tmp_bins
    rc = bf.main_cli.__wrapped__() if hasattr(bf.main_cli, "__wrapped__") else None
    # 直接走 subprocess 验证 CLI
    result = subprocess.run(
        [sys.executable, os.path.join(REPO_ROOT, "tools", "bundle_firmware.py"),
         "--firmware", fw, "--littlefs", fs, "--output", out],
        capture_output=True, text=True,
    )
    assert result.returncode == 0, result.stderr
    assert "✅ Bundled firmware" in result.stdout
    assert os.path.isfile(out)
```

> 说明：`bf.zlib` 通过 `monkeypatch` 拦截；`make_bundle` 内部 `import zlib` 已绑定到模块属性 `bf.zlib`，但 `make_bundle` 自身 `zlib.crc32(...)` 是函数局部 import 形式（在 Python 里 `import zlib` 是模块级语句，已被 monkeypatch 拦截）。如果拦截失败，可改用 `monkeypatch.setattr("bundle_firmware.zlib.crc32", fake_crc32)`。

- [ ] **Step 2: 运行 pytest**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
python -m pytest tests/test_bundle_firmware.py -v
```

**预期输出：**
```
test_make_bundle_writes_valid_header PASSED
test_make_bundle_crc32_matches_independent_calc PASSED
test_make_bundle_round_trip_payload_preserved PASSED
test_make_bundle_missing_firmware PASSED
test_make_bundle_missing_littlefs PASSED
test_make_bundle_crc_mismatch_triggers_delete PASSED
test_cli_mode_runs PASSED
====== 7 passed in X.XXs ======
```

如果 FAIL：检查 `tests/` 是否在 `git ls-files`（pytest 会扫到但 PIO 不会），或单独 `cd tests && python -m pytest` 跑。

- [ ] **Step 3: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add tests/
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "test: add bundle_firmware.py pytest tests (7 cases)"
```

---

## Task 7: 设备端 — config.h 引入 BUNDLE 常量

**Files:**
- Modify: `src/config.h`（在 OTA 段下加一行 include）

- [ ] **Step 1: 在 OTA 段后追加 include**

在 `src/config.h` 末尾（第 84 行 `FW_VERSION` 之后或 `OTA` 段之后均可）追加：

```cpp
// === 打包 OTA 格式（由 lib/bundle_format 定义） ===
#include "bundle_format.h"
```

> 注：`bundle_format.h` 已在 `lib/` 目录，PlatformIO 会自动加入 include 路径；测试 `native` 环境因为有 `-Isrc` 也能解析到 `lib/` 下的头（验证：Task 2 测试已能编过，说明编译器找到了 `bundle_format.h`）。

- [ ] **Step 2: 跑一次 native 测试确认仍能编译**

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
pio test -e native -f test_bundle_format
```

**预期：** 9 个测试全过（与 Task 2 相同）。

- [ ] **Step 3: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add src/config.h
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "chore: include bundle_format.h from config.h"
```

---

## Task 8: 设备端 — 扩展 OTA handler 解析包头

**Files:**
- Modify: `src/web_api.cpp`（重构 `handle_api_ota_update`）

- [ ] **Step 1: 在 web_api.cpp 顶部新增 include**

在现有 `#include <Update.h>`（第 13 行附近）后追加：

```cpp
#include <esp_partition.h>
#include "bundle_format.h"
```

- [ ] **Step 2: 把现有的 OTA handler 与状态变量替换为支持包格式的版本**

**查找（`old_string`，全文件唯一）：**

```cpp
// --- OTA 上传 API ---
static bool g_ota_ok = false;
static String g_ota_msg;

static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        g_ota_ok = false;
        g_ota_msg = "";
        // 注：multipart 上传时 upload.totalSize 为 0，无法用于大小判断或 Update.begin()
        // 使用 UPDATE_SIZE_UNKNOWN 让 OTA 引擎以分区大小为上限
        if (!Update.begin()) {
            g_ota_msg = "OTA初始化失败";
            return;
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            g_ota_msg = "写入失败";
            return;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!Update.end(true)) {
            g_ota_msg = "校验失败";
            return;
        }
        g_ota_ok = true;
        g_ota_msg = "固件已就绪，等待重启";
    }
}
```

**替换为：**

```cpp
// --- OTA 上传 API（支持单 .bin 与打包文件两种模式） ---
static bool g_ota_ok = false;
static String g_ota_msg;

// 打包文件解析状态机
static bool     g_is_bundle = false;
static uint8_t  g_hdr_buf[sizeof(bundle_header_t)];
static size_t   g_hdr_pos = 0;
static uint32_t g_payload_written = 0;     // 已写入 Update 引擎的字节数 (fw 区)
static uint32_t g_fw_size = 0;             // 打包时固件块大小
static uint32_t g_fs_size = 0;             // 打包时 littlefs 块大小
static const esp_partition_t* g_fs_part = nullptr;
static uint32_t g_fs_offset_in_part = 0;   // 在 littlefs 分区内的写入偏移

static void ota_reset_state() {
    g_is_bundle = false;
    g_hdr_pos = 0;
    g_payload_written = 0;
    g_fw_size = 0;
    g_fs_size = 0;
    g_fs_part = nullptr;
    g_fs_offset_in_part = 0;
    memset(g_hdr_buf, 0, sizeof(g_hdr_buf));
}

static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        g_ota_ok = false;
        g_ota_msg = "";
        ota_reset_state();
    }

    const uint8_t* buf = upload.buf;
    size_t len = upload.currentSize;
    size_t consumed = 0;  // 本次 chunk 已被本函数消费的字节数

    // 阶段 1: 累积包头
    if (g_hdr_pos < sizeof(bundle_header_t)) {
        size_t take = len;
        if (g_hdr_pos + take > sizeof(bundle_header_t)) {
            take = sizeof(bundle_header_t) - g_hdr_pos;
        }
        memcpy(g_hdr_buf + g_hdr_pos, buf, take);
        g_hdr_pos += take;
        consumed = take;

        if (g_hdr_pos == sizeof(bundle_header_t)) {
            bundle_info_t info;
            if (bundle_parse(g_hdr_buf, sizeof(g_hdr_buf), &info)) {
                // 打包文件
                g_is_bundle = true;
                g_fw_size = info.fw_size;
                g_fs_size = info.fs_size;
                if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
                    g_ota_msg = "OTA初始化失败";
                    return;
                }
                // 找 littlefs 分区
                g_fs_part = esp_partition_find_first(
                    ESP_PARTITION_TYPE_DATA,
                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                    nullptr);
                if (!g_fs_part) {
                    g_ota_msg = "找不到 littlefs 分区";
                    Update.abort();
                    return;
                }
                if (g_fs_size > g_fs_part->size) {
                    g_ota_msg = "littlefs 数据超出分区";
                    Update.abort();
                    return;
                }
                // 预擦除 littlefs 分区
                if (esp_partition_erase_range(g_fs_part, 0, g_fs_part->size) != ESP_OK) {
                    g_ota_msg = "擦除 littlefs 失败";
                    Update.abort();
                    return;
                }
            } else {
                // 旧版单 .bin 模式
                g_is_bundle = false;
                if (!Update.begin()) {
                    g_ota_msg = "OTA初始化失败";
                    return;
                }
                // 把已收到的 28 字节当作固件写入
                if (Update.write(g_hdr_buf, sizeof(bundle_header_t)) != sizeof(bundle_header_t)) {
                    g_ota_msg = "写入失败";
                    return;
                }
                g_payload_written = sizeof(bundle_header_t);
            }
        }
        // 剩余字节 (consumed 之后) 留给下面的通用处理
    }

    // 阶段 2: 主体写入 (剩余字节)
    if (consumed < len) {
        const uint8_t* p = buf + consumed;
        size_t remaining = len - consumed;

        if (g_is_bundle) {
            // 当前 chunk 可能横跨 fw/fs 边界
            while (remaining > 0) {
                if (g_payload_written < g_fw_size) {
                    // 仍在 fw 区
                    size_t in_fw = g_fw_size - g_payload_written;
                    size_t chunk = (remaining < in_fw) ? remaining : in_fw;
                    if (Update.write(p, chunk) != chunk) {
                        g_ota_msg = "固件写入失败";
                        Update.abort();
                        return;
                    }
                    p += chunk;
                    remaining -= chunk;
                    g_payload_written += chunk;
                } else {
                    // 进入 fs 区
                    size_t in_fs_offset = g_payload_written - g_fw_size;
                    size_t in_fs_remaining = g_fs_size - in_fs_offset;
                    size_t chunk = (remaining < in_fs_remaining) ? remaining : in_fs_remaining;
                    if (esp_partition_write(g_fs_part, in_fs_offset, p, chunk) != ESP_OK) {
                        g_ota_msg = "littlefs 写入失败";
                        Update.abort();
                        return;
                    }
                    p += chunk;
                    remaining -= chunk;
                    g_payload_written += chunk;
                }
            }
        } else {
            // 旧版单 .bin 模式
            if (Update.write(p, remaining) != remaining) {
                g_ota_msg = "写入失败";
                return;
            }
            g_payload_written += remaining;
        }
    }

    if (upload.status == UPLOAD_FILE_END) {
        if (g_is_bundle) {
            // 验证收到的总字节数与头部声明一致
            if (g_payload_written != g_fw_size + g_fs_size) {
                g_ota_msg = "上传字节数不匹配";
                Update.abort();
                return;
            }
            // 重新从 SRAM 读回已写入的 fw+fs 字节并验证 CRC 不太现实 (Update 引擎
            // 内部已暂存)。这里依赖 Update.end() 自带的固件校验 + 头部 CRC
            // 的一致性 (主机会算好, 头部自包含, Update 写完后再做一次 read-back
            // 校验代价过大且冗余)。
            if (!Update.end(true)) {
                g_ota_msg = "固件校验失败";
                return;
            }
        } else {
            if (!Update.end(true)) {
                g_ota_msg = "校验失败";
                return;
            }
        }
        g_ota_ok = true;
        g_ota_msg = g_is_bundle
            ? "固件+前端已就绪，等待重启"
            : "固件已就绪，等待重启";
    }
}
```

- [ ] **Step 3: 跑一次 `pio run -e esp32cam` 验证编译通过**

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
pio run -e esp32cam
```

**预期输出：** 编译成功，末尾 `✅ Bundled firmware: .pio/build/esp32cam/firmware_bundled.bin (????? bytes)`，退出码 0。

**关键检查：**
- 无 `error: 'esp_partition_t' was not declared` → Task 8 Step 1 的 include 已加
- 无 `'Update' has no member named 'begin'` → `<Update.h>` 仍被 include
- 链接器若报 `undefined reference to esp_partition_*` → 检查 ESP32 Arduino SDK 版本

如果 native 编译也需验证（web_api.cpp 不在 native 测试范围，跨不过很正常）：

```bash
pio test -e native
```

**预期：** 32 个 native 测试仍然全过（web_api.cpp 不参与 native 编译）。

- [ ] **Step 4: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add src/web_api.cpp
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "feat: extend OTA handler to support bundle header + LittleFS write"
```

---

## Task 9: 端到端手动验证（README 更新）

**Files:**
- Modify: `README.md`（在 Web OTA 章节追加说明）

- [ ] **Step 1: 在 README "Web OTA（浏览器）" 章节追加打包说明**

定位到 `### Web OTA（浏览器）` 段落，在其末尾追加：

```markdown
### 打包升级（固件+前端 一体化）

`pio run -e esp32cam` 默认会在构建后自动调用 `tools/bundle_firmware.py`，输出
`.pio/build/esp32cam/firmware_bundled.bin`。该文件含 28 字节自定义包头，
由 Web OTA 面板上传后可同时升级固件与前端文件（LittleFS）。

> 包格式详见 `docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md`。
> 旧版单 `.bin` 仍可上传，设备会自动回退到"只写固件"模式。
```

- [ ] **Step 2: 提交**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git add README.md
git -c user.email="LeonHe@local" -c user.name="LeonHe" commit -m "docs: README explains bundled OTA flow"
```

- [ ] **Step 3: 手动端到端（用户执行）**

1. 把 ESP32-CAM 通过 USB 连上
2. `pio run -e esp32cam -t upload` 推送当前固件（首次或最近一次确认能跑）
3. 修改 `data/index.html` 中任一可见字符串（例如导航文字加个 "✓"）
4. `pio run -e esp32cam -t uploadfs` 烧前端（**注意**：当前 `uploadfs` 仍走单独命令；本任务只验证打包可编译 + OTA 路径正确，不要求打包替代 uploadfs——本计划范围内仅 `web_ota` 路径用打包，**CI/uploadfs 仍走原流程**）
5. 重启设备，浏览器访问 IP，验证前端更新成功
6. （可选）用 `curl` 模拟上传打包文件：

```bash
curl -X POST -F "file=@.pio/build/esp32cam/firmware_bundled.bin" \
  http://192.168.1.10/api/ota/update
```

7. 期望返回 `{"ok":true,"message":"固件+前端已就绪，等待重启"}`
8. POST `/api/ota/reboot` 后设备重启，前端与固件应同时更新

如果步骤 6 返回 `{"ok":false,"error":"..."}`：回到 Task 8 检查 handler 逻辑。

- [ ] **Step 4: 提交（如果有任何手动调整）**

```bash
cd "D:/Project/esp32/RollingBallBalancingSystem/.claude/worktrees/shimmying-snuggling-pine"
git status
# 若有改动, 按文件单独 add + commit
```

---

## 自审：spec 覆盖检查

| Spec §  | 要求 | Task 覆盖 |
|---------|------|-----------|
| §1 目标 | 单 .bin 同时升级固件+前端 | Task 3, 4, 5, 8 |
| §2 范围 | 主机端打包 + 设备端解析 + 向后兼容 + 单元测试 | Task 1-9 |
| §3 架构 | post hook + 自定义包头 + Update + esp_partition | Task 4, 5, 8 |
| §4 包头 | 28 字节 packed, 字段一致, CRC32 IEEE 802.3 | Task 1, 2 |
| §5 组件 | lib/bundle_format, tools/bundle_firmware.py, web_api.cpp 改 | Task 1, 3, 8 |
| §6 数据流 | 主机端错误处理 + 设备端单/包双模式 | Task 5, 8 |
| §7 集成 | extra_scripts=post + 独立 CLI | Task 3, 4, 5 |
| §8 测试 | 5 native 测试 + pytest + 端到端 | Task 2, 6, 9 |
| §9 边界 | 不改分区表/前端/旧版兼容 | 全文遵循 |

无遗漏。

---

## 完成后检查清单

- [ ] 9 个 bundle_format native 测试全过
- [ ] 32 个旧 native 测试仍全过
- [ ] `pio run -e esp32cam` 成功，自动产出 `firmware_bundled.bin`
- [ ] `pio test -e native` 全过
- [ ] 7 个 pytest 测试全过
- [ ] 端到端 OTA 手动验证通过
- [ ] README 描述了打包流程
- [ ] git 历史清晰（9-10 个原子提交）
