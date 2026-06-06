# OTA / 文件上传 进度条与速度反馈 — 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为固件 OTA 与文件管理两个上传入口加上实时进度条、百分比、速度(KB/s)、已传/总量、ETA;支持取消与重试;100% 后用 ≥300 ms 的"校验中…"伪忙状态遮蔽服务端 SHA 校验空窗。

**Architecture:** 前端为主 — 抽 `data/upload.js` 单文件组件,被 `panel_ota.htm` / `panel_files.htm` 复用。后端仅在 `src/web_stream.cpp` 加 4 行注册 `/upload.js` 静态路由(`web_api.cpp` 业务逻辑零改动)。通过 `XMLHttpRequest` 监听 `upload.onprogress` 拿进度,本地 1 秒固定时间窗滑动平均算速度,二次 EMA 平滑算 ETA,100 ms 节流刷 DOM。

**Tech Stack:** Vanilla JS(XMLHttpRequest + FormData)、CSS3(`data-state` 状态变体 + `@keyframes` 脉动)、ESP32 Arduino WebServer + LittleFS。

**Spec:** [`docs/superpowers/specs/2026-06-07-ota-upload-progress-design.md`](../specs/2026-06-07-ota-upload-progress-design.md)

---

## 文件结构

| 文件 | 操作 | 职责 |
|------|------|------|
| `data/upload.js` *(新)* | 新增 | 通用上传组件,`startUpload(opts)` 一个入口 — 进度/速度/ETA/取消/重试/状态机的全部前端逻辑 |
| `data/style.css` | 修改 | 追加 `.upload-progress` 容器、`.upload-bar` 进度条、`data-state` 4 个状态变体、`@keyframes` 脉动动画 |
| `data/panel_ota.htm` | 修改 | 瘦身:把内联上传逻辑替换为 `<script src="/upload.js"></script>` + `startUpload({...})` 调用;新增 `#progress-mount` 容器 |
| `data/panel_files.htm` | 修改 | 同上 — 同样接入 `upload.js` |
| `src/web_stream.cpp` | 修改(微) | 新增 `handle_upload_js()` handler(1 函数 3 行) + `server.on("/upload.js", handle_upload_js)` 路由(1 行) |
| `src/web_api.cpp` | **不动** | 业务逻辑零改动 — 现有 multipart `HTTPUpload` 流程已满足全部需求 |
| `src/config.h` | **不动** | 无新增宏 |

---

## 前置说明

当前工作目录有 3 个未提交修改(为本特性预做的基础改造,见 `git status`):
- `data/panel_ota.htm` — 从 `FileReader.readAsArrayBuffer` 改成 `FormData`(让 multipart `HTTPUpload` 流可触发,本特性的前提)
- `src/web_api.cpp` — OTA handler 拆出 `g_ota_ok`/`g_ota_msg` 状态变量(multipart 上传不能在 `UPLOAD_FILE_WRITE` 阶段直接 `server.send()`,这是 ESP32 WebServer 的硬约束)
- `src/config.h` — `FW_VERSION` 1.0.0 → 1.1.0

Task 0 把它们作为"特性基线"先提交,后续 Task 才能干净 diff。

---

### Task 0: 提交前置基础改造为干净基线

**Files:**
- Modify: `data/panel_ota.htm`(已改)
- Modify: `src/web_api.cpp`(已改)
- Modify: `src/config.h`(已改)

- [ ] **Step 1: 确认 working tree 修改符合预期**

Run:
```bash
git status --short
git diff --stat
```

Expected: 仅 `data/panel_ota.htm`、`src/web_api.cpp`、`src/config.h` 3 个文件被修改;`.claude/` 是 untracked,忽略。

- [ ] **Step 2: 复核 panel_ota.htm 已改为 FormData 上传**

Run:
```bash
grep -n "FormData\|FileReader" data/panel_ota.htm
```

Expected: 只有 `new FormData()` 这一行,**没有** `FileReader`(确认旧实现已删)。

- [ ] **Step 3: 复核 web_api.cpp 已拆出 g_ota_ok / g_ota_msg**

Run:
```bash
grep -n "g_ota_ok\|g_ota_msg" src/web_api.cpp
```

Expected: 至少 10 处出现(声明 2 处 + START 重置 2 处 + ERROR 设 2 处 + END 设 2 处 + 最终 server.send 分支 2+ 处)。实际值约 11。

