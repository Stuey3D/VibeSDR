# RadioHead ASK packets (RH_ASK) and the Sensible Living plant-moisture sensor

Sources: **RadioHead library documentation, class RH_ASK** (airspayce.com/mikem/arduino/RadioHead),
quoted in the corpus `radiohead_ask/readme.md`; the reveng CRC catalogue; my own decoding. The
Sensible Living field layout is a community observation (no manufacturer document).

## Physical layer

- 315/433 MHz OOK, NRZ: 1 = carrier for one bit period. The bit rate is set by the sender. The library
  default is 2000 bit/s (500 µs); the corpus has 500, 2000 and 1000 bit/s (Sensible Living).
- The coding below never allows more than 4 equal bits in a row (6 in the start symbol). A gap of
  more than about 5 bit periods ends a packet.

## Packet

1. **Training preamble**: 36 bits of alternating `0 1` pairs.
2. **Start symbol** 0xB38, 12 bits, sent **LSB first**: `0001 1100 1101` in time order.
3. Then every byte as **two 6-bit symbols**: the high nibble's symbol first, then the low nibble's.
   **Each symbol is sent LSB first.** The 4-to-6 table (nibble → 6-bit symbol value):

   | nibble | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | A | B | C | D | E | F |
   |---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
   | symbol | 0D | 0E | 13 | 15 | 16 | 19 | 1A | 1C | 23 | 25 | 26 | 29 | 2A | 2C | 32 | 34 |

   Every symbol has three 1s and three 0s. Any other 6-bit value is invalid.
4. Decoded bytes: **[0] count** (the total number of bytes including itself and the 2 CRC bytes; per
   the RH_ASK documentation the 4 header bytes are included, and the library's default maximum
   message is 60 bytes. Pick your own upper bound to reject garbage), [1] to, [2] from, [3] ID,
   [4] flags, [5 … count−3] data, then 2 CRC bytes, **low byte first**.
5. **CRC = CRC-16/X-25** (also called IBM-SDLC): poly 0x1021 reflected (0x8408), init 0xFFFF, final
   XOR 0xFFFF. It covers bytes 0 … count−3.

**Reporting**: a hobby link's data belong to its owner. VibeSDR shows the packet length only, never
the bytes. Keep that rule.

## Sensible Living Mini-Plant Moisture Sensor (1000 µs bits, same framing and CRC)

| byte | meaning |
|---|---|
| 1 | house code |
| 2–3 | module ID, BE |
| 4 | sensor type |
| 5 | sensor count |
| 6 | alarm flags |
| 7–8 | sensor reading (moisture), BE, raw |
| 9–10 | battery voltage, BE, in units of 10 mV |

## Examples (decoded by the spec writer)

| recording | decoded bytes | meaning |
|---|---|---|
| `radiohead_ask/02/gfile001.cu8` (500 µs) | `0C FF FF 00 00 68 65 6C 6C 6F 1F 0F` | count 12, to/from 255, ID 0, flags 0, data "hello", CRC 0x0F1F |
| `radiohead_ask/03/g001_433.92M_250k.cu8` (1000 µs) | `0D 02 602D 01 01 00 03E8 0128 41 38` | Sensible Living: house 2, module 24621, type 1, count 1, alarms 0, reading 1000, battery 296 × 10 = 2960 mV |

## Recordings and baseline

- radiohead_ask/02/gfile001, gfile002: `match`.
- radiohead_ask/03/g001–g008 (Sensible Living): all `match`.
- radiohead_ask/01/gfile001–019 (500 bit/s, a counter payload): no key. **gfile011 is
  `decoded-nokey` as a Toyota TPMS**: a false positive from another unit to keep in mind. A rewritten
  RadioHead decoder should decode folder 01 at 2000 µs per bit (500 bit/s).
