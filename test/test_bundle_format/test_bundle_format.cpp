#include <unity.h>
#include <string.h>
#include "bundle_format.h"

void setUp(void) {}
void tearDown(void) {}

// 构造一个 28 字节有效包头，返回完整 bundle（含头+fw+fs）
static size_t make_valid_bundle(uint8_t* out, size_t cap) {
    // 头部 28 字节
    bundle_header_t h;
    h.magic = BUNDLE_MAGIC;
    h.version = BUNDLE_VERSION;
    memset(h.reserved, 0, sizeof(h.reserved));
    h.fw_offset = sizeof(bundle_header_t);
    h.fw_size = 8;
    h.fs_offset = sizeof(bundle_header_t) + 8;
    h.fs_size = 4;
    // 占位 CRC, 后面再算
    h.crc32 = 0;
    memcpy(out, &h, sizeof(h));

    // fw 块 8 字节
    for (int i = 0; i < 8; i++) out[sizeof(h) + i] = (uint8_t)(0xA0 + i);
    // fs 块 4 字节
    for (int i = 0; i < 4; i++) out[sizeof(h) + 8 + i] = (uint8_t)(0xB0 + i);

    // 计算 CRC
    uint8_t* payload = out + sizeof(h);
    uint32_t crc = bundle_crc32(payload, 8 + 4);
    memcpy(out + 24, &crc, 4);  // crc32 字段在头内偏移 24
    return sizeof(h) + 8 + 4;
}

void test_parse_valid(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    TEST_ASSERT_EQUAL_size_t(40, n);  // sizeof(header) 28 + fw 8 + fs 4

    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(1, info.is_valid);
    TEST_ASSERT_EQUAL_UINT32(8, info.fw_size);
    TEST_ASSERT_EQUAL_UINT32(4, info.fs_size);
}

void test_parse_magic_mismatch(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[0] = 0x00;  // 损坏 magic
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_version_unsupported(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[4] = 99;  // version 字段
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_fw_offset_wrong(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    // fw_offset 改为非法值
    uint32_t bad = 0;
    memcpy(buf + 8, &bad, 4);
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, n, &info));
}

void test_parse_buffer_too_short(void) {
    uint8_t buf[10] = {0};
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(0, bundle_parse(buf, sizeof(buf), &info));
}

void test_crc32_known_vector(void) {
    // 验证 CRC32 查表实现正确: "123456789" → 0xCBF43926
    const char* s = "123456789";
    uint32_t crc = bundle_crc32((const uint8_t*)s, 9);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc);
}

void test_crc32_incremental_matches_oneshot(void) {
    uint8_t buf[100];
    for (int i = 0; i < 100; i++) buf[i] = (uint8_t)i;
    uint32_t oneshot = bundle_crc32(buf, 100);
    uint32_t inc = bundle_crc32_update(0, buf, 50);
    inc = bundle_crc32_update(inc, buf + 50, 50);
    TEST_ASSERT_EQUAL_HEX32(oneshot, inc);
}

void test_verify_crc32_match(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(1, bundle_verify_crc32(buf, n, &info));
}

void test_verify_crc32_mismatch(void) {
    uint8_t buf[64];
    size_t n = make_valid_bundle(buf, sizeof(buf));
    buf[sizeof(bundle_header_t)] ^= 0xFF;  // 损坏 fw 第一字节
    bundle_info_t info;
    TEST_ASSERT_EQUAL_INT(1, bundle_parse(buf, n, &info));
    TEST_ASSERT_EQUAL_INT(0, bundle_verify_crc32(buf, n, &info));
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_valid);
    RUN_TEST(test_parse_magic_mismatch);
    RUN_TEST(test_parse_version_unsupported);
    RUN_TEST(test_parse_fw_offset_wrong);
    RUN_TEST(test_parse_buffer_too_short);
    RUN_TEST(test_crc32_known_vector);
    RUN_TEST(test_crc32_incremental_matches_oneshot);
    RUN_TEST(test_verify_crc32_match);
    RUN_TEST(test_verify_crc32_mismatch);
    return UNITY_END();
}