- [ ] **Step 4: 单独提交 panel_ota.htm 改动**

```bash
git add data/panel_ota.htm
git commit -m "refactor(ota): switch panel upload from ArrayBuffer to FormData (multipart prep)"
```

- [ ] **Step 5: 单独提交 web_api.cpp 改动**

```bash
git add src/web_api.cpp
git commit -m "refactor(ota): defer OTA response to outer handler via g_ota_ok/g_ota_msg"
```

- [ ] **Step 6: 单独提交 config.h bump**

```bash
git add src/config.h
git commit -m "chore: bump FW_VERSION to 1.1.0"
```

- [ ] **Step 7: 确认 working tree 干净**

Run:
```bash
git status --short
```

Expected: 只剩 `?? .claude/`,无 modified 文件。

---

### Task 1: 注册 `/upload.js` 静态路由(预热)

**Files:**
- Modify: `src/web_stream.cpp:60-62`(在 `handle_style()` 附近新增)
- Modify: `src/web_stream.cpp:117`(注册路由)

先让路由先存在,即便 `data/upload.js` 还没写 — 这样后续 Task 上传 LittleFS 后能立即用浏览器验证 404 → 200 切换。

- [ ] **Step 1: 添加 handle_upload_js() 函数**

在 `src/web_stream.cpp` 中,找到 `handle_style()` 函数(约第 60 行),**紧接其后**添加:

```cpp
static void handle_upload_js() {
    serve_static_file("/upload.js");
}
```

- [ ] **Step 2: 在 web_stream_start() 中注册路由**

找到 `server.on("/style.css", handle_style);`(约第 117 行),**紧接下一行**添加:

```cpp
    server.on("/upload.js", handle_upload_js);
```

- [ ] **Step 3: 编译固件,确认无语法错误**

Run:
```bash
pio run -e esp32cam
```

Expected: `SUCCESS` 在末尾;无 error/warning 与本改动相关。RAM/Flash 用量与上次构建几乎相同(增量 ~50 字节)。

- [ ] **Step 4: 烧录新固件(OTA)**

Run:
```bash
pio run -e esp32cam -t upload
```

Expected: ESP-OTA 上传成功,设备在 `192.168.1.10` 重启。

- [ ] **Step 5: 验证 /upload.js 路由已注册(目前应返 404,因为 LittleFS 还没这文件)**

Run:
```bash
curl -i http://192.168.1.10/upload.js
curl -i http://192.168.1.10/style.css | head -3
```

Expected:
- `/upload.js` → `HTTP/1.1 404 Not Found` + body `Not Found`(来自 `serve_static_file` 的 `fs_exists` 失败分支 — 见 `web_stream.cpp:32`)
- `/style.css` → `HTTP/1.1 200 OK` + `Content-Type: text/css`(已知好的 sibling 路由,证明 `serve_static_file` 工作正常,且 `/upload.js` 的 404 来自我们注册的 handler 而非 WebServer 内置缺省 404)

- [ ] **Step 6: 提交**

```bash
git add src/web_stream.cpp
git commit -m "feat(web): register /upload.js static route"
```

---

### Task 2: 进度条 CSS 样式

**Files:**
- Modify: `data/style.css`(追加到文件末尾)

- [ ] **Step 1: 追加进度组件样式到 style.css 末尾**

打开 `data/style.css`,在文件**最末尾**追加:

