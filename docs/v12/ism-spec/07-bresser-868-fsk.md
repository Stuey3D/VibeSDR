# Bresser 868 MHz FSK weather and air-quality sensors (5-in-1, 6-in-1 and 7-in-1 families)

The unit being rewritten decodes three frame families. The provenance finding was about the 7-in-1
part, but the whole function is being rewritten, so all three are specified here. Sources: andreafabrizi/
BresserWeatherCenter (5-in-1 layout); the community analyses in the rtl_433 issue tracker (#1492,
#2693, #2813, #2814, #2816, #3424), read for field facts; the corpus; my own decoding.

## Physical layer (all families)

- 868.3 MHz (one 915 MHz variant in the corpus). 2-FSK, NRZ, **124 µs per bit** (about 8.06 kbit/s).
  Bytes MSB first.
- Preamble: `AA` repeated (at least 2–5 bytes), then the sync word **`2D D4`**. The frame starts at the
  byte after `D4`. Preamble lengths: 6-in-1 `AA AA 2D D4`; 5-in-1 and 7-in-1 `AA AA AA 2D D4`.
- Bit polarity: with the upper tone as 1 the corpus frames read correctly (`AA` = 1010…).
- The keyed LFSR digest used below is defined in `11-lfsr-digest.md` ("right-stepping" form, 16-bit).

Tell the families apart by their own checks (a frame passes only one): 6-in-1 digest + byte sum;
7-in-1 whitened digest; 5-in-1 complement mirror.

---

## A. 6-in-1 family — 18 bytes

Products: Bresser 6-in-1 and new 5-in-1 outdoor sensors, 7-in-1 indoor sensor, 3-in-1 Professional
wind gauge (7002531), soil probe (7009972), 7-channel T/H sensors (7009999, 7009971), pool/spa
thermometer (7009973), Froggit WH6000, Ventus C8488A (W835), Sencor SWS 9898, Ambient TX-3110B.

Checks (both required):
- bytes 0–1 (big-endian) = 16-bit keyed LFSR digest of bytes 2–16 (15 bytes), generator 0x8810, key
  0x5412;
- (sum of bytes 2–17) mod 256 = 0xFF.

| byte(s) | meaning |
|---|---|
| 2–5 | 32-bit ID |
| 6 | high nibble: sensor type (1 weather station, 2 thermo/hygro, 3 pool, 4 soil). Bit 3: startup flag (1 in the corpus). Bits 2–0: channel |
| 7–9 | **stored inverted** (complement each byte). Gust = BCD digits [7 hi][7 lo][8 hi], 0.1 m/s. Average wind = [9 hi][9 lo][8 lo], 0.1 m/s. Valid only if every inverted byte is ≤ 0x99 |
| 10–11 | wind direction, BCD digits [10 hi][10 lo][11 hi], degrees |
| 16 bit 0 | message kind: 0 = temperature / humidity message, 1 = rain message |
| 12–14 (kind 0) | temperature BCD [12 hi][12 lo][13 hi], 0.1 °C. Valid if byte 12 ≤ 0x99 and the 13 hi digit ≤ 9. Byte 13 bit 3 set = negative, encoded as (value − 100.0 °C). Byte 13 bit 1 = battery OK (1 = good). Byte 14 = humidity BCD %, or on the soil probe (type 4) a moisture step 1–16 that maps to 0, 7, 13, 20, 27, 33, 40, 47, 53, 60, 67, 73, 80, 87, 93, 99 % |
| 12–14 (kind 1) | **inverted**: rain = six BCD digits, 0.1 mm. There is no battery bit in rain messages |
| 15–16 hi | **inverted**: UV index BCD [15 hi][15 lo][16 hi], 0.1. Valid only if the byte 16 low nibble is 0 and the inverted digits are BCD |
| 17 | the add-check byte above |

Notes: the 3-in-1 wind gauge sends negative temperatures in a way that, read by the rule above, comes
out below −50 °C. For that device the temperature is minus the raw value (×0.1). Types 2 and 4 have
no wind or UV hardware, so ignore those fields for them. Wind and temperature messages alternate with
rain messages (weather station: wind every 12 s, the rest every 24 s).

**Example (decoded by the spec writer):** `bresser_6in1/01/g002_868.3M_1000k.cu8`

`5EAA 188002C3 18 FA8FFB 2768 11 84 81 FF F0 72` — digest OK, sum 0xFF. ID 411042499. Type 1,
startup 1, channel 0. Gust 5.7 m/s, average 4.0 m/s, direction 276°. Temperature 11.8 °C, battery
bit 0 (battery-ok 0 in the key), humidity 81 %, UV 0.0.

Recordings and baseline: g002, g006, g015, g019 `match`; g004, g007, g010, g016, g020 and
02/g022_915M_1000k `miss`. My tool lost the end of g004 (a rain message, per its key), so I give no
example of the rain kind. Do not trust the tail bytes of that recording without the check passing.

---

## B. 7-in-1 family — 25 bytes, whitened

Products: 7-in-1 weather centre (type 1), 3-in-1 Professional (type 12: temperature, humidity, rain
only), 8-in-1 (type 13, adds a globe thermometer), PM2.5/PM10 sensor 7009970 (type 8), CO2 7009977
(type 10), HCHO/VOC 7009978 (type 11).

- **Byte 6 as received** (before de-whitening) carries: high nibble = sensor type; bit 3 = 0 during
  start-up after power-on, 1 otherwise; bits 2–0 = channel.
- **Whitening**: XOR every received byte 0–24 with 0xAA. Call the result w0…w24.
- **Check**: (w0·256 + w1) XOR (16-bit keyed LFSR digest of w2…w24, 23 bytes, generator 0x8810, key
  0xBA95) must equal **0x6DF1**.

De-whitened fields (BCD digits written [byte hi/lo]):

| type | field | location / scale |
|---|---|---|
| all | ID | w2–w3, 16 bits |
| all | battery low | w15 low nibble: bits 2 and 1 both set = low |
| 1, 12, 13 | wind direction | [4 hi][4 lo][5 hi] degrees (not present on type 12) |
| 1, 12, 13 | gust | [7 hi][7 lo][8 hi] × 0.1 m/s (not on 12) |
| 1, 12, 13 | average wind | [8 lo][9 hi][9 lo] × 0.1 m/s (not on 12) |
| 1, 12, 13 | rain | six digits w10–w12, × 0.1 mm |
| 1, 12, 13 | temperature | [14 hi][14 lo][15 hi] × 0.1 °C. Three-digit ten's-complement sign: a raw value above 600 (60.0 °C) means raw − 1000, e.g. 950 = −5.0 °C |
| 1, 12, 13 | humidity | w16 BCD % |
| 1, 13 | light | six digits w17–w19, lux |
| 1, 13 | UV index | [20 hi][20 lo][21 hi] × 0.1 |
| 13 | globe temperature | [22 hi] tens, [22 lo] units, [23 hi] tenths °C. Present only if the 23 hi digit ≤ 9 |
| 8 | PM2.5 | digits [10 lo][11 hi][11 lo][12 hi], µg/m³. Not ready if [10 lo] = 0xF |
| 8 | PM10 | digits [12 lo][13 hi][13 lo][14 hi], µg/m³. Not ready if [12 lo] = 0xF |
| 10 | CO2 | digits [4 hi][4 lo][5 hi][5 lo], ppm (400–5000). Not ready if [5 lo] = 0xF |
| 11 | HCHO | same position as CO2, ppb. Not ready if [5 lo] = 0xF |
| 11 | VOC level | w22 low nibble, 1 (bad) … 5 (good). 0xF = not ready |

Air-quality sensors send all-0xF digits in their first packets after power-on. Do not report those.

**Example (not in the corpus; a published 3-in-1 capture from the issue tracker):** received bytes
after `2D D4`:
`A6B2 BF4B 55AA C8 555555 AA3E8F 3E ABCA 33 555555 555555 55 AA`. Raw byte 6 = 0xC8 gives type 12,
start-up bit 1, channel 0. De-whitened:
`0C18 15E1 FF00 62 FFFFFF 009425 94 0160 99 FFFF…`. The check holds: 0x0C18 XOR digest = 0x6DF1.
ID 0x15E1. Temperature 1.6 °C, humidity 99 %, rain 942.5 mm. Wind and light are absent on this type.

Corpus: **no 7-in-1 recording.** Baseline: none.

---

## C. 5-in-1 (older compact outdoor sensor) — 26 bytes

Check: bytes 0–12 are the bitwise complement of bytes 13–25 (byte i XOR byte i+13 = 0xFF for i =
0…12). Byte 13 = the number of 1 bits in bytes 14–25.

| byte(s) | meaning |
|---|---|
| 14 | sensor ID |
| 15 | bit 7: start-up flag (0 just after reset, 1 after about an hour). Bits 6–0: sensor type. 0x39–0x3B = Professional Rain Gauge, whose rain value must be multiplied by 2.5 |
| 16, 17 lo | gust, 12-bit binary = (byte 17 low nibble × 256) + byte 16, × 0.1 m/s |
| 17 hi | wind direction, 0–15 × 22.5° |
| 18, 19 lo | average wind, BCD: byte 18 low = units, byte 18 high = tens, byte 19 low = hundreds; × 0.1 m/s |
| 20, 21 lo | temperature, BCD: byte 20 low = units, byte 20 high = tens, byte 21 low = hundreds; × 0.1 °C. A byte 20 low nibble of 0xF means invalid |
| 22 | humidity BCD %. A low nibble of 0xF means invalid |
| 23, 24 | rain, BCD: 23 lo units, 23 hi tens, 24 lo hundreds, 24 hi thousands; × 0.1 mm |
| 25 | high bit = battery low; low nibble non-zero = temperature negative |

**Example (decoded by the spec writer):** `bresser_5in1/01/g001_868.3M_250k.cu8`
`EA897FE12FDFEF7FFF6DFBFEFF 15 76 80 1E D0 20 10 80 00 92 04 01 00`. Mirror OK; popcount = 21 =
0x15. ID 118. Gust 3.0 m/s, direction 292.5°, average 2.0 m/s, temperature 8.0 °C, humidity 92 %, rain
10.4 mm, battery OK.

Recordings and baseline: bresser_5in1/01/g001, g002, g003 (250k) all `match`.
