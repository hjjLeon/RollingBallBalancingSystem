# OTA / 文件上传 进度条与速度反馈 — 设计文档

## 1. 概述

为 ESP32-CAM 滚球平衡系统 Web 界面的两个上传入口 —— 固件更新 (`panel_ota.htm`) 和文件管理 (`panel_files.htm`) —— 增加上传进度反馈。改动**以前端为主**:抽取一个公共 JS 组件 `upload.js`,在两个面板中复用;后端仅需在 `web_stream.cpp` 中新增一条静态文件路由(4 行)以暴露 `/upload.js`,**业务逻辑(`web_api.cpp`)零改动**。

显示元素:实时进度条 + 百分比 + 实时速度 (KB/s) + 已传/总量 + 预计剩余时间 (ETA)。100% 之后到服务端响应回来之间显示"校验中…"伪忙状态(至少可见 300 ms)。支持取消。

## 2. 范围与文件变更清单

| 文件 | 操作 | 说明 |
|------|------|------|
| `data/upload.js` | **新增** | 通用上传组件,导出 `startUpload(opts)` 函数 |
| `data/style.css` | 修改 | 新增进度条 / 状态变体样式(`.upload-progress` 及 `data-state` 变体) |
| `data/panel_ota.htm` | 修改 | 引用 `upload.js`,简化为薄壳调用;增加 `#progress-mount` 容器 |
| `data/panel_files.htm` | 修改 | 引用 `upload.js`,简化为薄壳调用;增加 `#progress-mount` 容器 |
| `src/web_stream.cpp` | 修改(微) | **新增 4 行**:`handle_upload_js()` 静态文件 handler + `server.on("/upload.js", ...)` 路由注册。复用现有 `serve_static_file()` 与 `get_content_type()`(`.js` MIME 已支持)。 |
| `src/web_api.cpp` | 已 prep(基线) | 业务逻辑变更已通过特性 baseline 完成:`g_ota_ok`/`g_ota_msg` 状态变量拆出(因 multipart 上传不能在 `UPLOAD_FILE_WRITE` 阶段直接 `server.send()`)。本特性 plan Task 0 把它作为 baseline commit 入分支,后续不再改动。 |
| `src/config.h` | 已 prep(基线) | `FW_VERSION` 已通过 Task 0 baseline commit 由 1.0.0 升至 1.1.0。本特性不另外新增宏。 |

`web_stream.cpp` 新增代码:
```cpp
static void handle_upload_js() {
    serve_static_file("/upload.js");
}
// 在 web_stream_start() 中,与其它静态路由并列:
server.on("/upload.js", handle_upload_js);
```

依赖:浏览器原生 `XMLHttpRequest`,无第三方库。

## 3. 架构与数据流

```
panel_ota.htm  / panel_files.htm
  ├─ <script src="/upload.js"></script>      ← 共享组件
  └─ uploadXxx() {
       startUpload({url, file, mountEl, verifyingText, onSuccess, onError, onAbort})
     }
                  ↓
upload.js
  ├─ 在 mountEl 内渲染 .upload-progress DOM
  ├─ 创建 XMLHttpRequest,POST FormData(file)
  ├─ xhr.upload.onprogress → 1s 滑窗速度、ETA 平滑、100ms DOM 节流
  ├─ xhr.onload → 解析 JSON、切到 success/error 状态
  ├─ xhr.onerror → 切到 error 状态(kind:'network')
  ├─ xhr.onabort → 切到 idle、回调 onAbort
  └─ 返回 {abort()} 句柄
                  ↓
POST /api/ota/update  或  POST /api/fs/upload
                  ↓
ESP32 WebServer(后端实现完全不变)
```

## 4. UI 设计

### 4.1 视觉状态

idle 态:进度条不显示,只有文件选择和上传按钮。

上传中(`data-state="uploading"`):
```
[选择文件]  fw_v1.2.0.bin   [上传] [取消]
┌──────────────────────────────────────┐
│██████████████░░░░░░░░░░░░░░░░░░░  43%│
└──────────────────────────────────────┘
658 KB / 1.50 MB  ·  186 KB/s  ·  ~4s
```

校验中(`data-state="verifying"`):
```
┌──────────────────────────────────────┐
│████████████████████████████████ 100% │
└──────────────────────────────────────┘
⟳ 校验中…(写入 flash、SHA 校验)
```

成功(`data-state="success"`):进度条切绿,文案显示成功消息,OTA 面板继续展示 `[立即重启]` 按钮(原有行为)。

失败(`data-state="error"`):进度条切红,显示错误消息,出现 `[重试]` 按钮。

### 4.2 DOM 结构

