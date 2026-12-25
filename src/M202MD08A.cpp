#include "M202MD08A.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>

// Protocol constants found on a REV.B board (see docs/protocol-notes.md)
static const uint32_t BAUD = 187500;

// ---------- CRC16 / X25 (poly 0x8408 reflected, init 0xFFFF, xorout 0xFFFF) ----------
static uint16_t crc16(const uint8_t *d, uint8_t n) {
  uint16_t c = 0xFFFF;
  while (n--) {
    c ^= *d++;
    for (uint8_t i = 0; i < 8; i++) c = (c & 1) ? (c >> 1) ^ 0x8408 : c >> 1;
  }
  return ~c;
}

// ---------- USART2 low level ----------
static uint8_t s_dePin = PA1;

static void uartBegin() {
  RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
  RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
  // PA2, PA3 -> alternate function 7
  GPIOA->MODER   = (GPIOA->MODER & ~((3u << 4) | (3u << 6))) | (2u << 4) | (2u << 6);
  GPIOA->AFR[0]  = (GPIOA->AFR[0] & ~((0xFu << 8) | (0xFu << 12))) | (7u << 8) | (7u << 12);
  GPIOA->OSPEEDR |= (3u << 4);
  GPIOA->PUPDR   = (GPIOA->PUPDR & ~(3u << 6)) | (1u << 6);   // pull-up on RX
  uint32_t pclk = HAL_RCC_GetPCLK1Freq();
  USART2->BRR = (pclk + BAUD / 2) / BAUD;                      // OVER8 = 0
  USART2->CR2 = (2u << 12);                                    // 2 stop bits
  USART2->CR1 = USART_CR1_M | USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;  // 9 data bits
}

static inline void txRaw(uint16_t v) {
  while (!(USART2->SR & USART_SR_TXE)) {}
  USART2->DR = v & 0x1FF;
}
static inline void busTx(bool on) { digitalWrite(s_dePin, on ? HIGH : LOW); }
static inline void txDone() { while (!(USART2->SR & USART_SR_TC)) {} }

// One bit = 5.33 us at 187.5 kbps
static inline void idleBits(uint8_t n) { delayMicroseconds((uint32_t)n * 16 / 3 + 2); }

static bool rxChar(uint16_t &v, uint32_t timeoutUs) {
  uint32_t t0 = micros();
  while ((micros() - t0) < timeoutUs) {
    uint32_t sr = USART2->SR;
    if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) { (void)USART2->DR; continue; }
    if (sr & USART_SR_RXNE) { v = USART2->DR & 0x1FF; return true; }
  }
  return false;
}
static void rxFlush() { uint16_t d; while (rxChar(d, 300)) {} }

// Triangle n (1..20) -> {byte index in the 0x21 frame (0..3), bit}.
// Byte 0: triangles 1 (bit 1), 2 (bit 0)     verified
// Byte 1: triangles 3..10, byte 2: 11..12, byte 3: 13..20     bit order verified on hardware
static const uint8_t TRI_MAP[20][2] = {
  {0, 1}, {0, 0},
  {1, 7}, {1, 6}, {1, 5}, {1, 4}, {1, 3}, {1, 2}, {1, 1}, {1, 0},
  {2, 1}, {2, 0},
  {3, 7}, {3, 6}, {3, 5}, {3, 4}, {3, 3}, {3, 2}, {3, 1}, {3, 0}
};

// ---------- public ----------
bool M202MD08A::begin(uint8_t dePin) {
  _dePin = dePin;
  s_dePin = dePin;
  pinMode(_dePin, OUTPUT);
  busTx(false);
  uartBegin();
  for (uint8_t r = 0; r < 2; r++) {
    for (uint8_t c = 0; c < 20; c++) _buf[r][c] = ' ';
    _dirty[r] = true;
  }
  _linked = false;
  _locked = false;
  _idleSince = 0;
  return true;
}

void M202MD08A::statusLed(bool enable) {
  _ledEnabled = enable;
  if (!enable && _ledInit) { digitalWrite(_ledPin, _ledActiveLow ? HIGH : LOW); _ledLit = false; }
}

void M202MD08A::setStatusLed(uint8_t pin, bool activeLow) {
  if (_ledInit) digitalWrite(_ledPin, _ledActiveLow ? HIGH : LOW);   // old pin off
  _ledPin = pin;
  _ledActiveLow = activeLow;
  _ledInit = false;                                                  // set up again on the next tick
  _ledEnabled = true;
}

void M202MD08A::ledTick(uint32_t now) {
  if (!_ledEnabled) return;
  if (!_ledInit) {
    pinMode(_ledPin, OUTPUT);
    digitalWrite(_ledPin, _ledActiveLow ? HIGH : LOW);
    _ledLit = false;
    _ledInit = true;
  }
  bool lit = _linked ? ((now % 1000) < 60) : (((now / 100) & 1) == 0);
  if (lit != _ledLit) {
    _ledLit = lit;
    digitalWrite(_ledPin, (lit != _ledActiveLow) ? HIGH : LOW);
  }
}

