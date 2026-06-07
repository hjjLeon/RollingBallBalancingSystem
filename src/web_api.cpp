#include "web_api.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "fs_manager.h"
#include "state.h"
#include "debug.h"
#include "config.h"
#include "tasks.h"
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_timer.h>
#include <esp_freertos_hooks.h>
#include <WiFi.h>
#include <Update.h>
#include <esp_partition.h>
#include <freertos/task.h>
#include "bundle_format.h"
#include "runtime_config.h"
#include "log.h"
#include "trace.h"
#include "servo_driver.h"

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

// === 校准心跳 ===
volatile unsigned long g_last_calib_heartbeat_ms = 0;    // 上次 servo/test 调用时刻
volatile unsigned long g_last_calib_hb_value_ms = 2000;  // 客户端要求的心跳间隔（默认 2s）

// === TEMPORARY STUB（Task 7 必须删除整个 block） ===
// Task 7 会在 src/tasks.cpp 加真实现 `void pid_reset_i_request() { g_reset_i_pending = true; }`（非 static, 外部链接）。
// 本 stub 是 static 内部链接，会遮蔽外部同名符号导致 web_api.cpp handler 仍调 no-op。
// 解决：删除以下 2 行 stub 定义（不是只删注释）。
static void pid_reset_i_request() {}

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

    // 前端版本: 从 LittleFS 上的 /version.json 读, 字段为 { "version": "1.1.2-20260607-140000" }
    // bundle_firmware.py 在每次构建时自动注入构建时间戳, 方便用户
    // 验证前端是否真的跟着新固件 OTA 升级了 (而不是旧的)。
    if (fs_exists("/version.json")) {
        String v = fs_read("/version.json");
        if (v.length() > 0) {
            // 用 ArduinoJson 解析
            StaticJsonDocument<128> vdoc;
            if (deserializeJson(vdoc, v) == DeserializationError::Ok) {
                if (vdoc["version"].is<const char*>()) {
                    doc["web_version"] = vdoc["version"].as<const char*>();
                }
            }
        }
    }
    if (!doc["web_version"].is<const char*>()) {
        doc["web_version"] = nullptr;  // JSON null — version.json 不存在
    }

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

// OTA 诊断: 阶段 2 进度日志节流 (每 ~50KB 打一次)
static uint32_t g_last_logged_consumed = 0;
static const uint32_t OTA_LOG_INTERVAL = 50 * 1024;

// OTA 看门狗: 阶段 2 超过 30s 没有任何 chunk 视为卡死
static unsigned long g_last_chunk_millis = 0;
static const unsigned long OTA_CHUNK_TIMEOUT_MS = 30000;

// 跨边界日志标志: 一次上传只打一次 "crossing to fs region"
static bool g_crossed_boundary = false;

// 摄像机任务暂停状态: 防止多次 vTaskResume
static bool g_camera_suspended = false;

static inline void ota_camera_suspend() {
    if (!g_camera_suspended && camera_task_handle != nullptr) {
        vTaskSuspend(camera_task_handle);
        g_camera_suspended = true;
        Serial.println("[ota] camera task suspended");
    }
}

static inline void ota_camera_resume() {
    if (g_camera_suspended && camera_task_handle != nullptr) {
        vTaskResume(camera_task_handle);
        g_camera_suspended = false;
        Serial.println("[ota] camera task resumed");
    }
}

static void ota_reset_state() {
    g_is_bundle = false;
    g_hdr_pos = 0;
    g_payload_consumed = 0;
    g_fw_size = 0;
    g_fs_size = 0;
    g_fs_part = nullptr;
    g_last_logged_consumed = 0;
    g_last_chunk_millis = 0;
    g_crossed_boundary = false;
    memset(g_hdr_buf, 0, sizeof(g_hdr_buf));
}