```html
<div class="upload-progress" data-state="idle|uploading|verifying|success|error">
  <div class="upload-bar">
    <div class="upload-bar-fill" style="width:43%"></div>
    <span class="upload-bar-pct">43%</span>
  </div>
  <div class="upload-stats">658 KB / 1.50 MB · 186 KB/s · ~4s</div>
  <button class="upload-cancel">取消</button>  <!-- 仅 uploading 状态显示 -->
  <button class="upload-retry">重试</button>   <!-- 仅 error 状态显示 -->
</div>
```

`mountEl` 由调用方提供(挂载点),组件首次启动时往 `mountEl.innerHTML` 写入上述结构。

### 4.3 配色

| 状态 | 进度条颜色 | 文字色 | 来源 |
|------|-----------|--------|------|
| uploading | `#0f3460` 蓝 | `#e0e0e0` | 复用现有 `.btn` 蓝 |
| verifying | `#0f3460` 蓝 + 脉动动画 | `#e0e0e0` | CSS keyframes,2 秒一个周期 |
| success | `#2ecc71` 绿 | `#e0e0e0` | 复用现有 `.btn-green` 绿 |
| error | `#e94560` 红 | `#e94560` | 复用现有 `.btn-danger` 红 |

不引入新色变量,完全复用 `style.css` 既有调色板。

## 5. `upload.js` 公共 API

### 5.1 函数签名

```js
// 启动一次上传。返回控制句柄。
// 同一 mountEl 同一时刻只允许一个上传(用 dataset.uploadActive 防重入)。
function startUpload(opts) -> { abort() }
```

### 5.2 `opts` 字段

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `url` | string | ✓ | POST 目标 |
| `file` | File | ✓ | 来自 `<input type="file">` |
| `field` | string | ✗ | FormData 字段名,默认 `"file"` |
| `mountEl` | HTMLElement | ✓ | 进度组件挂载点 |
| `verifyingText` | string | ✗ | 100% 后的文本,默认 `"处理中…"` |
| `onSuccess` | (json) => void | ✗ | 服务端 2xx 且 JSON `ok:true` |
| `onError` | (err) => void | ✗ | 任何失败,`err = {kind, message}` |
| `onAbort` | () => void | ✗ | 用户点了取消 |

### 5.3 `err.kind` 枚举

| kind | 触发 | message |
|------|------|---------|
| `"http"` | 非 2xx 响应,或 2xx body `ok:false` | `json.error` 或 `"HTTP " + status` |
| `"network"` | XHR `onerror` | `"网络错误"` |
| `"parse"` | 响应非合法 JSON | `"响应解析失败"` |
| `"timeout"` | XHR `ontimeout`(保留接口,当前不启用) | `"超时"` |

### 5.4 调用方写法 — `panel_ota.htm`

```js
var ctl = null;
function uploadFirmware() {
  var input = document.getElementById('fw-input');
  if (!input.files.length) return;
  if (!input.files[0].name.endsWith('.bin')) { alert('请选择 .bin 固件文件'); return; }

  ctl = startUpload({
    url: '/api/ota/update',
    file: input.files[0],
    mountEl: document.getElementById('progress-mount'),
    verifyingText: '校验中…(写入 flash、SHA 校验)',
    onSuccess: function(j) {
      document.getElementById('ota-msg').textContent = j.message;
      document.getElementById('reboot-btn').style.display = 'inline-block';
      document.getElementById('ota-status').classList.add('show');
    },
    onError: function(e) {
      document.getElementById('ota-msg').textContent = '失败: ' + e.message;
      document.getElementById('ota-status').classList.add('show');
    }
  });
}
```

### 5.5 调用方写法 — `panel_files.htm`

```js
function uploadFile() {
  var input = document.getElementById('file-input');
  if (!input.files.length) return;
  startUpload({
    url: '/api/fs/upload',
    file: input.files[0],
    mountEl: document.getElementById('progress-mount'),
    // verifyingText 用默认 "处理中…"
    onSuccess: function() { input.value = ''; loadFiles(); },
    onError: function(e) { alert('上传失败: ' + e.message); }
  });
}
```

### 5.6 取消与重试按钮归属

取消按钮和重试按钮**都由 `upload.js` 自己渲染并自己绑事件**,调用方无需关心。组件内部保留 `opts` 的引用,重试 = 重新执行 `startUpload(opts)`。

**`ctl` 句柄的生命周期**:`startUpload()` 返回的 `{abort()}` 只对**本次** XHR 有效。一旦本次到达 `success`/`error`/`abort` 终态(无论是用户点取消、服务端返结果、还是用户点了 [重试] 后内部启动了下一次上传),旧的 `ctl.abort()` 调用将变成 no-op。调用方若需要随时取消最新的一次上传,应该信任**组件内置的 [取消] 按钮**,而不是缓存自己拿到的 `ctl`。

