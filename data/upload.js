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

        var verifyStartTs = null;

        function enterVerifying() {
            setState('verifying');
            verifyStartTs = performance.now();
            fillEl.style.width = '100%';
            pctEl.textContent = '100%';
            statsEl.textContent = '⟳ ' + verifyingText;
        }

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

        // 构建 FormData
        var form = new FormData();
        form.append(opts.field || 'file', opts.file);

        // 启动 XHR
        var xhr = new XMLHttpRequest();
        xhr.open('POST', opts.url);
        xhr.upload.onprogress = onProgress;
        xhr.upload.onload = function () { enterVerifying(); };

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
                statsEl.textContent = '✓ 已完成';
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

        cancelEl.onclick = function () { xhr.abort(); };
        retryEl.onclick = function () {
            release();              // 先释放重入锁
            startUpload(opts);      // 用同一 opts 重新启动
        };

        xhr.send(form);

        return {
            abort: function () { xhr.abort(); }
        };
    }

    global.startUpload = startUpload;
}(window));
