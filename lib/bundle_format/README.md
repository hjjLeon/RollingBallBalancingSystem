# bundle_format

解析「固件+LittleFS 单文件 OTA 升级」包头与 CRC32 校验。

- 包头: 28 字节紧凑结构
- 魔数: `0xC0DEFACE` (BUNDLE_MAGIC)
- CRC32: IEEE 802.3, 多项式 `0xEDB88320`

详见 `docs/superpowers/specs/2026-06-07-firmware-bundle-ota-design.md` §4
