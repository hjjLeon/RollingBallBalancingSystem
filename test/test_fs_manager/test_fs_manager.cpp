#include <unity.h>
#include "fs_manager.h"

void setUp(void) {}
void tearDown(void) {}

void test_fs_mount_creates_dir(void) {
    bool ok = fs_mount();
    TEST_ASSERT_TRUE(ok);
}

void test_fs_write_and_read(void) {
    const char* data = "hello esp32";
    bool ok = fs_write("/test.txt", (const uint8_t*)data, 11);
    TEST_ASSERT_TRUE(ok);

    String content = fs_read("/test.txt");
    TEST_ASSERT_EQUAL_STRING("hello esp32", content.c_str());
}

void test_fs_exists(void) {
    TEST_ASSERT_TRUE(fs_exists("/test.txt"));
    TEST_ASSERT_FALSE(fs_exists("/no_such_file.txt"));
}

void test_fs_list(void) {
    fs_write("/a.txt", (const uint8_t*)"a", 1);
    fs_write("/b.txt", (const uint8_t*)"bb", 2);

    std::vector<FsEntry> files;
    bool ok = fs_list(files);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_TRUE(files.size() >= 2);
}

void test_fs_delete(void) {
    bool ok = fs_delete("/test.txt");
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_FALSE(fs_exists("/test.txt"));
}

void test_fs_size_reporting(void) {
    size_t used = fs_used();
    size_t total = fs_total();
    TEST_ASSERT_TRUE(total > 0);
    TEST_ASSERT_TRUE(used <= total);
}

void test_fs_write_cleanup(void) {
    // Clean up test files
    fs_delete("/a.txt");
    fs_delete("/b.txt");
    fs_delete("/test.txt");
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_fs_mount_creates_dir);
    RUN_TEST(test_fs_write_and_read);
    RUN_TEST(test_fs_exists);
    RUN_TEST(test_fs_list);
    RUN_TEST(test_fs_delete);
    RUN_TEST(test_fs_size_reporting);
    RUN_TEST(test_fs_write_cleanup);
    return UNITY_END();
}
