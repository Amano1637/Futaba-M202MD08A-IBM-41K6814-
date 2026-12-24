// Runs through the text effects by itself: startup animation, blinking, typewriter / wipe / reveal,
// bounce scrolling with a pause. Nothing to type.
#include <M202MD08A.h>

M202MD08A display;
uint8_t phase = 0;
uint32_t phaseStart = 0;

static void next(uint8_t p) { phase = p; phaseStart = millis(); }
static bool after(uint32_t ms) { return millis() - phaseStart >= ms; }

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);
  display.begin();
  display.waitForLink(20000);
  display.startupAnimation("M202MD08A", "EFFECTS DEMO");   // blocks for about 4 seconds
  next(0);
}

void loop() {
  display.update();

  switch (phase) {
    case 0:                                                  // blinking
      display.clear();
      display.printCentered(0, "BLINKING ROW");
      display.printAt(1, 0, "only THIS part blinks");
      display.blinkRow(0, 400);
      display.blink(1, 5, 4, 250);
      next(1);
      break;
    case 1:
      if (after(5000)) { display.stopBlink(0); display.stopBlink(1); next(2); }
      break;
    case 2:                                                  // typewriter, then wipe
      display.clear();
      display.animate(0, "Typewriter effect", M202MD08A::EFFECT_TYPEWRITER, 80);
      next(3);
      break;
    case 3:
      if (!display.animating(0)) { display.animate(1, "Wipe in from left", M202MD08A::EFFECT_WIPE, 60); next(4); }
      break;
    case 4:
      if (!display.animating(1) && after(1500)) { display.animate(0, "Reveal from middle", M202MD08A::EFFECT_REVEAL, 90, true); next(5); }
      break;
    case 5:
      if (!display.animating(0) && after(2000)) {
        display.clear();
        display.setScrollHold(0, 1500);                      // wait 1.5 s at both ends
        display.scroll(0, "BOUNCE: THIS TEXT RUNS TO THE END AND BACK AGAIN", 150, M202MD08A::SCROLL_BOUNCE);
        display.scroll(1, "LOOP: THIS ONE RUNS AROUND AND AROUND IN A CIRCLE", 100, M202MD08A::SCROLL_LOOP);
        next(6);
      }
      break;
    case 6:
      if (after(12000)) { display.pauseScroll(0); display.pauseScroll(1); next(7); }
      break;
    case 7:                                                  // paused for 3 s, then faster
      if (after(3000)) {
        display.resumeScroll(0); display.resumeScroll(1);
        display.setScrollSpeed(0, 60); display.setScrollSpeed(1, 50);
        next(8);
      }
      break;
    case 8:
      if (after(10000)) next(0);                             // start over
      break;
  }
}
