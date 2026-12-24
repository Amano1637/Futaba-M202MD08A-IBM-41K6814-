/*
  Futaba M202MD08A (IBM 41K6814) 2x20 VFD  <-  STM32F401CCU6 Black Pill
  RS-485, 9-bit UART, 187.5 kbps                                  -- v4.8

  What this does:
    The display already answers our polls with ROL, so the link works. What fails
    is the SNRM step. This sketch waits for ROL and then tries 96 variants of the
    SNRM frame, one per ROL, one result line per variant. A variant "works" when,
    after the SNRM, the display also answers our Device Info Request with a valid
    frame. The first working variant is kept and used to show text.

  Variants (all combinations):
    ctrl   0x83 / 0x93         SNRM control byte (0x93 = with P/F bit)
    stop   2 / 1               stop bits of the SNRM frame
    train  12 / 24             training bits before the frame
    gap    200 / 100 / 400 us  pause after the address character
    pre    200 / 1500 us       pause between the ROL and the SNRM
    marks  0 / 1               two 0x1CA marks before the SNRM
  Variant #0 = marks before the SNRM (the one that got an NSA in the first run).

  Arduino IDE: Board Generic STM32F4 series -> BlackPill F401CC, upload with
  STM32CubeProgrammer (DFU), USB support: CDC (generic 'Serial' supersede U(S)ART).
  Serial Monitor: 115200 baud, line ending "Newline".

  WIRING (same as before):
    PA2 -> MAX485 DI,  PA3 <- RO (1k/2k divider),  PA1 -> DE+RE,  common GND.

  Serial commands (not case sensitive):
    S           restart the sweep from variant #0
    TOP=hello   BOT=world   CLR       (after a variant worked)
    RAW=82 28 41 42 ...   send these hex bytes as one frame (experiments)
    SYM         define 8 user symbols (8th row may light the triangles) and show them
    ROWSWEEP[=xx]  writes 20 x FF under command bytes xx..9F; two triangles lit up during it
    TRISTEP=cc     like TRIPOS but waits for a key at each position
    TRIATTR=cc     command cc, 20 x FF, attribute byte 00..FF
    TRIPOS=cc      command cc with FF at one of 20 positions at a time (maps the triangles)
    CMDSWEEP[=xx]  short frames [cmd, 00/01/03] under command bytes xx..9F (brightness?)
    ATTRSWEEP   line 2 with attribute byte 00..FF, looking for the triangle marks
    CHARSWEEP   line 2 filled with codes 00..1F and 7F..FF, looking for the triangle marks

  LED PC13: fast blink = sweeping / searching, slow blink = link up.
*/

#define LED_PIN PC13

const uint8_t DE_PIN = PA1;

// Must stay above all functions (Arduino IDE auto-prototypes would miss them otherwise)
enum Reply { R_NONE, R_IDLE, R_FRAME, R_OTHER };

struct Variant {
  uint8_t  ctrl;
  uint8_t  stop;      // stop bits for our frames: 2 (normal) or 1
  uint8_t  train;     // training bits
  uint16_t gap;       // us after the address character
  uint16_t pre;       // us before the SNRM
  bool     marks;     // 0x1CA marks before the SNRM
};

const uint8_t NVAR = 96;

// ---------- CRC16 / X25 (poly 0x8408 reflected, init 0xFFFF, xorout 0xFFFF) ----------
uint16_t crc16(const uint8_t *d, uint8_t n) {
  uint16_t c = 0xFFFF;
  while (n--) {
    c ^= *d++;
    for (uint8_t i = 0; i < 8; i++) c = (c & 1) ? (c >> 1) ^ 0x8408 : c >> 1;
  }
  return ~c;
}