## 6. 内部算法

### 6.1 速度:1 秒固定时间窗滑动平均

```js
const WINDOW_MS = 1000;
const samples = []; // [{t, loaded}, ...]

function onProgress(t, loaded) {
  samples.push({t, loaded});
  while (samples.length > 1 && (t - samples[0].t) > WINDOW_MS) samples.shift();

  if (samples.length >= 2) {
    const first = samples[0], last = samples[samples.length - 1];
    const dt = (last.t - first.t) / 1000;
    speed = (last.loaded - first.loaded) / dt; // bytes/s
  }
}
```

选固定时间窗而不是 EMA:可解释性优先。"最近 1 秒"用户能直观理解,出问题时窗口大小一眼可调。

### 6.2 ETA:二次平滑

原始 ETA 在速度抖动时跳动难看,再过一层 EMA(α = 0.3)后取整秒输出:

```js
let etaSmoothed = null;
function computeEta(remaining, speed) {
  if (!speed || speed <= 0) return null;
  const raw = remaining / speed;
  etaSmoothed = etaSmoothed === null ? raw : (0.3 * raw + 0.7 * etaSmoothed);
  return Math.max(0, Math.round(etaSmoothed));
}
```

ETA 允许平滑,因为它本就是个估计;但**速度数字必须诚实**,所以速度不做二次平滑。

### 6.3 DOM 更新:100 ms 节流

`onprogress` 每秒触发 20–50 次,但人眼对 100 ms 以下文本变化感知不到。每次 `onprogress` 都更新内部 samples,但 DOM 渲染只在 ≥100 ms 间隔触发:

```js
const RENDER_MS = 100;
let lastRender = 0;
function maybeRender(t) {
  if (t - lastRender < RENDER_MS) return;
  lastRender = t;
  render();
}
```

不用 `requestAnimationFrame` — RAF 节奏与 100 ms 不对齐反而引入耦合,直接用 `performance.now()` 比较更可控。

### 6.4 显示格式化

| 量 | 规则 | 示例 |
|----|------|------|
| 字节 | `<1024` B; `<1024²` KB(整数); `≥1024²` MB(2 位小数) | `658 KB`, `1.50 MB` |
| 速度 | 同上 + `/s` | `186 KB/s` |
| ETA | `<60` → `~Ns`; `≥60` → `~Mm Ns` | `~4s`, `~1m 12s` |
| % | `Math.floor(loaded/total*100)`,封顶 99 | `43%` |

百分比用 `floor` 而非 `round`:防止 99.5% → 100% 让"100%→校验中"的状态切换显得突兀。100% 只在 `loaded === total` 时显示。

### 6.5 状态切换时序

```
[idle]
  ↓ startUpload()
[uploading]      onprogress 持续更新
  ↓ xhr.upload.onload(loaded===total),记录 verifyStartTs
[verifying]      进度条钉 100%、文案 verifyingText、速度/ETA 行清空
  ↓ xhr.onload(ok:true)         ↓ xhr.onload(ok:false) / onerror
[success]                       [error]
                ↑
                两条转出都受 VERIFY_MIN_MS = 300 ms 保护(见 6.6)
                注:进入 verifying 是即时的(loaded===total 时立刻切),floor 只作用在 verifying → success/error 这条出边上
```

`[verifying]` 阶段不显示速度/ETA — 数据已全部送出,继续显示的"速度"会衰减到 0,反而误导。

### 6.6 校验态最小驻留时间

`xhr.upload.onload` 触发后,立即切到 `verifying`。但如果 `xhr.onload`(整个响应)在极短时间内紧接而来(典型场景:上传 10 KB 小文件,服务端写入瞬间完成),用户会看到 "verifying" 状态闪烁一帧就跳走,反而比"什么都没有"更糟。

为此引入最小驻留时间 `VERIFY_MIN_MS = 300`:

```js
const VERIFY_MIN_MS = 300;
let verifyStartTs = null;

function onUploadLoad() {                 // xhr.upload.onload
  setState('verifying');
  verifyStartTs = performance.now();
}

function onResponse(result) {              // xhr.onload / onerror 内部
  const elapsed = performance.now() - verifyStartTs;
  const delay = Math.max(0, VERIFY_MIN_MS - elapsed);
  setTimeout(() => finalize(result), delay);
}
```

