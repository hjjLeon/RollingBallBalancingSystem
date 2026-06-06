#include "web_api.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "fs_manager.h"
#include "state.h"
#include "debug.h"
#include "config.h"
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_timer.h>
#include <esp_freertos_hooks.h>
#include <WiFi.h>
#include <Update.h>
#include <esp_partition.h>
#include "bundle_format.h"

// === CPU 使用率跟踪（idle hook 方式） ===
static volatile unsigned long idle_tick_core0 = 0;
static volatile unsigned long idle_tick_core1 = 0;

static bool IRAM_ATTR idle_hook_core0(void) {
    idle_tick_core0++;
    return true;
}

static bool IRAM_ATTR idle_hook_core1(void) {
    idle_tick_core1++;
    return true;
}

static unsigned long last_wall_ticks = 0;
static unsigned long last_idle_sum = 0;

// 返回 0–100 的 CPU 使用率百分比；首次调用返回 -1
static int calc_cpu_usage_pct() {
    TickType_t now = xTaskGetTickCount();
    unsigned long wall_delta = 0;
    if (now > last_wall_ticks) {
        wall_delta = now - last_wall_ticks;
    }
    last_wall_ticks = now;

    unsigned long idle_sum = idle_tick_core0 + idle_tick_core1;
    unsigned long idle_delta = 0;
    if (idle_sum > last_idle_sum) {
        idle_delta = idle_sum - last_idle_sum;
    }
    last_idle_sum = idle_sum;

    // 双核：wall_delta * 2 个 tick，idle 占比 = idle_delta / (wall_delta * 2)
    if (wall_delta == 0) return -1;
    unsigned long total_slots = wall_delta * 2;
    if (idle_delta > total_slots) idle_delta = total_slots;
    return (int)(100 - (idle_delta * 100 / total_slots));
}

// uptime 格式化: millis() → "Xd Xh Xm Xs"
static String format_uptime() {
    unsigned long sec = millis() / 1000;
    unsigned long days = sec / 86400;
    sec %= 86400;
    unsigned long hours = sec / 3600;
    sec %= 3600;
    unsigned long mins = sec / 60;
    sec %= 60;
    char buf[32];
    if (days > 0) {
        snprintf(buf, sizeof(buf), "%lud %luh %lum %lus", days, hours, mins, sec);
    } else {
        snprintf(buf, sizeof(buf), "%luh %lum %lus", hours, mins, sec);
    }
    return String(buf);
}

// Flash mode 枚举 → 字符串
static const char* flash_mode_str() {
    FlashMode_t m = ESP.getFlashChipMode();
    switch (m) {
        case FM_QIO:       return "QIO";
        case FM_QOUT:      return "QOUT";
        case FM_DIO:       return "DIO";
        case FM_DOUT:      return "DOUT";
        case FM_FAST_READ: return "FAST_READ";
        case FM_SLOW_READ: return "SLOW_READ";
        default:           return "UNKNOWN";
    }
}

// --- 系统信息收集（纯数据 → JSON，不依赖 WebServer）---
static bool idle_hooks_registered = false;

