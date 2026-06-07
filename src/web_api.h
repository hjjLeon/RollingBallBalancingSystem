#pragma once
#include <WebServer.h>

void web_api_register(WebServer& server);

// === 校准心跳（tasks.cpp 读取以判定超时）===
// 定义在 web_api.cpp（file-scope，非 static — static 会限内部链接）
extern volatile unsigned long g_last_calib_heartbeat_ms;
extern volatile unsigned long g_last_calib_hb_value_ms;   // 客户端最近发的 hb 值

// === PID 积分重置请求（web_api.cpp 调，tasks.cpp 真正实现并消费 flag）===
// 定义在 tasks.cpp（外部链接，非 static）
void pid_reset_i_request();
