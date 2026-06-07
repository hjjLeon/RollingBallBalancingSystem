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
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from datetime import datetime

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

    # 在系统临时目录里建 .tmp, 避免和 PIO build 目录的 AV/索引器锁冲突
    # (Windows 下 .pio/build/ 经常被 Defender 实时扫描短暂占住, 直接在同目录
    # 写 .tmp 会被 Access Denied; 用 %TEMP% 绕过, 最后再 os.replace 回去)。
    tmp_fd, tmp_path = tempfile.mkstemp(prefix="firmware_bundled.", suffix=".tmp")
    try:
        with os.fdopen(tmp_fd, "wb") as f:
            f.write(header)
            f.write(fw_data)
            f.write(fs_data)
            f.flush()
            try:
                os.fsync(f.fileno())
            except (AttributeError, OSError):
                # Windows: os.fsync 在某些 file object 上不可用/不必要
                pass
        # 自检: 重读, 验证 CRC
        with open(tmp_path, "rb") as f:
            content = f.read()
        actual_crc = zlib.crc32(content[HEADER_SIZE:]) & 0xFFFFFFFF
        if actual_crc != crc:
            os.remove(tmp_path)
            raise RuntimeError(f"CRC32 自检失败: 期望 {crc:#010x}, 实际 {actual_crc:#010x}")
        # 用 shutil.move (而不是 os.replace):
        #   1. 跨卷 (例如 %TEMP% 在 C:, project 在 D:) 时 os.replace 报
        #      ERROR_NOT_SAME_DEVICE (17); shutil.move 会回退到 copy+delete。
        #   2. 目标被 AV/索引器短暂占住时, 重试几次。
        last_err = None
        for attempt in range(5):
            try:
                shutil.move(tmp_path, output_path)
                last_err = None
                break
            except (PermissionError, OSError) as e:
                last_err = e
                import time as _time
                _time.sleep(0.5 * (attempt + 1))
        if last_err is not None:
            raise RuntimeError(
                f"shutil.move 失败 (目标被占用?): {output_path}: {last_err}"
            )
    except Exception:
        if os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass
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


# === mklittlefs 工具路径与默认 LittleFS 参数 ===
# 这些常量匹配 PIO espressif32 平台 (__fetch_fs_size + DataToBin) 对 littlefs 的
# 内部调用: FS_PAGE=0x100=256, FS_BLOCK=0x1000=4096, FS_SIZE 取分区表 (默认
# 0x20000=128KB, 对应 min_spiffs.csv 的 spiffs/littlefs 分区)。
#
# 直接调 mklittlefs 而不再 `pio run -t buildfs` 的原因: buildfs target 会重建
# .pio/build/<env>/, 把 firmware.bin 干掉; 我们的 hook 在 firmware.bin 构建
# *之后* 调度, 重新调 buildfs 就会自伤 (firmware 不存在 → RuntimeError)。
_LITTLEFS_PAGE_SIZE = 256
_LITTLEFS_BLOCK_SIZE = 4096
_LITTLEFS_DEFAULT_SIZE = 0x20000  # 128KB, min_spiffs.csv 的 spiffs 分区


def _find_mklittlefs() -> str:
    """定位 mklittlefs(.exe) 绝对路径。

    查找顺序:
      1. ~/.platformio/packages/tool-mklittlefs/mklittlefs[.exe]
      2. PATH 上的 mklittlefs
    """
    candidates = []
    home = os.path.expanduser("~")
    pkg_dir = os.path.join(home, ".platformio", "packages", "tool-mklittlefs")
    for name in ("mklittlefs.exe", "mklittlefs"):
        candidates.append(os.path.join(pkg_dir, name))
    candidates.append("mklittlefs")

    for c in candidates:
        if os.path.isabs(c):
            if os.path.isfile(c):
                return c
        else:
            found = shutil.which(c)
            if found:
                return found
    raise RuntimeError(
        "找不到 mklittlefs: 期望在 ~/.platformio/packages/tool-mklittlefs/ "
        "或 PATH 上"
    )


