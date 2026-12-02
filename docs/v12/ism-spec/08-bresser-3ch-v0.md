# Bresser Thermo-/Hygro-Sensor 3CH — older "V0" format (433.92 MHz)

Sources: corpus `bresser_3ch/v0/01/README.md` (format description, drawn from the Flipper Zero
protocol notes); my own decoding of the three corpus recordings. The sensor sends this format before
its newer V1 format, which is a different unit and out of scope here.

## Physical layer

- 433.92 MHz OOK, pulse-position coded. Every mark is about 475 µs. **The space after a mark carries
  the bit: about 990 µs = 0, about 1980 µs = 1.**
- 52 bits per message (52 marks with a bit space after each, plus a closing mark). 8 messages per
  transmission, separated by about 3975 µs.
- Measured: marks 464–500 µs; bit spaces 980–1020 and 1970–2010 µs; message gap 3948–3984 µs.

## Message (52 bits, MSB first)

| bits | meaning |
|---|---|
| 0–7 | 8-bit ID (random per power-up) |
| 8 | channel bit 0 (value 1) |
| 9 | channel bit 1 (value 2) |
| 10 | test button pressed |
| 11 | battery low |
| 12–23 | temperature, 12-bit two's complement, × 0.1 °C |
| 24–27 | separator, always 0xF |
| 28–35 | humidity, % (binary) |
| 36–51 | zero tail (16 bits) |

Channel = bit 8 + 2 × bit 9 (1–3).

**Validity:** there is no check field. Use the fixed separator and zero tail, at least two identical
messages in a transmission, a channel of 1–3 and a humidity of at most 100. Rejecting an ID of 0x00 or
0xFF is a reasonable extra guard.

## Examples (decoded by the spec writer; 52 bits as 13 hex digits)

| recording | frame | expected |
|---|---|---|
| `bresser_3ch/v0/01/bresser_3ch_v0_5a_ch1_21.5C_45H_433.92M_250k.cu8` | `5A 8 0D7 F 2D 0000` | ID 90, channel 1, 21.5 °C, 45 %, battery OK |
| `bresser_3ch/v0/01/bresser_3ch_v0_5a_ch2_-7.3C_88H_433.92M_250k.cu8` | `5A 4 FB7 F 58 0000` | ID 90, channel 2, −7.3 °C, 88 %, battery OK |
| `bresser_3ch/v0/01/bresser_3ch_v0_c3_ch3_30.2C_61H_batlow_433.92M_250k.cu8` | `C3 D 12E F 3D 0000` | ID 195, channel 3, 30.2 °C, 61 %, battery low |

## Baseline

All three `match`.
