#pragma once
#include <vector>

#ifdef PIO_UNIT_TESTING
#include <string>
using String = std::string;
#else
#include <Arduino.h>
#endif

struct FsEntry {
    String name;
    size_t size;
};

bool fs_mount();
bool fs_list(std::vector<FsEntry>& out);
String fs_read(const char* path);
bool fs_write(const char* path, const uint8_t* data, size_t len);
bool fs_delete(const char* path);
bool fs_exists(const char* path);
size_t fs_size(const char* path);  // 单文件大小;不存在返回 0
size_t fs_used();
size_t fs_total();