static void handle_api_ota_update(WebServer& server) {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        g_ota_ok = false;
        g_ota_msg = "";
        ota_reset_state();
        // 暂停摄像头任务: OTA 期间长 flash 写会饿死 DMA, 导致 cam_hal OVF
        ota_camera_suspend();
        Serial.printf("[ota] start t=%lu name=%s totalSize=%u currentSize=%u\n",
                      millis(), upload.filename.c_str(),
                      (unsigned)upload.totalSize, (unsigned)upload.currentSize);
    }

    // 看门狗: 阶段 2 卡死检测 (Upload 状态为 WRITE 但 >30s 没有新 chunk)
    if (g_hdr_pos >= sizeof(bundle_header_t) && upload.status == UPLOAD_FILE_WRITE) {
        if (g_last_chunk_millis != 0 &&
            (millis() - g_last_chunk_millis) > OTA_CHUNK_TIMEOUT_MS) {
            Serial.printf("[ota] watchdog: no chunk for %lu ms, aborting (consumed=%u fw=%u fs=%u)\n",
                          (unsigned long)(millis() - g_last_chunk_millis),
                          (unsigned)g_payload_consumed, (unsigned)g_fw_size, (unsigned)g_fs_size);
            g_ota_msg = "OTA 超时：阶段 2 写入卡死";
            Update.abort();
            g_last_chunk_millis = 0;
            ota_camera_resume();
            return;
        }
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

        if (g_hdr_pos < sizeof(bundle_header_t)) {
            // 包头尚未收完: 打印进度 (每个 chunk 都打, 包头只有 28 字节)
            Serial.printf("[ota] header t=%lu pos=%u/%u magic=%08lX\n",
                          millis(), (unsigned)g_hdr_pos,
                          (unsigned)sizeof(bundle_header_t),
                          (unsigned long)(*(uint32_t*)g_hdr_buf));
        } else {
            // 包头收完: 先打一次完整 hex 前缀供诊断
            Serial.printf("[ota] header complete t=%lu magic=%08lX\n",
                          millis(), (unsigned long)(*(uint32_t*)g_hdr_buf));

            bundle_info_t info;
            if (bundle_parse(g_hdr_buf, sizeof(g_hdr_buf), &info)) {
                // 打包文件
                g_is_bundle = true;
                g_fw_size = info.fw_size;
                g_fs_size = info.fs_size;
                Serial.printf("[ota] bundle parsed fw_size=%u fs_size=%u total=%u\n",
                              (unsigned)g_fw_size, (unsigned)g_fs_size,
                              (unsigned)(g_fw_size + g_fs_size));

                // 关键修复: 用已知的 fw_size (而非 UPDATE_SIZE_UNKNOWN) 调
                // Update.begin, 让 Update 引擎准确知道 fw 区的结束位置。
                // 之前用 UPDATE_SIZE_UNKNOWN 会让引擎把后续的 fs 字节也当成
                // 固件来尝试写入, 触发混淆/卡死。
                bool begin_ok = Update.begin((size_t)g_fw_size);
                Serial.printf("[ota] Update.begin(fw_size=%u) -> %s\n",
                              (unsigned)g_fw_size, begin_ok ? "OK" : "FAIL");
                if (!begin_ok) {
                    g_ota_msg = "OTA初始化失败";
                    Update.abort();
                    ota_camera_resume();
                    return;
                }
                // 找 littlefs 分区
                g_fs_part = esp_partition_find_first(
                    ESP_PARTITION_TYPE_DATA,
                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                    nullptr);
                if (!g_fs_part) {
                    Serial.println("[ota] FATAL: littlefs partition not found");
                    g_ota_msg = "找不到 littlefs 分区";
                    Update.abort();
                    ota_camera_resume();
                    return;
                }
                Serial.printf("[ota] fs partition name=%s addr=0x%08x size=%u\n",
                              g_fs_part->label, (unsigned)g_fs_part->address,
                              (unsigned)g_fs_part->size);
                if (g_fs_size > g_fs_part->size) {
                    Serial.printf("[ota] FATAL: fs_size=%u > part_size=%u\n",
                                  (unsigned)g_fs_size, (unsigned)g_fs_part->size);
                    g_ota_msg = "littlefs 数据超出分区";
                    Update.abort();
                    ota_camera_resume();
                    return;
                }
                if (g_fw_size > OTA_MAX_FW_SIZE) {
                    Serial.printf("[ota] FATAL: fw_size=%u > OTA_MAX_FW_SIZE=%u\n",
                                  (unsigned)g_fw_size, (unsigned)OTA_MAX_FW_SIZE);
                    g_ota_msg = "固件超出分区";
                    Update.abort();
                    ota_camera_resume();
                    return;
                }
                // 预擦除 littlefs 分区
                esp_err_t er = esp_partition_erase_range(g_fs_part, 0, g_fs_part->size);
                Serial.printf("[ota] fs partition erase -> %s\n",
                              er == ESP_OK ? "OK" : "FAIL");
                if (er != ESP_OK) {
                    g_ota_msg = "擦除 littlefs 失败";
                    Update.abort();
                    ota_camera_resume();
                    return;
                }
            } else {
                // 旧版单 .bin 模式
                g_is_bundle = false;
                Serial.println("[ota] old single .bin mode");
                if (!Update.begin()) {
                    g_ota_msg = "OTA初始化失败";
                    ota_camera_resume();
                    return;
                }
                // 把已收到的 28 字节当作固件写入
                if (Update.write(g_hdr_buf, sizeof(bundle_header_t)) != sizeof(bundle_header_t)) {
                    g_ota_msg = "写入失败";
                    Update.abort();
                    ota_camera_resume();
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

        // 记录首个阶段 2 chunk 的时间戳, 启动看门狗
        if (g_last_chunk_millis == 0 && g_hdr_pos >= sizeof(bundle_header_t)) {
            g_last_chunk_millis = millis();
        }

        if (g_is_bundle) {
            // 当前 chunk 可能横跨 fw/fs 边界
            // esp_partition_write 对一个未擦除的 sector 写入时, 内部会
            // 触发擦除, 单次大块会卡数百毫秒, 累计可达数秒, 加上
            // web 任务独占 CPU 0, IDLE0 拿不到调度, TWDT 直接 reboot。
            // 这里把 fs 区单次写入限制在一个 flash sector (4KB) 以内,
            // 并在每个 chunk 写完后 yield 一次, 让 IDLE0 喂狗。
            const size_t OTA_FS_CHUNK_MAX = 4096;  // 一个 flash sector
            while (remaining > 0) {
                // 提前退出: fw+fs 已全部写完, 客户端可能继续发送尾随字节
                // (curl --keepalive / 浏览器重试等), 直接忽略, 等待 UPLOAD_FILE_END
                // 调用 Update.end(true) 收尾。避免 remaining>0 时的死循环 yield。
                if (g_payload_consumed >= g_fw_size + g_fs_size) {
                    Serial.printf("[ota] payload complete at %u bytes, ignoring remaining %u\n",
                                  (unsigned)g_payload_consumed, (unsigned)remaining);
                    remaining = 0;
                    break;
                }
                if (g_payload_consumed < g_fw_size) {
                    // 仍在 fw 区
                    size_t in_fw = g_fw_size - g_payload_consumed;
                    size_t chunk = (remaining < in_fw) ? remaining : in_fw;
                    // Update.write 在成功时返回写入字节数, 部分写/失败时可能 < chunk。
                    // 之前用 != chunk 的方式会忽略"短写": g_payload_consumed 仍按 chunk 累加,
                    // 后续就会越过 fw/fs 边界, 进入 fs 分支后 in_fs_offset/remaining
                    // size_t 下溢, esp_partition_write 越界 offset 静默失败, 死循环。
                    size_t written = Update.write(p, chunk);
                    if (written != chunk) {
                        Serial.printf("[ota] FATAL: Update.write returned %u (expected %u) at fw_offset=%u\n",
                                      (unsigned)written, (unsigned)chunk, (unsigned)g_payload_consumed);
                        g_ota_msg = "固件写入失败";
                        Update.abort();
                        ota_camera_resume();
                        return;
                    }
                    p += written;
                    remaining -= written;
                    g_payload_consumed += written;
                } else {
                    // 进入 fs 区
                    if (!g_crossed_boundary) {
                        g_crossed_boundary = true;
                        Serial.println("[ota] crossing to fs region");
                    }
                    // 防御: 如果 fw 区被多写了几字节 (Update.write 短写/累加 bug/打包工具
                    // 报头错误), 不应跨过 fw+fs 总长。size_t 下溢会变成巨大数, 让
                    // esp_partition_write 越界 offset 静默失败, 死循环。
                    if (g_payload_consumed > g_fw_size + g_fs_size) {
                        Serial.printf("[ota] FATAL: consumed %u exceeds fw+fs=%u (overshoot=%u)\n",
                                      (unsigned)g_payload_consumed,
                                      (unsigned)(g_fw_size + g_fs_size),
                                      (unsigned)(g_payload_consumed - g_fw_size - g_fs_size));
                        g_ota_msg = "上传字节数超界";
                        Update.abort();
                        ota_camera_resume();
                        return;
                    }
                    size_t in_fs_offset = g_payload_consumed - g_fw_size;
                    size_t in_fs_remaining = g_fs_size - in_fs_offset;
                    size_t chunk = (remaining < in_fs_remaining) ? remaining : in_fs_remaining;
                    if (chunk > OTA_FS_CHUNK_MAX) chunk = OTA_FS_CHUNK_MAX;
                    if (esp_partition_write(g_fs_part, in_fs_offset, p, chunk) != ESP_OK) {
                        Serial.printf("[ota] FATAL: esp_partition_write failed at fs_offset=%u chunk=%u\n",
                                      (unsigned)in_fs_offset, (unsigned)chunk);
                        g_ota_msg = "littlefs 写入失败";
                        Update.abort();
                        ota_camera_resume();
                        return;
                    }
                    p += chunk;
                    remaining -= chunk;
                    g_payload_consumed += chunk;
                }
                // 阶段 2 有进展, 重置看门狗时间戳
                g_last_chunk_millis = millis();
                // 关键: yield 给 IDLE0, 否则 TWDT (默认 5s) 会 reboot
                vTaskDelay(0);
                Serial.printf("[ota] yield at %u bytes\n", (unsigned)g_payload_consumed);
            }
            // 节流进度日志
            if (g_payload_consumed - g_last_logged_consumed >= OTA_LOG_INTERVAL) {
                uint32_t total = g_fw_size + g_fs_size;
                uint32_t pct = (total > 0) ? (g_payload_consumed * 100 / total) : 0;
                Serial.printf("[ota] phase2 progress t=%lu consumed=%u/%u (%u%%) crossed=%d\n",
                              millis(), (unsigned)g_payload_consumed, (unsigned)total,
                              (unsigned)pct, (int)g_crossed_boundary);
                g_last_logged_consumed = g_payload_consumed;
            }
        } else {
            // 旧版单 .bin 模式
            if (Update.write(p, remaining) != remaining) {
                g_ota_msg = "写入失败";
                Update.abort();
                ota_camera_resume();
                return;
            }
            g_payload_consumed += remaining;
        }
        // 阶段 2 有进展, 重置看门狗
        g_last_chunk_millis = millis();
    }

    if (upload.status == UPLOAD_FILE_END) {
        Serial.printf("[ota] end received, validating... t=%lu consumed=%u (expected %u)\n",
                      millis(), (unsigned)g_payload_consumed,
                      (unsigned)(g_fw_size + g_fs_size));
        g_last_chunk_millis = 0;  // 关闭看门狗

        if (g_is_bundle) {
            // 验证收到的总字节数与头部声明一致
            if (g_payload_consumed != g_fw_size + g_fs_size) {
                Serial.printf("[ota] FATAL: byte count mismatch consumed=%u expected=%u\n",
                              (unsigned)g_payload_consumed, (unsigned)(g_fw_size + g_fs_size));
                g_ota_msg = "上传字节数不匹配";
                Update.abort();
                ota_camera_resume();
                return;
            }
            // 依赖 Update.end() 自带的固件校验 + 头部 CRC 的一致性
            // (主机会算好, 头部自包含, Update 写完后再做一次 read-back
            // 校验代价过大且冗余)。
            bool end_ok = Update.end(true);
            Serial.printf("[ota] Update.end(true) bundle -> %s\n", end_ok ? "OK" : "FAIL");
            if (!end_ok) {
                g_ota_msg = "固件校验失败";
                ota_camera_resume();
                return;
            }
        } else {
            bool end_ok = Update.end(true);
            Serial.printf("[ota] Update.end(true) single -> %s\n", end_ok ? "OK" : "FAIL");
            if (!end_ok) {
                g_ota_msg = "校验失败";
                ota_camera_resume();
                return;
            }
        }
        g_ota_ok = true;
        g_ota_msg = g_is_bundle
            ? "固件+前端已就绪，等待重启"
            : "固件已就绪，等待重启";
        Serial.printf("[ota] OK, ready for reboot msg=\"%s\"\n", g_ota_msg.c_str());
        // 恢复摄像头: 客户端可能不调 reboot 就断开, 摄像头需要继续工作
        ota_camera_resume();
    }
}

// --- OTA 重启 API ---
static void handle_api_ota_reboot(WebServer& server) {
    server.send(200, "application/json", "{\"ok\":true}");
    delay(OTA_REBOOT_DELAY_MS);
    ESP.restart();
}

// --- 运行时配置 API ---
static void handle_api_config_get(WebServer& server) {
    JsonDocument doc = rc_to_json();
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_patch(WebServer& server) {
    String body = server.arg("plain");
    JsonDocument doc;
    if (deserializeJson(doc, body) || !doc.is<JsonObject>()) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad json\"}");
        return;
    }
    rc_set_from_json(doc.as<JsonObject>());
    JsonDocument resp;
    resp["ok"] = true;
    resp["dirty"] = rc_is_dirty();
    String out; serializeJson(resp, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_save(WebServer& server) {
    if (!rc_save_to_fs()) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"fs write failed\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_config_reset(WebServer& server) {
    rc_reset_to_defaults();
    JsonDocument resp;
    resp["ok"] = true;
    resp["dirty"] = rc_is_dirty();
    String out; serializeJson(resp, out);
    server.send(200, "application/json", out);
}

static void handle_api_config_revert(WebServer& server) {
    rc_revert_to_saved();
    server.send(200, "application/json", "{\"ok\":true,\"dirty\":false}");
}

// === 日志 API ===
static void handle_api_logs_content(WebServer& server) {
    if (!fs_exists(LOG_FILE_PATH)) {
        server.send(404, "application/json", "{\"error\":\"no log file\"}");
        return;
    }
    String body = fs_read(LOG_FILE_PATH);
    server.send(200, "text/plain", body);
}

static void handle_api_logs_download(WebServer& server) {
    if (!fs_exists(LOG_FILE_PATH)) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"no log file\"}");
        return;
    }
    String body = fs_read(LOG_FILE_PATH);
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"" LOG_FILE_NAME "\"");
    server.send(200, "application/octet-stream", body);
}

