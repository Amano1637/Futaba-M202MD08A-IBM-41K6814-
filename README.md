# Futaba M202MD08A / IBM 41K6814 VFD controller

Arduino library and reverse-engineering notes for the **Futaba M202MD08A (IBM 41K6814)** 2x20 vacuum
fluorescent display, driven through its original **RS-485** port from an **STM32F401 Black Pill** and a
MAX485 module. The goal: bring this older industrial display back to life with a modern microcontroller,
without its original host system.

**Status: working.** The link comes up, text, scrolling, effects and all 20 triangle marks run on a real
board. Details under [Status](#status).

## Project overview

The M202MD08A is an industrial alphanumeric VFD originally designed for IBM systems. Instead of a
conventional parallel interface it uses RS-485 with an unusual configuration:

- Baud rate: 187,500 bps
- UART: 9-bit data
- Stop bits: 2
- Communication: half-duplex RS-485
- Protocol: IBM 4680 serial architecture (SDLC-like framing, CRC-16/X-25)

The library handles polling, the SNRM handshake, sequence numbers, CRC and acknowledgements, so your
sketch only needs `begin()`, `print()` and `setCursor()`.

## Status

Tested on a real **REV.B** board with an STM32F401 Black Pill: link and handshake, text and positioning,
scrolling (loop and bounce), the 20 triangle marks, blinking text, typewriter / wipe / reveal animations,
the startup animation, serial text commands and the status LED (fast blinking without the display, a slow
flash with it). Other board revisions are untested; reports are welcome (see [Feedback](#feedback)).

**Brightness and inversion do not exist as software commands on this display.** We swept every command
byte 00..FF in several frame shapes and watched for any change; nothing happened (details under
[Not supported](#not-supported)).

### Development stages

- [x] **Stage 1, communication:** USART2 at 187,500 baud, 9-bit data, 2 stop bits, manual RS-485 direction
  control, device address detection, polling, CRC-16/X-25.
- [x] **Stage 2, protocol connection:** SNRM (with the two `0x1CA` marks), NSA, device info request,
  sequence numbers, RR acknowledgements.
- [x] **Stage 3, display control:** character set, clearing, text on both 20-character lines, user-defined
  characters, the triangle marks.
- [x] **Stage 4, standalone controller:** USB serial commands, scrolling, blinking, animations, startup
  animation, status LED.
- [ ] Bluetooth control (HC-05), more projects built on top of it.

## Hardware

| Component | Purpose |
|---|---|
| Futaba M202MD08A (IBM 41K6814) | 2x20 VFD |
| STM32F401CCU6 Black Pill | main microcontroller |
| MAX485 module | RS-485 transceiver |
| 12 V power supply | display power |
| USB connection | programming and serial debugging |

### Wiring (3.3 V MCU, MAX485 module on 5 V)

| Black Pill | MAX485 module |
|---|---|
| PA2 (USART2 TX) | DI |
| PA3 (USART2 RX) | RO, through a divider (1k from RO to PA3, 2k from PA3 to GND) |
| PA1 (or the pin passed to `begin()`) | DE and RE tied together |
| 5V | VCC |
| GND | GND, common with the display |

The divider protects the 3.3 V input of the STM32 from the 5 V receiver output.

MAX485 **A and B go to U10, the SN75176 footprint on the display board: pin 6 = A, pin 7 = B** (the CN2
connector has no A/B). Swap them if the display never answers. Power the display with 12 V on CN2 pins 7
and 9, GND on pins 1 and 5.

## Install

1. On GitHub press **Code > Download ZIP**.
2. In the Arduino IDE: **Sketch > Include Library > Add .ZIP Library** and pick the zip.
3. Open **File > Examples > M202MD08A**. Try `EffectsDemo` first.

### Arduino IDE settings

Arduino IDE 1.8.19, STM32 core (STM32duino) 2.7.1, Board *Generic STM32F4 series*, part
*BlackPill F401CC*, **USB support: CDC**, upload method STM32CubeProgrammer (DFU). Serial Monitor 115200.
The firmware writes to the STM32 USART2 registers directly, because the standard Arduino serial
interface cannot do the 9-bit communication.

## Usage

```cpp
#include <M202MD08A.h>
M202MD08A display;

void setup() {
  display.begin();
  display.waitForLink(20000);
  display.clear();
  display.print("HELLO");
  display.setCursor(1, 7);
  display.print("WORLD");
}

void loop() { display.update(); }    // keeps the link alive and sends changed text
```

## API

| Call | What it does |
|---|---|
| `begin(dePin = PA1)` | set up USART2 and the direction pin |
| `update()` | **call from `loop()` often**; polls, handshakes, sends changed rows, advances scrolling; blocks a few ms per call |
| `linked()`, `waitForLink(ms)` | link state |
| `clear()` | blank both rows of text; the triangles stay as they are |
| `clearRow(row)` | blank only the top (0) or bottom (1) row, and stop its scroll / animation / blinking; the other row and the triangles are not touched |
| `clearAll()` | blank both rows **and** switch off all 20 triangles |
| `setCursor(row, col)` | row 0-1, column 0-19 |
| `print(...)`, `println(...)` | normal Arduino printing, `\n` moves to the next row. **Overwrites automatically:** the rest of the row after the text is filled with spaces, so shorter text never leaves old characters behind |
| `printAt(row, col, text)` | text at any position, same automatic overwrite: everything to the right of the text is blanked |
| `setAutoPad(false)` | turn the automatic overwrite off (then only the characters you print are replaced) |
| `printLeft(row, text)`, `printCentered(row, text)`, `printRight(row, text)` | align a whole row (the rest of the row is blanked, so no old characters are left over); `printAt` stays available for exact placement |
| `printField(row, col, width, text)` | write text into a fixed-width field and pad with blanks, so a shorter value never leaves old characters behind. Unlike `printAt` it touches only its own `width` characters, so use it for a partial update next to other text on the same row (a number in a corner, say) |
| `scroll(row, text, ms, mode)`, `stopScroll(row)` | non-blocking scrolling for text longer than 20 characters (up to 80); mode `SCROLL_LOOP` or `SCROLL_BOUNCE` |
| `setScrollSpeed(row, ms)`, `setScrollHold(row, ms)`, `pauseScroll(row)`, `resumeScroll(row)` | change speed, wait at the start / ends, pause |
| `blinkRow(row, ms)`, `blink(row, col, len, ms)`, `stopBlink(row)`, `setBlinkInterval(row, ms)` | blinking text; keeps blinking when the text changes |
| `animate(row, text, effect, stepMs, centered)`, `animating(row)`, `stopAnimation(row)`, `waitAnimations()` | `EFFECT_TYPEWRITER`, `EFFECT_WIPE`, `EFFECT_REVEAL` |
| `startupAnimation(line1, line2)` | triangles run across and fill, line 1 typed, line 2 revealed, triangles flash (blocks about 4 s) |
| `statusLed(bool)`, `setStatusLed(pin, activeLow)` | the Black Pill LED (PC13): fast blinking while the display is not linked or stops answering (switched off, cable unplugged), a short flash every second when linked; on by default |
| `pollSerial(Serial)`, `command("BLINK=0,500")` | control the display with text commands from a PC, see below |
| `triangleOn(n)`, `triangleOff(n)`, `setTriangle(n, on)`, `triangle(n)` | the 20 triangle marks under row 2, n = 1..20 from the left; `triangle(n)` tells if one is on |
| `setTriangles(mask)`, `allTrianglesOn()`, `allTrianglesOff()`, `clearTriangles()` | all triangles at once (mask bit 0 = triangle 1 ... bit 19 = triangle 20) |
| `createChar(index, rows[7])` | user character 0-7, shown with character codes 0-7 |
| `sendRaw(data, n)` | one information frame, for experiments |
| `setDebug(&Serial)` | link messages |

See [Character set](#character-set) for the characters that are known to work.

## Examples

* `Basic` - positioned text
* `ScrollAndClock` - scrolling message plus an uptime clock
* `EffectsDemo` - runs through blinking, animations and scroll modes by itself
* `SerialConsole` - control everything from the Serial Monitor, type `HELP`
* `TriangleWalk` - lights the 20 triangles one at a time, with their number on the display
* `CharMap` - shows character codes 0x20-0xFF, 20 per page, so you can see what your display has
  (serial keys `n` / `p` / `a`)
* `ProtocolExplorer` - the reverse-engineering tool, kept on purpose: it tries 96 handshake variants and
  has the command sweeps that found the triangle marks. Start here if your board revision does not link.

## Triangle marks

There is one triangle under each of the 20 character cells of line 2. Command `0x21` (found with the
sweeps in `ProtocolExplorer`, tested on a REV.B board): the frame data is `21, A, B, C, D, ...` followed
by padding to 23 bytes and the sum of the 20 data bytes. A bit 1 = triangle 1, A bit 0 = triangle 2,
B lights triangles 3-10, C lights 11-12, D lights 13-20, everything after D is ignored, and all-zero turns
them off. In each byte the leftmost triangle is the highest bit (verified with `examples/TriangleWalk`).

The checksum is the 8-bit sum of the 20 bytes **after** the `A` byte (so `RAW=21 03 FF*20` ends in `EC`).
This is verified on the real display; including `A` in the sum does not work.

Triangles are independent of text: `clear()`, `clearRow()` and every print call leave them alone.
Use `triangleOn(n)` / `triangleOff(n)` for one mark, `allTrianglesOn()` / `allTrianglesOff()` for all,
and `clearAll()` if you want text and triangles gone together.

## Serial commands

`display.pollSerial(Serial)` in `loop()` runs one command per line (rows are 0 and 1):

```
TOP=text  BOT=text  AT=row,col,text  LEFT=row,text  RIGHT=row,text  CENTER=row,text
FIELD=row,col,width,text
CLR  CLRTOP  CLRBOT  CLR=row  CLRALL      (CLR* clears text only; CLRALL also clears the triangles)
SCROLL=row,ms,text  BOUNCE=row,ms,text  SPEED=row,ms  HOLD=row,ms  PAUSE=row  RESUME=row  STOP=row
BLINK=row[,ms]  BLINK=row,col,len[,ms]  NOBLINK=row
ANIM=row,TYPE|WIPE|REVEAL,ms,text   ANIMC=... (centered)   STARTUP=line1,line2
TRION=n  TRIOFF=n  TRIALL  TRICLR  TRI=n,0|1  TRIMASK=hex  RAW=hex bytes  HELP
```

## Not supported

* **Brightness and display inversion**: no software command exists as far as we could find. Every command
  byte 00..FF was sent in two frame shapes, and the two commands the display accepts silently (10 and 20)
  were swept with all values in eight frame shapes; nothing changed on the display. If you find one, please
  tell us.
* Other STM32 chips or UARTs: the code uses USART2 on PA2/PA3 and the F4 register layout directly.

## Troubleshooting

* No COM port after upload: USB support must be **CDC**.
* The LED blinks fast and the display shows nothing new: no answer from the display. Check 12 V on the
  display, the common ground, A/B (swap them), the DE/RE wire, and the RX divider.
* The display stays in an old session after an MCU reset: the library sends the SNRM by itself after
  about two seconds; power-cycling the display also works.

## Protocol

See [`docs/protocol-notes.md`](docs/protocol-notes.md).

## Character set

What is verified on a real display (REV.B):

* ASCII text, codes 0x20-0x7E, as used by all examples.
* Codes 0x00-0x07 are the user-defined characters (`createChar`).
* Codes 0x80-0x87 are Greek capitals: A B G D E Z H Th (`Α Β Γ Δ Ε Ζ Η Θ`).
* Codes 0x08-0x1F are turned into `?` by the library.

The rest of the built-in table (0x88-0xFF and anything in 0x7F) has **not** been mapped yet. The `CharMap`
example shows 20 codes per page with the code range on the bottom row; if you photograph the pages you can
add the missing table here (open an issue or a pull request).

## Feedback

This section does nothing by itself, it is just an invitation. If you try this library:

* Open an **Issue** (the Issues tab above) and say whether it works on your board: the board revision
  (printed on the PCB, ours is REV.B), what you see, and the Serial Monitor output with
  `display.setDebug(&Serial)` on.
* If the link never comes up, run the `ProtocolExplorer` example and attach its log.
* Ports to other microcontrollers are welcome: the code talks to USART2 of an STM32F4 directly.

## Why?

I bought this VFD out of curiosity and wanted to see whether an old industrial display could be reused
with modern microcontrollers. Rather than simply finding an existing controller, I wanted to understand
how the display communicates and build my own interface from the ground up. This is an ongoing learning
project involving embedded systems, serial communication, reverse engineering, and a bit of hardware
restoration (the display needed all its capacitors replaced before it ran cool). More projects are on the way.

## Sources

What this project is based on, and where each piece came from:

* **IBM 4680 serial architecture documentation (PDF):** frame format, address bit, polling, SNRM / NSA,
  CRC-16/X-25. It does not define any display commands.
* **An existing Arduino sketch for this kind of IBM/Futaba display** (supplied by the project owner):
  the character set command `41 0A 00` and the first ideas for the handshake. The original author is
  not known to us.
* **Logic analyzer captures (PulseView `.sr` files)** made by the project owner of a working
  display: the handshake and the line write command (`81/82 28 ...`).
* **[boricha/M202MD08A](https://github.com/boricha/M202MD08A)** drives the same kind of display directly
  (without the RS-485 port); its notes were the first hint about the triangle marks.
* Related projects looked at: [nastronot/check-out](https://github.com/nastronot/check-out) (M202MD10C,
  a different serial mode, mentions brightness values) and
  [gzalo/LCD-M202MD08A](https://github.com/gzalo/LCD-M202MD08A).
* The STM32F401 reference manual (USART) and STM32duino.
* Everything else (the triangle command `0x21`, user characters, the library itself) was found by testing
  on the real display; see [`docs/protocol-notes.md`](docs/protocol-notes.md).

## Credits

This library was written **with Claude (Anthropic)**, an AI assistant, which wrote the code and helped work
out the protocol from logic analyzer captures. The hardware, the repair of the display, every test on
the real display and every report of what it showed were done by the project owner, step by step: without
those tests, none of this would work. Thank you, Claude, for helping make this actually work.

## License

Public domain, see [`LICENSE`](LICENSE) (The Unlicense). Do whatever you want with it. No warranty.

Not affiliated with IBM or Futaba. The display needs 12 V; use at your own risk.
