// === 通用文件下载触发器 ===
// 用法: triggerDownload({ url: '/api/logs/download', filename: 'log.txt' });
(function (global) {
    'use strict';
    function triggerDownload(opts) {
        if (!opts || !opts.url) throw new Error('triggerDownload: url required');
        var a = document.createElement('a');
        a.href = opts.url;
        a.download = opts.filename || '';
        a.style.display = 'none';
        document.body.appendChild(a);
        a.click();
        document.body.removeChild(a);
    }
    global.triggerDownload = triggerDownload;
}(window));