```css
/* === 上传进度组件 === */
.upload-progress { margin: 12px 0; }
.upload-progress[data-state="idle"] { display: none; }

.upload-bar {
    position: relative;
    width: 100%;
    height: 24px;
    background: #16213e;
    border: 1px solid #0f3460;
    border-radius: 4px;
    overflow: hidden;
}
.upload-bar-fill {
    height: 100%;
    background: #0f3460;
    transition: width 100ms linear;
}
.upload-bar-pct {
    position: absolute;
    top: 0; left: 0; right: 0; bottom: 0;
    display: flex; align-items: center; justify-content: center;
    font-size: 13px;
    color: #fff;
    text-shadow: 0 1px 2px rgba(0,0,0,.6);
}

.upload-stats {
    margin-top: 6px;
    font-size: 13px;
    color: #888;
    font-family: "Cascadia Code", "Fira Code", monospace;
}

.upload-cancel, .upload-retry {
    margin-top: 8px;
    padding: 4px 12px;
    border: none;
    border-radius: 4px;
    background: #0f3460;
    color: #fff;
    cursor: pointer;
    font-size: 13px;
}
.upload-cancel:hover, .upload-retry:hover { background: #1a4a8a; }

/* 状态变体 */
.upload-progress[data-state="uploading"] .upload-retry { display: none; }
.upload-progress[data-state="uploading"] .upload-cancel { display: inline-block; }

.upload-progress[data-state="verifying"] .upload-cancel,
.upload-progress[data-state="verifying"] .upload-retry { display: none; }
.upload-progress[data-state="verifying"] .upload-bar-fill {
    animation: upload-pulse 1.5s ease-in-out infinite;
}

.upload-progress[data-state="success"] .upload-bar-fill { background: #2ecc71; }
.upload-progress[data-state="success"] .upload-cancel,
.upload-progress[data-state="success"] .upload-retry { display: none; }

.upload-progress[data-state="error"] .upload-bar-fill { background: #e94560; }
.upload-progress[data-state="error"] .upload-stats { color: #e94560; }
.upload-progress[data-state="error"] .upload-cancel { display: none; }
.upload-progress[data-state="error"] .upload-retry { display: inline-block; }

@keyframes upload-pulse {
    0%, 100% { opacity: 1; }
    50% { opacity: 0.5; }
}
```

- [ ] **Step 2: 提交**

```bash
git add data/style.css
git commit -m "feat(ui): add .upload-progress styles with data-state variants"
```

> 不在这一步烧 LittleFS — CSS 没有调用方,Task 6 之后一起刷。

---

### Task 3: `upload.js` 骨架 — DOM + XHR 启动 + 退出态

**Files:**
- Create: `data/upload.js`

本 Task 实现 `startUpload()` 的最小可走通路径:渲染 DOM、启动 XHR、把 onload/onerror 转成 onSuccess/onError 回调。速度/ETA/取消/重试在 Task 4–5 加。

- [ ] **Step 1: 创建 data/upload.js 文件,写入骨架**

```js
// === 通用文件上传组件 ===
// 单一入口: startUpload(opts) -> { abort() }
// 详见 docs/superpowers/specs/2026-06-07-ota-upload-progress-design.md §5

(function (global) {
    'use strict';

    var VERIFY_MIN_MS = 300;     // verifying 态最小驻留(出边)
    var WINDOW_MS = 1000;        // 速度滑窗
    var RENDER_MS = 100;         // DOM 节流间隔

    // ---- 工具:格式化 ----
    function fmtBytes(b) {
        if (b < 1024) return b + ' B';
        if (b < 1024 * 1024) return Math.floor(b / 1024) + ' KB';
        return (b / (1024 * 1024)).toFixed(2) + ' MB';
    }
    function fmtSpeed(bps) {
        if (!bps || bps <= 0) return '—';
        return fmtBytes(bps) + '/s';
    }
    function fmtEta(sec) {
        if (sec === null || sec === undefined) return '—';
        if (sec < 60) return '~' + sec + 's';
        var m = Math.floor(sec / 60);
        var s = sec % 60;
        return '~' + m + 'm ' + s + 's';
    }

    // ---- 主入口 ----
    function startUpload(opts) {
        if (!opts || !opts.url || !opts.file || !opts.mountEl) {
            throw new Error('startUpload: url/file/mountEl required');
        }
        var mountEl = opts.mountEl;

        // 防重入
        if (mountEl.dataset.uploadActive === '1') {
            return { abort: function () {} };
        }
        mountEl.dataset.uploadActive = '1';

        // 渲染 DOM
        var verifyingText = opts.verifyingText || '处理中…';
        mountEl.innerHTML =
            '<div class="upload-progress" data-state="uploading">' +
              '<div class="upload-bar">' +
                '<div class="upload-bar-fill" style="width:0%"></div>' +
                '<span class="upload-bar-pct">0%</span>' +
              '</div>' +
              '<div class="upload-stats">准备中…</div>' +
              '<button class="upload-cancel">取消</button>' +
              '<button class="upload-retry">重试</button>' +
            '</div>';

        var rootEl   = mountEl.querySelector('.upload-progress');
        var fillEl   = mountEl.querySelector('.upload-bar-fill');
        var pctEl    = mountEl.querySelector('.upload-bar-pct');
        var statsEl  = mountEl.querySelector('.upload-stats');
        var cancelEl = mountEl.querySelector('.upload-cancel');
        var retryEl  = mountEl.querySelector('.upload-retry');

        function setState(s) { rootEl.setAttribute('data-state', s); }

        // 构建 FormData
        var form = new FormData();
        form.append(opts.field || 'file', opts.file);

        // 启动 XHR
        var xhr = new XMLHttpRequest();
        xhr.open('POST', opts.url);

        xhr.onload = function () {
            finalize(parseResponse(xhr));
        };
        xhr.onerror = function () {
            finalize({ ok: false, kind: 'network', message: '网络错误' });
        };
        xhr.onabort = function () {
            release();
            if (opts.onAbort) opts.onAbort();
        };

        function parseResponse(x) {
            var status = x.status;
            var body = x.responseText;
            var json = null;
            try { json = JSON.parse(body); } catch (e) { /* ignore */ }
            if (status >= 200 && status < 300) {
                if (json && json.ok === true) return { ok: true, data: json };
                if (json && json.ok === false) {
                    return { ok: false, kind: 'http', message: json.error || 'unknown' };
                }
                if (!json) return { ok: false, kind: 'parse', message: '响应解析失败' };
                return { ok: true, data: json };
            }
            // 非 2xx
            if (json && json.error) {
                return { ok: false, kind: 'http', message: json.error };
            }
            return { ok: false, kind: 'http', message: 'HTTP ' + status };
        }

        function finalize(result) {
            release();
            if (result.ok) {
                setState('success');
                statsEl.textContent = '✓ 完成';
                if (opts.onSuccess) opts.onSuccess(result.data);
            } else {
                setState('error');
                statsEl.textContent = '✗ ' + result.message;
                if (opts.onError) opts.onError({ kind: result.kind, message: result.message });
            }
        }

        function release() {
            mountEl.dataset.uploadActive = '';
        }

        xhr.send(form);

        return {
            abort: function () { xhr.abort(); }
        };
    }

    global.startUpload = startUpload;
}(window));
```

