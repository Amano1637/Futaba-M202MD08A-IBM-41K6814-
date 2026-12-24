# Protocol notes: M202MD08A over RS-485

Observed on a REV.B board at address 0x24, STM32F401 USART2 at 187.5 kbps (BRR from PCLK1 = 42 MHz).

## Characters

12 bits: start, 8 data bits, address bit (9th data bit), 2 stop bits. The STM32 runs USART2 in
9-bit mode (`M = 1`), no parity, 2 stop bits.

Before every transmission the sender holds the line for 12 one bits ("training").

## Poll

```
training (12 bits)
0x180 | addr          (9th bit set, data bit 7 set)
24 bit times of idle
0x180 | addr
```

The display answers only when polled.

## Frame

```
0x100 | addr           address character (9th bit set), then ~200 us pause
control
data ...               ~100 us after every byte
CRC low, CRC high      CRC-16/X25 over [addr, control, data...]
0x17E                  end flag (9th bit set)
```

Information frames after the first one are preceded by the two marks:

```
1500 us idle, 0x1CA, 24 bit times, 0x1CA, 3078 us idle, then the frame
```

**The SNRM also needs the marks.** SNRM with marks: the display answered NSA.
SNRM without marks: the display kept sending ROL.

## Control bytes

| Name | Value |
|---|---|
| ROL (display, request on line) | 0x0F |
| SNRM (us) | 0x83 (CRC 87 FD for address 0x24) |
| NSA (display) | 0x63 |
| RR (receive ready) | `(Nr << 5) \| 0x01` |
| Information frame | `(Nr << 5) \| (Ns << 1)` |

## Replies

The reply to a poll starts with `0x15A`. If the display has a frame, it follows about 0.7 ms later.
A bare `0x15A` means the display has nothing to say.

Capture of the display's repeated answer after the handshake (we had not sent RR yet):

```
15A  124 20 10 20 07 00 02 01 E7 17 17E
```

That is the Device Info reply: control 0x20 (Nr = 1, Ns = 0), data `10 20 07 00 02 01`.
We answer with RR 0x21, and from then on Ns = 1 for our information frames.

If the display is already in a session when the controller restarts, take Ns from the display's Nr
field and Nr from its Ns + 1, then send RR. If it only answers idle and sends no ROL, send SNRM.

## Handshake sequence that works

```
poll -> ROL
SNRM (with marks)           -> NSA
information frame 00 00 01  (Device Info request, control 0x00, no marks)  -> info frame
RR 0x21
```

## Display commands

| Data | Meaning |
|---|---|
| `01 28` / `02 28` | clear line 1 / line 2 |
| `41 0A 00` | select character set (from the reference sketch) |
| `81 28` + 20 chars + sum | write line 1 |
| `82 28` + 20 chars + sum | write line 2 |
| `40 idx r1..r8` | define user symbol idx (0-7); shown with character codes 0x00-0x07 |

Sum = 8-bit sum of the 20 character bytes. Character codes 0x80-0x87 show Greek capitals.

## Triangle marks under line 2 (command 0x21)

One triangle per character cell on line 2, 20 in total. Found with the sweeps in the ProtocolExplorer
example. Frame data:

```
21  A  B  C  D  (16 more bytes, ignored)  sum        23 bytes, sum = 8-bit sum of the 20 bytes A..
```

| Byte | Effect (tested) |
|---|---|
| A | bit 1 = triangle 1, bit 0 = triangle 2 |
| B | FF lights triangles 3-10 |
| C | FF lights triangles 11-12 |
| D | FF lights triangles 13-20 |
| rest | no effect |

All bytes zero turns all triangles off. The bit order inside B, C, D is verified: in each byte the leftmost
triangle is the highest bit, like in A (triangle 3 = bit 7 of B ... triangle 10 = bit 0, triangle 11 = bit 1 of C,
triangle 12 = bit 0, triangle 13 = bit 7 of D ... triangle 20 = bit 0).

## Replies to commands

* Valid display commands (line writes, clears, triangles) get no information frame back; only the RR.
* An unknown command byte gets an information frame from the display with the single data byte `0x80`
  (for example `6A 80 BB BA`: control, data 80, CRC). The character set command `41 0A 00` also gets one.
* Command `00` (Device Info request) returns the Device Info frame with data `10 20 07 00 02 01`.
* Commands `10` and `20` are the only unknown ones in 00..FF that get no reply, like valid commands, but
  they did nothing visible in any frame shape we tried.

## Brightness and inversion: not found

Searched on a REV.B board by watching the display. Every command byte 00..FF with `[cmd, 00]` and a
23-byte frame, commands 03..9F also with values 01, 20, 40, 60, FF, and for the silent commands 10 and 20 all
values 00..FF in eight frame shapes (`[c v]`, `[c 28 v]`, `[c 28 v*20 sum]`, `[c v 00]`, `[c 28 v 00]`,
`[c v 00*21]`, `[c 28 v 00*19 v]`, `[c 00 v]`). No change in brightness, polarity or anything else.
This display most likely has no software brightness or inversion control.
