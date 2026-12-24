// Lights the 20 triangle marks one at a time, left to right, with its number on the display.
// Check the order: if a step lights a different triangle than the number shown, tell me.
#include <M202MD08A.h>

M202MD08A display;
uint8_t n = 0;
uint32_t last = 0;

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);
  display.begin();
  display.waitForLink(20000);
  display.clear();
  display.printCentered(0, "TRIANGLE WALK");
}

void loop() {
  display.update();
  if (millis() - last < 1000) return;
  last = millis();

  n = (n % 22) + 1;                       // 1..20 single triangles, 21 = all on, 22 = all off
  char t[21];
  if (n <= 20) {
    display.setTriangles(1UL << (n - 1));
    snprintf(t, sizeof t, "triangle %u", n);
  } else if (n == 21) {
    display.setTriangles(0xFFFFFUL);
    snprintf(t, sizeof t, "all on");
  } else {
    display.clearTriangles();
    snprintf(t, sizeof t, "all off");
  }
  display.printCentered(1, t);
  Serial.println(t);
}