static void handle_api_logs_clear(WebServer& server) {
    // log_clear 内部已处理 flush → delete → create 顺序
    log_clear();
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_logs_level_get(WebServer& server) {
    LogLevel l = log_get_level();
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"level\":\"%s\",\"value\":%d}", log_level_str(l), (int)l);
    server.send(200, "application/json", buf);
}

static void handle_api_logs_level_post(WebServer& server) {
    String lvl = server.arg("level");
    if (lvl.length() == 0 && server.hasArg("plain")) {
        StaticJsonDocument<64> doc;
        if (deserializeJson(doc, server.arg("plain"))) {
            server.send(400, "application/json", "{\"error\":\"bad json\"}");
            return;
        }
        lvl = doc["level"].as<String>();
    }
    LogLevel new_lvl;
    if      (lvl == "DEBUG") new_lvl = LOG_DEBUG;
    else if (lvl == "INFO")  new_lvl = LOG_INFO;
    else if (lvl == "WARN")  new_lvl = LOG_WARN;
    else if (lvl == "ERROR") new_lvl = LOG_ERROR;
    else { server.send(400, "application/json", "{\"error\":\"bad level\"}"); return; }
    log_set_level(new_lvl);
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"level\":\"%s\"}", log_level_str(new_lvl));
    server.send(200, "application/json", buf);
}

