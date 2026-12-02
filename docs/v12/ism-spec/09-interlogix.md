# Interlogix / GE / UTC (ITI) 319.5 MHz security sensors

Sources: **US patent 5,761,206** (the message format, bit by bit); the corpus `interlogix/readme.md`;
community observations of device-type codes and key fobs; my own decoding, which checks the patent's
parity definition on every corpus frame.

## Physical layer

- 319.5 MHz OOK, pulse-position coded. Marks are short (measured 120–132 µs). **The space after a mark
  carries the bit: about 122 µs = 0, about 244 µs = 1.**
- A message is 57–64 bits. The corpus frames run to about bit 58–61, then a gap of about 0.5 ms or
  more.

## Message (patent numbering; bit n = n-th bit position of the packet)

| bits | meaning |
|---|---|
| 0–2 | RF "front porch" (wake-up). Not seen as data bits by a space-coded slicer |
| 3–14 | 12 sync bits, all 0 |
| 15 | start bit, 1 |
| 16–35 | 20-bit sensor ID, **LSB first** (bit 16 = 2⁰) |
| 36–39 | 4-bit device type, LSB first |
| 40–42 | 3-bit trigger count, LSB first (increments per event) |
| 43 | low battery |
| 44 / 45 | input F1: latch / debounced level |
| 46 / 47 | F2: latch / level |
| 48 / 49 | F3 (cover / tamper on contact sensors): latch / level |
| 50 / 51 | F4: latch / level |
| 52 / 53 | F5: positive latch / level |
| 54 | F5 negative latch |
| 55 | parity bit (see below) |
| 56 | parity bit (see below) |
| 57 | programmable bit |
| 58 | old stop bit (RF on about 366 µs) |
| 59 | 1 |
| 60–62 | number of 1 bits in bits 15–54, mod 8 |
| 63 | 0 (new stop bit) |

Finding the start: the 0-run ending in the start bit. "Eight bits `00000001`" (seven sync zeros + the
start 1) is a sufficient anchor.

**Integrity (patent; verified on every corpus frame):**
- even parity over the odd-numbered bits 15, 17, …, 55: their XOR is 0;
- odd parity over the even-numbered bits 16, 18, …, 56: their XOR is 1.

This is a weak 2-bit check. Also require the device type to be a known code, and reject an all-0 or
all-1 ID or all-0 / all-1 status bytes. The mod-8 count (bits 60–62) is a further check when the frame
is long enough. **No corpus frame reaches bit 60, so that part is unverified.**

**Device type codes** (value of bits 36–39): 0x2 smoke, 0x3 panic, 0x4 motion (PIR), 0x6 heat,
0x9 glass break, 0xD glass break (newer), 0xA door/window contact, 0xE freeze, 0xF key fob.

**Input states**: report the five debounced levels (bits 45, 47, 49, 51, 53), with 1 = open / active.
On contact sensors, F3 floats (reads randomly) when the external terminals are used without the
end-of-line resistor.

**Key fobs (type 0xF)** do not follow the patent. They have no battery bit, and the button is carried
in bits 44–46 (community observation): bits (44,45,46) = (0,1,0) button 1, (1,0,0) button 2, (1,1,0)
button 3, (0,0,1) button 4, (1,0,1) button 5 (the lock+unlock combination). **No fob recording exists
in the corpus**, so treat this as provisional.

**Displayed ID**: the corpus key shows 6 hex digits = device type nibble followed by the 20-bit ID,
e.g. `4aa707` = type 4, ID 0xAA707.

## Examples (decoded by the spec writer)

"bits 16–57" = 42 bits, packed MSB-first in received order.

| recording | bits 16–57 | type / ID | bits 44–54 | expected |
|---|---|---|---|---|
| `interlogix/01/gfile001.cu8` | `E0E55281148` | 4 / AA707 | `00010001010` | motion, switches 1 closed, 2 open, 3 closed, 4 open, 5 open; battery OK |
| `interlogix/04/gfile001.cu8` | `B608E5CD158` | A / 7106D | `11010001010` | contact, 1 open, 2 open, 3 closed, 4 open, 5 open |
| `interlogix/05/status_report_319.5M_250k.cu8` | `A2B394C4018` | 2 / 9CD45 | `01000000000` | smoke, switch 1 open, rest closed |
| `interlogix/05/smoke_detected_319.5M_250k.cu8` | `A2B394A7408` | 2 / 9CD45 | `01110100000` | smoke; 1, 2, 3 open |
| `interlogix/06/motion_319.5M_250k.cu8` | `98B162E9150` | 4 / 68D19 | `10010001010` | motion |

In every row: XOR of the odd bits 15–55 = 0 and XOR of the even bits 16–56 = 1.

## Recordings and baseline

`match` (32): 01/gfile001–008, 02/gfile001–007, 03/gfile001–004, 04/gfile001–004 and 006–012,
05/status_report, 06/status_report.
`miss` (6): 04/gfile005, 05/device_test_tamper, 05/smoke_detected, 06/motion, 06/motion_tamper,
06/tamper. My tool decodes valid frames (patent parity correct) from all of 05/* and 06/*, so these are
recoverable.
