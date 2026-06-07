#include "fs_manager.h"

#ifdef PIO_UNIT_TESTING
// Native backend: POSIX file I/O
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <direct.h>
#include <dirent.h>

static const char* NATIVE_FS_ROOT = ".pio/native_fs_test";

bool fs_mount() {
    struct stat st;
    if (stat(NATIVE_FS_ROOT, &st) == 0) return true;
    // Create directory if it doesn't exist
    return mkdir(NATIVE_FS_ROOT) == 0;
}

static String make_path(const char* path) {
    String p = NATIVE_FS_ROOT;
    p += path;
    return p;
}

bool fs_list(std::vector<FsEntry>& out) {
    out.clear();
    DIR* d = opendir(NATIVE_FS_ROOT);
    if (!d) return false;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        String full = NATIVE_FS_ROOT;
        full += "/";
        full += e->d_name;
        struct stat st;
        if (stat(full.c_str(), &st) != 0) continue;
        FsEntry entry;
        entry.name = e->d_name;
        entry.size = st.st_size;
        out.push_back(entry);
    }
    closedir(d);
    return true;
}

String fs_read(const char* path) {
    String full = make_path(path);
    FILE* f = fopen(full.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    size_t sz = ftell(f);
    rewind(f);
    String out;
    out.reserve(sz);
    char buf[256];
    while (sz > 0) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        out.append(buf, n);
        sz -= n;
    }
    fclose(f);
    return out;
}

bool fs_write(const char* path, const uint8_t* data, size_t len) {
    String full = make_path(path);
    FILE* f = fopen(full.c_str(), "wb");
    if (!f) return false;
    size_t written = fwrite(data, 1, len, f);
    fclose(f);
    return written == len;
}

bool fs_delete(const char* path) {
    String full = make_path(path);
    return remove(full.c_str()) == 0;
}

bool fs_exists(const char* path) {
    String full = make_path(path);
    struct stat st;
    return stat(full.c_str(), &st) == 0;
}

size_t fs_size(const char* path) {
    String full = make_path(path);
    struct stat st;
    if (stat(full.c_str(), &st) != 0) return 0;
    return (size_t)st.st_size;
}

size_t fs_used() {
    std::vector<FsEntry> files;
    if (!fs_list(files)) return 0;
    size_t s = 0;
    for (auto& f : files) s += f.size;
    return s;
}

size_t fs_total() {
    return 1024 * 1024;  // 1MB placeholder for native
}

bool fs_write_string(const char* path, const String& contents) {
    return fs_write(path, (const uint8_t*)contents.c_str(), contents.length());
}

bool fs_rename(const char* from, const char* to) {
    String full_from = make_path(from);
    String full_to = make_path(to);
    return rename(full_from.c_str(), full_to.c_str()) == 0;
}

#else
// ESP32 backend: LittleFS
#include <LittleFS.h>

bool fs_mount() {
    if (!LittleFS.begin(true)) {
        log_e("LittleFS mount failed");
        return false;
    }
    return true;
}

bool fs_list(std::vector<FsEntry>& out) {
    out.clear();
    File root = LittleFS.open("/");
    if (!root || !root.isDirectory()) return false;
    File f = root.openNextFile();
    while (f) {
        FsEntry entry;
        entry.name = f.name();
        if (entry.name.startsWith("/")) entry.name = entry.name.substring(1);
        entry.size = f.size();
        out.push_back(entry);
        f = root.openNextFile();
    }
    return true;
}

String fs_read(const char* path) {
    File f = LittleFS.open(path, "r");
    if (!f) return "";
    String out = f.readString();
    f.close();
    return out;
}

bool fs_write(const char* path, const uint8_t* data, size_t len) {
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    size_t written = f.write(data, len);
    f.close();
    return written == len;
}

bool fs_delete(const char* path) {
    return LittleFS.remove(path);
}

bool fs_exists(const char* path) {
    return LittleFS.exists(path);
}

size_t fs_size(const char* path) {
    File f = LittleFS.open(path, "r");
    if (!f) return 0;
    size_t s = f.size();
    f.close();
    return s;
}

size_t fs_used() {
    return LittleFS.usedBytes();
}

size_t fs_total() {
    return LittleFS.totalBytes();
}

bool fs_write_string(const char* path, const String& contents) {
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    size_t n = f.write((const uint8_t*)contents.c_str(), contents.length());
    f.close();
    return n == contents.length();
}

bool fs_rename(const char* from, const char* to) {
    return LittleFS.rename(from, to);
}
#endif