bool M202MD08A::waitForLink(uint32_t timeoutMs) {
  uint32_t t0 = millis();
  while (!_linked && (millis() - t0) < timeoutMs) update();
  return _linked;
}

void M202MD08A::clearRow(uint8_t row) {
  if (row > 1) return;
  for (uint8_t i = 0; i < 20; i++) _buf[row][i] = ' ';
  _dirty[row] = true;
  _scrolling[row] = false;
  _scrollPaused[row] = false;
  _anim[row] = false;
  _blinkOn[row] = false;
  _blinkVisible[row] = true;
  _row = row;
  _col = 0;
}

void M202MD08A::clear() {
  clearRow(1);
  clearRow(0);                                   // cursor ends at row 0, column 0
}

void M202MD08A::clearAll() {
  clear();
  clearTriangles();
}

void M202MD08A::printField(uint8_t row, uint8_t col, uint8_t width, const char *text) {
  if (row > 1 || col > 19) return;
  if (col + width > 20) width = 20 - col;
  uint8_t len = strlen(text);
  setCursor(row, col);
  for (uint8_t i = 0; i < width; i++) write(i < len ? (uint8_t)text[i] : ' ');
}

void M202MD08A::setCursor(uint8_t row, uint8_t col) {
  _row = row > 1 ? 1 : row;
  _col = col > 19 ? 19 : col;
}

size_t M202MD08A::write(uint8_t c) {
  if (c == '\r') return 1;
  if (c == '\n') { _row = (_row + 1) & 1; _col = 0; return 1; }
  if (c >= 8 && c < 0x20) c = '?';            // unknown control codes
  if (_col < 20) {
    _buf[_row][_col++] = (char)c;
    _dirty[_row] = true;
    _scrolling[_row] = false;                 // direct writing stops a scroll or animation on that row
    _anim[_row] = false;
  }
  return 1;
}

void M202MD08A::padRow() {
  if (!_autoPad || _col >= 20) return;
  for (uint8_t i = _col; i < 20; i++) {
    if (_buf[_row][i] != ' ') { _buf[_row][i] = ' '; _dirty[_row] = true; }
  }
}

size_t M202MD08A::write(const uint8_t *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (b[i] == '\n') padRow();                 // finish the line we are leaving
    write(b[i]);
  }
  if (n == 0 || b[n - 1] != '\n') padRow();      // blank whatever is left to the right of the text
  return n;
}

void M202MD08A::printAt(uint8_t row, uint8_t col, const char *text) {
  setCursor(row, col);
  print(text);
}

void M202MD08A::printCentered(uint8_t row, const char *text) {
  uint8_t len = strlen(text);
  if (len > 20) len = 20;
  uint8_t start = (20 - len) / 2;
  setCursor(row, 0);
  for (uint8_t i = 0; i < 20; i++) write((i >= start && i < start + len) ? (uint8_t)text[i - start] : ' ');
}

void M202MD08A::printLeft(uint8_t row, const char *text) {
  uint8_t len = strlen(text);
  if (len > 20) len = 20;
  setCursor(row, 0);
  for (uint8_t i = 0; i < 20; i++) write(i < len ? (uint8_t)text[i] : ' ');
}

void M202MD08A::printRight(uint8_t row, const char *text) {
  uint8_t len = strlen(text);
  if (len > 20) len = 20;
  uint8_t start = 20 - len;
  setCursor(row, 0);
  for (uint8_t i = 0; i < 20; i++) write(i >= start ? (uint8_t)text[i - start] : ' ');
}

void M202MD08A::scroll(uint8_t row, const char *text, uint16_t intervalMs, ScrollMode mode) {
  if (row > 1) return;
  _anim[row] = false;
  uint8_t len = strlen(text);
  if (len <= 20) {                            // fits: no scrolling needed
    printCentered(row, text);
    _scrolling[row] = false;
    return;
  }
  if (len > 80) len = 80;
  memcpy(_scrollText[row], text, len);
  _scrollLen[row] = len;
  _scrollPos[row] = 0;
  _scrollDir[row] = 1;
  _scrollMode[row] = mode;
  _scrollInt[row] = intervalMs < 20 ? 20 : intervalMs;
  _scrollPaused[row] = false;
  _scrollNext[row] = millis();
  _scrolling[row] = true;
}

void M202MD08A::stopScroll(uint8_t row) {
  if (row <= 1) _scrolling[row] = false;
}

void M202MD08A::setScrollSpeed(uint8_t row, uint16_t intervalMs) {
  if (row <= 1) _scrollInt[row] = intervalMs < 20 ? 20 : intervalMs;
}

void M202MD08A::setScrollHold(uint8_t row, uint16_t holdMs) {
  if (row <= 1) _scrollHold[row] = holdMs;
}

void M202MD08A::pauseScroll(uint8_t row) {
  if (row <= 1) _scrollPaused[row] = true;
}

void M202MD08A::resumeScroll(uint8_t row) {
  if (row > 1) return;
  _scrollPaused[row] = false;
  _scrollNext[row] = millis();
}

