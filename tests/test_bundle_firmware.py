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

# 与 tools/bundle_firmware.py 的 _HEADER_FMT 保持一致:
#   magic(u32) + version(u8) + reserved(3s) + fw_offset(u32) +
#   fw_size(u32) + fs_offset(u32) + fs_size(u32) + crc32(u32) = 28 字节
HEADER_FMT = "<IB3sIIIII"
HEADER_SIZE = 28
MAGIC = 0xC0DEFACE
VERSION = 1

# 测试数据: 64 字节 fw + 32 字节 fs
FW_DATA = b"FW_DATA_12345678" * 4   # 16 * 4 = 64
FS_DATA = b"FS_DATA_ABCDEFGH" * 2   # 16 * 2 = 32
FW_SIZE = len(FW_DATA)              # 64
FS_SIZE = len(FS_DATA)              # 32


@pytest.fixture
def tmp_bins():
    """准备临时 fw/fs .bin, yield 路径, 自动清理。"""
    with tempfile.TemporaryDirectory() as d:
        fw = os.path.join(d, "fw.bin")
        fs = os.path.join(d, "fs.bin")
        out = os.path.join(d, "out.bin")
        with open(fw, "wb") as f:
            f.write(FW_DATA)
        with open(fs, "wb") as f:
            f.write(FS_DATA)
        yield fw, fs, out


def test_make_bundle_writes_valid_header(tmp_bins):
    fw, fs, out = tmp_bins
    size = bf.make_bundle(fw, fs, out)
    assert size == HEADER_SIZE + FW_SIZE + FS_SIZE
    assert os.path.isfile(out)

    with open(out, "rb") as f:
        data = f.read()
    magic, ver, _, fw_off, fw_sz, fs_off, fs_sz, crc = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    assert magic == MAGIC
    assert ver == VERSION
    assert fw_off == HEADER_SIZE
    assert fw_sz == FW_SIZE
    assert fs_off == HEADER_SIZE + FW_SIZE
    assert fs_sz == FS_SIZE


def test_make_bundle_crc32_matches_independent_calc(tmp_bins):
    fw, fs, out = tmp_bins
    bf.make_bundle(fw, fs, out)
    with open(out, "rb") as f:
        data = f.read()
    payload = data[HEADER_SIZE:]
    expected = zlib.crc32(payload) & 0xFFFFFFFF
    unpacked = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    crc = unpacked[7]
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
    assert data[HEADER_SIZE:HEADER_SIZE + FW_SIZE] == fw_data
    assert data[HEADER_SIZE + FW_SIZE:] == fs_data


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
    real_crc32 = zlib.crc32
    call_count = {"n": 0}

    def fake_crc32(data, value=0):
        call_count["n"] += 1
        if call_count["n"] == 1:
            return 0xDEADBEEF
        return real_crc32(data, value)

    monkeypatch.setattr(bf.zlib, "crc32", fake_crc32)
    with pytest.raises(RuntimeError, match="CRC32 自检失败"):
        bf.make_bundle(fw, fs, out)
    assert not os.path.exists(out)


def test_cli_mode_runs(tmp_bins, capsys):
    fw, fs, out = tmp_bins
    # Windows GBK 终端解码 UTF-8 stdout 可能报错, 显式指定 utf-8 并以 bytes 接收
    result = subprocess.run(
        [sys.executable, os.path.join(REPO_ROOT, "tools", "bundle_firmware.py"),
         "--firmware", fw, "--littlefs", fs, "--output", out],
        capture_output=True,
    )
    assert result.returncode == 0, result.stderr
    stdout = result.stdout.decode("utf-8", errors="replace")
    assert "Bundled firmware" in stdout
    assert os.path.isfile(out)