def _parse_partitions_for_fs(partitions_csv: str, filesystem: str = "littlefs"):
    """从分区表 CSV 解析 filesystem 分区大小。

    参考 PIO espressif32 builder/main.py 的 _parse_partitions + __fetch_fs_size。
    找到 type=data 且 subtype 匹配 filesystem 类型的分区, 返回 size (int, bytes)。
    若找不到, 返回 None (调用方决定是否回退到默认值)。

    注意 subtype 约定: ESP32 框架默认 CSV 一直用 "spiffs" 作为 subtype 名
    (即使 board_build.filesystem = littlefs), 所以 littlefs 查询同时接受
    两种 subtype 写法。"""
    subtype_aliases = {
        # "littlefs" partition 实际可写为 "littlefs" 或 "spiffs" (legacy/default)
        "littlefs": ("littlefs", "spiffs"),
        "spiffs": ("spiffs", "littlefs"),
        "fatfs": ("fat", "fatfs"),
    }
    wanted = subtype_aliases.get(filesystem, (filesystem,))
    if not os.path.isfile(partitions_csv):
        return None
    try:
        with open(partitions_csv, "r", encoding="utf-8") as f:
            for raw in f:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                parts = [p.strip() for p in line.split(",")]
                if len(parts) < 5:
                    continue
                # Name, Type, SubType, Offset, Size[, Flags]
                _name, ptype, psubtype, _offset, psize = parts[:5]
                if ptype == "data" and psubtype in wanted:
                    return int(psize, 16) if psize.startswith("0x") else int(psize, 0)
    except (OSError, ValueError):
        return None
    return None


def _resolve_fs_size(project_dir: str, env_name: str) -> int:
    """解析 FS 分区大小。

    优先级:
      1. 从 platformio.ini 的 board_build.partitions 字段读出 CSV 路径
         (可能含 "partitions/foo.csv" 这种项目相对路径, 或纯文件名 "default.csv"
         表示 framework 自带)。
      2. 按 PIO 的查找顺序解析:
         a. 项目根相对路径 (例如 "partitions/dual_ota_1p5M_256K.csv")
         b. framework-arduinoespressif32/tools/partitions/<name>
      3. 都找不到: 回退到 _LITTLEFS_DEFAULT_SIZE (128KB), 匹配 min_spiffs.csv。
    """
    partitions_csv_name = None
    ini_path = os.path.join(project_dir, "platformio.ini")
    if os.path.isfile(ini_path):
        try:
            with open(ini_path, "r", encoding="utf-8") as f:
                in_target = False
                for line in f:
                    s = line.strip()
                    if not s or s.startswith(";"):
                        continue
                    if s.startswith("[") and s.endswith("]"):
                        in_target = s == f"[env:{env_name}]"
                        continue
                    if in_target and s.startswith("board_build.partitions"):
                        parts = s.split("=", 1)
                        if len(parts) == 2:
                            partitions_csv_name = parts[1].strip()
                        break
        except OSError:
            pass

    if partitions_csv_name:
        # 1. 项目级路径 (含分隔符 → 视作相对 project_dir 的路径)
        project_csv = os.path.join(project_dir, partitions_csv_name)
        if os.path.isfile(project_csv):
            size = _parse_partitions_for_fs(project_csv, "littlefs")
            if size is not None:
                return size

        # 2. framework 自带 (纯文件名, 无路径分隔符)
        if os.sep not in partitions_csv_name and "/" not in partitions_csv_name:
            fw_partitions = os.path.join(
                os.path.expanduser("~"),
                ".platformio",
                "packages",
                "framework-arduinoespressif32",
                "tools",
                "partitions",
                partitions_csv_name,
            )
            size = _parse_partitions_for_fs(fw_partitions, "littlefs")
            if size is not None:
                return size

    return _LITTLEFS_DEFAULT_SIZE