// ---------- blinking ----------
void M202MD08A::blink(uint8_t row, uint8_t col, uint8_t len, uint16_t intervalMs) {
  if (row > 1) return;
  if (col > 19 || len == 0) { stopBlink(row); return; }
  if (col + len > 20) len = 20 - col;
  _blinkOn[row] = true;
  _blinkCol[row] = col;
  _blinkLen[row] = len;
  _blinkInt[row] = intervalMs < 100 ? 100 : intervalMs;
  _blinkStart[row] = millis();
  _blinkVisible[row] = true;
  _dirty[row] = true;
}

void M202MD08A::blinkRow(uint8_t row, uint16_t intervalMs) { blink(row, 0, 20, intervalMs); }

void M202MD08A::setBlinkInterval(uint8_t row, uint16_t intervalMs) {
  if (row > 1) return;
  _blinkInt[row] = intervalMs < 100 ? 100 : intervalMs;
  _blinkStart[row] = millis();
}

void M202MD08A::stopBlink(uint8_t row) {
  if (row > 1) return;
  _blinkOn[row] = false;
  if (!_blinkVisible[row]) { _blinkVisible[row] = true; _dirty[row] = true; }
}

void M202MD08A::blinkTick(uint32_t now) {
  for (uint8_t r = 0; r < 2; r++) {
    if (!_blinkOn[r]) continue;
    bool vis = (((now - _blinkStart[r]) / _blinkInt[r]) & 1) == 0;
    if (vis != _blinkVisible[r]) { _blinkVisible[r] = vis; _dirty[r] = true; }
  }
}

// ---------- text animation ----------
void M202MD08A::animate(uint8_t row, const char *text, Effect effect, uint16_t stepMs, bool centered) {
  if (row > 1) return;
  uint8_t len = strlen(text);
  if (len > 20) len = 20;
  uint8_t start = centered ? (20 - len) / 2 : 0;
  for (uint8_t i = 0; i < 20; i++)
    _animTarget[row][i] = (i >= start && i < start + len) ? text[i - start] : ' ';
  memcpy(_animOld[row], _buf[row], 20);
  _scrolling[row] = false;
  _animEffect[row] = effect;
  _animInt[row] = stepMs < 10 ? 10 : stepMs;
  _animStep[row] = 0;
  uint8_t first = 0;
  while (first < 20 && _animTarget[row][first] == ' ') first++;
  uint8_t last = 19;
  while (last > 0 && _animTarget[row][last] == ' ') last--;
  _animFirst[row] = first;
  _animLast[row] = last;
  if (first >= 20) {                          // empty text: just blank the row
    memcpy(_buf[row], _animTarget[row], 20);
    _anim[row] = false;
  } else {
    if (effect != EFFECT_WIPE) for (uint8_t i = 0; i < 20; i++) _buf[row][i] = ' ';
    _animNext[row] = millis();
    _anim[row] = true;
  }
  _dirty[row] = true;
}

void M202MD08A::animStep(uint8_t row) {
  const char *t = _animTarget[row];
  char *b = _buf[row];
  bool done = false;
  switch (_animEffect[row]) {
    case EFFECT_TYPEWRITER: {
      uint8_t s = _animFirst[row] + _animStep[row];          // last typed character
      for (uint8_t i = 0; i < 20; i++) b[i] = i <= s ? t[i] : ' ';
      if (s < _animLast[row] && s + 1 < 20) b[s + 1] = '_';  // cursor
      done = s >= _animLast[row];
      break;
    }
    case EFFECT_WIPE: {
      uint8_t s = _animStep[row];
      for (uint8_t i = 0; i < 20; i++) b[i] = i <= s ? t[i] : (i == s + 1 ? '|' : _animOld[row][i]);
      done = s >= 19;
      break;
    }
    case EFFECT_REVEAL: {
      uint8_t k = _animStep[row] + 1;                        // 1..10 columns each side of the middle
      for (uint8_t i = 0; i < 20; i++) b[i] = (i >= 10 - k && i <= 9 + k) ? t[i] : ' ';
      done = k >= 10;
      break;
    }
  }
  _animStep[row]++;
  if (done) {
    memcpy(b, t, 20);
    _anim[row] = false;
  }
  _dirty[row] = true;
}

void M202MD08A::animTick(uint32_t now) {
  for (uint8_t r = 0; r < 2; r++) {
    if (!_anim[r] || (int32_t)(now - _animNext[r]) < 0) continue;
    _animNext[r] = now + _animInt[r];
    animStep(r);
  }
}

void M202MD08A::stopAnimation(uint8_t row) {
  if (row > 1 || !_anim[row]) return;
  memcpy(_buf[row], _animTarget[row], 20);
  _anim[row] = false;
  _dirty[row] = true;
}

bool M202MD08A::waitAnimations(uint32_t timeoutMs) {
  uint32_t t0 = millis();
  while ((_anim[0] || _anim[1]) && (millis() - t0) < timeoutMs) update();
  return !(_anim[0] || _anim[1]);
}

