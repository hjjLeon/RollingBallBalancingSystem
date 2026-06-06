#include <unity.h>
#include "vision.h"

void setUp(void) {}
void tearDown(void) {}

void test_placeholder_returns_false(void) {
    uint16_t frame[320 * 240] = {0};
    BallPos pos;
    bool found = vision_find_ball(frame, 320, 240, &pos);
    TEST_ASSERT_FALSE(found);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_placeholder_returns_false);
    return UNITY_END();
}
