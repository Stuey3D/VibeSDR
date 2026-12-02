# Honeywell / Ademco 5800-series and 2GIG / Resolution Products 345 MHz security sensors

Sources: Logan Lamb, "Home Insecurity: No Alarms, False Alarms, and SIGINT", DEF CON 22 (2014); the
corpus READMEs; my own decoding of the corpus. Devices: Honeywell 5811 / 5816 / 5820L / 5890PI,
2GIG DW10 / DW11 / GB1, Resolution Products RE208 repeater.

## Physical layer

- 344.94–345.0 MHz, OOK, Manchester. Half-bit nominally about 136 µs. Measured half-bits 132–153 µs:
  2GIG units about 136, Honeywell 5811 about 150.
- Messages repeat several times per event, a few ms apart.
- The receiver may see noise before a message (AGC at close range), so find the preamble at the chip
  level instead of trusting the first edge.

## Chip-level framing

- Slice the carrier into half-bit chips (1 = carrier). The lead-in is a long run of alternating chips
  that ends in `…0101 0110`. As 24 raw chips this is `0x555556`.
- **Manchester rule: chip pair `01` = 1, `10` = 0.** By that rule the lead-in decodes to 16 bits `FF
  FE`: fifteen 1s, then the 0 that marks the start.
- After the lead-in, Manchester-decode 48 bits (most sensors) or up to 96 bits (DW11 sends longer
  frames whose first 6 bytes have the same layout).
- The alternating run can also match `0x555556` one or two chips earlier. Try each candidate
  alignment and keep the one whose CRC is valid.

## Message (first 6 decoded bytes)

| bits | meaning |
|---|---|
| 0–3 | channel / device class nibble |
| 4–23 | 20-bit serial number (on some products a counter) |
| 24–31 | event byte |
| 32–47 | CRC-16 of bytes 0–3, high byte first |

**CRC**: CRC-16, MSB-first (not reflected), initial value 0, no final XOR, over bytes 0–3. Two
polynomials are in use:
- **0x8005** — Honeywell 5800 family (channel 8 in the corpus);
- **0x8050** — 2GIG family (channel 0xA in the corpus; 2GIG uses channels 2, 4, 9, A, C, the C type
  being a tilt sensor).

Rule: accept the frame if the CRC matches either polynomial, and report which family matched. A frame
with serial 0 and CRC 0 always passes. Reject it.

**Event byte bits** (MSB = bit 7):
- bit 7: contact open (open / closed state)
- bit 6: tamper (case open)
- bit 5: reed switch open (on units with both an external contact and a reed)
- bit 4: alarm
- bit 3: battery low
- bit 2: heartbeat / supervision
- bits 1–0: unknown

Report: serial (5 hex digits), channel, event byte, the six flags above, and the family.

## Examples (decoded by the spec writer, 6 bytes)

| recording | frame | CRC poly | expected |
|---|---|---|---|
| `honeywell/01/honeywell-001.cu8` | `8A A9 9B C0 D8 82` | 0x8005 | channel 8, serial 698779 (0xAA99B), event 0xC0: open, tamper, battery ok |
| `honeywell/01/honeywell-003.cu8` | `8C 70 75 C0 CA 7A` | 0x8005 | serial 815221, event 0xC0 |
| `honeywell/RE208/g011_344.975M_250k.cu8` | `82 CE 51 20 C1 22` | 0x8005 | serial 183889, event 0x20 (closed, reed open) |
| `honeywell/2Gig-DW10/g001_344.975M_250k.cu8` (and g002) | `A1 20 D6 A0 45 F0` | 0x8050 | channel 10, serial 73942, event 0xA0 |
| `honeywell/RE208/g013_344.975M_250k.cu8` | `A1 24 AD 84 3E 20` | 0x8050 | channel 10, serial 74925, event 0x84 (open, heartbeat) |
| `honeywell_5816/g001_344.975M_250k.cu8` | `83 87 87 A0 A7 99` | 0x8005 | serial 231303, event 0xA0 |
| `honeywell_5890PI/02/g001_345M_250k.cu8` | `83 31 4A 20 03 2D` (one of its frames) | 0x8005 | serial 209226 |

## Recordings and baseline

`match` (27): honeywell/01/honeywell-001…010, honeywell/2Gig-DW10/g001…g010, honeywell/RE208/g011…g015,
honeywell_5816/g001, g002.
`miss` (2): honeywell_5890PI/01/g005_344.975M_250k.cu8 and honeywell_5890PI/02/g001_345M_250k.cu8. My
tool decodes the 02 file. Several frames in the 01 file did not decode with a fixed 150 µs half-bit,
so the half-bit is probably different again on that unit.
Other corpus files with no key: honeywell_5816/g003, g004; honeywell_5890PI/01 g002, g003, g007, g008,
g009.
