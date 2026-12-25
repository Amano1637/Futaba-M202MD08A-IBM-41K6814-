/*
  M202MD08A - Futaba M202MD08A / IBM 41K6814 2x20 VFD over RS-485 (STM32F4, USART2)

  Wiring (3.3 V MCU, MAX485 module on 5 V):
    PA2 (USART2 TX) -> MAX485 DI
    PA3 (USART2 RX) <- MAX485 RO through a 1k / 2k divider
    dePin (default PA1) -> MAX485 DE and RE tied together
    MAX485 A/B -> display U10 pins 6 (A) / 7 (B); common GND

  Usage:
    M202MD08A display;
    void setup() { display.begin(); display.waitForLink(15000); display.print("HELLO"); }
    void loop()  { display.update(); }          // call often; it blocks a few ms per call

  Text is kept in a buffer and sent to the display by update() when something changed.
*/
#pragma once
#include <Arduino.h>

#ifndef LED_BUILTIN
#define LED_BUILTIN PC13            // Black Pill onboard LED
#endif

class M202MD08A : public Print {
public:
  // Sets up USART2 (PA2/PA3) and the direction pin. Returns true when the UART is ready.
  bool begin(uint8_t dePin = PA1);

  // Call from loop() as often as you can. Polls the display, (re)establishes the link,
  // sends changed text, advances scrolling. Blocks for a few ms per call.
  void update();

  bool linked() const { return _linked; }
  // Calls update() until the link is up or the time is over. Returns linked().
  bool waitForLink(uint32_t timeoutMs);

  // ---- status LED (the Black Pill LED on PC13, on by default) ----
  // Not linked (or the display stopped answering): fast blinking, 10 times per second.
  // Linked: a short flash once per second.
  void statusLed(bool enable);                                   // false = never touch the LED pin
  void setStatusLed(uint8_t pin, bool activeLow = true);         // another pin; Black Pill LED is active low

  // ---- text ----
  void clear();                                   // both rows blank, cursor to 0,0 (triangles stay as they are)
  void clearRow(uint8_t row);                     // only this row (0 = top, 1 = bottom); also stops its scroll/animation/blink; triangles stay
  void clearAll();                                // both rows AND all 20 triangles
  void setCursor(uint8_t row, uint8_t col);       // row 0..1, col 0..19
  void printAt(uint8_t row, uint8_t col, const char *text);
  void printCentered(uint8_t row, const char *text);   // overwrites the whole row
  void printLeft(uint8_t row, const char *text);       // text at the left edge, rest of the row blank
  void printRight(uint8_t row, const char *text);      // text at the right edge, rest of the row blank
  // Text in a fixed field of `width` characters starting at col; shorter text is padded with spaces,
  // so no characters of an older, longer text are left over (good for clocks and numbers).
  void printField(uint8_t row, uint8_t col, uint8_t width, const char *text);
  size_t write(uint8_t c) override;               // one character at the cursor, nothing else is touched
  size_t write(const uint8_t *buf, size_t n) override;   // used by print() / println() / printAt(): see setAutoPad
  using Print::write;
  // Automatic overwrite (on by default): after print("text") or printAt(row, col, "text") the rest of that
  // row, from the end of the text to column 19, is filled with spaces, so a shorter text never leaves old
  // characters behind. The cursor stays right after the text. setAutoPad(false) gives the old behaviour
  // (only the characters you print are replaced). printField() always pads just its own field.
  void setAutoPad(bool on) { _autoPad = on; }
  // '\n' moves to the start of the next row

  // ---- scrolling (non-blocking) ----
  // Text longer than 20 characters (up to 80). SCROLL_LOOP: runs off the left side and comes back
  // on the right. SCROLL_BOUNCE: runs to the end, then back again.
  enum ScrollMode : uint8_t { SCROLL_LOOP, SCROLL_BOUNCE };
  void scroll(uint8_t row, const char *text, uint16_t intervalMs = 200, ScrollMode mode = SCROLL_LOOP);
  void stopScroll(uint8_t row);
  void setScrollSpeed(uint8_t row, uint16_t intervalMs);   // ms per step (smaller = faster)
  void setScrollHold(uint8_t row, uint16_t holdMs);        // wait this long at the start (loop) / both ends (bounce)
  void pauseScroll(uint8_t row);
  void resumeScroll(uint8_t row);
  bool scrolling(uint8_t row) const { return row < 2 && _scrolling[row]; }

  // ---- blinking text (non-blocking, keeps blinking while you change the text) ----
  void blinkRow(uint8_t row, uint16_t intervalMs = 500);                                 // whole row
  void blink(uint8_t row, uint8_t col, uint8_t len, uint16_t intervalMs = 500);          // part of a row
  void setBlinkInterval(uint8_t row, uint16_t intervalMs);                               // ms visible = ms hidden
  void stopBlink(uint8_t row);                                                           // text stays visible

  // ---- text animation (non-blocking) ----
  // TYPEWRITER: characters appear one by one with a "_" cursor. WIPE: the new text replaces the
  // old one from left to right behind a "|" edge. REVEAL: the new text opens up from the middle.
  enum Effect : uint8_t { EFFECT_TYPEWRITER, EFFECT_WIPE, EFFECT_REVEAL };
  void animate(uint8_t row, const char *text, Effect effect, uint16_t stepMs = 60, bool centered = false);
  bool animating(uint8_t row) const { return row < 2 && _anim[row]; }
  void stopAnimation(uint8_t row);                          // jump to the final text
  bool waitAnimations(uint32_t timeoutMs = 10000);          // runs update() until both rows are done

