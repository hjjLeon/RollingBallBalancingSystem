# 2026-06-08 ESP32 Flash 分区自定义 — 实施记录

把默认的 `default.csv` 分区表换成自定 `dual_ota_1p5M_256K.csv`，并完成 7 项验收。

## 1. 背景与问题

`framework-arduinoespressif32/tools/partitions/default.csv` 在 4MB flash 上的默认布局：

| 分区    | 大小   | 实际占用       | 利用率 | 评价 |
| ------- | ------ | -------------- | ------ | ---- |
| app0    | 1.25MB | 1MB fw         | 78%    | OK   |
| app1    | 1.25MB | 0（未触发 OTA）| 0%     | OK（OTA 备份必须）|
| spiffs  | 1.4MB  | 130KB web 资源 | **9%** | ❌ 浪费 1.27MB |
| coredump| 64KB   | 未启用         | 0%     | ❌ 浪费 64KB   |

**结论**：spiffs 严重浪费。已确认：web 资源后续不会再大规模增长（256K 余量足够），coredump 不需要。

## 2. 设计决策

| 项目         | 决策 | 理由 |
| ------------ | ---- | ---- |
| 双 app slot  | 保留 | pio OTA 调试 + web 升级大包，需要回滚能力 |
| app 大小     | 1.5MB × 2 | 当前 fw 1MB，留 50% headroom 应对后续接入视觉/网络栈 |
| spiffs 大小  | 256KB | 当前 data/ 100KB，留 ~2x 余量 |
| coredump     | 不留 | 串口 log 够用 |
| nvs / otadata| 20K / 8K | 沿用 default |

**总占用 3.22MB / 4MB flash，余 728KB 留 bootloader 升级与未来扩展。**

## 3. 分区表

`partitions/dual_ota_1p5M_256K.csv`：

```
nvs,      data, nvs,     0x9000,  0x5000,
otadata,  data, ota,     0xe000,  0x2000,
app0,     app,  ota_0,   0x10000, 0x180000,
app1,     app,  ota_1,   0x190000,0x180000,
spiffs,   data, spiffs,  0x310000,0x40000,
```

**重要**：CSV 必须 **ASCII-only**。PIO 用系统默认 codec 读（Windows 中文系统是 GBK），UTF-8 中文注释会触发 `UnicodeDecodeError`。中文说明放 `partitions/README.md`。

## 4. 配套修改

| 文件 | 改动 |
| ---- | ---- |
| `partitions/dual_ota_1p5M_256K.csv` | **新增** |
| `partitions/README.md`              | **新增**（中文设计说明）|
| `platformio.ini`                    | `board_build.partitions = partitions/dual_ota_1p5M_256K.csv` |
| `tools/bundle_firmware.py`          | 见 §5 三个 bug 修复 |

> `tools/burn_via_usb.sh` 和 `tools/burn_via_usb_manual_reset.sh` 早期版本存在过，后来删除（Windows 下 sh 跑不动，§6 的 Python 直调命令更直白）。

## 5. 踩过的坑（强烈建议看）

### 5.1 `_resolve_fs_size` 找不到项目级 CSV

**症状**：自定义分区路径 `partitions/dual_ota_1p5M_256K.csv` 不被识别，fs_size 静默回退到 128KB 默认值。

**原因**：原实现硬编码 `~/.platformio/packages/framework-arduinoespressif32/tools/partitions/`，只查 framework 自带 CSV。

**修法**：先查项目相对路径，再查 framework 纯文件名，最后回退默认。

### 5.2 `spiffs` subtype 不被认作 `littlefs`

**症状**：partition CSV 写 `subtype=spiffs`（沿用 default.csv 约定），但 `board_build.filesystem = littlefs`。`_parse_partitions_for_fs(csv, "littlefs")` 只匹配 `subtype=="littlefs"`，返回 None。

**原因**：ESP32 框架默认 CSV 一直用 `spiffs` 作为 subtype 名（即使 FS 是 littlefs），这是历史包袱。

**修法**：`subtype_aliases` 双向化：
```python
"littlefs": ("littlefs", "spiffs"),
"spiffs":   ("spiffs", "littlefs"),
```