static void collect_sysinfo(JsonDocument& doc) {
    // 一次性注册 idle hooks（用于 CPU 使用率采样）
    if (!idle_hooks_registered) {
        esp_register_freertos_idle_hook_for_cpu(idle_hook_core0, 0);
        esp_register_freertos_idle_hook_for_cpu(idle_hook_core1, 1);
        idle_hooks_registered = true;
    }

    // 固件
    doc["version"] = FW_VERSION;
    doc["built"] = __DATE__ " " __TIME__;

    // CPU
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    JsonObject cpu = doc["cpu"].to<JsonObject>();
    cpu["model"] = (chip.model == CHIP_ESP32) ? "ESP32" :
                   (chip.model == CHIP_ESP32S2) ? "ESP32-S2" :
                   (chip.model == CHIP_ESP32S3) ? "ESP32-S3" :
                   (chip.model == CHIP_ESP32C3) ? "ESP32-C3" :
                   (chip.model == CHIP_ESP32H2) ? "ESP32-H2" : "ESP32-?";
    cpu["cores"] = chip.cores;
    cpu["freq_mhz"] = getCpuFrequencyMhz();
    int usage = calc_cpu_usage_pct();
    if (usage >= 0) {
        cpu["usage_pct"] = usage;
    } else {
        cpu["usage_pct"] = nullptr;  // JSON null — 首次调用
    }

    // 内存
    JsonObject mem = doc["mem"].to<JsonObject>();
    mem["heap_free"] = ESP.getFreeHeap();
    mem["heap_total"] = ESP.getHeapSize();
    mem["psram_free"] = ESP.getFreePsram();
    mem["psram_total"] = ESP.getPsramSize();

    // Flash
    JsonObject flash = doc["flash"].to<JsonObject>();
    flash["size_mb"] = (int)(ESP.getFlashChipSize() / (1024 * 1024));
    flash["speed_mhz"] = (int)(ESP.getFlashChipSpeed() / (1000 * 1000));
    flash["mode"] = flash_mode_str();

    // 文件系统
    JsonObject fs = doc["fs"].to<JsonObject>();
    fs["used_kb"] = (int)(fs_used() / 1024);
    fs["total_kb"] = (int)(fs_total() / 1024);

    // 网络
    JsonObject net = doc["net"].to<JsonObject>();
    if (WiFi.status() == WL_CONNECTED) {
        net["ssid"] = WiFi.SSID();
        net["ip"] = WiFi.localIP().toString();
        net["mac"] = WiFi.macAddress();
        net["rssi"] = WiFi.RSSI();
    } else {
        net["ssid"] = nullptr;
        net["ip"] = nullptr;
        net["mac"] = WiFi.macAddress();
        net["rssi"] = nullptr;
    }

    // 运行时长
    doc["uptime"] = format_uptime();
}

