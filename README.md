# M202MD08A

Arduino library for the **Futaba M202MD08A / IBM 41K6814** 2x20 vacuum fluorescent display, driven
through its original **RS-485** port from an **STM32F4 Black Pill** (USART2, 9-bit, 187.5 kbps).
It handles the IBM 4680 serial I/O protocol (polling, SNRM handshake, CRC, acknowledgements), so your
sketch only needs `begin()`, `print()` and `setCursor()`.

## Status

Tested on a real **REV.B** board with an STM32F401 Black Pill: link and handshake, text and positioning,
scrolling, the 20 triangle marks, blinking, typewriter / wipe / reveal animations, the startup animation,
the serial commands and the status LED (fast blinking without the display, a slow flash with it).
Other board revisions are untested; reports are welcome (see below).

**Brightness and inversion do not exist as software commands on this display.** We swept every command
byte 00..FF in several frame shapes and watched for any change; nothing happened (details under
"Not supported").

## Wiring (3.3 V MCU, MAX485 module on 5 V)

| Black Pill | MAX485 module |
|---|---|
| PA2 (USART2 TX) | DI |
| PA3 (USART2 RX) | RO, through a divider (1k RO to PA3, 2k PA3 to GND) |
| PA1 (or the pin passed to `begin()`) | DE and RE tied together |
| GND | GND, common with the display |

MAX485 **A and B go to U10, the SN75176 footprint: pin 6 = A, pin 7 = B** (CN2 has no A/B). Swap them
if the display never answers. Power the display with 12 V on CN2 pins 7 and 9, GND on 1 and 5.

## Install

1. On GitHub press **Code > Download ZIP**.
2. In the Arduino IDE: **Sketch > Include Library > Add .ZIP Library** and pick the zip.
3. Open **File > Examples > M202MD08A**. Try `EffectsDemo` first.

If you installed an older version, delete the old `M202MD08A` folder from your Arduino `libraries`
folder first, then restart the IDE.

## Arduino IDE settings

STM32 core (STM32duino) 2.7.1, Board *Generic STM32F4 series*, part *BlackPill F401CC*,
**USB support: CDC**, upload method STM32CubeProgrammer (DFU). Serial Monitor 115200.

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
| `clear()` | blank both rows |
| `setCursor(row, col)` | row 0-1, column 0-19 |
| `print(...)`, `println(...)` | normal Arduino printing, `\n` moves to the next row |
| `printAt(row, col, text)`, `printCentered(row, text)` | positioned text |
| `scroll(row, text, ms, mode)`, `stopScroll(row)` | non-blocking scrolling for text longer than 20 characters (up to 80); mode `SCROLL_LOOP` or `SCROLL_BOUNCE` |
| `setScrollSpeed(row, ms)`, `setScrollHold(row, ms)`, `pauseScroll(row)`, `resumeScroll(row)` | change speed, wait at the start / ends, pause |
| `blinkRow(row, ms)`, `blink(row, col, len, ms)`, `stopBlink(row)`, `setBlinkInterval(row, ms)` | blinking text; keeps blinking when the text changes |
| `animate(row, text, effect, stepMs, centered)`, `animating(row)`, `stopAnimation(row)`, `waitAnimations()` | `EFFECT_TYPEWRITER`, `EFFECT_WIPE`, `EFFECT_REVEAL` |
| `startupAnimation(line1, line2)` | triangles run across and fill, line 1 typed, line 2 revealed, triangles flash (blocks about 4 s) |
| `statusLed(bool)`, `setStatusLed(pin, activeLow)` | the Black Pill LED (PC13): fast blinking while the display is not linked or stops answering (switched off, cable unplugged), a short flash every second when linked; on by default |
| `pollSerial(Serial)`, `command("BLINK=0,500")` | control the display with text commands from a PC, see below |
| `setTriangle(n, on)`, `setTriangles(mask)`, `clearTriangles()` | the 20 triangle marks under row 2, n = 1..20 from the left (verified on hardware) |
| `createChar(index, rows[7])` | user character 0-7, shown with character codes 0-7 |
| `sendRaw(data, n)` | one information frame, for experiments |
| `setDebug(&Serial)` | link messages |