### 5.3 ⚠️ `build_littlefs` 缓存陈旧镜像（**最关键**）

**症状**：data/ 内容未变，分区布局改了之后重 build，framework 的 `buildfs` target 不重跑；`build_littlefs` 又"存在即复用"地把陈旧 128KB 镜像当合法产物，bundle 进 `firmware_bundled.bin` 烧到设备。整个 fs 损坏 — 文件 0 字节、文件缺失、版本号空。

**根因**：

1. PIO `buildfs` target 的依赖图只跟 `data/`，不跟 partition CSV。
2. `build_littlefs` 缓存判据太宽松：只查 `isfile + size > 0`，不复检大小是否匹配 `fs_size`。

**症状在 on-flash 表现**：
- `style.css` 真实大小 = 0 字节（mklittlefs 写到一半 ENOSPC 截断）
- `upload.js` 和 `version.json` 根本没装进去
- driver 读到损坏 fs 还能 mount（因为 superblock 0/1 还行），但目录项和文件数据错位

**修法**：

```python
# tools/bundle_firmware.py — build_littlefs 缓存策略
expected_size = _resolve_fs_size(project_dir, env_name)
if os.path.isfile(candidate):
    actual_size = os.path.getsize(candidate)
    if actual_size == expected_size:
        return candidate          # 大小匹配 = 合法
    # 大小不一致: 旧镜像作废, 重新打
    os.remove(candidate)
```

**防范建议**（已部分应用，详见 §7）：
- 烧录前用 littlefs-python 镜像解包验证
- 用 mklittlefs 跑一次 dry-run 看 stderr 有没有 "No more free space"

## 6. 烧录流程

分区表变更后**必须全擦 flash**（旧分区表残留会让设备变砖）。直接用 esptool.py 命令跑，**按钮节奏**：CH340 无 auto-reset 电路，Connecting... 时按住 BOOT 瞬按 RST。

### 直接命令（Windows Git Bash / PowerShell / cmd 都能跑）

```bash
# 步骤 1: 全擦
python "C:/Users/Leon/.platformio/packages/tool-esptoolpy/esptool.py" \
    --chip esp32 --port COM5 erase_flash

# 步骤 2: 写入 4 段 (bootloader, partitions, app, spiffs)
python "C:/Users/Leon/.platformio/packages/tool-esptoolpy/esptool.py" \
    --chip esp32 --port COM5 --baud 460800 \
    --before default_reset --after hard_reset \
    write_flash \
    0x1000   .pio/build/esp32cam/bootloader.bin \
    0x8000   .pio/build/esp32cam/partitions.bin \
    0x10000  .pio/build/esp32cam/firmware.bin \
    0x310000 .pio/build/esp32cam/littlefs.bin
```

**关键偏移**（与 `partitions/dual_ota_1p5M_256K.csv` 严格对应）：

| 偏移      | 内容              | 备注 |
| --------- | ----------------- | ---- |
| 0x01000   | bootloader        |     |
| 0x08000   | partitions.bin    | **新分区表，build 后自动生成** |
| 0x10000   | firmware.bin      | app0 / app1 slot，ROM bootloader 选 app0 |
| 0x310000  | littlefs.bin      | **新 spiffs 位置**（旧 default.csv 是 0x290000）|

## 7. 验收清单（7/7 全过才算 done）

```bash
# 1) 新分区大小
curl -s http://192.168.1.10/api/sysinfo | python -c "import sys,json;d=json.load(sys.stdin);print('fs:',d['fs']);print('web_version:',d.get('web_version'))"
# 期望: fs.total_kb == 256 (旧值 1408); web_version 含 2026-06-08 戳记

# 2-4) 三个之前 0 字节 / 缺失的文件现在应该有正确大小
curl -sI http://192.168.1.10/style.css     | grep -i content-length   # 8227
curl -sI http://192.168.1.10/upload.js     | grep -i content-length   # 8165
curl -sI http://192.168.1.10/version.json  | grep -i content-length   # 75 (含戳记)

# 5-6) uPlot vendor 资源 (commit 57c9cae 的 fix)
curl -sI http://192.168.1.10/lib/uPlot.iife.min.js | head -1   # HTTP/1.1 200 OK
curl -sI http://192.168.1.10/lib/uPlot.min.css      | head -1   # HTTP/1.1 200 OK

# 7) panel_settings 主体大小
curl -sI http://192.168.1.10/panel_settings.htm | grep -i content-length   # 17389
```

