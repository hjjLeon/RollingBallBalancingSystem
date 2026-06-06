#ifdef PIO_UNIT_TESTING
// Native test mode: provide a stub so the src library compiles
// The actual main() is in each test file
void setup() {}
void loop() {}
#else
#include <Arduino.h>
#include "servo_driver.h"
#include "config.h"

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("M2: servo driver test");

    servo_driver_init();
    Serial.println("servos initialized to neutral (90 deg)");
}

void loop() {
    // 慢扫三个舵机：90° → 100° → 80° → 90°（每个 1s）
    double angles[3] = {GEOM_THETA0, GEOM_THETA0, GEOM_THETA0};
    servo_driver_set_angles(angles);
    Serial.println("90 90 90");
    delay(1000);

    angles[0] = 100; angles[1] = 100; angles[2] = 100;
    servo_driver_set_angles(angles);
    Serial.println("100 100 100");
    delay(1000);

    angles[0] = 80; angles[1] = 80; angles[2] = 80;
    servo_driver_set_angles(angles);
    Serial.println("80 80 80");
    delay(1000);
}
#endif
