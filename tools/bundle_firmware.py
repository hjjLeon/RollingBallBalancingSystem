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

# 让 emoji 输出在 Windows GBK 终端也能正确打印 (不破坏 PIO 的 stdout 重定向)
try:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
except (AttributeError, OSError):
    pass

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
