# X10 Security sensors and remotes

Devices: DS10/DS18 door/window, MS10/MS18 motion, KR10/KR15/KR18 key fobs, SH624 security remote.
"A" models are on 310 MHz, "E" models on 433.92 MHz. Sources: the X10 RF line's NEC-IR-style timing
(public descriptions of the X10 RF protocol); community observations of the codes (W. Herzig 2014,
A. Kava 2018); the corpus README; my own decoding.

## Physical layer

- OOK, pulse-position coded, like the NEC infrared format.
- Start: a **sync mark of about 9 ms, then a space of about 4.5 ms**.
- Bits: every mark about 562 µs. **The space after it carries the bit: about 562 µs = 0, about 1687
  µs = 1.**
- 41 bits per message. A transmission is about 5 messages about 40 ms apart.
- Measured: sync 8936–8948 µs + 4468–4472 µs; marks 552–564 µs; spaces 560–580 / 1700–1720 µs.

## Message (41 bits; bytes MSB first)

| bits | meaning |
|---|---|
| 0–7 | ID, first byte |
| 8–15 | byte 0 XOR 0x0F: the high nibble repeated, the low nibble inverted |
| 16–23 | code byte |
| 24–31 | code byte inverted (byte 2 XOR byte 3 = 0xFF) |
| 32–39 | ID, second byte |
| 40 | parity: the XOR of all 41 bits is 0 (even parity) |

**Validity**: byte1 = byte0 XOR 0x0F, byte3 = NOT byte2, and even parity.

**ID** shown as 4 hex digits: byte 0 then byte 4. A DS18 reports its reed and external inputs under
two different IDs.

## Code byte meanings (bit 0 = battery low for sensors; the rest by observation)

Mask off bit 0 (battery) and read the remaining value:
- **0x00 / 0x04 / 0x40 / 0x44**: door/window **open**. **0x80 / 0x84 / 0xC0 / 0xC4**: door/window
  **closed**. In these codes bit 6 = tamper (lid open; not on DS10), and bit 2 = delay setting
  (**bit 2 clear = "max" delay, set = "min"**).
- 0x0C / 0x4C: motion detected; 0x8C / 0xCC: motion sensor ready again (bit 6 = tamper).
- 0x06: arm; 0x86: disarm (key fob); 0x82: disarm (SH624 remote).
- 0x26: panic (KR18); 0x88: panic (KR15); 0x98: panic held 3 s (KR15).
- 0x42 / 0xC2: lights group A on / off (KR18); 0x46 / 0xC6: lights group B on / off (KR15, KR18).

Describe these events in your own words (e.g. "door open", "lights B off").

## Examples (decoded by the spec writer; 41 bits)

| recording | bytes 0–4 + parity bit | expected |
|---|---|---|
| `x10_sec/g002_310.558M_250k.ds10a.close.cu8` | `F5 FA 84 7B 8E` + 0 | ID f58e, code 0x84: closed, min delay |
| `x10_sec/g003_310.558M_250k.ds10a.open.cu8` | `F5 FA 04 FB 8E` + 0 | ID f58e, code 0x04: open |
| `x10_sec/x10_sec-DS10A-test-low-battery_310.808M_250k.cu8` | `31 3E 85 7A 33` + 0 and `31 3E 05 FA 33` | ID 3133, code 0x85: closed, battery low (then 0x05 open) |
| `x10_sec/x10_sec-DS10A-test-delay-low-battery_310.808M_250k.cu8` | `31 3E 81 7E 33` and `31 3E 01 FE 33` | code 0x81: closed, delay bit clear (key: delay 1), battery low |
| `x10_sec/x10_sec-DS10A-closex5-openx5.250k.cu8` | both F58E frames above | closed ×5, open ×5 |

## Baseline

All five recordings `match`.