static void handle_api_fs_download(WebServer& server) {
    String fname = server.arg("f");
    if (fname.length() == 0 || fname.indexOf('/') >= 0 || fname.indexOf("..") >= 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad filename\"}");
        return;
    }
    String path = "/" + fname;
    if (!fs_exists(path.c_str())) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    String body = fs_read(path.c_str());
    server.sendHeader("Content-Disposition", "attachment; filename=\"" + fname + "\"");
    server.send(200, "application/octet-stream", body);
}

// --- Trace API（最近 N 个样本） ---
static void handle_api_trace(WebServer& server) {
    uint32_t n = 60;  // 默认 2s
    if (server.hasArg("n")) {
        long v = server.arg("n").toInt();
        if (v < 1) v = 1;
        if (v > 900) v = 900;
        n = (uint32_t)v;
    }
    // 900 × 36 B = 32 KB — 太大不进栈; 一次性 PSRAM 分配后缓存。
    // ESP32-CAM 有 PSRAM, ps_malloc 优先走 PSRAM, 失败则回退 DRAM。
    static trace_sample_t* buf = nullptr;
    static bool buf_ready = false;
    if (!buf_ready) {
        buf = (trace_sample_t*)ps_malloc(sizeof(trace_sample_t) * 900);
        buf_ready = (buf != nullptr);
    }
    if (!buf_ready) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"trace buf alloc failed\"}");
        return;
    }
    size_t got = trace_dump_recent(n, buf);

    JsonDocument doc;
    doc["now_ms"] = millis();
    JsonArray arr = doc["samples"].to<JsonArray>();
    for (size_t i = 0; i < got; i++) {
        JsonArray row = arr.add<JsonArray>();
        row.add(buf[i].t_ms);
        row.add(buf[i].state);
        row.add(buf[i].x_norm);
        row.add(buf[i].y_norm);
        row.add(buf[i].alpha_x);
        row.add(buf[i].alpha_y);
        row.add(buf[i].s0_deg);
        row.add(buf[i].s1_deg);
        row.add(buf[i].s2_deg);
    }
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// --- 校准 API ---
static void handle_api_calibrate_enter(WebServer& server) {
    if (g_state == SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"already in CALIBRATION\"}");
        return;
    }
    g_state = SystemState::CALIBRATION;
    g_last_calib_heartbeat_ms = millis();
    Serial.println("[calib] enter CALIBRATION");
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handle_api_calibrate_exit(WebServer& server) {
    if (g_state != SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in CALIBRATION\"}");
        return;
    }
    g_state = SystemState::INIT;
    Serial.println("[calib] exit CALIBRATION");
    server.send(200, "application/json", "{\"ok\":true}");
}