// ---------- USART2, 9 data bits, no parity, 2 stop bits ----------
void uartBegin(uint32_t baud) {
  RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
  RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
  // PA2, PA3 -> alternate function 7
  GPIOA->MODER   = (GPIOA->MODER & ~((3u << 4) | (3u << 6))) | (2u << 4) | (2u << 6);
  GPIOA->AFR[0]  = (GPIOA->AFR[0] & ~((0xFu << 8) | (0xFu << 12))) | (7u << 8) | (7u << 12);
  GPIOA->OSPEEDR |= (3u << 4);
  GPIOA->PUPDR   = (GPIOA->PUPDR & ~(3u << 6)) | (1u << 6);   // pull-up on RX
  uint32_t pclk = HAL_RCC_GetPCLK1Freq();
  USART2->BRR = (pclk + baud / 2) / baud;                      // OVER8 = 0
  USART2->CR2 = (2u << 12);                                    // STOP = 10 -> 2 stop bits
  USART2->CR1 = USART_CR1_M | USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;  // M=1 -> 9 bits
}

// change the number of stop bits (UART briefly disabled)
void setStop(uint8_t n) {
  uint32_t cr1 = USART2->CR1;
  USART2->CR1 = cr1 & ~USART_CR1_UE;
  USART2->CR2 = (n == 2) ? (2u << 12) : 0;
  USART2->CR1 = cr1 | USART_CR1_UE;
}

inline void txRaw(uint16_t v) {
  while (!(USART2->SR & USART_SR_TXE)) {}
  USART2->DR = v & 0x1FF;
}
inline void busTx(bool on) { digitalWrite(DE_PIN, on ? HIGH : LOW); }
inline void txDone() { while (!(USART2->SR & USART_SR_TC)) {} }

// One bit = 5.33 us at 187.5 kbps
inline void idleBits(uint8_t n) { delayMicroseconds((uint32_t)n * 16 / 3 + 2); }

// returns true and a 9-bit value if a character arrives within timeout_us
bool rxChar(uint16_t &v, uint32_t timeout_us) {
  uint32_t t0 = micros();
  while ((micros() - t0) < timeout_us) {
    uint32_t sr = USART2->SR;
    if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) { (void)USART2->DR; continue; }
    if (sr & USART_SR_RXNE) { v = USART2->DR & 0x1FF; return true; }
  }
  return false;
}
void rxFlush() { uint16_t d; while (rxChar(d, 300)) {} }

// ---------- protocol ----------
uint8_t  ADDR = 0x25;       // 0x24 or 0x25, found by polling, then locked
bool     addrLocked = false;
uint8_t  ns   = 0;
uint8_t  nr   = 0;
bool     linkUp = false;

Variant  cur = {0x83, 2, 12, 200, 200, true};          // used by sendFrame (default = v3.1)
const Variant DEF = {0x83, 2, 12, 200, 200, true};

void txChar(uint16_t v) { txRaw(v); txDone(); }
void txData(uint8_t b)  { txRaw(b); txDone(); delayMicroseconds(100); }

void sendMark(uint16_t v) { txChar(v); idleBits(24); txChar(v); }

void sendPoll() {
  busTx(true);
  idleBits(12);
  sendMark(0x180 | ADDR);
  busTx(false);
}

// address char (9th bit set), ctrl, data, CRC lo, CRC hi, flag 0x17E. Timing from 'cur'.
void sendFrame(uint8_t ctrl, const uint8_t *data, uint8_t n, bool marks) {
  uint8_t buf[64];
  uint8_t k = 0;
  buf[k++] = ADDR;
  buf[k++] = ctrl;
  for (uint8_t i = 0; i < n; i++) buf[k++] = data[i];
  uint16_t c = crc16(buf, k);
  buf[k++] = c & 0xFF;
  buf[k++] = c >> 8;

  if (cur.stop != 2) setStop(cur.stop);
  busTx(true);
  idleBits(cur.train);
  if (marks) {
    delayMicroseconds(1500);
    sendMark(0x1CA);
    delayMicroseconds(3078);
  }
  txChar(0x100 | ADDR);
  delayMicroseconds(cur.gap);
  for (uint8_t i = 1; i < k; i++) txData(buf[i]);
  txChar(0x17E);
  busTx(false);
  if (cur.stop != 2) setStop(2);
}

Reply readReply(uint8_t *rb, uint8_t *rn, uint32_t timeout_us) {
  uint16_t v;
  *rn = 0;
  if (!rxChar(v, timeout_us)) return R_NONE;
  if (v == 0x15A) {
    // 0x15A = end-of-poll marker. When the display has a frame to send, the frame
    // follows ~0.7 ms later (seen on the analyzer). Alone = really idle.
    if (!rxChar(v, 2500)) return R_IDLE;
  }
  if (v != (0x100u | ADDR)) { return R_OTHER; }
  uint8_t k = 0;
  while (rxChar(v, 3000)) {
    if (v == 0x17E) { *rn = k; return R_FRAME; }
    if (k < 60) rb[k++] = v & 0xFF;
  }
  *rn = k;
  return R_OTHER;
}