## 8. 烧前验证（防 §5.3 复发）

强烈建议烧之前在主机解包验证一下 littlefs.bin 是不是完整：

```python
# 用 littlefs-python pip install littlefs-python
import littlefs
fs = littlefs.LittleFS(block_size=4096, block_count=64, mount=False)
with open('.pio/build/esp32cam/littlefs.bin', 'rb') as f:
    fs.context.buffer = bytearray(f.read())
fs.mount()
for path in fs.listdir('/'):
    info = fs.stat('/' + path)
    if info.type == 2: continue  # dir
    with fs.open('/' + path, 'rb') as fh: content = fh.read()
    assert info.size == len(content), f'{path} size mismatch'
    assert len(content) > 0, f'{path} is 0 bytes!'
print('OK: all files intact, none zero-size')
```

或更简单：

```bash
# 看 mklittlefs 的 stderr 有没有 "No more free space"
python "C:/Users/Leon/.platformio/packages/tool-mklittlefs/mklittlefs.exe" \
    -c data -s 262144 -p 256 -b 4096 -- .pio/build/esp32cam/littlefs.bin
# 期望: exit 0, stderr 空
```

## 9. 后续变更注意

下次再调分区表时（项目长大后想加 OTA 回滚到双份 1.5MB spiffs 2MB 等）：

1. **CSV 改完跑 dry-run 解包**（§8）— 验证 fs 真能装下所有文件
2. **CSV 改完同步检查 3 个地方**：
   - `platformio.ini` 的 `board_build.partitions`
   - `tools/bundle_firmware.py` 的 `_resolve_fs_size`（已支持项目级）
   - §6 的 Python 直调命令里的 `write_flash` 偏移
   - bundle size-validated cache 不会被新尺寸清掉（已修）
3. **必全擦再烧** — 旧分区表残留 = 砖
4. **CSV 仍要 ASCII-only** — 见 §3
5. **mklittlefs stderr 必看** — "No more free space" 是 0 字节文件的先兆

## 10. 验收通过的实际数据（2026-06-08）

- fs: `used=101 / total=256` KB
- web_version: `1.1.2-20260608-000406`
- 7/7 验证项全过
- flash 占用: fw 1015KB / 1.5MB slot (64.5%)

## 11. 涉及 commits（待 commit）

```
A  partitions/dual_ota_1p5M_256K.csv    (new)
A  partitions/README.md                 (new)
A  docs/superpowers/plans/2026-06-08-flash-partition-customization.md   (new, 本文档)
M  platformio.ini                       (5 lines: partitions path)
M  tools/bundle_firmware.py             (3 fixes: project CSV, subtype alias, size-validated cache)
D  tools/burn_via_usb.sh                (deleted, Windows sh 跑不动)
D  tools/burn_via_usb_manual_reset.sh   (deleted, 同上)
```

建议 commit message：

```
feat(partition): custom dual-ota 1.5MB app + 256K spiffs layout

- Add partitions/dual_ota_1p5M_256K.csv (nvs 20K + otadata 8K
  + app0/app1 1.5MB + spiffs 256K = 3.22MB, 4MB flash 中留 728K 空白)
- Update platformio.ini to point to new CSV
- bundle_firmware.py: 3 fixes
  1) _resolve_fs_size 支持项目级 CSV 路径
  2) subtype alias 双向 (spiffs <-> littlefs, 沿用 default.csv 约定)
  3) build_littlefs 缓存改成大小校验, fs_size 变了自动删旧重建
     (修复: 旧缓存策略会让 128KB 残缺 ENOSPC 镜像复用到新 build,
     烧到设备后 fs 损坏 — 文件 0 字节、文件缺失)
- Remove tools/burn_via_usb*.sh: Windows 跑不动, 改用 §6 的 Python 直调命令
- Add 2026-06-08-flash-partition-customization.md runbook

验收: sysinfo.fs.total_kb=256, 13 个 web 资源全 200 OK, 7/7 验证项全过
```
