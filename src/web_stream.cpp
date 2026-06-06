#include "web_stream.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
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
    char html[512];
    snprintf(html, sizeof(html),
        "<!DOCTYPE html><html><head>"
        "<meta http-equiv='refresh' content='1'>"
        "<title>Ball-on-Plate</title></head><body>"
        "<h1>Ball-on-Plate v1</h1>"
        "<table border='1' cellpadding='8'>"
        "<tr><th>State</th><td>%s</td></tr>"
        "<tr><th>x (norm)</th><td>%.3f</td></tr>"
        "<tr><th>y (norm)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_x (rad)</th><td>%.3f</td></tr>"
        "<tr><th>alpha_y (rad)</th><td>%.3f</td></tr>"
        "<tr><th>Servo 0 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 1 (deg)</th><td>%.1f</td></tr>"
        "<tr><th>Servo 2 (deg)</th><td>%.1f</td></tr>"
        "</table></body></html>",
        state_name(s.state),
        s.x_norm, s.y_norm, s.alpha_x, s.alpha_y,
        s.angles_deg[0], s.angles_deg[1], s.angles_deg[2]);
    server.send(200, "text/html", html);
}

void web_stream_start() {
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.print("WiFi connecting");
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries++ < 20) {
        delay(500);
        Serial.print(".");
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println(" FAILED");
        return;
    }
    String ip = WiFi.localIP().toString();
    Serial.printf(" OK, IP: %s\n", ip.c_str());
    server.on("/", handle_root);
    server.begin();
}

void web_stream_stop() {
    server.stop();
    WiFi.disconnect();
}

void web_stream_loop() {
    server.handleClient();
}
