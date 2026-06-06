#include "web_api.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "fs_manager.h"
#include "state.h"
#include "debug.h"
#include "config.h"
#include <Update.h>

// --- 状态 API ---
static void handle_api_status(WebServer& server) {
    StateSnapshot s = snapshot_get();
    StaticJsonDocument<256> doc;
    doc["state"] = state_name(s.state);
    doc["x"] = s.x_norm;
    doc["y"] = s.y_norm;
    doc["ax"] = s.alpha_x;
    doc["ay"] = s.alpha_y;
    doc["s0"] = s.angles_deg[0];
    doc["s1"] = s.angles_deg[1];
    doc["s2"] = s.angles_deg[2];

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 文件列表 API ---
static void handle_api_fs_list(WebServer& server) {
    std::vector<FsEntry> files;
    if (!fs_list(files)) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"读取失败\"}");
        return;
    }
    DynamicJsonDocument doc(files.size() * 128 + 64);
    JsonArray arr = doc.to<JsonArray>();
    for (auto& f : files) {
        JsonObject o = arr.createNestedObject();
        o["name"] = f.name;
        o["size"] = f.size;
    }
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 文件上传 API（流式写入 LittleFS）---
static File g_upload_file;
static bool g_upload_ok = true;

static void handle_api_fs_upload(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        String path = "/" + upload.filename;
        if (path.length() > FS_MAX_FILENAME_LEN + 1) {
            g_upload_ok = false;
            return;
        }
        if (upload.totalSize > FS_MAX_FILE_SIZE) {
            g_upload_ok = false;
            return;
        }
        g_upload_file = LittleFS.open(path, "w");
        g_upload_ok = (bool)g_upload_file;
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (g_upload_file && g_upload_ok) {
            size_t n = g_upload_file.write(upload.buf, upload.currentSize);
            if (n != upload.currentSize) g_upload_ok = false;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (g_upload_file) g_upload_file.close();
        if (!g_upload_ok) {
            server.send(507, "application/json", "{\"ok\":false,\"error\":\"写入失败\"}");
        } else {
            server.send(200, "application/json", "{\"ok\":true}");
        }
    }
}

// --- 文件删除 API ---
static void handle_api_fs_delete(WebServer& server) {
    String fname = server.arg("f");
    if (fname.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"缺少参数f\"}");
        return;
    }
    String path = "/" + fname;
    if (!fs_exists(path.c_str())) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"文件不存在\"}");
        return;
    }
    if (!fs_delete(path.c_str())) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"删除失败\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

// --- OTA 上传 API ---
static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        if (upload.totalSize > OTA_MAX_FW_SIZE) {
            server.send(400, "application/json", "{\"ok\":false,\"error\":\"固件过大\"}");
            return;
        }
        if (!Update.begin(upload.totalSize)) {
            server.send(500, "application/json", "{\"ok\":false,\"error\":\"OTA初始化失败\"}");
            return;
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            server.send(500, "application/json", "{\"ok\":false,\"error\":\"写入失败\"}");
            return;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!Update.end(true)) {
            server.send(400, "application/json", "{\"ok\":false,\"error\":\"校验失败\"}");
            return;
        }
        server.send(200, "application/json", "{\"ok\":true,\"message\":\"固件已就绪，等待重启\"}");
    }
}

// --- OTA 重启 API ---
static void handle_api_ota_reboot(WebServer& server) {
    server.send(200, "application/json", "{\"ok\":true}");
    delay(OTA_REBOOT_DELAY_MS);
    ESP.restart();
}

// --- 统一注册 ---
void web_api_register(WebServer& server) {
    server.on("/api/status", HTTP_GET, [&server]() {
        handle_api_status(server);
    });
    server.on("/api/fs/list", HTTP_GET, [&server]() {
        handle_api_fs_list(server);
    });
    server.on("/api/fs/upload", HTTP_POST, [&server]() {
        server.send(200, "application/json", "{\"ok\":true}");
    }, [&server]() {
        handle_api_fs_upload(server);
    });
    server.on("/api/fs/delete", HTTP_POST, [&server]() {
        handle_api_fs_delete(server);
    });
    server.on("/api/ota/update", HTTP_POST, [&server]() {
        server.send(200, "application/json", "{\"ok\":true}");
    }, [&server]() {
        handle_api_ota_update(server);
    });
    server.on("/api/ota/reboot", HTTP_POST, [&server]() {
        handle_api_ota_reboot(server);
    });
}