def _stamp_web_version(project_dir: str) -> str:
    """读取 data/version.json, 在 version 字段后追加 "YYYYMMDD-HHMMSS" 时间戳。
    返回临时文件路径 (在 data 目录外, 避免污染 mklittlefs 的 -c 输入)。

    设计:
      - data/version.json 是用户手动维护的源 (含 "version": "X.Y.Z")
      - 每次 build 注入构建时间戳: "X.Y.Z-20260607-140000", 方便验证
        前端是否真的跟着新固件 OTA 升级了
      - 用 git show 拿 last-modified 不靠谱 (git 可能没装 / data/ 不在仓库)
    """
    data_dir = os.path.join(project_dir, "data")
    src = os.path.join(data_dir, "version.json")
    if not os.path.isfile(src):
        # 没有源文件: 静默跳过, 不阻断 build
        return None
    try:
        with open(src, "r", encoding="utf-8") as f:
            meta = json.load(f)
    except (OSError, ValueError) as e:
        print(f"[bundle] WARN: 无法解析 data/version.json ({e}); 跳过时间戳注入", file=sys.stderr)
        return None
    base_version = meta.get("version", "0.0.0")
    timestamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    stamped = {**meta, "version": f"{base_version}-{timestamp}", "built": timestamp}

    # 写到 data/ 外的临时位置, 然后 mklittlefs 跑完拷贝进镜像;
    # 实际更简单: 直接覆盖 data/version.json 一次, mklittlefs 完后再恢复。
    # 但覆盖会污染源 (如果中途 mklittlefs 失败)。用 tempfile 更安全。
    fd, tmp = tempfile.mkstemp(prefix="version_", suffix=".json", text=True)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(stamped, f, ensure_ascii=False, indent=2)
            f.write("\n")
        return tmp
    except Exception:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


def _inject_version_into_data(project_dir: str) -> tuple:
    """把带时间戳的 version.json 复制到 data/version.json (覆盖原文件)。
    返回 (原文件内容 str, 原始 mtime)。出错返回 (None, None)。

    调用方负责在 mklittlefs 跑完后用 restore_version_file 恢复。
    """
    data_dir = os.path.join(project_dir, "data")
    src = os.path.join(data_dir, "version.json")
    if not os.path.isfile(src):
        return (None, None)
    try:
        with open(src, "r", encoding="utf-8") as f:
            original = f.read()
    except OSError:
        return (None, None)

    base = None
    try:
        base = json.loads(original).get("version", "0.0.0")
    except ValueError:
        base = "0.0.0"
    timestamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    stamped = {"version": f"{base}-{timestamp}", "built": timestamp}

    # 原子写入 (写到 .tmp 然后 rename, 防 mklittlefs 读到半文件)
    tmp = src + ".stamped.tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(stamped, f, ensure_ascii=False, indent=2)
        f.write("\n")
    os.replace(tmp, src)
    print(f"[bundle] web version: {stamped['version']}")
    return (original, src)


def _restore_version_file(original_content, path):
    """把 version.json 恢复到原始内容。"""
    if original_content is None or path is None:
        return
    try:
        with open(path, "w", encoding="utf-8") as f:
            f.write(original_content)
    except OSError as e:
        print(f"[bundle] WARN: 恢复 data/version.json 失败: {e}", file=sys.stderr)