> 这一版**没有**进度更新、没有取消按钮接线、没有 verifying 态切换 — 是最小骨架,验证基础路径。

- [ ] **Step 2: 提交骨架**

```bash
git add data/upload.js
git commit -m "feat(upload): skeleton startUpload() — DOM render + XHR send + result dispatch"
```

---

### Task 4: `upload.js` 进度算法 — 速度滑窗 / ETA / 节流 / 格式化集成

**Files:**
- Modify: `data/upload.js`

挂 `xhr.upload.onprogress`,维护样本环形缓冲算速度,二次 EMA 平滑 ETA,100 ms 节流刷 DOM。

- [ ] **Step 1: 在 startUpload 内部新增进度状态变量**

在 `data/upload.js` 中找到注释 `// 启动 XHR` 之前,**插入**以下变量声明(在 `setState` 函数之后):

```js
        // ---- 进度算法状态 ----
        var samples = [];              // [{t, loaded}, ...] 1s 滑窗
        var etaSmoothed = null;        // EMA 平滑后的 ETA
        var lastRenderTs = 0;
        var lastSnapshot = { loaded: 0, total: 0, speed: 0, eta: null };

        function onProgress(e) {
            if (!e.lengthComputable) {
                // 退化:走不确定进度条;Task 5 实现完整退化路径
                lastSnapshot = { loaded: e.loaded || 0, total: 0, speed: 0, eta: null };
                maybeRender(performance.now());
                return;
            }
            var t = performance.now();
            samples.push({ t: t, loaded: e.loaded });
            while (samples.length > 1 && (t - samples[0].t) > WINDOW_MS) samples.shift();

            var speed = 0;
            if (samples.length >= 2) {
                var first = samples[0], last = samples[samples.length - 1];
                var dt = (last.t - first.t) / 1000;
                if (dt > 0) speed = (last.loaded - first.loaded) / dt;
            }

            var eta = computeEta(e.total - e.loaded, speed);
            lastSnapshot = { loaded: e.loaded, total: e.total, speed: speed, eta: eta };
            maybeRender(t);
        }

        function computeEta(remaining, speed) {
            if (!speed || speed <= 0) return null;
            var raw = remaining / speed;
            etaSmoothed = (etaSmoothed === null) ? raw : (0.3 * raw + 0.7 * etaSmoothed);
            return Math.max(0, Math.round(etaSmoothed));
        }

        function maybeRender(t) {
            if (t - lastRenderTs < RENDER_MS) return;
            lastRenderTs = t;
            render();
        }

        function render() {
            var s = lastSnapshot;
            var pct = s.total > 0 ? Math.min(99, Math.floor(s.loaded / s.total * 100)) : 0;
            fillEl.style.width = pct + '%';
            pctEl.textContent = pct + '%';
            if (s.total > 0) {
                statsEl.textContent =
                    fmtBytes(s.loaded) + ' / ' + fmtBytes(s.total) +
                    '  ·  ' + fmtSpeed(s.speed) +
                    '  ·  ' + fmtEta(s.eta);
            } else {
                statsEl.textContent = fmtBytes(s.loaded) + '  ·  —  ·  —';
            }
        }
```

