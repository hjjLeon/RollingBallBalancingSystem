#include <unity.h>
#include "fs_manager.h"
#include <cstring>

void setUp(void) {}
void tearDown(void) {}

void test_fs_mount(void) {
    bool ok = fs_mount();
    TEST_ASSERT_TRUE(ok);
}

void test_fs_write_and_read(void) {
    const char* data = "hello esp32";
    bool ok = fs_write("/test.txt", (const uint8_t*)data, strlen(data));
    TEST_ASSERT_TRUE(ok);

    String content = fs_read("/test.txt");
    TEST_ASSERT_EQUAL_STRING("hello esp32", content.c_str());

    fs_delete("/test.txt");
}

void test_fs_exists(void) {
    fs_write("/test.txt", (const uint8_t*)"x", 1);
    TEST_ASSERT_TRUE(fs_exists("/test.txt"));
    TEST_ASSERT_FALSE(fs_exists("/no_such_file.txt"));
    fs_delete("/test.txt");
}

void test_fs_list(void) {
    fs_write("/a.txt", (const uint8_t*)"a", 1);
    fs_write("/b.txt", (const uint8_t*)"bb", 2);

    std::vector<FsEntry> files;
    bool ok = fs_list(files);
    TEST_ASSERT_TRUE(ok);

    bool found_a = false, found_b = false;
    for (auto& f : files) {
        if (f.name == "a.txt") { found_a = true; TEST_ASSERT_EQUAL(1, f.size); }
        if (f.name == "b.txt") { found_b = true; TEST_ASSERT_EQUAL(2, f.size); }
    }
    TEST_ASSERT_TRUE(found_a);
    TEST_ASSERT_TRUE(found_b);

    fs_delete("/a.txt");
    fs_delete("/b.txt");
}

void test_fs_delete(void) {
    fs_write("/del.txt", (const uint8_t*)"x", 1);
    bool ok = fs_delete("/del.txt");
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_FALSE(fs_exists("/del.txt"));
}

void test_fs_size_reporting(void) {
    size_t total = fs_total();
    size_t used = fs_used();
    TEST_ASSERT_TRUE(total > 0);
    TEST_ASSERT_TRUE(used <= total);
}

void test_fs_size(void) {
    fs_write("/size_test.txt", (const uint8_t*)"12345", 5);
    TEST_ASSERT_EQUAL(5, fs_size("/size_test.txt"));
    fs_write("/size_test.txt", (const uint8_t*)"1234567890", 10);
    TEST_ASSERT_EQUAL(10, fs_size("/size_test.txt"));
    TEST_ASSERT_EQUAL(0, fs_size("/no_such_file.txt"));
    fs_delete("/size_test.txt");
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_fs_mount);
    RUN_TEST(test_fs_write_and_read);
    RUN_TEST(test_fs_exists);
    RUN_TEST(test_fs_list);
    RUN_TEST(test_fs_delete);
    RUN_TEST(test_fs_size_reporting);
    RUN_TEST(test_fs_size);
    return UNITY_END();
}
