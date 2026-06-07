# 日志功能 web smoke 清单

实施后,设备 + 浏览器手动验证以下步骤,全部 OK 才算 Done。

> **状态**: 待用户在设备上手动跑(本机无 ESP32 设备直连,自动化无法做 web smoke)。

## 烧录

```bash
pio run -e esp32cam -t upload
pio run -e esp32cam -t uploadfs
```

## 串口监控

```bash
pio device monitor -e esp32cam
```

期望看到:

```
[log] created /log.txt
[log] init OK, threshold=INFO
```

## web 验证 (浏览器开 `http://<IP>/`)

切到「日志」tab。

- [ ] 1. 页面加载,日志内容出现(空或 boot 日志)
- [ ] 2. 切到「自动刷新」,pre 底端有新行追加 (触发 web 请求或 boot 日志)
- [ ] 3. 改级别下拉为 DEBUG,提示"级别已存: DEBUG",状态栏更新
- [ ] 4. 改级别为 WARN,DEBUG/INFO 行不再出现
- [ ] 5. 重启设备,级别仍是上一步选的值 (NVS 持久化)
- [ ] 6. 点「下载」按钮,浏览器保存 `log.txt`,文件内容与页面一致
- [ ] 7. 点「清空」,确认对话框,确认后 pre 变空,刷新仍空
- [ ] 8. 切到「文件管理」,对 `style.css` 点「下载」,浏览器保存;`index.html` 同理
- [ ] 9. 在「日志」tab 切到「自动刷新」,pre 底端有新行追加,说明 rewind + 自动刷新都工作

## 性能

- [ ] 写 ~5KB 日志,刷新页面 < 100ms
- [ ] boot 启动后 5 秒内可访问 web
- [ ] 写日志时控制循环不被拖慢(球位置仍流畅更新)
