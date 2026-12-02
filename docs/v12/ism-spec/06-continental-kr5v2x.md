# Continental KR5V2X car key fob (72147-SNA-A01, OEM for Honda)

Sources: corpus `continental/72147-SNA-A01/README.md` (button behaviour); FCC ID KR5V2X; my own
decoding of the corpus.

## Physical layer

- 313.8 MHz, 2-FSK.
- Manchester coded. Half-bit nominally 100 µs (bit 200 µs). Measured half-bit about 104 µs, full runs
  about 209 µs.
- **Manchester rule: upper tone then lower tone (`10`) = 1; lower then upper (`01`) = 0.**
- A long wake-up / preamble comes first. The last 20 decoded preamble bits are
  `1111 0000 1111 0000 0110`. The message starts right after them.

## Message (112 bits = 14 bytes after the preamble)

| bytes | meaning |
|---|---|
| 0–3 | 32-bit fob ID |
| 4 | unknown (0x10 in the corpus) |
| 5 high nibble | button code |
| 5 low nibble | unknown (0) |
| 6–8 | 24-bit sequence counter (plain, increments per press) |
| 9–12 | 32-bit rolling (encrypted) code |
| 13 | check byte: XOR of bytes 0–13 must be 0 |

Button codes: 1 lock, 3 unlock, 9 trunk (long press), 0xA trunk or panic (short press; both buttons
send the same code), 0xB panic (long press, repeated while held).

**Sanity.** Beyond the XOR check, reject frames whose ID, sequence or rolling code are degenerate
(all zeros or all ones), and button codes of 0. Choose and test your own rule against the corpus.

**Reported values.** Button meaning. Existing privacy practice: the ID, sequence and rolling code
identify a car, so do not show them.

## Examples (decoded by the spec writer)

| recording | 14 bytes | expected |
|---|---|---|
| `continental/72147-SNA-A01/01/lock_313.8M_1024k.cu8` | `F42E6789 10 10 0005F2 9391771C AA` | ID F42E6789, button 1 (lock), sequence 1522, code 9391771C |
| `continental/72147-SNA-A01/01/unlock_313.8M_1024k.cu8` | `F42E6789 14 30 0005F3 8ED2F8E3 A1` | button 3 (unlock), sequence 1523 |

(Byte 4 differs between the two frames: 0x10 vs 0x14. Its meaning is unknown.)

## Recordings and baseline

All `match`: 01/lock, 01/unlock, 01/panic_long_press, 01/trunk_long_press, 01/trunk_panic_short_press,
02/lock, 02/unlock (all `_313.8M_1024k.cu8`).
