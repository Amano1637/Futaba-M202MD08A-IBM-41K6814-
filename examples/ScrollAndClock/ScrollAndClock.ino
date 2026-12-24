// A scrolling message on the top row and an uptime clock on the bottom row.
#include <M202MD08A.h>

M202MD08A display;

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);
  display.begin();
  display.waitForLink(20000);
  display.clear();
  display.scroll(0, "OLD TECH, NEW LIFE - A 20x2 VFD DRIVEN BY AN STM32 OVER RS-485", 150);
}

void loop() {
  display.update();

  static uint32_t last = 0;
  if (millis() - last >= 1000) {
    last = millis();
    uint32_t s = millis() / 1000;
    char t[21];
    snprintf(t, sizeof t, "%02lu:%02lu:%02lu", (unsigned long)((s / 3600) % 100), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
    display.printCentered(1, t);
  }
}
