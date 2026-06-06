#include "web_stream.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "img_converters.h"
#include "camera.h"
#include "debug.h"
#include "state.h"

static WebServer server(80);

#ifndef WIFI_SSID
#define WIFI_SSID "your-ssid"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "your-pass"
#endif

static void handle_root() {
    StateSnapshot s = snapshot_get();
    char html[768];
    snprintf(html, sizeof(html),
        "<!DOCTYPE html><html><head>"
        "<meta http-equiv='refresh' content='1'>"
        "<title>Ball-on-Plate</title></head><body>"
        "<h1>Ball-on-Plate v1.1</h1>"
        "<table border='1' cellpadding='8'>"
        "<tr><th>State</th><td>%s</td></tr>"
        "<tr><th>x (norm)</th><td>%.3f</td></tr>"
        "<tr><th>y (norm)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_x (rad)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_y (rad)</th><td>%.3f</td></tr>"
        "<tr><th>Servo 0 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 1 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 2 (deg)</th><td>%.1f</td></tr>"
        "</table>"
        "<p><a href='/stream'>Live Stream</a></p>"
        "</body></html>",
        state_name(s.state),
        s.x_norm, s.y_norm, s.alpha_x, s.alpha_y,
        s.angles_deg[0], s.angles_deg[1], s.angles_deg[2]);
    server.send(200, "text/html", html);
}

// JPEG 输出回调：直接写给 HTTP client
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

        delay(33);  // ~30 fps
    }
}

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
    server.on("/", handle_root);
    server.on("/stream", handle_stream);
    server.begin();
}

void web_stream_stop() {
    server.stop();
    WiFi.disconnect();
}

void web_stream_loop() {
    server.handleClient();
}
