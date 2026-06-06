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
import subprocess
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


def run_pio_hook(target, source, env) -> None:
    """PlatformIO post hook 入口。被 platformio.ini 的 extra_scripts 调用。
    SCons AddPostAction 回调签名固定为 (target, source, env)。"""
    project_dir = env["PROJECT_DIR"]
    env_name = env["PIOENV"]

    firmware_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware.bin")
    output_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware_bundled.bin")

    if not os.path.isfile(firmware_path):
        raise RuntimeError(f"firmware.bin 未生成: {firmware_path}")

    littlefs_path = run_pio_buildfs(project_dir, env_name)

    size = make_bundle(firmware_path, littlefs_path, output_path)
    # 避免 PIO 终端用 GBK 编码时, emoji 触发 UnicodeEncodeError;
    # 此处用 ASCII-safe 标记, PIO 终端仍能正常显示。
    print(f"[bundle] OK: {output_path} ({size} bytes)")


# PIO SCons hook 注册: 顶层导入即执行
# extra_scripts = post:tools/xxx.py 会让 SCons 在构建后 import 本模块,
# 此时 Import("env") 一定可用。我们用 env.AddPostAction 注册回调。
# 顶层 Import 在 CLI 模式下不可用, 用 try/except 守卫确保 CLI 模式可独立运行。
#
# 注意: SCons 的 env.AddPostAction("buildprog", ...) 只在 buildprog 目标实际
# 被重建时才触发。当源码未变化、SCons 命中 buildprog 的缓存时, post action
# 会被跳过 — 即使我们希望每次 `pio run` 都重新打包 firmware_bundled.bin。
# 修复方案: 把 hook 挂到 PIO 自带的 `checkprogsize` 目标上 — 它是 PlatformIO
# 内部用 AlwaysBuild 包装的 alias, 每次 `pio run` 都会执行 (用于打印
# "Checking size ..."), 因此我们的打包动作会随之触发。
try:
    Import("env")  # noqa: F821 — PlatformIO 注入
    env.AddPostAction("checkprogsize", run_pio_hook)
except NameError:
    # CLI 模式: Import 未定义, 跳过 PIO hook 注册; 由下方 if __name__ 分支接管
    pass


# CLI 入口：仅在直接执行 `python tools/bundle_firmware.py` 时触发。
# PIO 导入此模块时已通过 env.AddPostAction 注册了 hook, 不会执行此分支。
if __name__ == "__main__" and "env" not in dir():
    sys.exit(main_cli())