bool frameCrcOk(const uint8_t *rb, uint8_t n) {
  if (n < 3) return false;
  uint8_t tmp[64];
  tmp[0] = ADDR;
  for (uint8_t i = 0; i < n - 2; i++) tmp[1 + i] = rb[i];
  uint16_t c = crc16(tmp, n - 1);
  return (rb[n - 2] == (c & 0xFF)) && (rb[n - 1] == (c >> 8));
}

void printHex(uint8_t b) { if (b < 16) Serial.print('0'); Serial.print(b, HEX); }

void printFrame(const char *tag, Reply r, const uint8_t *rb, uint8_t n) {
  Serial.print(tag);
  if (r == R_NONE)  { Serial.println(" -"); return; }
  if (r == R_IDLE)  { Serial.println(" 15A (idle)"); return; }
  Serial.print(r == R_FRAME ? " frame: 1" : " garbage: 1");
  Serial.print(ADDR, HEX);
  for (uint8_t i = 0; i < n; i++) { Serial.print(' '); printHex(rb[i]); }
  if (r == R_FRAME) Serial.print(frameCrcOk(rb, n) ? "  [CRC ok]" : "  [CRC BAD]");
  Serial.println();
}

// Poll (quietly) until a frame or an idle answer comes back; at most 'tries' polls.
Reply pollQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries) {
  Reply r = R_NONE;
  for (uint8_t t = 0; t < tries; t++) {
    delayMicroseconds(1600);
    rxFlush();
    sendPoll();
    r = readReply(rb, rn, 6000);
    if (r == R_FRAME || r == R_IDLE) return r;
  }
  return r;
}

// Answer may come at once or only on the next polls.
Reply waitQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries) {
  Reply r = readReply(rb, rn, 8000);
  if (r == R_FRAME || r == R_IDLE) return r;
  return pollQuiet(rb, rn, tries);
}

void ackDeviceFrame(const uint8_t *rb, uint8_t rn) {
  (void)rn;
  if ((rb[0] & 1) == 0) {
    uint8_t dns = (rb[0] >> 1) & 7;
    if (dns == nr) nr = (nr + 1) & 7;
    delayMicroseconds(200);
    sendFrame(((nr & 7) << 5) | 0x01, nullptr, 0, false);
  }
}

bool sendInfo(const uint8_t *data, uint8_t n, bool marks) {
  uint8_t ctrl = ((nr & 7) << 5) | ((ns & 7) << 1);
  sendFrame(ctrl, data, n, marks);
  uint8_t rb[64], rn;
  Reply r = waitQuiet(rb, &rn, 25);
  printFrame("  <-", r, rb, rn);
  if (r != R_FRAME || !frameCrcOk(rb, rn)) return false;
  ns = (ns + 1) & 7;
  ackDeviceFrame(rb, rn);
  return true;
}

// ---------- the sweep ----------
Variant makeVariant(uint8_t i) {
  static const uint16_t gaps[3] = {200, 100, 400};
  Variant v;
  v.marks = (i % 2) == 0;            i /= 2;     // #00 = with marks (this one worked)
  v.pre   = (i % 2) ? 1500 : 200;    i /= 2;
  v.gap   = gaps[i % 3];             i /= 3;
  v.train = (i % 2) ? 24 : 12;       i /= 2;
  v.stop  = (i % 2) ? 1 : 2;         i /= 2;
  v.ctrl  = (i % 2) ? 0x93 : 0x83;
  return v;
}

void printTag(uint8_t idx, const Variant &v) {
  char b[80];
  snprintf(b, sizeof b, "#%02u ctrl=%02X stop=%u train=%u gap=%u pre=%u marks=%u | ",
           idx, v.ctrl, v.stop, v.train, v.gap, v.pre, v.marks ? 1 : 0);
  Serial.print(b);
}