def build_littlefs(project_dir: str, env_name: str = "esp32cam") -> str:
    """直接调用 mklittlefs 生成 littlefs.bin, 不依赖 `pio run -t buildfs`。

    返回 littlefs.bin 绝对路径。这样做避免了 buildfs target 重写
    .pio/build/<env>/ 把 firmware.bin 干掉的问题 (因为 hook 是在 firmware.bin
    构建完成 *之后* 调度的, 重新跑 buildfs 会自伤)。

    缓存策略: 若 littlefs.bin 存在, 比对其大小与当前 fs_size, 仅在一致时复用;
    不一致 (例如分区 CSV 改了) 直接删掉重建。背景: 此前 "存在即复用" 的
    激进缓存会在分区布局变更、fs_size 改大/改小时复用到陈旧镜像, 把
    ENOSPC 截断的镜像当成合法的, 烧到设备上整个 fs 损坏。
    """
    candidate = os.path.join(project_dir, ".pio", "build", env_name, "littlefs.bin")
    expected_size = _resolve_fs_size(project_dir, env_name)

    if os.path.isfile(candidate):
        actual_size = os.path.getsize(candidate)
        if actual_size == expected_size:
            return candidate
        # 大小不一致: 旧镜像作废, 重新打
        print(
            f"[bundle] WARN: littlefs.bin 大小 {actual_size} != 分区 fs_size "
            f"{expected_size}, 重新打"
        )
        try:
            os.remove(candidate)
        except OSError as e:
            raise RuntimeError(f"无法删除陈旧 littlefs.bin: {e}")

    mklittlefs = _find_mklittlefs()
    data_dir = os.path.join(project_dir, "data")
    if not os.path.isdir(data_dir):
        # 没有 data 目录: 不应静默成功, 给出明确错误
        raise RuntimeError(f"data 目录不存在: {data_dir}")
    fs_size = expected_size

    # 注入时间戳到 version.json (mklittlefs 之前), 跑完恢复
    original_ver, ver_path = _inject_version_into_data(project_dir)

    print(
        f"[bundle] running: {mklittlefs} -c {data_dir} "
        f"-s {fs_size} -p {_LITTLEFS_PAGE_SIZE} -b {_LITTLEFS_BLOCK_SIZE} "
        f"-- {candidate}"
    )
    # mklittlefs 本身是 C++ 工具, 偶尔会有二进制状态输出;
    # 用 bytes 模式 + errors='replace' 解码, 与原 buildfs 调用一致。
    result = subprocess.run(
        [
            mklittlefs,
            "-c", data_dir,
            "-s", str(fs_size),
            "-p", str(_LITTLEFS_PAGE_SIZE),
            "-b", str(_LITTLEFS_BLOCK_SIZE),
            "--",
            candidate,
        ],
        capture_output=True,
    )
    # 不管 mklittlefs 成功失败, 都恢复 version.json (避免污染源代码)
    _restore_version_file(original_ver, ver_path)

    if result.returncode != 0:
        sys.stderr.write(result.stdout.decode("utf-8", errors="replace"))
        sys.stderr.write(result.stderr.decode("utf-8", errors="replace"))
        raise RuntimeError(
            f"mklittlefs 失败 (exit {result.returncode}); "
            f"请检查 data 目录内容 (路径: {data_dir})"
        )
    if not os.path.isfile(candidate):
        raise RuntimeError(f"mklittlefs 完成但 littlefs.bin 仍不存在: {candidate}")
    return candidate


# 向后兼容: 旧名字 `run_pio_buildfs` 仍可被外部 import, 但已切换到
# mklittlefs 直调实现。
def run_pio_buildfs(project_dir: str, env_name: str = "esp32cam") -> str:
    """DEPRECATED: 旧实现调 `pio run -t buildfs`, 会清掉 firmware.bin。
    现已重定向到 build_littlefs (直调 mklittlefs)。保留旧名仅为避免破坏
    任何外部调用方。"""
    return build_littlefs(project_dir, env_name)


def run_pio_hook(target, source, env) -> None:
    """PlatformIO post hook 入口。被 platformio.ini 的 extra_scripts 调用。
    SCons AddPostAction 回调签名固定为 (target, source, env)。

    这里是被 Command builder 调用的 action, 由 SCons 在 $BUILD_DIR/firmware.bin
    构建之后调度。hook 触发时 firmware.bin 已经存在, 直接打包。"""
    project_dir = env["PROJECT_DIR"]
    env_name = env["PIOENV"]

    firmware_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware.bin")
    output_path = os.path.join(project_dir, ".pio", "build", env_name, "firmware_bundled.bin")

    if not os.path.isfile(firmware_path) or os.path.getsize(firmware_path) == 0:
        raise RuntimeError(f"firmware.bin 不存在或为空: {firmware_path}")

    littlefs_path = build_littlefs(project_dir, env_name)
    size = make_bundle(firmware_path, littlefs_path, output_path)
    # 避免 PIO 终端用 GBK 编码时, emoji 触发 UnicodeEncodeError;
    # 此处用 ASCII-safe 标记, PIO 终端仍能正常显示。
    print(f"[bundle] OK: {output_path} ({size} bytes)")


