#include <unity.h>
#include <cstring>
#include <thread>
#include <atomic>
#include <chrono>
#include "log.h"
#include "log_native.h"

void setUp(void) {
    log_native_reset_all();
}
void tearDown(void) {}

void test_format(void) {
    log_native_set_millis(1234);
    LOG_INFO("camera", "frame %d captured", 42);
    log_native_flush_now();

    const char* content = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(content, "[t=1234ms]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[INFO]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "[camera]"));
    TEST_ASSERT_NOT_NULL(strstr(content, "frame 42 captured"));
    TEST_ASSERT_NOT_NULL(strchr(content, '\n'));  // 行尾有换行
}

void test_threshold_filter(void) {
    log_native_set_millis(0);
    log_set_level(LOG_INFO);
    log_native_flush_now();  // 清空 ring
    // ring 已空但 FS 已有内容,清掉
    log_native_reset_all();
    log_set_level(LOG_INFO);

    LOG_DEBUG("m", "should be dropped");
    log_native_flush_now();
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));

    log_set_level(LOG_DEBUG);
    LOG_DEBUG("m", "should appear");
    LOG_INFO("m", "and this");
    log_native_flush_now();
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "should appear"));
    TEST_ASSERT_NOT_NULL(strstr(c, "and this"));
}

void test_ring_drain(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    for (int i = 0; i < 10; i++) {
        LOG_INFO("drain", "line-%d", i);
    }
    log_native_flush_now();
    const char* c = log_native_fs_read("/log.txt");
    const char* p0 = strstr(c, "line-0");
    const char* p5 = strstr(c, "line-5");
    const char* p9 = strstr(c, "line-9");
    TEST_ASSERT_NOT_NULL(p0);
    TEST_ASSERT_NOT_NULL(p5);
    TEST_ASSERT_NOT_NULL(p9);
    TEST_ASSERT_LESS_THAN(p5, p0);  // 0 在 5 前: p0 实际值 < p5 阈值
    TEST_ASSERT_LESS_THAN(p9, p5);  // 5 在 9 前
}

void test_ring_overflow(void) {
    log_native_set_millis(0);
    log_set_level(LOG_INFO);
    log_native_reset_all();
    log_set_level(LOG_INFO);

    // 写 200 行,每行 ~100 字节,远超 4KB ring
    for (int i = 0; i < 200; i++) {
        LOG_INFO("test", "line-%04d-padding-padding-padding-padding-padding", i);
    }
    log_native_flush_now();

    // 文件应 < ring 大小 + 200 行 (因为丢老)
    size_t sz = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(4096 + 200, sz);  // = LOG_BUFFER_SIZE + 200 行 prefix

    // 至少最后几行应在
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "line-0199"));
    TEST_ASSERT_NOT_NULL(strstr(c, "line-0198"));
    // 最早的行应不在
    TEST_ASSERT_NULL(strstr(c, "line-0000\n"));
}

void test_long_line(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    // 500 字符的消息,超过 LOG_LINE_MAX=256
    LOG_INFO("m", "%0500d", 1);
    log_native_flush_now();

    const char* c = log_native_fs_read("/log.txt");
    size_t sz = log_native_fs_size("/log.txt");
    // 截断后 line = "[t=*ms] [INFO] [m] " (20 字节) + 截断的 fmt + "\n" = ≤ 256
    TEST_ASSERT_LESS_OR_EQUAL(256, sz);
    // 不应崩溃,且行尾有 \n
    TEST_ASSERT_EQUAL('\n', c[sz - 1]);
}

void test_set_level_persists(void) {
    log_native_reset_all();
    log_set_level(LOG_DEBUG);
    // set_level 异步落 NVS,触发 flush 落盘
    log_native_flush_now();
    // 验证 NVS 已被写
    uint8_t v = log_native_nvs_get("log", "level");
    TEST_ASSERT_EQUAL_HEX8((uint8_t)LOG_DEBUG, v);
    TEST_ASSERT_EQUAL(LOG_DEBUG, log_get_level());
}

void test_nvs_default(void) {
    log_native_reset_all();
    // NVS 初始空
    TEST_ASSERT_FALSE(log_native_nvs_has("log", "level"));
    // log_init 时应读到 LOG_LEVEL_DEFAULT
    log_init();
    TEST_ASSERT_EQUAL(LOG_INFO, log_get_level());  // 默认 INFO
}

void test_file_auto_create(void) {
    log_native_reset_all();
    TEST_ASSERT_FALSE(log_native_fs_exists("/log.txt"));
    log_init();
    TEST_ASSERT_TRUE(log_native_fs_exists("/log.txt"));
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));
}

