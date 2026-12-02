# Neptune R900 water-meter radio (E-CODER R900i, MACH 10 R900, T-10)

Sources: the rtlamr protocol wiki ("R900 consumption message") and rtlamr issue #29 (bemasher); the
corpus write-ups `Neptune-R900/01/readme.txt` (a fully worked example) and
`Neptune-R900BCD/01/readme.txt` + `rtlamr.txt`; Neptune product literature (FCC ID P2SR900M).
Every frame below was decoded with my own tool and matches the corpus values.

## Physical layer

- 902–928 MHz band (corpus: 912.0–912.6 MHz), OOK.
- Chip period about 30.5 µs (32.768 kchip/s). In the payload a chip is 1 = carrier, 0 = no carrier.
- **Marks come out wider and spaces narrower than the chip grid.** Measured: an isolated 1 is about
  37–44 µs and an isolated 0 about 17–24 µs, depending on recording and threshold. The corpus write-up
  gives 0 ≈ 17, 1 ≈ 44, 00 ≈ 48, 11 ≈ 74, 000 ≈ 79, 111 ≈ 104 µs. A run of n equal chips is about
  n × 30.5 µs ± the same widening. Estimate the widening from the preamble, which alternates single
  chips, and correct for it before counting chips.
- A gap of more than about 10 chips ends a transmission. Frames are well under 1 ms apart from other
  traffic.

## Frame

1. Preamble and sync, as chips: a run of `01` pairs (at least 26 chips seen before the sync), then
   the 32-chip sync `1010 1001 0110 0110 0110 1001 0110 0101` (bytes A9 66 69 65). With one extra
   0 chip in front, the full lead-in reads `55 55 55 55 A9 66 69 65`.
2. Payload: 168 chips = 42 symbols of 4 chips. Each symbol is one base-6 digit:

   | chips | 0011 | 0101 | 0110 | 1100 | 1010 | 1001 |
   |---|---|---|---|---|---|---|
   | digit | 0 | 1 | 2 | 3 | 4 | 5 |

   Any other 4-chip group is invalid. **The 42 valid symbols are the only integrity check** (about 6
   of every 16 random symbols are valid).
3. Pair the digits in order, (d0,d1), (d2,d3)…: value = 6·first + second (0–35). Write each value as
   5 bits, MSB first. That gives 21 × 5 = 105 bits. Bits 0–103 are the message (13 bytes); bit 104 is
   spare (1 in every corpus frame).

## Message (13 bytes, byte n = bits 8n…8n+7)

| bits | width | meaning |
|---|---|---|
| 0–31 | 32 | meter ID (printed on the meter), big-endian |
| 32–35 | 4 | unknown, 0xA in every corpus frame |
| 36–39 | 4 | meter-type nibble (3 on the E-CODER, 1 on the T-10) |
| 40–42 | 3 | unknown |
| 43–45 | 3 | days with no water use: 0 none, 1 = 1–2, 2 = 3–7, 3 = 8–14, 4 = 15–21, 5 = 22–34, 6 = 35+ days |
| 46–47 | 2 | backflow in the last 35 days: 0 none, 1 low, 2 high |
| 48–71 | 24 | consumption (see below) |
| 72–74 | 3 | consumption high bits on binary meters ("wrap"), unused on BCD meters |
| 75–77 | 3 | days with a leak, same scale as days with no use |
| 78–79 | 2 | leak now, over the last 24 h: 0 none, 1 intermittent (use in ≥ 50 of 96 quarter-hours), 2 continuous |
| 80–103 | 24 | further data, meaning unknown (shown as 6 hex digits if at all) |

rtlamr's wiki groups bits 32–39 as one 8-bit field, 40–45 as a 6-bit "no use" field, and 72–79 as
2 + 4 + 2 bits. The table above is the split that matches the meters' displays and the corpus values.

**Consumption.** The frame does not say which encoding a meter uses:
- binary meters (E-CODER): value = (bits 72–74 « 24) | bits 48–71, in the register's units. On the
  corpus meter that is hundredths of a cubic foot: 404986 → 4049.86 ft³.
- BCD meters (T-10): bits 48–71 are six BCD digits (each 0–9), and bits 72–74 are not used. A nibble
  above 9 means the meter is not BCD.

A frame whose 24 bits are all valid BCD is ambiguous on its own. VibeSDR's current behaviour (show
both readings when the value is valid BCD) is a product choice, so keep or change it on purpose.

## Examples (decoded by the spec writer; 104 message bits)

| recording | frame (13 bytes) | expected |
|---|---|---|
| `r900/01/g018_912.6M_1000k.cu8` and `Neptune-R900/01/g018_912.6M_1000k.cu8` | `5C24BB46 A3 84 062DFA 00 35B96E` | ID 1545911110, type 3, no-use code 1, backflow 0, consumption 404986, leak 0, leak-now 0, extra 35b96e |
| `Neptune-R900/01/g001_912M_1024k.cu8` | `5C24BB46 A3 84 063104 00 F05168` | consumption 405764, extra f05168 |
| `Neptune-R900BCD/01/g012_912.38M_1000k.cu8` and `g020` | `585008D8 A1 00 223700 3F 7A0AA5` | ID 1481640152, type 1, consumption (BCD) 223700, leak days code 7, leak-now 3, extra 7a0aa5 (the rtlamr reading for the same meter is 223700) |

The corpus write-up also spells out g018 digit by digit: symbols `15 24 30 15 34 25 33 03 | 24 24
03 02 43 50 24 00 | 10 34 44 34 45` give the bytes above.

## Recordings and baseline (2026-12-02)

| recording | baseline |
|---|---|
| Neptune-R900/01/g001_912M_2048k.cu8 | match |
| Neptune-R900/01/g001_912M_1024k.cu8 | miss |
| Neptune-R900/01/g018_912.6M_1000k.cu8 | miss |
| r900/01/g018_912.6M_1000k.cu8 | miss |
| Neptune-R900BCD/01/g012_912.38M_1000k.cu8 | miss |
| Neptune-R900BCD/01/g020_912.38M_1000k.cu8 | miss |

My tool decodes 5 of these 6 (the 2048k file has one bad symbol near the end in my slicer). Correcting
for the mark widening explains most of today's misses.
