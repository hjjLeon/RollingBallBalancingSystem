#ifdef PIO_UNIT_TESTING
// Native test mode: provide a stub so the src library compiles
// The actual main() is in each test file
void setup() {}
void loop() {}
#else
#include <Arduino.h>

#define STATUS_LED 33  // 板载红色 LED

void setup() {
    Serial.begin(115200);
    pinMode(STATUS_LED, OUTPUT);
    delay(1000);
    Serial.println("hello from esp32-cam");
}

void loop() {
    digitalWrite(STATUS_LED, HIGH);
    delay(500);
    digitalWrite(STATUS_LED, LOW);
    delay(500);
    Serial.println("tick");
}
#endif