// --- 系统信息 API ---
static void handle_api_sysinfo(WebServer& server) {
    JsonDocument doc;
    collect_sysinfo(doc);

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 状态 API ---
static void handle_api_status(WebServer& server) {
    StateSnapshot s = snapshot_get();
    JsonDocument doc;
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
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (auto& f : files) {
        JsonObject o = arr.add<JsonObject>();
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

// --- OTA 上传 API（支持单 .bin 与打包文件两种模式） ---
static bool g_ota_ok = false;
static String g_ota_msg;

// 打包文件解析状态机
static bool     g_is_bundle = false;
static uint8_t  g_hdr_buf[sizeof(bundle_header_t)];
static size_t   g_hdr_pos = 0;
static uint32_t g_payload_consumed = 0;     // 已消费 (fw+fs 拼接) 字节数
static uint32_t g_fw_size = 0;             // 打包时固件块大小
static uint32_t g_fs_size = 0;             // 打包时 littlefs 块大小
static const esp_partition_t* g_fs_part = nullptr;

static void ota_reset_state() {
    g_is_bundle = false;
    g_hdr_pos = 0;
    g_payload_consumed = 0;
    g_fw_size = 0;
    g_fs_size = 0;
    g_fs_part = nullptr;
    memset(g_hdr_buf, 0, sizeof(g_hdr_buf));
}

static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        g_ota_ok = false;
        g_ota_msg = "";
        ota_reset_state();
    }

    const uint8_t* buf = upload.buf;
    size_t len = upload.currentSize;
    size_t consumed = 0;  // 本次 chunk 已被本函数消费的字节数

    // 阶段 1: 累积包头
    if (g_hdr_pos < sizeof(bundle_header_t)) {
        size_t take = len;
        if (g_hdr_pos + take > sizeof(bundle_header_t)) {
            take = sizeof(bundle_header_t) - g_hdr_pos;
        }
        memcpy(g_hdr_buf + g_hdr_pos, buf, take);
        g_hdr_pos += take;
        consumed = take;

        if (g_hdr_pos == sizeof(bundle_header_t)) {
            bundle_info_t info;
            if (bundle_parse(g_hdr_buf, sizeof(g_hdr_buf), &info)) {
                // 打包文件
                g_is_bundle = true;
                g_fw_size = info.fw_size;
                g_fs_size = info.fs_size;
                if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
                    g_ota_msg = "OTA初始化失败";
                    Update.abort();
                    return;
                }
                // 找 littlefs 分区
                g_fs_part = esp_partition_find_first(
                    ESP_PARTITION_TYPE_DATA,
                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                    nullptr);
                if (!g_fs_part) {
                    g_ota_msg = "找不到 littlefs 分区";
                    Update.abort();
                    return;
                }
                if (g_fs_size > g_fs_part->size) {
                    g_ota_msg = "littlefs 数据超出分区";
                    Update.abort();
                    return;
                }
                if (g_fw_size > OTA_MAX_FW_SIZE) {
                    g_ota_msg = "固件超出分区";
                    Update.abort();
                    return;
                }
                // 预擦除 littlefs 分区
                if (esp_partition_erase_range(g_fs_part, 0, g_fs_part->size) != ESP_OK) {
                    g_ota_msg = "擦除 littlefs 失败";
                    Update.abort();
                    return;
                }
            } else {
                // 旧版单 .bin 模式
                g_is_bundle = false;
                if (!Update.begin()) {
                    g_ota_msg = "OTA初始化失败";
                    return;
                }
                // 把已收到的 28 字节当作固件写入
                if (Update.write(g_hdr_buf, sizeof(bundle_header_t)) != sizeof(bundle_header_t)) {
                    g_ota_msg = "写入失败";
                    Update.abort();
                    return;
                }
                g_payload_consumed = sizeof(bundle_header_t);
            }
        }
        // 剩余字节 (consumed 之后) 留给下面的通用处理
    }

    // 阶段 2: 主体写入 (剩余字节)
    if (consumed < len) {
        // Update.write() / esp_partition_write() 都要求 non-const 指针。
        // 这里 const_cast 是安全的: buf 来自 WebServer upload 的内部 scratch
        // RAM (upload.buf), 不会被这些 API 改动语义, 我们也只读不写。
        uint8_t* p = (uint8_t*)buf + consumed;
        size_t remaining = len - consumed;

        if (g_is_bundle) {
            // 当前 chunk 可能横跨 fw/fs 边界
            while (remaining > 0) {
                if (g_payload_consumed < g_fw_size) {
                    // 仍在 fw 区
                    size_t in_fw = g_fw_size - g_payload_consumed;
                    size_t chunk = (remaining < in_fw) ? remaining : in_fw;
                    if (Update.write(p, chunk) != chunk) {
                        g_ota_msg = "固件写入失败";
                        Update.abort();
                        return;
                    }
                    p += chunk;
                    remaining -= chunk;
                    g_payload_consumed += chunk;
                } else {
                    // 进入 fs 区
                    size_t in_fs_offset = g_payload_consumed - g_fw_size;
                    size_t in_fs_remaining = g_fs_size - in_fs_offset;
                    size_t chunk = (remaining < in_fs_remaining) ? remaining : in_fs_remaining;
                    if (esp_partition_write(g_fs_part, in_fs_offset, p, chunk) != ESP_OK) {
                        g_ota_msg = "littlefs 写入失败";
                        Update.abort();
                        return;
                    }
                    p += chunk;
                    remaining -= chunk;
                    g_payload_consumed += chunk;
                }
            }
        } else {
            // 旧版单 .bin 模式
            if (Update.write(p, remaining) != remaining) {
                g_ota_msg = "写入失败";
                Update.abort();
                return;
            }
            g_payload_consumed += remaining;
        }
    }

    if (upload.status == UPLOAD_FILE_END) {
        if (g_is_bundle) {
            // 验证收到的总字节数与头部声明一致
            if (g_payload_consumed != g_fw_size + g_fs_size) {
                g_ota_msg = "上传字节数不匹配";
                Update.abort();
                return;
            }
            // 依赖 Update.end() 自带的固件校验 + 头部 CRC 的一致性
            // (主机会算好, 头部自包含, Update 写完后再做一次 read-back
            // 校验代价过大且冗余)。
            if (!Update.end(true)) {
                g_ota_msg = "固件校验失败";
                return;
            }
        } else {
            if (!Update.end(true)) {
                g_ota_msg = "校验失败";
                return;
            }
        }
        g_ota_ok = true;
        g_ota_msg = g_is_bundle
            ? "固件+前端已就绪，等待重启"
            : "固件已就绪，等待重启";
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
    server.on("/api/sysinfo", HTTP_GET, [&server]() {
        handle_api_sysinfo(server);
    });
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
        JsonDocument doc;
        String out;
        if (g_ota_ok) {
            doc["ok"] = true;
            doc["message"] = g_ota_msg;
            serializeJson(doc, out);
            server.send(200, "application/json", out);
        } else {
            String err = g_ota_msg.isEmpty() ? "上传失败" : g_ota_msg;
            doc["ok"] = false;
            doc["error"] = err;
            serializeJson(doc, out);
            server.send(400, "application/json", out);
        }
    }, [&server]() {
        handle_api_ota_update(server);
    });
    server.on("/api/ota/reboot", HTTP_POST, [&server]() {
        handle_api_ota_reboot(server);
    });
}
