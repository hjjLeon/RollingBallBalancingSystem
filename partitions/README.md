# 分区表说明

本目录放自定义 ESP32 分区表 CSV。当前使用 **`dual_ota_1p5M_256K.csv`**。

## 为什么不用 framework 自带的 default.csv？

`framework-arduinoespressif32/tools/partitions/default.csv` 的 4MB 布局：

| 分区  | 大小   | 实际占用 | 利用率 | 评价 |
| ----- | ------ | -------- | ------ | ---- |
| app0  | 1.25MB | 1MB fw   | 78%    | OK   |
| app1  | 1.25MB | 0        | 0%     | OK(OTA 备份必须) |
| spiffs| 1.4MB  | 130KB    | **9%** | ❌ 浪费 1.27MB |
| coredump | 64KB | 未启用  | 0%     | ❌ 浪费 64KB   |

**问题**：spiffs 1.4MB 但只装 130KB web 资源，浪费 1.27MB；用户已确认 web 不会再大规模增加（256K 余量足够），coredump 不需要。

## 自定义布局

`dual_ota_1p5M_256K.csv`：

| 名称     | 类型 | 子类型  | 偏移     | 大小     | 说明 |
| -------- | ---- | ------- | -------- | -------- | ---- |
| nvs      | data | nvs     | 0x009000 | 0x5000   | 20K  偏好/凭据 |
| otadata  | data | ota     | 0x00E000 | 0x2000   | 8K   OTA 状态 |
| app0     | app  | ota_0   | 0x010000 | 0x180000 | **1.5MB** 当前 fw |
| app1     | app  | ota_1   | 0x190000 | 0x180000 | **1.5MB** 下一份 fw |
| spiffs   | data | spiffs  | 0x310000 | 0x40000  | **256KB** web 资源 |

合计 3.22MB / 4MB flash，余 728KB 空白（bootloader 升级、未来扩展）。

## 设计权衡

- **app 1.5MB**：当前 fw 1MB，OTA 升级留 50% headroom
- **spiffs 256KB**：当前 data/ 130KB，留 ~2x 余量给后续 PID 校准导入等场景
- **无 coredump**：调试用串口 log 足够
- **双 app slot**：保留 OTA + 大包升级（web OTA 需要）

## 配套修改

当本目录的 CSV 变更时，同步检查：

1. `platformio.ini` 的 `board_build.partitions` 路径
2. `tools/bundle_firmware.py` 的 `_resolve_fs_size`：能识别项目级 CSV
3. `tools/burn_via_usb.sh` 和 `tools/burn_via_usb_manual_reset.sh` 的 `write_flash` spiffs 偏移
4. 分区表变更后**必须全擦 flash**（旧分区表残留会让设备无法启动）

## 重要：CSV 必须 ASCII-only

PIO 框架用 `fp.readlines()` 读 CSV，Windows 中文系统下默认 GBK，UTF-8 注释会触发 `UnicodeDecodeError`。中文说明放在本 README，CSV 注释只写英文。