// One attempt. Returns true if the display answered the Device Info Request.
bool tryVariant(uint8_t idx) {
  uint8_t rb[64], rn;
  Variant v = makeVariant(idx);
  cur = v;
  printTag(idx, v);

  delayMicroseconds(v.pre);
  sendFrame(v.ctrl, nullptr, 0, v.marks);                 // SNRM
  Reply r = waitQuiet(rb, &rn, 10);

  // what did the display say to the SNRM?
  uint8_t state;   // 0 none, 1 idle, 2 NSA, 3 ROL again, 4 other frame, 5 bad CRC, 6 garbage
  if (r == R_FRAME) {
    if (!frameCrcOk(rb, rn)) state = 5;
    else if (rb[0] == 0x63) state = 2;
    else if (rb[0] == 0x0F) state = 3;
    else state = 4;
  } else if (r == R_IDLE) state = 1;
  else if (r == R_OTHER) state = 6;
  else state = 0;

  static const char *const names[] = {"silent", "idle", "NSA", "ROL again (refused)",
                                      "other frame", "bad CRC", "garbage"};
  Serial.print("SNRM: ");
  Serial.print(names[state]);
  if (state == 4 || state == 5) { for (uint8_t i = 0; i < rn; i++) { Serial.print(' '); printHex(rb[i]); } }

  bool ok = false;
  if (state == 1 || state == 2) {
    // display seems to have accepted: first I-frame = Device Info Request
    static const uint8_t devReq[] = {0x00, 0x00, 0x01};
    ns = 0;
    nr = 0;
    delayMicroseconds(200);
    cur = DEF;                                            // I-frames with the default timing
    sendFrame(0x00, devReq, sizeof devReq, false);
    Reply r2 = waitQuiet(rb, &rn, 15);
    if (r2 == R_FRAME && frameCrcOk(rb, rn) && (rb[0] & 1) == 0) {
      Serial.print(" | DEVINFO: frame");
      for (uint8_t i = 0; i < rn; i++) { Serial.print(' '); printHex(rb[i]); }
      ns = 1;
      ackDeviceFrame(rb, rn);
      ok = true;
    } else {
      Serial.print(" | DEVINFO: ");
      Serial.print(r2 == R_FRAME ? "other frame" : r2 == R_IDLE ? "idle" : r2 == R_OTHER ? "garbage" : "silent");
    }
  }
  Serial.println();
  cur = DEF;           // after the attempt all frames use the default timing
  return ok;
}

// ---------- display commands ----------
void clearLines() {
  static const uint8_t c1[] = {0x01, 0x28};
  static const uint8_t c2[] = {0x02, 0x28};
  sendInfo(c1, 2, true);
  sendInfo(c2, 2, true);
}

void selectCharset() {
  static const uint8_t cs[] = {0x41, 0x0A, 0x00};
  sendInfo(cs, 3, true);
}

// 20 raw character codes, any attribute byte (the normal value is 0x28)
void writeLineRaw(uint8_t cmd, uint8_t attr, const uint8_t *ch) {
  uint8_t d[2 + 20 + 1];
  d[0] = cmd;
  d[1] = attr;
  uint8_t sum = 0;
  for (uint8_t i = 0; i < 20; i++) { d[2 + i] = ch[i]; sum += ch[i]; }
  d[22] = sum;
  sendInfo(d, 23, true);
}

void writeLineAttr(uint8_t cmd, uint8_t attr, const char *text) {
  uint8_t ch[20];
  bool end = false;
  for (uint8_t i = 0; i < 20; i++) {
    uint8_t c = 0x20;
    if (!end && text[i]) c = (uint8_t)text[i]; else end = true;
    if (c < 0x20 || c > 0x7E) c = '?';
    ch[i] = c;
  }
  writeLineRaw(cmd, attr, ch);
}

void writeLine(uint8_t cmd, const char *text) {   // cmd 0x81 top, 0x82 bottom
  writeLineAttr(cmd, 0x28, text);
}

// keep the link alive while waiting (poll every ~5 ms, acknowledge what the display sends)
void keepAlive(uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    rxFlush();
    sendPoll();
    uint8_t rb[64], rn;
    Reply r = readReply(rb, &rn, 6000);
    if (r == R_FRAME && frameCrcOk(rb, rn)) ackDeviceFrame(rb, rn);
    delay(5);
  }
}