- [ ] **Step 2: 挂 xhr.upload.onprogress**

在 `data/upload.js` 中找到 `xhr.open('POST', opts.url);` 这一行,**紧接其下**插入:

```js
        xhr.upload.onprogress = onProgress;
```

- [ ] **Step 3: 提交进度算法**

```bash
git add data/upload.js
git commit -m "feat(upload): wire xhr.upload.onprogress — 1s sliding speed, EMA ETA, 100ms throttle"
```

---

### Task 5: `upload.js` 状态机 — verifying 最小驻留 + 取消 + 重试

**Files:**
- Modify: `data/upload.js`

实现 `[uploading]→[verifying]→[success/error]` 的状态机,verifying 最小驻留 300 ms,取消/重试按钮接线。

- [ ] **Step 1: 在 setState 之后新增 verifying 时间戳和切入逻辑**

在 `data/upload.js` 中找到 `function setState(s) { ... }`,**紧接其下**插入:

```js
        var verifyStartTs = null;

        function enterVerifying() {
            setState('verifying');
            verifyStartTs = performance.now();
            fillEl.style.width = '100%';
            pctEl.textContent = '100%';
            statsEl.textContent = '⟳ ' + verifyingText;
        }
```

- [ ] **Step 2: 挂 xhr.upload.onload(整段已传完)切到 verifying**

在 Task 4 添加的 `xhr.upload.onprogress = onProgress;` 这一行**之后**插入:

```js
        xhr.upload.onload = function () { enterVerifying(); };
```

- [ ] **Step 3: 改造 finalize 让它尊重 VERIFY_MIN_MS**

把现有 `function finalize(result) { ... }` **整段替换**为:

```js
        function finalize(result) {
            // 若已进入 verifying,保证最小驻留时间
            var delay = 0;
            if (verifyStartTs !== null) {
                var elapsed = performance.now() - verifyStartTs;
                delay = Math.max(0, VERIFY_MIN_MS - elapsed);
            }
            setTimeout(function () { applyFinal(result); }, delay);
        }

        function applyFinal(result) {
            release();
            if (result.ok) {
                setState('success');
                statsEl.textContent = '✓ 完成';
                if (opts.onSuccess) opts.onSuccess(result.data);
            } else {
                setState('error');
                statsEl.textContent = '✗ ' + result.message;
                if (opts.onError) opts.onError({ kind: result.kind, message: result.message });
            }
        }
```

- [ ] **Step 4: 接线取消按钮**

在 `xhr.send(form);` 这一行**之前**插入:

```js
        cancelEl.onclick = function () { xhr.abort(); };
```

- [ ] **Step 5: 接线重试按钮**

在 Step 4 紧接其后插入:

```js
        retryEl.onclick = function () {
            release();              // 先释放重入锁
            startUpload(opts);      // 用同一 opts 重新启动
        };
```

- [ ] **Step 6: 补成功态文案 — 让 onSuccess 决定 stats 文本**

在 `applyFinal` 函数中,把成功分支的 `statsEl.textContent = '✓ 完成';` **替换**为:

```js
                statsEl.textContent = '✓ 已完成';
```

> (这只是一行文案,保证用户即便没传 onSuccess 也能看到积极反馈;真正的业务消息由 onSuccess 在 mountEl 外部 DOM 中展示。)

- [ ] **Step 7: 提交状态机**

```bash
git add data/upload.js
git commit -m "feat(upload): verifying state with 300ms min dwell + cancel/retry wiring"
```

---

### Task 6: 接入 `panel_ota.htm`

**Files:**
- Modify: `data/panel_ota.htm`(整文件替换 — 现有版本仅 60 行)

- [ ] **Step 1: 整文件覆盖 panel_ota.htm**

