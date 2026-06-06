#include <unity.h>
#include <cstring>
#include <cstdio>
#include <string>

// 从 web_api.cpp 提取的纯逻辑副本（用于测试）
static std::string format_uptime_test(unsigned long total_sec) {
    unsigned long sec = total_sec;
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
    return std::string(buf);
}

void setUp(void) {}
void tearDown(void) {}

void test_uptime_seconds_only(void) {
    std::string r = format_uptime_test(33);
    TEST_ASSERT_EQUAL_STRING("0h 0m 33s", r.c_str());
}

void test_uptime_hours_minutes(void) {
    std::string r = format_uptime_test(3723);  // 1h 2m 3s
    TEST_ASSERT_EQUAL_STRING("1h 2m 3s", r.c_str());
}

void test_uptime_with_days(void) {
    std::string r = format_uptime_test(90061);  // 1d 1h 1m 1s
    TEST_ASSERT_EQUAL_STRING("1d 1h 1m 1s", r.c_str());
}

void test_uptime_zero(void) {
    std::string r = format_uptime_test(0);
    TEST_ASSERT_EQUAL_STRING("0h 0m 0s", r.c_str());
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_uptime_seconds_only);
    RUN_TEST(test_uptime_hours_minutes);
    RUN_TEST(test_uptime_with_days);
    RUN_TEST(test_uptime_zero);
    return UNITY_END();
}