// ---------- experiments: find the command for the triangle marks under line 2 ----------
int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// RAW=82 28 41 42 ...   sends these bytes as one information frame (no checksum added)
void rawSend(const char *s) {
  uint8_t buf[40];
  uint8_t n = 0;
  while (*s && n < sizeof buf) {
    while (*s == ' ') s++;
    int h = hexVal(*s);
    if (h < 0) break;
    int l = hexVal(s[1]);
    if (l < 0) { buf[n++] = h; s += 1; }
    else { buf[n++] = (h << 4) | l; s += 2; }
  }
  Serial.print("RAW "); Serial.print(n); Serial.println(" bytes");
  if (n) sendInfo(buf, n, true);
}

// ATTRSWEEP: line 2 written with attribute byte 0x00..0xFF (normal = 0x28), 0.5 s each.
// Watch the triangles and note the value shown on the display. Any key in the monitor stops it.
void attrSweep() {
  Serial.println("ATTRSWEEP: line 2 shows the attribute byte; watch the triangles. Send any key to stop.");
  for (int a = 0; a < 256; a++) {
    char t[24];
    snprintf(t, sizeof t, "ATTR %02X ABCDEFGHIJKL", a);
    Serial.print("attr "); printHex(a); Serial.println();
    writeLineAttr(0x82, a, t);
    keepAlive(500);
    if (Serial.available()) { while (Serial.available()) Serial.read(); break; }
  }
  writeLine(0x82, "SWEEP DONE");
}

// CHARSWEEP: line 2 filled with one character code, 0x00..0xFF except plain ASCII, 0.5 s each.
void charSweep() {
  Serial.println("CHARSWEEP: line 2 = 20 x one code. Send any key to stop.");
  for (int c = 0; c < 256; c++) {
    if (c >= 0x20 && c <= 0x7E) continue;
    uint8_t ch[20];
    for (uint8_t i = 0; i < 20; i++) ch[i] = c;
    Serial.print("code "); printHex(c); Serial.println();
    writeLineRaw(0x82, 0x28, ch);
    keepAlive(500);
    if (Serial.available()) { while (Serial.available()) Serial.read(); break; }
  }
  writeLine(0x82, "SWEEP DONE");
}

// SYM: define the 8 user symbols (command 0x40, index, 8 rows) and show them.
// Idea: the 8th row byte of a user symbol may drive the triangle mark under line 2.
// Symbol k = a bar (7 rows of 0x0E). 8th row: sym 0,2,4,6 = 0x00; sym 1 = 0x01, 3 = 0x04, 5 = 0x10, 7 = 0x1F.
void defineUserSyms() {
  static const uint8_t last[8] = {0x00, 0x01, 0x00, 0x04, 0x00, 0x10, 0x00, 0x1F};
  for (uint8_t k = 0; k < 8; k++) {
    uint8_t d[10];
    d[0] = 0x40;
    d[1] = k;
    for (uint8_t i = 0; i < 7; i++) d[2 + i] = 0x0E;
    d[9] = last[k];
    sendInfo(d, 10, true);
  }
}

void showUserSyms() {
  uint8_t ch[20];
  for (uint8_t i = 0; i < 20; i++) ch[i] = 0x20;
  for (uint8_t i = 0; i < 8; i++) { ch[i] = i; ch[10 + i] = 0x80 + i; }   // codes 00-07 and 80-87
  writeLineRaw(0x81, 0x28, ch);
  writeLineRaw(0x82, 0x28, ch);
}

// parse a hex number from "xx" (returns -1 when empty / not hex)
int parseHexArg(const char *s) {
  int v = 0, n = 0;
  while (*s && hexVal(*s) >= 0 && n < 2) { v = (v << 4) | hexVal(*s); s++; n++; }
  return n ? v : -1;
}