Character codes 0x80-0x87 are Greek capitals on the display's built-in character set.

## Examples

* `Basic` - positioned text
* `ScrollAndClock` - scrolling message plus an uptime clock
* `EffectsDemo` - runs through blinking, animations and scroll modes by itself
* `SerialConsole` - control everything from the Serial Monitor, type `HELP`
* `TriangleWalk` - lights the 20 triangles one at a time, with their number on the display
* `ProtocolExplorer` - the reverse-engineering tool, kept on purpose: it tries 96 handshake variants and
  has the command sweeps that found the triangle marks. Start here if your board revision does not link.

## Triangle marks

Command `0x21` (found with `ROWSWEEP` and `TRISTEP`, tested on a REV.B board): the frame data is
`21, A, B, C, D, ...` followed by padding to 23 bytes and the sum of the 20 data bytes. Verified:
A bit 1 = triangle 1, A bit 0 = triangle 2, B lights triangles 3-10, C lights 11-12, D lights 13-20,
everything after D is ignored, and all-zero turns them off. **Verified:** the leftmost triangle in each group is the highest bit, like in A.
Run `examples/TriangleWalk`; if the order is wrong, edit `TRI_MAP` in `src/M202MD08A.cpp`.

## Serial commands

`display.pollSerial(Serial)` in `loop()` runs one command per line (rows are 0 and 1):

```
TOP=text  BOT=text  CLR  AT=row,col,text
SCROLL=row,ms,text  BOUNCE=row,ms,text  SPEED=row,ms  HOLD=row,ms  PAUSE=row  RESUME=row  STOP=row
BLINK=row[,ms]  BLINK=row,col,len[,ms]  NOBLINK=row
ANIM=row,TYPE|WIPE|REVEAL,ms,text   ANIMC=... (centered)   STARTUP=line1,line2
TRI=n,0|1  TRIMASK=hex  TRICLR  RAW=hex bytes  HELP
```

## Not supported (yet)

* **Brightness and display inversion**: no software command exists as far as we could find. Every command
  00..FF was sent in two frame shapes, and the two commands the display accepts silently (10 and 20) were
  swept with all values in three frame shapes; nothing changed on the display.
* Other STM32 chips or UARTs: the code uses USART2 on PA2/PA3 and the F4 register layout directly.

## Troubleshooting

* No COM port after upload: USB support must be **CDC**.
* "answers heard 0": the display is off, or A/B are swapped.
* The display stays in an old session after an MCU reset: the library sends the SNRM by itself after
  about two seconds; power-cycling the display also works.

## Protocol

See [`docs/protocol-notes.md`](docs/protocol-notes.md).

## Help wanted

* Does it work on your board? Please open an issue with your board revision (printed on the PCB, ours is
  REV.B), what you see, and the Serial Monitor output with `display.setDebug(&Serial)` on.
* If the link never comes up, run the `ProtocolExplorer` example and attach its log.
* Other microcontrollers: the code talks to USART2 of an STM32F4 directly. Ports are welcome.

## Credits

This library was written **with Claude (Anthropic)**, an AI assistant, which wrote the code and helped work
out the protocol from logic analyzer captures. The hardware, the repair of the display, every test on
the real display and every report of what it showed were done by the project owner, step by step: without
those tests, none of this would work.

Related work: [boricha/M202MD08A](https://github.com/boricha/M202MD08A) drives the same kind of display
directly (without the RS-485 port) and was the first hint about the triangle marks.

## License

Public domain, see [`LICENSE`](LICENSE) (The Unlicense). Do whatever you want with it. No warranty.

Not affiliated with IBM or Futaba. The display needs 12 V; use at your own risk.