效果:
- 大固件(verifying 真实 3–8 秒):`delay = 0`,即时切换,无额外等待。
- 小文件(verifying 真实 10 ms):`delay ≈ 290 ms`,凑齐 300 ms 才切换,用户能感知到"校验中"。

### 6.7 退化:`lengthComputable === false`

FormData 上传时 `e.lengthComputable` 永远为 true,理论上不会触发。但 `upload.js` 内部仍保留分支:此时进度条改为不确定进度条(纯 CSS 流动条纹),速度/ETA 显示 `—`。

## 7. 错误处理

| 触发条件 | UI 表现 | `onError.err` |
|---------|---------|---------------|
| `xhr.onerror`(网络断、TCP RST) | 进度条变红,`✗ 网络错误`,[重试] | `{kind:'network', message:'网络错误'}` |
| 非 2xx,响应是合法 JSON | 红,`✗ <json.error>`,[重试] | `{kind:'http', message: json.error}` |
| 非 2xx,响应非 JSON | 红,`✗ HTTP <status>`,[重试] | `{kind:'http', message:'HTTP '+status}` |
| 2xx,`JSON.parse` 抛 | 红,`✗ 响应解析失败`,[重试] | `{kind:'parse', message:'响应解析失败'}` |
| 2xx,`ok:false` | 红,`✗ <json.error>`,[重试] | `{kind:'http', message: json.error}` |

> 当前后端实际行为:`/api/ota/update` 失败时返 **HTTP 500** + `ok:false`,`/api/fs/upload` 失败时返 **HTTP 507** + `ok:false`。前端将"2xx + ok:false"和"非 2xx + ok:false"归为同一 `kind:'http'`,行为一致 — 用户看到的就是"`json.error` 描述了什么"。

## 8. 取消语义

```
用户点 [取消]
  → ctl.abort()
  → xhr.abort()
      ├─ xhr.onabort 触发(不触发 onload/onerror)
      └─ TCP 连接断
  → 组件:清空进度区、释放 dataset.uploadActive、调 onAbort
  → 后端:ESP32 WebServer 检测到流断,退出当前 multipart 处理
```

**已知风险**:

1. **OTA 取消后引擎残留**。`Update` 对象在 `begin()` 之后、`end()` 之前如果连接断,处于"未关闭"状态。Arduino-ESP32 的 `Update.begin()` 实现内部会先 `_reset()`,**应该**能恢复。本设计**不预先**加 `Update.abort()`,等 UAT 实测;若发现下次上传失败,补一行 `Update.abort()` 到 `UPLOAD_FILE_START` 之前(单行改动)。
2. **LittleFS 留半文件**。取消时 `g_upload_file` 没走 `.close()`(下次 `LittleFS.open(path, "w")` 会析构旧句柄并截断同名文件),但**异名**取消会留下半文件占空间。本设计接受这一点,不做清理 — 用户可在文件列表手动删。

## 9. 不做的(YAGNI)

- ❌ 服务端进度端点 + 轮询:ESP32 `WebServer` 单线程,上传期间其它请求阻塞,轮询拿不到中间值。
- ❌ WebSocket 推送:同样的单线程问题,且引入整个推送通道,投入产出比极差。
- ❌ 后端 `/api/*/abort` 端点:依赖"下次上传自动覆盖/重置"已足够干净。
- ❌ 断点续传(Range / 分片):OTA 后端不支持,且 1.5 MB 在局域网内 5 秒以内传完,需求不强。
- ❌ Web Component / 第三方框架:现有代码风格是原生 DOM + 普通 JS 函数,引入 Custom Element 会破坏一致性。
- ❌ 自动重试:网络断后由用户点 [重试];自动重试会让"用户拔了网想取消"的场景反复触发。
- ❌ 上传超时:暂设 `xhr.timeout = 0`(无超时)。`upload.js` 保留 `kind:'timeout'` 错误分类,但当前不启用。

## 10. 测试策略

### 10.1 自动化测试

- **后端代码不动**,现有 C++ 单元测试覆盖不变,**不新增**。
- **前端 JS 当前无测试基础设施**(项目 `test/` 下只有 PlatformIO host-side C++ 测试)。为单个组件搭一套 JS 测试框架投入产出比差,**不新增**。

### 10.2 手动 UAT 检查表

UAT 全部通过为本特性合并门槛。