// ROWSWEEP[=start]: the triangle marks seem to be a command that takes [0x28, 20 x 0xFF, sum].
// Tries cmd = start..0x9F (default 03), 0.9 s each, not the known commands.
// Watch the triangles under line 2 (and any other change). Send any key to stop: the monitor then
// tells you the command it was on and the one before it.
// Once triangles are on, power-cycle the display (12 V off/on) before sweeping again.
void rowSweep(int start) {
  Serial.println("ROWSWEEP: watch the triangles under line 2. Send any key to stop.");
  uint8_t ff[20];
  for (uint8_t i = 0; i < 20; i++) ff[i] = 0xFF;
  int prev = -1;
  for (int c = (start < 0x03 ? 0x03 : start); c <= 0x9F; c++) {
    if (c == 0x40 || c == 0x41 || c == 0x81 || c == 0x82) continue;      // known commands
    Serial.print("cmd "); printHex(c); Serial.println();
    writeLineRaw(c, 0x28, ff);
    keepAlive(900);
    if (Serial.available()) {
      while (Serial.available()) Serial.read();
      Serial.print("STOPPED at cmd "); printHex(c);
      Serial.print("  (the one before: "); if (prev >= 0) printHex(prev); else Serial.print("-");
      Serial.println(")");
      return;
    }
    prev = c;
  }
  Serial.println("ROWSWEEP finished");
}

// CMDSWEEP[=start]: short frames [cmd, level] with level 00, 01, 03 for every command byte
// (looking for BRIGHTNESS, or anything else that changes). 0.5 s per frame. Any key stops it.
void cmdSweep(int start) {
  Serial.println("CMDSWEEP: watch brightness / triangles. Send any key to stop.");
  static const uint8_t levels[3] = {0x00, 0x01, 0x03};
  for (int c = (start < 0x03 ? 0x03 : start); c <= 0x9F; c++) {
    if (c == 0x40 || c == 0x41 || c == 0x81 || c == 0x82) continue;
    for (uint8_t k = 0; k < 3; k++) {
      uint8_t d[2] = {(uint8_t)c, levels[k]};
      Serial.print("cmd "); printHex(c); Serial.print(" level "); printHex(levels[k]); Serial.println();
      sendInfo(d, 2, true);
      keepAlive(500);
      if (Serial.available()) {
        while (Serial.available()) Serial.read();
        Serial.print("STOPPED at cmd "); printHex(c); Serial.print(" level "); printHex(levels[k]); Serial.println();
        return;
      }
    }
  }
  Serial.println("CMDSWEEP finished");
}

// TRIPOS=cc : tests command cc as the triangle row. First all 20 data bytes = 0 (do the triangles go
// OUT?), then 0xFF at one position at a time (which triangle lights for which position?). 0.7 s each.
// Run it for the candidates, e.g. TRIPOS=1F, TRIPOS=20, TRIPOS=21. Any key stops it.
void triPos(int cmd) {
  if (cmd < 0) { Serial.println("TRIPOS=cc  (cc = command byte in hex)"); return; }
  Serial.print("TRIPOS cmd "); printHex(cmd); Serial.println("  - watch the triangles. Any key stops.");
  uint8_t ch[20];
  memset(ch, 0, sizeof ch);
  Serial.println("all zero");
  writeLineRaw(cmd, 0x28, ch);
  keepAlive(1500);
  for (uint8_t p = 0; p < 20; p++) {
    memset(ch, 0, sizeof ch);
    ch[p] = 0xFF;
    Serial.print("FF at position "); Serial.println(p);
    writeLineRaw(cmd, 0x28, ch);
    keepAlive(700);
    if (Serial.available()) { while (Serial.available()) Serial.read(); Serial.println("stopped"); return; }
  }
  memset(ch, 0, sizeof ch);
  Serial.println("all zero again");
  writeLineRaw(cmd, 0x28, ch);
}

// waits for a key while keeping the link alive; returns the key
char waitKey() {
  while (!Serial.available()) keepAlive(100);
  char c = Serial.read();
  while (Serial.available()) Serial.read();
  return c;
}