# PIO SCons hook 注册: 顶层导入即执行
# extra_scripts = post:tools/xxx.py 会让 SCons 在构建后 import 本模块,
# 此时 Import("env") 一定可用。我们注册一个 AlwaysBuild 的 Command builder,
# 它以 $BUILD_DIR/firmware.bin 为 source, 确保:
#   1. 在 SCons 调度图中, 我们的 builder 在 firmware.bin 构建 *之后* 才执行,
#      不会遇到 "firmware.bin 未生成"。
#   2. AlwaysBuild 让 builder 永远被视为 dirty, 即便 firmware.bin 内容没变
#      (命中 SCons 缓存), 也会重新执行, 满足"每次 pio run 都重打
#      firmware_bundled.bin"的需求。
#   3. 不需要任何轮询/线程/死锁魔法, 是 SCons 原生依赖图机制。
#
# 历史踩坑 (都失败过):
#   1. env.AddPostAction("buildprog", ...) — buildprog 命中 SCons 缓存时
#      post action 会被跳过。
#   2. env.AddPostAction("checkprogsize", ...) — checkprogsize 在 esptool
#      写 firmware.bin 之前调度, 且 SCons 调度是阻塞的, 同步轮询 firmware.bin
#      会死锁 (30s 超时后 build 中止, .bin 仍未生成)。
#   3. env.AlwaysBuild(Alias("bundle_firmware", PIOMAINPROG, ...)) — PIOMAINPROG
#      是 .elf 父节点, alias 调度在 esptool 转 .bin 之前, 同样拿不到 .bin。
#   4. env.AddPostAction($BUILD_DIR/firmware.bin, ...) — 文件级 post action
#      在文件内容未变 (SCons 缓存命中) 时会被跳过, 二次 pio run 不重打。
try:
    Import("env")  # noqa: F821 — PlatformIO 注入
    from SCons.Script import Command, AlwaysBuild  # pylint: disable=import-error

    _project_dir = env["PROJECT_DIR"]
    _env_name = env["PIOENV"]
    _build_dir = env["BUILD_DIR"]
    _firmware_bin = os.path.join(_build_dir, "firmware.bin")
    _output_path = os.path.join(_build_dir, "firmware_bundled.bin")
    _target_stamp = _output_path + ".stamp"

    # Command builder: source = firmware.bin, target = stamp 文件,
    # action = run_pio_hook。SCons 调度保证 action 在 source 构建之后执行;
    # AlwaysBuild 保证每次 build 都会触发 (不依赖 SCons 内容缓存判断)。
    _bundle_node = env.Command(
        target=_target_stamp,
        source=_firmware_bin,
        action=env.VerboseAction(run_pio_hook, "Bundling firmware + littlefs"),
    )
    AlwaysBuild(_bundle_node)

    # 把 bundle 节点加入 Default, 这样 `pio run` 默认目标集 [buildprog,
    # checkprogsize] 会通过 SCons 依赖图自动把它拉进来执行。
    # 不修改 buildprog / checkprogsize 本身的依赖, 只在 Default 列表里追加。
    from SCons.Script import Default  # pylint: disable=import-error
    Default(_bundle_node)
except NameError:
    # CLI 模式: Import 未定义, 跳过 PIO hook 注册; 由下方 if __name__ 分支接管
    pass


# CLI 入口：仅在直接执行 `python tools/bundle_firmware.py` 时触发。
# PIO 导入此模块时已通过 env.AddPostAction 注册了 hook, 不会执行此分支。
if __name__ == "__main__" and "env" not in dir():
    sys.exit(main_cli())