void M202MD08A::waitMs(uint32_t ms) {
  uint32_t t0 = millis();
  while ((millis() - t0) < ms) update();
}

void M202MD08A::startupAnimation(const char *line1, const char *line2) {
  clear();
  clearTriangles();
  waitMs(300);
  for (uint8_t n = 1; n <= 20; n++) { setTriangles(1UL << (n - 1)); waitMs(40); }          // one triangle runs across
  for (uint8_t n = 1; n <= 20; n++) { setTriangles((1UL << n) - 1); waitMs(25); }          // fills up again
  if (line1) { animate(0, line1, EFFECT_TYPEWRITER, 60, true); waitAnimations(); }
  if (line2) { animate(1, line2, EFFECT_REVEAL, 70, true);     waitAnimations(); }
  for (uint8_t k = 0; k < 3; k++) {                                                        // flash
    clearTriangles(); waitMs(150);
    setTriangles(0xFFFFFUL); waitMs(150);
  }
  waitMs(300);
  clearTriangles();
  waitMs(100);
}

void M202MD08A::setTriangle(uint8_t n, bool on) {
  if (n < 1 || n > 20) return;
  uint32_t m = _triMask;
  if (on) m |= (1UL << (n - 1)); else m &= ~(1UL << (n - 1));
  setTriangles(m);
}

void M202MD08A::setTriangles(uint32_t mask) {
  mask &= 0xFFFFFUL;
  if (mask != _triMask || !_triUsed) _triDirty = true;
  _triMask = mask;
  _triUsed = true;
}

void M202MD08A::createChar(uint8_t index, const uint8_t rows[7]) {
  if (index > 7) return;
  for (uint8_t i = 0; i < 7; i++) _sym[index][i] = rows[i] & 0x1F;
  _symDefined |= (1 << index);
  _symPending |= (1 << index);
}

bool M202MD08A::sendRaw(const uint8_t *data, uint8_t n) {
  if (!_linked) return false;
  return sendInfo(data, n, true);
}

// ---------- protocol (ported from the sketch that linked on a real display) ----------
void M202MD08A::txChar(uint16_t v) { txRaw(v); txDone(); }
void M202MD08A::txData(uint8_t b)  { txRaw(b); txDone(); delayMicroseconds(100); }
void M202MD08A::sendMark(uint16_t v) { txChar(v); idleBits(24); txChar(v); }

void M202MD08A::sendPoll() {
  busTx(true);
  idleBits(12);                               // training: 12 one bits
  sendMark(0x180 | _addr);
  busTx(false);
}

void M202MD08A::sendFrame(uint8_t ctrl, const uint8_t *data, uint8_t n, bool marks) {
  uint8_t buf[64];
  uint8_t k = 0;
  buf[k++] = _addr;
  buf[k++] = ctrl;
  for (uint8_t i = 0; i < n && k < 60; i++) buf[k++] = data[i];
  uint16_t c = crc16(buf, k);
  buf[k++] = c & 0xFF;
  buf[k++] = c >> 8;

  busTx(true);
  idleBits(12);                               // training
  if (marks) {
    delayMicroseconds(1500);
    sendMark(0x1CA);
    delayMicroseconds(3078);
  }
  txChar(0x100 | _addr);                      // 9th bit set: start of frame
  delayMicroseconds(200);                     // long address character
  for (uint8_t i = 1; i < k; i++) txData(buf[i]);
  txChar(0x17E);                              // 9th bit set: end of frame
  busTx(false);
}

M202MD08A::Reply M202MD08A::readReply(uint8_t *rb, uint8_t *rn, uint32_t timeoutUs) {
  uint16_t v;
  *rn = 0;
  if (!rxChar(v, timeoutUs)) return R_NONE;
  if (v == 0x15A) {
    // 0x15A = end-of-poll marker; when the display has a frame it follows ~0.7 ms later
    if (!rxChar(v, 2500)) return R_IDLE;
  }
  if (v != (0x100u | _addr)) return R_OTHER;
  uint8_t k = 0;
  while (rxChar(v, 3000)) {
    if (v == 0x17E) { *rn = k; return R_FRAME; }
    if (k < 60) rb[k++] = v & 0xFF;
  }
  *rn = k;
  return R_OTHER;
}

bool M202MD08A::frameCrcOk(const uint8_t *rb, uint8_t n) {
  if (n < 3) return false;
  uint8_t tmp[64];
  tmp[0] = _addr;
  for (uint8_t i = 0; i < n - 2; i++) tmp[1 + i] = rb[i];
  uint16_t c = crc16(tmp, n - 1);
  return (rb[n - 2] == (c & 0xFF)) && (rb[n - 1] == (c >> 8));
}