// TRISTEP=cc : like TRIPOS but it WAITS for you at every step (no timing problems).
// For each data position 0..19 it sends FF there and zero elsewhere, prints the position and waits.
// Write down which triangles (1..20 from the left) are lit, then send any key (q = quit).
void triStep(int cmd) {
  if (cmd < 0) { Serial.println("TRISTEP=cc"); return; }
  uint8_t ch[20];
  memset(ch, 0, sizeof ch);
  writeLineRaw(cmd, 0x28, ch);
  Serial.println("all zero sent: are ALL triangles off now? Send a key to start.");
  if (waitKey() == 'q') return;
  for (uint8_t p = 0; p < 20; p++) {
    memset(ch, 0, sizeof ch);
    ch[p] = 0xFF;
    writeLineRaw(cmd, 0x28, ch);
    Serial.print("position "); Serial.print(p); Serial.println(" = FF   -> which triangles are lit? then a key");
    if (waitKey() == 'q') break;
  }
  memset(ch, 0, sizeof ch);
  writeLineRaw(cmd, 0x28, ch);
  Serial.println("done, all zero sent");
}

// TRIATTR=cc : command cc with all 20 data bytes FF and the attribute byte 00..FF (normal 28).
// Maybe the two left triangles depend on it. 0.6 s per value, any key stops.
void triAttr(int cmd) {
  if (cmd < 0) { Serial.println("TRIATTR=cc"); return; }
  uint8_t ff[20];
  memset(ff, 0xFF, sizeof ff);
  for (int a = 0; a < 256; a++) {
    Serial.print("attr "); printHex(a); Serial.println();
    writeLineRaw(cmd, a, ff);
    keepAlive(600);
    if (Serial.available()) { while (Serial.available()) Serial.read(); Serial.print("STOPPED at attr "); printHex(a); Serial.println(); return; }
  }
  Serial.println("TRIATTR finished");
}

// ---------- state / input ----------
uint8_t sweepIdx = 0;
bool    sweeping = true;
uint32_t idleSince = 0, lastTry = 0;   // old-session detection (see loop)
char    usbBuf[44];  uint8_t usbLen = 0;

void handleLine(char *s) {
  if (!strcasecmp(s, "S")) {
    sweepIdx = 0; sweeping = true; linkUp = false; addrLocked = false; idleSince = 0;
    Serial.println("sweep restarted");
  }
  else if (!linkUp) Serial.println("no link yet (S = restart the sweep)");
  else if (!strncasecmp(s, "TOP=", 4)) writeLine(0x81, s + 4);
  else if (!strncasecmp(s, "BOT=", 4)) writeLine(0x82, s + 4);
  else if (!strcasecmp(s, "CLR"))      clearLines();
  else if (!strncasecmp(s, "RAW=", 4)) rawSend(s + 4);
  else if (!strcasecmp(s, "SYM")) { defineUserSyms(); showUserSyms(); }
  else if (!strncasecmp(s, "ROWSWEEP", 8)) rowSweep(s[8] == '=' ? parseHexArg(s + 9) : -1);
  else if (!strncasecmp(s, "TRISTEP", 7)) triStep(s[7] == '=' ? parseHexArg(s + 8) : -1);
  else if (!strncasecmp(s, "TRIATTR", 7)) triAttr(s[7] == '=' ? parseHexArg(s + 8) : -1);
  else if (!strncasecmp(s, "TRIPOS", 6)) triPos(s[6] == '=' ? parseHexArg(s + 7) : -1);
  else if (!strncasecmp(s, "CMDSWEEP", 8)) cmdSweep(s[8] == '=' ? parseHexArg(s + 9) : -1);
  else if (!strcasecmp(s, "ATTRSWEEP")) attrSweep();
  else if (!strcasecmp(s, "CHARSWEEP")) charSweep();
  else Serial.println("Use TOP=..., BOT=..., CLR, RAW=hex bytes, SYM, TRIPOS=cc, ROWSWEEP, CMDSWEEP, ATTRSWEEP, CHARSWEEP, S");
}

void readInput() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { usbBuf[usbLen] = 0; if (usbLen) handleLine(usbBuf); usbLen = 0; }
    else if (usbLen < 40) usbBuf[usbLen++] = c;
  }
}

void setup() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  Serial.begin(115200);
  pinMode(DE_PIN, OUTPUT);
  busTx(false);
  uartBegin(187500);
  uint32_t t0 = millis();
  while (!Serial && (millis() - t0) < 8000) {}
  delay(500);
  Serial.println();
  Serial.print("M202MD08A v4.8 / PCLK1 = ");
  Serial.print(HAL_RCC_GetPCLK1Freq());
  Serial.print(" Hz, BRR = ");
  Serial.println(USART2->BRR);
  Serial.println("Waiting for ROL, then trying 96 SNRM variants (send S to restart)");
}