| # | 场景 | 期望 |
|---|------|------|
| 1 | OTA 上传 1.5 MB 正常固件 | 进度条平滑;速度落在 50–500 KB/s;ETA 单调递减(允许小幅抖动);100% → "校验中…(写入 flash、SHA 校验)" **可观察到至少 1 秒**(因 SHA 校验慢) → 成功绿 + [立即重启] |
| 2 | 文件管理上传 10 KB 配置 | 进度可能瞬间到 100% → "处理中…" **可见 ≥ 300 ms**(由 `VERIFY_MIN_MS` 保证) → 成功 → 文件列表刷新 |
| 3 | 上传 50% 时点 [取消] | 进度区消失;立即同一文件重新上传成功 |
| 4 | 上传中断 WiFi 5 秒再连 | 红色 + "网络错误" + [重试];点 [重试] 成功 |
| 5 | OTA 选非 `.bin` 后缀 | 前端 `alert` 拦截,不发请求,进度区不出现 |
| 6 | OTA 上传一个改名的 .bin(无效固件) | 100% → "校验中…" → 红色 + "校验失败" + [重试] |
| 7 | 上传中再次点 [上传] | 第二次被忽略(`dataset.uploadActive` 防重入),当前进度不打断 |
| 8 | 上传中切到其它 tab | iframe 切换销毁文档,XHR 自动 abort;切回来面板初态干净 |
| 9 | OTA 成功后点 [立即重启] | 设备重启;启动后 `/api/sysinfo` 返新 `FW_VERSION` |
| 10 | 上传期间 `curl /api/status` | 上传期间阻塞(已知 ESP32 WebServer 限制),上传完恢复;非新功能引入的回归 |
| 11 | OTA 取消后立即再传一个有效固件 | 成功 — 验证风险点 #1。**失败信号**:若 [重试] 区域出现错误文本 `OTA初始化失败` 或类似服务端 500,即视为风险 #1 实际发生 → 必须在 `web_api.cpp` 的 `UPLOAD_FILE_START` 之前补一行 `Update.abort();` 并重测。 |
| 12 | 文件管理上传 `a.txt` → 取消 → 上传 `b.txt` | `b.txt` 上传成功;`a.txt` 半文件残留可见(接受,文档中已说明) |

### 10.3 验证 `upload.js` 体积

`platformio run -t buildfs` 后查看 `data/upload.js` 在 LittleFS 镜像中占用,目标 ≤ 8 KB(压缩前;原 4 KB 估计过紧,plan 阶段修订为 8 KB)。

**分区上下文**:`platformio.ini` 中 `board_build.partitions = min_spiffs.csv`,LittleFS 分区约 **190 KB**。当前 `data/` 总占用约 **16.5 KB**(6 个文件),加 ~8 KB `upload.js` 后约 24 KB,余量 > 7 倍,**无空间风险**。OTA 双 app 分区各 ~1.9 MB,与 `OTA_MAX_FW_SIZE = 1.5 MB` 一致。

## 11. 风险一览

| # | 风险 | 影响 | 缓解 |
|---|------|------|------|
| 1 | OTA 取消后下次 `Update.begin()` 失败 | 用户必须重启设备才能再次 OTA | UAT #11 验证;如失败补 `Update.abort()` 单行 |
| 2 | LittleFS 异名取消留半文件 | 占用 FS 空间 | 用户可手动删;文档中说明 |
| 3 | ESP32 上传期间阻塞其它 API | 上传 5 秒内 `/api/status` 等无响应 | 既有限制,非新引入;无需缓解 |
| 4 | 浏览器内存:大文件 `FormData` 把整文件加载进内存 | 1.5 MB 固件无碍,> 100 MB 文件不适用 | 项目最大文件 1.5 MB(`OTA_MAX_FW_SIZE`),不构成实际问题 |

## 12. 验收标准

特性完成的判据:

1. `data/upload.js`、修改后的 `data/style.css`、`data/panel_ota.htm`、`data/panel_files.htm` 已提交。
2. `src/web_stream.cpp` 仅新增 1 个 handler 函数 + 1 行 `server.on("/upload.js", ...)` 注册(共 4 行,见 §2);**`src/` 下其它 `.cpp` / `.h` 文件未被本特性额外修改**(`web_api.cpp` / `config.h` 的 Task 0 prep commits 是 baseline,不计;可用 `git diff <branch-base>..HEAD -- src/ ':!src/web_stream.cpp'` 排除 Task 0 后验证为空)。
3. 第 10.2 节 12 项 UAT 全部通过,并在 PR 描述中逐项打勾。
4. `pio run -e esp32cam -t buildfs` 成功,生成的 LittleFS 镜像可上传。
5. `data/upload.js` 体积 ≤ 8 KB(未压缩;原 spec 估 4 KB 过紧,plan `b76d7c4` 修订为 8 KB,实测 7951 B)。
6. 浏览器直接 `GET http://<device>/upload.js` 返回 200 + `application/javascript`(回归 §2 新增路由)。