先 `cat data/panel_ota.htm` 过一遍当前文件,确认没有本计划之外引入的内联 script/style(目前应只含 `<link rel="stylesheet" href="/style.css">` + 一个 `<script>` 块)。然后把 `data/panel_ota.htm` **整文件**替换为:

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<script src="/upload.js"></script>
<div class="panel">
<h2>固件更新</h2>
<div class="upload-zone">
    <input type="file" id="fw-input" accept=".bin">
    <button class="btn" onclick="uploadFirmware()">上传固件</button>
    <span id="fw-msg"></span>
</div>
<div id="progress-mount"></div>
<div id="ota-status">
    <span id="ota-msg"></span>
    <button class="btn btn-green" id="reboot-btn" style="display:none" onclick="reboot()">立即重启</button>
</div>
<p style="margin-top:12px;font-size:13px;opacity:0.6">
    上传 .bin 固件文件，校验通过后手动确认重启。若新固件启动失败，ESP32 会自动回滚。
</p>
<script>
function uploadFirmware() {
    var input = document.getElementById('fw-input');
    if (!input.files.length) return;
    if (!input.files[0].name.endsWith('.bin')) { alert('请选择 .bin 固件文件'); return; }

    document.getElementById('fw-msg').textContent = '';
    document.getElementById('ota-status').classList.remove('show');
    document.getElementById('reboot-btn').style.display = 'none';

    startUpload({
        url: '/api/ota/update',
        file: input.files[0],
        mountEl: document.getElementById('progress-mount'),
        verifyingText: '校验中…(写入 flash、SHA 校验)',
        onSuccess: function(j) {
            document.getElementById('fw-msg').textContent = '上传完成';
            document.getElementById('ota-msg').textContent = j.message;
            document.getElementById('reboot-btn').style.display = 'inline-block';
            document.getElementById('ota-status').classList.add('show');
        },
        onError: function(e) {
            document.getElementById('fw-msg').textContent = '上传失败';
            document.getElementById('ota-msg').textContent = '失败: ' + e.message;
            document.getElementById('reboot-btn').style.display = 'none';
            document.getElementById('ota-status').classList.add('show');
        }
    });
}
function reboot() {
    if (!confirm('确定重启设备？')) return;
    fetch('/api/ota/reboot', { method: 'POST' }).then(function() {
        document.getElementById('ota-msg').textContent = '设备正在重启...';
        document.getElementById('reboot-btn').style.display = 'none';
    });
}
</script>
</div>
```

- [ ] **Step 2: 提交**

```bash
git add data/panel_ota.htm
git commit -m "feat(ota): integrate /upload.js — progress bar + speed + ETA + cancel"
```

---

### Task 7: 接入 `panel_files.htm`

**Files:**
- Modify: `data/panel_files.htm`(整文件替换)

- [ ] **Step 1: 整文件覆盖 panel_files.htm**

先 `cat data/panel_files.htm` 过一遍,确认没有本计划之外引入的内联依赖。然后把 `data/panel_files.htm` **整文件**替换为:

```html
<!DOCTYPE html>
<meta charset="UTF-8">
<link rel="stylesheet" href="/style.css">
<script src="/upload.js"></script>
<div class="panel">
<h2>文件管理</h2>
<div class="upload-zone">
    <input type="file" id="file-input">
    <button class="btn" onclick="uploadFile()">上传</button>
    <span id="upload-msg"></span>
</div>
<div id="progress-mount"></div>
<table>
    <thead><tr><th>文件名</th><th>大小</th><th>操作</th></tr></thead>
    <tbody id="file-list"></tbody>
