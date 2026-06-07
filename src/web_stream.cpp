#include "web_stream.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include "img_converters.h"
#include "camera.h"
#include "debug.h"
#include "state.h"
#include "fs_manager.h"
#include "web_api.h"

static WebServer server(80);

#ifndef WIFI_SSID
#define WIFI_SSID "your-ssid"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "your-pass"
#endif

// --- 静态文件服务 ---
static String get_content_type(const String& path) {
    if (path.endsWith(".htm") || path.endsWith(".html")) return "text/html";
    if (path.endsWith(".css")) return "text/css";
    if (path.endsWith(".js")) return "application/javascript";
    return "text/plain";
}

static void serve_static_file(const char* path) {
    if (!fs_exists(path)) {
        server.send(404, "text/plain", "Not Found");
        return;
    }
    String content = fs_read(path);
    server.send(200, get_content_type(path), content);
}

// --- 页面路由 ---
static void handle_root() {
    serve_static_file("/index.html");
}

static void handle_panel_status() {
    serve_static_file("/panel_status.htm");
}

static void handle_panel_files() {
    serve_static_file("/panel_files.htm");
}

static void handle_panel_ota() {
    serve_static_file("/panel_ota.htm");
}

static void handle_panel_sysinfo() {
    serve_static_file("/panel_sysinfo.htm");
}

static void handle_panel_log() {
    serve_static_file("/panel_log.htm");
}

static void handle_panel_settings() {
    serve_static_file("/panel_settings.htm");
}

static void handle_download_js() {
    serve_static_file("/download.js");
}

static void handle_style() {
    serve_static_file("/style.css");
}

static void handle_upload_js() {
    serve_static_file("/upload.js");
}

// --- /lib/* 通配路由（uPlot 等 vendor 资源） ---
// mklittlefs 把 /lib/ 当真子目录存文件，所以原样传 server.uri() 即可
static void handle_lib_assets() {
    String path = server.uri();   // e.g. "/lib/uPlot.min.css"
    if (!path.startsWith("/lib/")) {
        server.send(404, "text/plain", "Not Found");
        return;
    }
    // 路径原样查 fs（mklittlefs 写 image 时已把 /lib/uPlot.* 作为 flat 路径）
    serve_static_file(path.c_str());
}

// --- MJPEG 流（保持现有实现） ---
static size_t jpg_write_cb(void* arg, size_t index, const void* data, size_t len) {
    (void)index;
    WiFiClient* client = (WiFiClient*)arg;
    client->write((const uint8_t*)data, len);
    return len;
}

static void handle_stream() {
    WiFiClient client = server.client();

    server.sendContent("HTTP/1.1 200 OK\r\n");
    server.sendContent("Content-Type: multipart/x-mixed-replace; boundary=FRAME\r\n");
    server.sendContent("Access-Control-Allow-Origin: *\r\n\r\n");

    while (client.connected()) {
        int w, h;
        const uint16_t* buf = camera_get_latest(&w, &h);
        if (!buf) {
            delay(10);
            continue;
        }

        server.sendContent("--FRAME\r\nContent-Type: image/jpeg\r\n\r\n");
        fmt2jpg_cb((uint8_t*)buf, w * h * 2, w, h, PIXFORMAT_RGB565, 50,
                   jpg_write_cb, &client);
        server.sendContent("\r\n");

        delay(33);
    }
}

// --- 启动/停止 ---
void web_stream_start() {
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.println("WiFi connecting...");
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries++ < 40) {
        delay(500);
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("WiFi FAILED");
        return;
    }
    Serial.print("WiFi OK, IP: ");
    Serial.println(WiFi.localIP());

    // 静态页面路由
    server.on("/", handle_root);
    server.on("/panel_status", handle_panel_status);
    server.on("/panel_files", handle_panel_files);
    server.on("/panel_ota", handle_panel_ota);
    server.on("/panel_sysinfo", handle_panel_sysinfo);
    server.on("/panel_log", handle_panel_log);
    server.on("/panel_settings", handle_panel_settings);
    server.on("/download.js", handle_download_js);
    server.on("/style.css", handle_style);
    server.on("/upload.js", handle_upload_js);
    server.on("/lib/uPlot.iife.min.js", handle_lib_assets);
    server.on("/lib/uPlot.min.css", handle_lib_assets);
    server.on("/stream", handle_stream);

    // API 路由
    web_api_register(server);

    server.begin();
    Serial.println("Web server started (static files from LittleFS)");

    ArduinoOTA.begin();
    Serial.println("ArduinoOTA ready");
}

void web_stream_stop() {
    server.stop();
    WiFi.disconnect();
}

void web_stream_loop() {
    ArduinoOTA.handle();
    server.handleClient();
}