// --- 舵机测试 API ---
static void handle_api_servo_test(WebServer& server) {
    if (g_state != SystemState::CALIBRATION) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in CALIBRATION\"}");
        return;
    }
    String body = server.arg("plain");
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad json\"}");
        return;
    }
    JsonArray angles = doc["angles"].as<JsonArray>();
    if (angles.size() != 3) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"angles must be 3\"}");
        return;
    }
    config_t cfg = rc_get_snapshot();
    double theta0 = cfg.geom.theta0_deg;
    double lo = theta0 - 30, hi = theta0 + 30;
    double a[3];
    for (int i = 0; i < 3; i++) {
        a[i] = angles[i];
        if (a[i] < lo || a[i] > hi) {
            char err[128];
            snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"angle[%d]=%.1f out of [%.1f,%.1f]\"}",
                     i, a[i], lo, hi);
            server.send(400, "application/json", err);
            return;
        }
    }
    servo_driver_set_angles(a);
    g_last_calib_heartbeat_ms = millis();
    // 记下客户端要求的心跳间隔（用于动态 timeout）
    if (doc["hb"].is<unsigned long>()) {
        unsigned long hb = doc["hb"];
        if (hb >= 100 && hb <= 60000) g_last_calib_hb_value_ms = hb;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

// --- PID 重置 I 项 API ---
static void handle_api_pid_reset_i(WebServer& server) {
    if (g_state != SystemState::BALANCE) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"not in BALANCE\"}");
        return;
    }
    pid_reset_i_request();   // 见 Task 7 — tasks.cpp 提供 flag
    server.send(200, "application/json", "{\"ok\":true}");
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
    server.on("/api/config", HTTP_GET,  [&server](){ handle_api_config_get(server); });
    server.on("/api/config", HTTP_POST, [&server](){ handle_api_config_patch(server); });
    server.on("/api/config/save",   HTTP_POST, [&server](){ handle_api_config_save(server); });
    server.on("/api/config/reset",  HTTP_POST, [&server](){ handle_api_config_reset(server); });
    server.on("/api/config/revert", HTTP_POST, [&server](){ handle_api_config_revert(server); });
    server.on("/api/logs/content", HTTP_GET, [&server]() { handle_api_logs_content(server); });
    server.on("/api/logs/download", HTTP_GET, [&server]() { handle_api_logs_download(server); });
    server.on("/api/logs/clear", HTTP_POST, [&server]() { handle_api_logs_clear(server); });
    server.on("/api/logs/level", HTTP_GET, [&server]() { handle_api_logs_level_get(server); });
    server.on("/api/logs/level", HTTP_POST, [&server]() { handle_api_logs_level_post(server); });
    server.on("/api/fs/download", HTTP_GET, [&server]() { handle_api_fs_download(server); });
    server.on("/api/trace",            HTTP_GET,  [&server](){ handle_api_trace(server); });
    server.on("/api/calibrate/enter",  HTTP_POST, [&server](){ handle_api_calibrate_enter(server); });
    server.on("/api/calibrate/exit",   HTTP_POST, [&server](){ handle_api_calibrate_exit(server); });
    server.on("/api/servo/test",       HTTP_POST, [&server](){ handle_api_servo_test(server); });
    server.on("/api/pid/reset_i",      HTTP_POST, [&server](){ handle_api_pid_reset_i(server); });
}