void test_clear_truncates(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    log_init();  // 创建 /log.txt
    LOG_INFO("m", "before clear");
    log_native_flush_now();
    TEST_ASSERT_GREATER_THAN(0, log_native_fs_size("/log.txt"));

    log_clear();
    TEST_ASSERT_TRUE(log_native_fs_exists("/log.txt"));  // 文件应仍存在(空)
    TEST_ASSERT_EQUAL(0, log_native_fs_size("/log.txt"));

    // clear 后再写,功能应正常
    LOG_INFO("m", "after clear");
    log_native_flush_now();
    TEST_ASSERT_GREATER_THAN(0, log_native_fs_size("/log.txt"));
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "after clear"));
    TEST_ASSERT_NULL(strstr(c, "before clear"));
}

void test_rewind_truncates(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);
    log_init();  // creates /log.txt

    // 阶段 1: 跑 25 轮,每轮 200 行 ≈ 16KB,但 ring 4KB 每轮只 flush 4KB
    // 25 轮 × 4KB ≈ 100KB > 64KB,触发 rewind
    for (int round = 0; round < 25; round++) {
        for (int i = 0; i < 200; i++) {
            LOG_INFO("big", "padding-padding-padding-padding-padding-%04d", i);
        }
        log_native_flush_now();
    }

    // 阶段 2: 此时文件应稳定在 ≤ 64KB + 1 行 (rewind 持续生效)
    size_t s1 = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, s1);
    TEST_ASSERT_GREATER_THAN(32 * 1024, s1);  // 不应被吞到 0

    // 阶段 3: 写一行 marker,验证新内容被保留(rewind 不会删最新)
    LOG_INFO("new", "RETAIL-MARKER-XYZ");
    log_native_flush_now();
    size_t s2 = log_native_fs_size("/log.txt");
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, s2);

    // 阶段 4: 早期内容应被 truncate 掉
    const char* c = log_native_fs_read("/log.txt");
    TEST_ASSERT_NOT_NULL(strstr(c, "RETAIL-MARKER-XYZ"));  // 最新在
    // 最早的几行 "padding...-0000" 应不在 (因为 rewind)
    TEST_ASSERT_NULL(strstr(c, "padding-padding-padding-padding-padding-0000\n"));
}

void test_concurrent_emit(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    auto worker = [](int tid) {
        for (int i = 0; i < 1000; i++) {
            LOG_INFO("t", "[%d-%04d]", tid, i);
        }
    };

    std::thread t1(worker, 1);
    std::thread t2(worker, 2);
    std::thread t3(worker, 3);
    std::thread t4(worker, 4);
    t1.join(); t2.join(); t3.join(); t4.join();
    log_native_flush_now();

    size_t sz = log_native_fs_size("/log.txt");
    // 4000 行 × ~40 字节 = 160KB,远超 4KB ring,会有大量 drop
    // 但 flush 后文件应包含最新的一部分
    TEST_ASSERT_GREATER_THAN(0, sz);
    TEST_ASSERT_LESS_OR_EQUAL(64 * 1024 + 256, sz);

    // 4 个 thread 各自 1000 行,reorder + rewind 后,文件里至少有一些完整行
    // (不做 "特定 thread 的最新行必须在" 的强假设,因为 ring 4KB < 总 100KB,
    //  大量 drop,具体哪些行活下来取决于 OS 调度顺序,不是确定性)
    const char* c = log_native_fs_read("/log.txt");
    size_t line_count = 0;
    for (const char* p = c; *p; p++) if (*p == '\n') line_count++;
    TEST_ASSERT_GREATER_THAN(0, line_count);
    // 4KB ring,每行 ~25 字节 → 最多 ~160 行;远低于 4000
    TEST_ASSERT_LESS_OR_EQUAL(200, line_count);
}

void test_concurrent_set_get(void) {
    log_native_reset_all();
    log_set_level(LOG_INFO);

    std::atomic<bool> stop{false};
    auto setter = [&stop]() {
        int i = 0;
        while (!stop) {
            log_set_level((LogLevel)(i % 4));
            i++;
        }
    };
    auto getter = [&stop]() {
        while (!stop) {
            LogLevel l = log_get_level();
            TEST_ASSERT(l >= LOG_DEBUG && l <= LOG_ERROR);
        }
    };

    std::thread t1(setter);
    std::thread t2(getter);
    std::thread t3(getter);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop = true;
    t1.join(); t2.join(); t3.join();
}

void test_init_idempotent(void) {
    log_native_reset_all();
    log_init();
    log_set_level(LOG_DEBUG);
    log_init();  // 第二次,应 no-op
    TEST_ASSERT_EQUAL(LOG_DEBUG, log_get_level());
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_format);
    RUN_TEST(test_threshold_filter);
    RUN_TEST(test_ring_drain);
    RUN_TEST(test_ring_overflow);
    RUN_TEST(test_long_line);
    RUN_TEST(test_set_level_persists);
    RUN_TEST(test_nvs_default);
    RUN_TEST(test_file_auto_create);
    RUN_TEST(test_clear_truncates);
    RUN_TEST(test_rewind_truncates);
    RUN_TEST(test_concurrent_emit);
    RUN_TEST(test_concurrent_set_get);
    RUN_TEST(test_init_idempotent);
    return UNITY_END();
}