  // ---- startup animation (blocking, takes about 4 seconds) ----
  // Triangles run across and fill up, line1 is typed, line2 is revealed, triangles flash, then off.
  void startupAnimation(const char *line1, const char *line2 = nullptr);

  // ---- control from a PC (serial text commands, see examples/SerialConsole) ----
  // Reads characters from the stream without blocking, runs a command at every newline.
  void pollSerial(Stream &s);
  // Runs one command line, e.g. "BLINK=0,500". Answers are printed to reply (may be nullptr).
  bool command(const char *line, Print *reply = nullptr);

  // ---- the 20 triangle marks under row 2 (n = 1..20 from the left) ----
  // Command 0x21: byte 1 = triangles 1,2 (bits 1,0), byte 2 = triangles 3-10, byte 3 = 11-12,
  // byte 4 = 13-20. Bit order verified on hardware (see TRI_MAP in the .cpp).
  void setTriangle(uint8_t n, bool on);
  void setTriangles(uint32_t mask);           // bit 0 = triangle 1 ... bit 19 = triangle 20
  void clearTriangles() { setTriangles(0); }
  void triangleOn(uint8_t n)  { setTriangle(n, true); }
  void triangleOff(uint8_t n) { setTriangle(n, false); }
  void allTrianglesOn()  { setTriangles(0xFFFFFUL); }
  void allTrianglesOff() { setTriangles(0); }
  bool triangle(uint8_t n) const { return n >= 1 && n <= 20 && ((_triMask >> (n - 1)) & 1); }

  // User-defined character 0..7 (shown with character codes 0..7). rows: 7 bytes of 5 bits, top to bottom.
  void createChar(uint8_t index, const uint8_t rows[7]);

  // Experiments: send one information frame (command bytes as the display expects them).
  bool sendRaw(const uint8_t *data, uint8_t n);

  // Optional debug output, e.g. display.setDebug(&Serial);
  void setDebug(Print *p) { _dbg = p; }

private:
  enum Reply { R_NONE, R_IDLE, R_FRAME, R_OTHER };

  // protocol layer
  void txChar(uint16_t v);
  void txData(uint8_t b);
  void sendMark(uint16_t v);
  void sendPoll();
  void sendFrame(uint8_t ctrl, const uint8_t *data, uint8_t n, bool marks);
  Reply readReply(uint8_t *rb, uint8_t *rn, uint32_t timeoutUs);
  bool frameCrcOk(const uint8_t *rb, uint8_t n);
  Reply pollQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries);
  Reply waitQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries);
  void ackDeviceFrame(const uint8_t *rb);
  bool sendInfo(const uint8_t *data, uint8_t n, bool marks);
  bool handshake();
  void linkUp();
  void sendPending();
  void scrollTick(uint32_t now);
  void blinkTick(uint32_t now);
  void ledTick(uint32_t now);
  void animTick(uint32_t now);
  void animStep(uint8_t row);
  void waitMs(uint32_t ms);
  void dbgHex(const char *tag, const uint8_t *b, uint8_t n);

  Print   *_dbg = nullptr;
  uint8_t  _dePin = PA1;
  uint8_t  _addr = 0x24;
  bool     _locked = false;       // display address found
  bool     _linked = false;
  uint8_t  _ns = 0, _nr = 0;
  uint32_t _lastPoll = 0, _idleSince = 0, _lastTry = 0;
  uint8_t  _which = 0;
  uint8_t  _fails = 0;
  uint8_t  _noReply = 0;          // polls in a row the display did not answer

  char     _buf[2][20];
  bool     _dirty[2];
  uint8_t  _row = 0, _col = 0;
  bool     _autoPad = true;
  void     padRow();

  uint32_t _triMask = 0;
  bool     _triDirty = false;
  bool     _triUsed = false;

  uint8_t  _sym[8][7];
  uint8_t  _symDefined = 0;       // bit k: symbol k was defined by the user
  uint8_t  _symPending = 0;       // bit k: symbol k still has to be sent

  bool     _scrolling[2] = {false, false};
  bool     _scrollPaused[2] = {false, false};
  ScrollMode _scrollMode[2] = {SCROLL_LOOP, SCROLL_LOOP};
  char     _scrollText[2][84];
  uint8_t  _scrollLen[2] = {0, 0};
  uint8_t  _scrollPos[2] = {0, 0};      // next position to show
  int8_t   _scrollDir[2] = {1, 1};
  uint16_t _scrollInt[2] = {200, 200};
  uint16_t _scrollHold[2] = {0, 0};
  uint32_t _scrollNext[2] = {0, 0};

  bool     _blinkOn[2] = {false, false};
  bool     _blinkVisible[2] = {true, true};
  uint8_t  _blinkCol[2] = {0, 0};
  uint8_t  _blinkLen[2] = {20, 20};
  uint16_t _blinkInt[2] = {500, 500};
  uint32_t _blinkStart[2] = {0, 0};

  bool     _anim[2] = {false, false};
  Effect   _animEffect[2] = {EFFECT_TYPEWRITER, EFFECT_TYPEWRITER};
  uint8_t  _animStep[2] = {0, 0};
  uint8_t  _animFirst[2] = {0, 0};
  uint8_t  _animLast[2] = {0, 0};
  uint16_t _animInt[2] = {60, 60};
  uint32_t _animNext[2] = {0, 0};
  char     _animTarget[2][20];
  char     _animOld[2][20];

  uint8_t  _ledPin = LED_BUILTIN;
  bool     _ledActiveLow = true;
  bool     _ledEnabled = true;
  bool     _ledLit = false;
  bool     _ledInit = false;

  char     _cmdLine[100];
  uint8_t  _cmdLen = 0;
};
