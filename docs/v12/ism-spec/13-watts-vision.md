# Watts Vision thermostats and central unit (BT-D03-RF; TI CC110L radio)

Sources: the corpus write-up **`watts_vision/watts_vision_cc110l_analysis.md`** (full public protocol
analysis: physical layer, both CRCs, the record grammar, per-tag findings and confidence) and
`watts_vision/README.md`; the TI CC110L datasheet (packet engine); the reveng CRC catalogue; my own
CRC checks and decoding.

Do not confuse this with the Watts WFHT-RF thermostat, an unrelated OOK device.

## Physical layer

- 868.3 MHz, GFSK (2-FSK). Symbol period about 26 µs (38.4 kbit/s). Tone separation about 38 kHz
  (±19 kHz). No Manchester, no whitening. Bytes MSB first.
- Preamble `AA…` (at least 4 bytes), then the **sync word sent twice: `D3 91 D3 91`**. The packet
  follows directly.

## Packet (after the sync)

| field | size | meaning |
|---|---|---|
| LEN | 1 | number of bytes from SRC through CRC_A inclusive (0x14 = 20 or 0x22 = 34 in known traffic) |
| SRC | 4 | source address (the central unit is `d0904d89` in every capture; endpoints are `d037….`) |
| MARK | 1 | always 0xC6 (meaning unknown; a useful structural check) |
| DST | 4 | destination address |
| RECORDS | LEN − 11 | tag/value records |
| CRC_A | 2 | **CRC-16/MODBUS** (poly 0x8005 reflected, init 0xFFFF, no final XOR) over SRC … end of RECORDS; **low byte first** |
| CRC_B | 2 | **CRC-16/CMS** (poly 0x8005, not reflected, init 0xFFFF, no final XOR) over LEN … CRC_A; **high byte first** (the CC110L hardware CRC) |

Require both CRCs. Together they form a 32-bit check.

**Records.** Read a tag byte. A tag of 0x00 ends the stream. Otherwise the value is (tag » 6) + 1
bytes (1–4), then the next tag follows. Skip unknown tags by their length.

| tag | value | meaning |
|---|---|---|
| 0x03 | 1 | association / pairing slot of the endpoint (stable per endpoint). Base → endpoint |
| 0xDF | 4 | packed state bytes (undecoded) — base → endpoint |
| 0x3B | 1 | status byte, always 0 so far |
| 0x4B | 2 | measured temperature, unsigned BE, **tenths of °F** (0x084C = no sensor) |
| 0x5E | 2 | second (floor / external) temperature, same scale and sentinel |
| 0x8A | 3 | [0–1] a setpoint, tenths of °F, BE; [2] which setpoint bank it is: 0x00 comfort, 0x01 off, 0x02 anti-freeze, 0x03 reduced/eco, 0x04 boost/timer, 0x08 / 0x0B scheduled comfort / reduced phase, 0x10 manual/temporary (provisional) |
| 0x8D | 3 | packed report flags. Byte 1 bit 0 says whether the paired 0x8A is a setpoint update |
| 0x8E | 3 | [0] setpoint range minimum, whole °C; [1] maximum, whole °C; [2] low 2 bits = regulation sensor: 0 ambient, 1 floor (FLR), 2 floor-limited (FLL), 3 air |
| 0xCC | 4 | two floor-limit temperatures, tenths °F BE (0 = inactive); order unconfirmed |
| 0x4C | 2 | diagnostic code, warning flags |

Short packets (LEN 0x14) are central unit → endpoint command/state, with records `03 xx | DF xx xx
xx xx | 3B xx`. Long packets (LEN 0x22) are endpoint → central unit status reports.

**Report**: direction (command / status), source and destination addresses, measured temperature (°F
as sent, or converted), setpoint and its bank, slot number, and the raw state bytes as hex if wanted.
Name these in your own words.

## Examples

| source | packet bytes (LEN … CRC_B) | meaning |
|---|---|---|
| `watts_vision/01/g001_868.25M_1000k.cu8` (decoded by the spec writer; the last nibble rebuilt from the CRC) | `14 D0904D89 C6 D03715C1 03 04 DF 00110100 3B 00 111B 4750` | command to D03715C1, slot 4, state 00110100, status 0 |
| `watts_vision/01/g002_868.25M_1000k.cu8` (rebuilt from the key, with both CRCs computed and checked; my demodulation had errors in the last 5 bytes) | `14 D0904D89 C6 D0374655 03 07 DF 00110800 3B 00 1B7F C328` | slot 7, state 00110800 |
| `codes_test.txt` (from the issue log; both CRCs verified by the spec writer) | `22 D0374654 C6 D0904D89 8D 001101 8A 0284 03 4B 02BF CC 00000000 8E 0A2493 4C 0000 310D 98A4` | status from D0374654: measured 70.3 °F, reduced/eco setpoint 64.4 °F, range 10–36 °C, air regulation |
| `codes_test.txt` | `22 D0374655 C6 D0904D89 8D 001008 8A 02CC 00 4B 02CF CC 00000000 8E 0A2493 4C 0000 7492 FAF3` | measured 71.9 °F, comfort setpoint 71.6 °F |

## Recordings and baseline

watts_vision/01/g001, g002, g003 (`_868.25M_1000k.cu8`): all `match`. The corpus README notes these
need a min/max-style FSK level detector, because a plain FSK pulse detector does not recover them.
The long frames exist only in `codes_test.txt`.