</table>
<script>
function loadFiles() {
    fetch('/api/fs/list').then(function(r) { return r.json(); }).then(function(files) {
        var tbody = document.getElementById('file-list');
        tbody.innerHTML = '';
        files.forEach(function(f) {
            var size = f.size < 1024 ? f.size + ' B' : (f.size / 1024).toFixed(1) + ' KB';
            tbody.innerHTML += '<tr><td>' + f.name + '</td><td>' + size + '</td><td><button class="btn btn-danger" onclick="deleteFile(\'' + f.name + '\')">删除</button></td></tr>';
        });
    });
}
function uploadFile() {
    var input = document.getElementById('file-input');
    if (!input.files.length) return;
    document.getElementById('upload-msg').textContent = '';
    startUpload({
        url: '/api/fs/upload',
        file: input.files[0],
        mountEl: document.getElementById('progress-mount'),
        onSuccess: function() {
            document.getElementById('upload-msg').textContent = '上传成功';
            input.value = '';
            loadFiles();
        },
        onError: function(e) {
            document.getElementById('upload-msg').textContent = '错误: ' + e.message;
        }
    });
}
function deleteFile(name) {
    if (!confirm('删除 ' + name + ' ？')) return;
    var form = new FormData();
    form.append('f', name);
    fetch('/api/fs/delete', { method: 'POST', body: form }).then(function(r) { return r.json(); }).then(function(j) {
        if (j.ok) loadFiles();
        else alert('删除失败: ' + j.error);
    });
}
loadFiles();
</script>
</div>
```

- [ ] **Step 2: 提交**

```bash
git add data/panel_files.htm
git commit -m "feat(files): integrate /upload.js — progress bar + speed + ETA + cancel"
```

---

### Task 8: 构建 LittleFS 镜像并烧录

**Files:** 无修改 — 仅构建 + 烧录验证。

- [ ] **Step 1: 检查 data/ 总大小,确认 < LittleFS 分区(~190 KB)**

Run:
```bash
du -bc data/ | tail -1
```

Expected: 总字节 < 25,000(当前约 16.5 KB + upload.js 约 4 KB)。

- [ ] **Step 2: 检查 upload.js 体积 ≤ 8 KB**

Run:
```bash
wc -c data/upload.js
```

Expected: ≤ 8192 字节(plan 修订:原 4 KB 估计过紧,骨架已 4.6 KB + Task 4/5 增量 ~2 KB ≈ 6.5 KB)。硬件实际可用空间远超此值:LittleFS 分区约 190 KB,本特性总占用 ~22 KB,余量 > 8 倍。如超过 8 KB,精简变量名 / 删注释。

- [ ] **Step 3: 构建 LittleFS 镜像**

Run:
```bash
pio run -e esp32cam -t buildfs
```

Expected: `Building file system image from 'data' directory to .pio/build/esp32cam/littlefs.bin` — SUCCESS。

- [ ] **Step 4: 通过 OTA 上传 LittleFS 镜像**

Run:
```bash
pio run -e esp32cam -t uploadfs
```

Expected: 上传成功,设备重启。

- [ ] **Step 5: 验证 /upload.js 现在返回 200**

Run:
```bash
curl -i http://192.168.1.10/upload.js | head -20
```

Expected:
- `HTTP/1.1 200 OK`
- `Content-Type: application/javascript`
- body 起始为 `// === 通用文件上传组件 ===`

- [ ] **Step 6: 验证 /style.css 仍有进度条样式**

Run:
```bash
curl -s http://192.168.1.10/style.css | grep -c "upload-progress"
```

Expected: ≥ 5(`.upload-progress` 出现在多个选择器中)。

---

### Task 9: 手动 UAT 验收 — 12 项检查表

**Files:** 无修改 — 仅验证。打开浏览器访问 `http://192.168.1.10/`,逐项操作并打勾。

> Spec §10.2 UAT 表的完整复制。每项失败要在 commit message 中描述并新建修复 commit。

#### 主流程

- [ ] **UAT #1: OTA 上传 1.5 MB 正常固件**
  操作:固件更新 tab → 选 `.pio/build/esp32cam/firmware.bin` → 上传固件
  期望:进度条平滑前进;速度落在 50–500 KB/s;ETA 单调递减(允许小幅抖动);100% → "校验中…(写入 flash、SHA 校验)" **可观察到至少 1 秒** → 成功绿 + "[立即重启]" 出现

- [ ] **UAT #2: 文件管理上传 10 KB 配置**
  操作:文件管理 tab → 选一个本地 < 10 KB 的小文件(如 `data/index.html`)→ 上传
  期望:进度瞬间到 100% → "处理中…" **可见 ≥ 300 ms**(感知到一闪) → 成功 → 文件列表自动刷新出现新文件

- [ ] **UAT #3: 上传一半点取消**
  操作:同 UAT #1 上传固件,进度 ~50% 时点 [取消]
  期望:进度区消失;立即再次点 [上传固件] 同一文件成功

- [ ] **UAT #4: 上传中断 WiFi 5 秒再连**
  操作:开始 UAT #1 上传,~50% 时手动关闭电脑 WiFi 5 秒后重连
  期望:红色进度 + "✗ 网络错误" + [重试] 按钮出现;点 [重试] 重新上传成功

