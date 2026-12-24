// Basic: write text at chosen positions. Serial Monitor 115200 shows what the library is doing.
#include <M202MD08A.h>

M202MD08A display;

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);        // optional: link messages in the Serial Monitor
  display.begin();                  // USART2: PA2 -> DI, PA3 <- RO (divider), PA1 -> DE+RE
  display.waitForLink(20000);       // up to 20 s for the handshake

  display.clear();
  display.print("HELLO");                 // row 0, column 0
  display.setCursor(1, 7);                // row 1, column 7
  display.print("WORLD");
  display.printAt(0, 15, "ok");           // row 0, column 15
}

void loop() {
  display.update();                 // keeps the link alive and sends changed text
}