void loop() {
  static uint32_t lastPoll = 0;
  static uint8_t which = 0;

  static uint32_t lastLed = 0;
  static bool ledOn = true;
  if (millis() - lastLed >= (linkUp ? 1000u : 200u)) {
    lastLed = millis();
    ledOn = !ledOn;
    digitalWrite(LED_PIN, ledOn ? LOW : HIGH);
  }

  if (millis() - lastPoll >= 5) {
    lastPoll = millis();
    if (!linkUp && !addrLocked) { ADDR = (which++ & 1) ? 0x24 : 0x25; }

    rxFlush();
    sendPoll();
    uint8_t rb[64], rn;
    Reply r = readReply(rb, &rn, 6000);

    // heartbeat while nothing has answered yet (so the monitor is never blank)
    static uint32_t polls = 0, lastBeat = 0, seen = 0;
    polls++;
    if (r != R_NONE) seen++;
    if (!addrLocked && millis() - lastBeat >= 2000) {
      lastBeat = millis();
      Serial.print("alive: polls sent ");
      Serial.print(polls);
      Serial.print(", answers heard ");
      Serial.println(seen);
    }

    // The display may still be in an old session (e.g. after we were reset): it then
    // answers every poll with a bare 0x15A and never sends ROL. Then send the SNRM anyway.
    bool rol = (r == R_FRAME && frameCrcOk(rb, rn) && rb[0] == 0x0F);
    if (r == R_IDLE && !linkUp && !addrLocked) {
      addrLocked = true;
      idleSince = millis();
      Serial.print("display answers idle at address 0x"); Serial.print(ADDR, HEX);
      Serial.println(" and sends no ROL: probably still in an old session -> will send SNRM");
    }
    bool stale = (r == R_IDLE && !linkUp && sweeping && idleSince &&
                  millis() - idleSince > 2000 && millis() - lastTry > 1500);

    if ((rol && !linkUp) || stale) {
      lastTry = millis();
      if (rol && !addrLocked) {
        addrLocked = true;
        Serial.print("ROL from address 0x"); Serial.println(ADDR, HEX);
      }
      if (sweeping) {
        if (tryVariant(sweepIdx)) {
          Serial.print(">>> VARIANT #"); Serial.print(sweepIdx);
          Serial.println(" WORKS - tell me this line and the SNRM line above it");
          linkUp = true;
          sweeping = false;
          delay(20);
          selectCharset();
          clearLines();
          writeLine(0x81, "STM32 + M202MD08A");
          writeLine(0x82, "SWEEP OK");
        } else {
          sweepIdx++;
          if (sweepIdx >= NVAR) {
            sweeping = false;
            Serial.println("Sweep finished: no variant worked. Send me this whole log + the analyzer capture.");
          }
        }
      }
    } else if (r == R_FRAME && frameCrcOk(rb, rn) && (rb[0] & 1) == 0) {
      // information frame from the display
      printFrame(linkUp ? "display ->" : "display (already linked, resync) ->", r, rb, rn);
      if (!linkUp) {
        // The display is already past SNRM (it was waiting for our RR). Take the counters
        // from its frame: its Ns = what we have received, its Nr = what it expects from us.
        nr = (rb[0] >> 1) & 7;
        ns = (rb[0] >> 5) & 7;
        addrLocked = true;
        sweeping = false;
        ackDeviceFrame(rb, rn);
        linkUp = true;
        Serial.println(">>> LINK UP (display was already in session)");
        delay(20);
        selectCharset();
        clearLines();
        writeLine(0x81, "STM32 + M202MD08A");
        writeLine(0x82, "SWEEP OK");
      } else {
        ackDeviceFrame(rb, rn);
      }
    } else if (linkUp && r == R_FRAME && frameCrcOk(rb, rn) && rb[0] == 0x0F) {
      linkUp = false;
      sweeping = true;
      sweepIdx = 0;
      Serial.println("display dropped the link (ROL again) - redoing the handshake");
    }
  }

  readInput();
}