- [ ] **UAT #5: OTA 选非 `.bin` 后缀**
  操作:固件更新 tab → 选一个 `.txt` 文件 → 上传固件
  期望:弹出 `alert("请选择 .bin 固件文件")`;不发请求;进度区不出现

- [ ] **UAT #6: OTA 上传一个改名的 .bin(无效固件)**
  操作:把 `data/index.html` 复制并改名为 `fake.bin` → 固件更新上传
  期望:100% → "校验中…" → 红色 + "✗ 校验失败" + [重试]

#### 边界 / 并发

- [ ] **UAT #7: 上传中再次点 [上传]**
  操作:开始 UAT #1,~30% 时再次点击 [上传固件]
  期望:第二次被忽略(`dataset.uploadActive` 防重入),当前进度不打断,无新 XHR 启动(浏览器 DevTools → Network 验证)

- [ ] **UAT #8: 上传中切到其它 tab**
  操作:开始 UAT #1,~30% 时切到"状态"或"文件管理" tab
  期望:iframe 切换销毁文档,XHR 自动 abort;切回"固件更新" tab,面板初态干净(无残留进度条)

- [ ] **UAT #9: OTA 成功后点 [立即重启]**
  操作:UAT #1 成功后点 [立即重启]
  期望:设备重启;~10 秒后 `curl -s http://192.168.1.10/api/sysinfo | python -c "import sys, json; print(json.load(sys.stdin)['version'])"` 返回 `1.1.0`(由 Task 0 Step 6 写入 `config.h`)。

- [ ] **UAT #10: 上传期间观察其它 API**
  操作:开始 UAT #1,期间另一终端 `watch -n 0.5 'curl -s --max-time 2 http://192.168.1.10/api/status'`
  期望:上传期间 `/api/status` 阻塞(已知 ESP32 WebServer 单线程限制),上传完恢复。**非新功能引入的回归**,记录现象即可,不是失败。

#### 风险点回归

- [ ] **UAT #11: OTA 取消后立即再传一个有效固件 — 验证风险点 #1**
  操作:UAT #3 完成后(取消过一次)立即再传完整 1.5 MB 固件
  期望:成功。**失败信号**:若进入 error 态且消息为 "OTA初始化失败" 或类似服务端 500 → 风险 #1 实际发生 → 必须在 `src/web_api.cpp` 的 `if (upload.status == UPLOAD_FILE_START) {` 之后、`if (!Update.begin())` 之前补一行 `Update.abort();`,重新烧固件,重测 UAT #11 通过。

- [ ] **UAT #12: 文件管理上传 a.txt → 取消 → 上传 b.txt — 验证风险点 #2**
  操作:文件管理 tab,创建本地 `a.txt`(任意内容)开始上传,中途点 [取消];立即创建并上传 `b.txt`
  期望:`b.txt` 上传成功;**`a.txt` 半文件残留可见**(在文件列表中)— 这是 spec 已接受的行为,文档已说明。用户可手动 [删除]。

#### 完成

- [ ] **Step Final: 标记 UAT 通过并 push**

UAT 全过后:

```bash
git log --oneline -15
git push
```

Expected: 推送成功;PR 描述中粘贴 UAT 12 项打勾结果。

---

## 风险与回滚

- **如果 Task 1 的路由编译失败**:回滚 `git checkout src/web_stream.cpp`;检查是否漏掉了 `serve_static_file` 的前置声明位置(它在文件中段)。
- **如果 Task 8 的 buildfs 失败**(LittleFS 镜像超大):删 spec 之外的临时文件;`upload.js` 精简到 < 7 KB。
- **如果 UAT #11 失败**(OTA 取消后无法再传):按 UAT #11 描述补 `Update.abort();`,这是 spec §8 风险点 #1 的预案,**不**视为 plan 失败。

## 关键不变量

- `src/web_api.cpp` 全程不动(可用 `git diff src/web_api.cpp` 验证为空 — 排除 UAT #11 触发的 `Update.abort()` 那一行)。
- `src/config.h` 全程不动(同上)。
- `data/upload.js` 体积 ≤ 8 KB(plan 修订;原 spec 估 4 KB 过紧,实际 ~6.5 KB,硬件可用 190 KB 余量充足)。
- 任何时刻 working tree 干净后才能开始下一 Task。