M202MD08A::Reply M202MD08A::pollQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries) {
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

M202MD08A::Reply M202MD08A::waitQuiet(uint8_t *rb, uint8_t *rn, uint8_t tries) {
  Reply r = readReply(rb, rn, 8000);          // the answer may come at once ...
  if (r == R_FRAME || r == R_IDLE) return r;
  return pollQuiet(rb, rn, tries);            // ... or only on the next polls
}

void M202MD08A::ackDeviceFrame(const uint8_t *rb) {
  if ((rb[0] & 1) == 0) {                     // information frame from the display
    uint8_t dns = (rb[0] >> 1) & 7;
    if (dns == _nr) _nr = (_nr + 1) & 7;
    delayMicroseconds(200);
    sendFrame(((_nr & 7) << 5) | 0x01, nullptr, 0, false);   // RR
  }
}

bool M202MD08A::sendInfo(const uint8_t *data, uint8_t n, bool marks) {
  uint8_t ctrl = ((_nr & 7) << 5) | ((_ns & 7) << 1);
  sendFrame(ctrl, data, n, marks);
  uint8_t rb[64], rn;
  Reply r = waitQuiet(rb, &rn, 25);
  if (r != R_FRAME || !frameCrcOk(rb, rn)) return false;
  _ns = (_ns + 1) & 7;
  ackDeviceFrame(rb);
  return true;
}

// SNRM (with the two 0x1CA marks in front) -> NSA, then Device Info Request -> info frame.
bool M202MD08A::handshake() {
  uint8_t rb[64], rn;
  delayMicroseconds(200);
  sendFrame(0x83, nullptr, 0, true);
  Reply r = waitQuiet(rb, &rn, 10);
  bool accepted = false;
  if (r == R_FRAME && frameCrcOk(rb, rn)) accepted = (rb[0] == 0x63);   // NSA
  else if (r == R_IDLE) accepted = true;     // display left ROL but the NSA was not seen
  if (!accepted) return false;

  _ns = 0;
  _nr = 0;
  static const uint8_t devReq[] = {0x00, 0x00, 0x01};      // Device Info Request
  delayMicroseconds(200);
  sendFrame(0x00, devReq, sizeof devReq, false);
  Reply r2 = waitQuiet(rb, &rn, 15);
  if (r2 == R_FRAME && frameCrcOk(rb, rn) && (rb[0] & 1) == 0) {
    _ns = 1;
    ackDeviceFrame(rb);
    return true;
  }
  return false;
}

void M202MD08A::linkUp() {
  _linked = true;
  _fails = 0;
  _noReply = 0;
  _locked = true;
  if (_dbg) _dbg->println("[M202] link up");
  delay(20);
  static const uint8_t cs[] = {0x41, 0x0A, 0x00};          // select character set
  sendInfo(cs, 3, true);
  _symPending = _symDefined;                               // re-send symbols and text after a (re)link
  _dirty[0] = _dirty[1] = true;
  if (_triUsed) _triDirty = true;
}

// One pending item per call, so update() never blocks for long.
void M202MD08A::sendPending() {
  bool ok = true;
  if (_symPending) {
    uint8_t k = 0;
    while (!(_symPending & (1 << k))) k++;
    uint8_t d[10];
    d[0] = 0x40;
    d[1] = k;
    for (uint8_t i = 0; i < 7; i++) d[2 + i] = _sym[k][i];
    d[9] = 0x00;
    ok = sendInfo(d, 10, true);
    if (ok) _symPending &= ~(1 << k);
  } else if (_triDirty) {
    uint8_t b[4] = {0, 0, 0, 0};
    for (uint8_t n = 0; n < 20; n++)
      if ((_triMask >> n) & 1) b[TRI_MAP[n][0]] |= (uint8_t)(1 << TRI_MAP[n][1]);
    uint8_t d[23];
    memset(d, 0, sizeof d);
    d[0] = 0x21;
    d[1] = b[0];                               // triangles 1, 2
    d[2] = b[1];                               // 3..10
    d[3] = b[2];                               // 11, 12
    d[4] = b[3];                               // 13..20
    d[22] = (uint8_t)(b[1] + b[2] + b[3]);     // sum of the 20 data bytes
    _triDirty = false;
    ok = sendInfo(d, 23, true);
    if (!ok) _triDirty = true;
  } else {
    for (uint8_t r = 0; r < 2; r++) {
      if (!_dirty[r]) continue;
      uint8_t d[2 + 20 + 1];
      d[0] = r == 0 ? 0x81 : 0x82;
      d[1] = 0x28;
      uint8_t sum = 0;
      char out[20];
      memcpy(out, _buf[r], 20);
      if (_blinkOn[r] && !_blinkVisible[r])                  // hidden phase of a blinking range
        for (uint8_t i = _blinkCol[r]; i < _blinkCol[r] + _blinkLen[r]; i++) out[i] = ' ';
      for (uint8_t i = 0; i < 20; i++) { d[2 + i] = (uint8_t)out[i]; sum += d[2 + i]; }
      d[22] = sum;
      _dirty[r] = false;                       // cleared first: text changed while sending sets it again
      ok = sendInfo(d, 23, true);
      if (!ok) _dirty[r] = true;
      break;                                   // one row per call
    }
  }
  if (ok) {
    _fails = 0;
  } else if (++_fails >= 3) {
    _linked = false;                           // lost the display: handshake again
    _idleSince = millis();
    if (_dbg) _dbg->println("[M202] lost link, retrying");
  }
}

void M202MD08A::scrollTick(uint32_t now) {
  for (uint8_t r = 0; r < 2; r++) {
    if (!_scrolling[r] || _scrollPaused[r] || (int32_t)(now - _scrollNext[r]) < 0) continue;
    uint8_t len = _scrollLen[r];
    uint8_t p = _scrollPos[r];
    bool hold = false;
    if (_scrollMode[r] == SCROLL_LOOP) {
      uint8_t period = len + 3;                // text + 3 spaces, then it wraps around
      for (uint8_t i = 0; i < 20; i++) {
        uint8_t j = (p + i) % period;
        _buf[r][i] = j < len ? _scrollText[r][j] : ' ';
      }
      hold = (p == 0);
      _scrollPos[r] = (p + 1) % period;
    } else {                                   // bounce: to the end and back
      uint8_t maxPos = len - 20;
      for (uint8_t i = 0; i < 20; i++) _buf[r][i] = _scrollText[r][p + i];
      if (p >= maxPos) { _scrollDir[r] = -1; hold = true; }
      else if (p == 0) { _scrollDir[r] = 1; hold = true; }
      _scrollPos[r] = (uint8_t)(p + _scrollDir[r]);
    }
    _dirty[r] = true;
    _scrollNext[r] = now + _scrollInt[r] + (hold ? _scrollHold[r] : 0);
  }
}

void M202MD08A::dbgHex(const char *tag, const uint8_t *b, uint8_t n) {
  if (!_dbg) return;
  _dbg->print(tag);
  for (uint8_t i = 0; i < n; i++) { _dbg->print(' '); if (b[i] < 16) _dbg->print('0'); _dbg->print(b[i], HEX); }
  _dbg->println();
}

void M202MD08A::update() {
  uint32_t now = millis();
  scrollTick(now);
  animTick(now);
  blinkTick(now);
  ledTick(now);
  if (now - _lastPoll < 5) return;
  _lastPoll = now;

  if (!_linked && !_locked) _addr = (_which++ & 1) ? 0x24 : 0x25;   // search for the display address

  rxFlush();
  sendPoll();
  uint8_t rb[64], rn;
  Reply r = readReply(rb, &rn, 6000);
  bool crcOk = (r == R_FRAME) && frameCrcOk(rb, rn);

  if (!_linked) {
    bool rol = crcOk && rb[0] == 0x0F;
    if (r == R_IDLE && !_locked) {             // only the right address answers
      _locked = true;
      _idleSince = now;
      if (_dbg) _dbg->println("[M202] display found (idle); will send SNRM if no ROL comes");
    }
    // A display that is still in an old session answers idle forever and sends no ROL.
    bool stale = (r == R_IDLE) && _idleSince && (now - _idleSince > 2000) && (now - _lastTry > 1500);
    if (rol || stale) {
      _lastTry = now;
      if (rol) _locked = true;
      if (_dbg) _dbg->println(rol ? "[M202] ROL, handshake" : "[M202] idle, sending SNRM");
      if (handshake()) linkUp();
      else if (_dbg) _dbg->println("[M202] handshake failed");
    } else if (crcOk && (rb[0] & 1) == 0) {
      // Display already in a session: take the counters from its own frame.
      _nr = (rb[0] >> 1) & 7;
      _ns = (rb[0] >> 5) & 7;
      _locked = true;
      ackDeviceFrame(rb);
      linkUp();
    }
    return;
  }

  // linked: a display that is switched off or unplugged stops answering the polls
  if (r == R_NONE) {
    if (++_noReply >= 40) {                    // about half a second of silence
      _linked = false;
      _noReply = 0;
      _idleSince = now;
      if (_dbg) _dbg->println("[M202] display not answering, link lost");
      return;
    }
  } else {
    _noReply = 0;
  }
  if (crcOk && rb[0] == 0x0F) {                // display fell back to ROL (reset)
    _linked = false;
    _idleSince = 0;
    if (_dbg) _dbg->println("[M202] display sent ROL again, redoing the handshake");
    return;
  }
  if (crcOk && (rb[0] & 1) == 0) {
    dbgHex("[M202] display frame:", rb, rn);
    ackDeviceFrame(rb);
    return;
  }
  sendPending();
}

// ---------- serial command interface ----------
static void say(Print *p, const char *s) { if (p) p->println(s); }

// Reads up to max comma separated numbers from p. *rest = text after the last comma that was consumed.
static uint8_t parseNums(const char *p, long *v, uint8_t max, const char **rest) {
  uint8_t n = 0;
  while (n < max) {
    char *end;
    long x = strtol(p, &end, 10);
    if (end == p) break;
    v[n++] = x;
    const char *q = end;
    while (*q == ' ') q++;
    if (*q == ',') { p = q + 1; } else { p = q; break; }
  }
  *rest = p;
  return n;
}

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void M202MD08A::pollSerial(Stream &s) {
  while (s.available()) {
    char c = s.read();
    if (c == '\r') continue;
    if (c == '\n') {
      _cmdLine[_cmdLen] = 0;
      if (_cmdLen) command(_cmdLine, &s);
      _cmdLen = 0;
    } else if (_cmdLen < sizeof _cmdLine - 1) {
      _cmdLine[_cmdLen++] = c;
    }
  }
}

bool M202MD08A::command(const char *s, Print *reply) {
  long v[4];
  const char *rest;
  uint8_t n;

  // ---- text ----
  if (!strncasecmp(s, "TOP=", 4) || !strncasecmp(s, "BOT=", 4)) {
    uint8_t row = (s[0] == 'T' || s[0] == 't') ? 0 : 1;
    setCursor(row, 0);
    const char *t = s + 4;
    for (uint8_t i = 0; i < 20; i++) write(t[0] ? *t++ : ' ');     // pads the row
    return true;
  }
  if (!strcasecmp(s, "CLR")) { clear(); return true; }                 // both rows of text; triangles stay
  if (!strcasecmp(s, "CLRTOP")) { clearRow(0); return true; }
  if (!strcasecmp(s, "CLRBOT")) { clearRow(1); return true; }
  if (!strcasecmp(s, "CLRALL")) { clearAll(); return true; }           // text AND triangles
  if (!strncasecmp(s, "CLR=", 4)) {                                    // one row
    int row = atoi(s + 4);
    if (row < 0 || row > 1 || (s[4] != '0' && s[4] != '1')) { say(reply, "CLR=row   (row 0 or 1), or CLR / CLRTOP / CLRBOT / CLRALL"); return false; }
    clearRow(row);
    return true;
  }
  if (!strncasecmp(s, "LEFT=", 5) || !strncasecmp(s, "RIGHT=", 6) || !strncasecmp(s, "CENTER=", 7)) {
    char k = s[0] | 0x20;                                       // 'l', 'r' or 'c'
    n = parseNums(s + (k == 'l' ? 5 : k == 'r' ? 6 : 7), v, 1, &rest);
    if (n != 1 || rest[-1] != ',' || v[0] < 0 || v[0] > 1) { say(reply, "LEFT=row,text  RIGHT=row,text  CENTER=row,text   (row 0 or 1)"); return false; }
    if (k == 'l') printLeft(v[0], rest);
    else if (k == 'r') printRight(v[0], rest);
    else printCentered(v[0], rest);
    return true;
  }
  if (!strncasecmp(s, "AT=", 3)) {
    n = parseNums(s + 3, v, 2, &rest);
    if (n != 2 || rest[-1] != ',' || v[0] < 0 || v[0] > 1) { say(reply, "AT=row,col,text   (row 0 or 1; blanks the rest of the row)"); return false; }
    printAt(v[0], v[1], rest);
    return true;
  }
  if (!strncasecmp(s, "FIELD=", 6)) {
    n = parseNums(s + 6, v, 3, &rest);
    if (n != 3 || rest[-1] != ',' || v[0] < 0 || v[0] > 1 || v[1] < 0 || v[1] > 19 || v[2] < 1) { say(reply, "FIELD=row,col,width,text   (row 0 or 1)"); return false; }
    printField(v[0], v[1], v[2], rest);
    return true;
  }

  // ---- scrolling ----
  if (!strncasecmp(s, "SCROLL=", 7) || !strncasecmp(s, "BOUNCE=", 7)) {
    ScrollMode m = (s[0] == 'S' || s[0] == 's') ? SCROLL_LOOP : SCROLL_BOUNCE;
    n = parseNums(s + 7, v, 2, &rest);
    if (n != 2 || rest[-1] != ',' || v[0] < 0 || v[0] > 1) { say(reply, "SCROLL=row,ms,text  or  BOUNCE=row,ms,text"); return false; }
    scroll(v[0], rest, v[1], m);
    return true;
  }
  if (!strncasecmp(s, "STOP=", 5))   { stopScroll(atoi(s + 5)); return true; }
  if (!strncasecmp(s, "PAUSE=", 6))  { pauseScroll(atoi(s + 6)); return true; }
  if (!strncasecmp(s, "RESUME=", 7)) { resumeScroll(atoi(s + 7)); return true; }
  if (!strncasecmp(s, "SPEED=", 6) || !strncasecmp(s, "HOLD=", 5)) {
    bool speed = (s[0] == 'S' || s[0] == 's');
    n = parseNums(s + (speed ? 6 : 5), v, 2, &rest);
    if (n != 2 || v[0] < 0 || v[0] > 1) { say(reply, "SPEED=row,ms  or  HOLD=row,ms"); return false; }
    if (speed) setScrollSpeed(v[0], v[1]); else setScrollHold(v[0], v[1]);
    return true;
  }

  // ---- blinking ----
  if (!strncasecmp(s, "BLINK=", 6)) {
    n = parseNums(s + 6, v, 4, &rest);
    if (n < 1 || v[0] < 0 || v[0] > 1) { say(reply, "BLINK=row[,ms]   or   BLINK=row,col,len[,ms]"); return false; }
    if (n == 1) blinkRow(v[0]);
    else if (n == 2) blinkRow(v[0], v[1]);
    else if (n == 3) blink(v[0], v[1], v[2]);
    else blink(v[0], v[1], v[2], v[3]);
    return true;
  }
  if (!strncasecmp(s, "NOBLINK=", 8)) { stopBlink(atoi(s + 8)); return true; }

  // ---- animation ----
  if (!strncasecmp(s, "ANIM=", 5) || !strncasecmp(s, "ANIMC=", 6)) {
    bool centered = (s[4] == 'C' || s[4] == 'c');
    n = parseNums(s + (centered ? 6 : 5), v, 1, &rest);
    Effect e = EFFECT_TYPEWRITER;
    bool ok = (n == 1 && rest[-1] == ',' && v[0] >= 0 && v[0] <= 1);
    if (ok) {
      if (!strncasecmp(rest, "TYPE,", 5)) { e = EFFECT_TYPEWRITER; rest += 5; }
      else if (!strncasecmp(rest, "WIPE,", 5)) { e = EFFECT_WIPE; rest += 5; }
      else if (!strncasecmp(rest, "REVEAL,", 7)) { e = EFFECT_REVEAL; rest += 7; }
      else ok = false;
    }
    long ms = 0;
    const char *text = rest;
    if (ok) {
      uint8_t k = parseNums(rest, &ms, 1, &text);
      ok = (k == 1 && text[-1] == ',');
    }
    if (!ok) { say(reply, "ANIM=row,TYPE|WIPE|REVEAL,ms,text   (ANIMC= centers the text)"); return false; }
    animate(v[0], text, e, ms, centered);
    return true;
  }
  if (!strncasecmp(s, "STARTUP=", 8)) {
    char l1[21], l2[21];
    const char *c = strchr(s + 8, ',');
    size_t a = c ? (size_t)(c - (s + 8)) : strlen(s + 8);
    if (a > 20) a = 20;
    memcpy(l1, s + 8, a); l1[a] = 0;
    strncpy(l2, c ? c + 1 : "", 20); l2[20] = 0;
    startupAnimation(l1, l2[0] ? l2 : nullptr);
    return true;
  }

  // ---- triangles ----
  if (!strncasecmp(s, "TRI=", 4)) {
    n = parseNums(s + 4, v, 2, &rest);
    if (n != 2 || v[0] < 1 || v[0] > 20) { say(reply, "TRI=n,0|1   (n = 1..20)"); return false; }
    setTriangle(v[0], v[1] != 0);
    return true;
  }
  if (!strncasecmp(s, "TRIMASK=", 8)) { setTriangles(strtoul(s + 8, nullptr, 16)); return true; }
  if (!strcasecmp(s, "TRICLR") || !strcasecmp(s, "TRIOFFALL")) { allTrianglesOff(); return true; }
  if (!strcasecmp(s, "TRIALL")) { allTrianglesOn(); return true; }
  if (!strncasecmp(s, "TRION=", 6) || !strncasecmp(s, "TRIOFF=", 7)) {
    bool on = (s[3] == 'O' || s[3] == 'o') && (s[4] == 'N' || s[4] == 'n');
    int t = atoi(s + (on ? 6 : 7));
    if (t < 1 || t > 20) { say(reply, "TRION=n or TRIOFF=n   (n = 1..20)"); return false; }
    setTriangle(t, on);
    return true;
  }

  // ---- raw frame ----
  if (!strncasecmp(s, "RAW=", 4)) {
    uint8_t b[40]; uint8_t k = 0;
    const char *p = s + 4;
    while (*p && k < sizeof b) {
      while (*p == ' ') p++;
      int h = hexv(*p); if (h < 0) break;
      int l = hexv(p[1]);
      if (l < 0) { b[k++] = h; p++; } else { b[k++] = (h << 4) | l; p += 2; }
    }
    say(reply, sendRaw(b, k) ? "sent" : "not sent (no link?)");
    return true;
  }

  if (!strcasecmp(s, "HELP") || !strcmp(s, "?")) {
    say(reply, "TOP=text BOT=text CLR CLRTOP CLRBOT CLRALL CLR=row FIELD=row,col,width,text AT=row,col,text  LEFT=row,text RIGHT=row,text CENTER=row,text");
    say(reply, "SCROLL=row,ms,text BOUNCE=row,ms,text SPEED=row,ms HOLD=row,ms PAUSE=row RESUME=row STOP=row");
    say(reply, "BLINK=row[,ms] BLINK=row,col,len[,ms] NOBLINK=row");
    say(reply, "ANIM=row,TYPE|WIPE|REVEAL,ms,text  (ANIMC= centered)  STARTUP=line1,line2");
    say(reply, "TRION=n TRIOFF=n TRIALL TRICLR TRI=n,0|1 TRIMASK=hex RAW=hex bytes");
    return true;
  }
  say(reply, "unknown command, send HELP");
  return false;
}
