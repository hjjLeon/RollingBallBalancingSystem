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
