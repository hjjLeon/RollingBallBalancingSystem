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
