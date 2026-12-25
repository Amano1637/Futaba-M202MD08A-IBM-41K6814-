// Shows the display's characters 20 at a time (codes 0x20 to 0xFF), with the code range on the bottom row.
// Use it to find out which characters this display can show: photograph each page.
// Codes 0x00-0x07 are the user-defined characters (empty until you define them with createChar).
// Open the Serial Monitor at 115200 (line ending "Newline"):  n = next page, p = previous, a = auto on/off.
#include <M202MD08A.h>

M202MD08A display;
uint8_t base = 0x20;
bool autoAdvance = true;
uint32_t last = 0;

void show() {
  display.clear();
  display.setCursor(0, 0);
  for (uint8_t i = 0; i < 20; i++) {
    uint16_t code = base + i;
    display.write(code <= 0xFF ? (uint8_t)code : (uint8_t)' ');
  }
  uint16_t end = base + 19 > 0xFF ? 0xFF : base + 19;
  char label[21];
  snprintf(label, sizeof label, "%02X-%02X", (unsigned)base, (unsigned)end);
  display.printCentered(1, label);
  Serial.print("codes ");
  Serial.println(label);
}

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);
  display.begin();
  display.waitForLink(20000);
  show();
  last = millis();
}

void loop() {
  display.update();
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'n') { base = base + 20 > 0xFF ? 0x20 : base + 20; show(); last = millis(); }
    if (c == 'p') { base = base <= 0x20 ? 0xFC : base - 20; show(); last = millis(); }
    if (c == 'a') autoAdvance = !autoAdvance;
  }
  if (autoAdvance && millis() - last >= 5000) {
    last = millis();
    base = base + 20 > 0xFF ? 0x20 : base + 20;
    show();
  }
}
