# Honeywell evohome / RAMSES II (CM921, DTS92, HR92 TRVs, BDR91 relays, R8810 OpenTherm bridge, T87RF …)

**This is the most-heard device on Stuart's Pi 500** (V4L on 868 MHz, background ISM). On 2026-12-01
it logged 584 evohome readings, last reading "heat demand 7 %". On 2026-12-02 it had 241 readings by
10:56 UTC, last reading "relay 0 %". The rewrite must keep the same message coverage and values (see
Acceptance).

Sources: the RAMSES II community wikis (github.com/zxdavb/ramses_protocol and
github.com/Evsdd/The-Evohome-Protocol: one page per command code, the device-ID scheme, the packet
structure); the domoticaforum.eu "Evohome" thread (radio framing); the corpus; my own decoding.

## Physical layer

- 868.3 MHz, 2-FSK, **38.4 kbit/s (26.04 µs per bit)**, NRZ.
- **Every byte on air is UART-framed**: a 0 start bit, 8 data bits **LSB first**, then a 1 stop bit
  (10 bits per byte).
- Byte sequence on air (values after UART de-framing):
  1. preamble: `55` repeated, then `FF 00`;
  2. header `33 55 53`. These are deliberately not valid Manchester, which marks the start;
  3. the **message, Manchester-coded**: each message byte becomes two on-air bytes. Write the on-air
     bytes' bits MSB first and decode them in pairs, **`01` = 1, `10` = 0**. Every 16 bits give one
     message byte, MSB first;
  4. footer `35`;
  5. trailing `55` bytes.
- A raw-bit anchor that works: the UART form of `55 FF 00`, i.e. `0101010101 0111111111 0000000001`.

## Message

| part | size | meaning |
|---|---|---|
| header | 1 byte | message type and addressing flags (see below) |
| addresses | 3 bytes each, 1–3 of them | device IDs |
| command | 2 bytes, big-endian | RAMSES II command code ("opcode") |
| length | 1 byte | payload length L (1–48) |
| payload | L bytes | per command, below |
| checksum | 1 byte | makes the **sum of every message byte (header … checksum) ≡ 0 mod 256** |

**Header.** RAMSES II has four verbs: I (information), RQ (request), RP (reply), W (write). It also
has three address slots, some of which may be empty. Header values seen and their address counts:
0x14 → 1 address (corpus), 0x18 → 2 (corpus), 0x1C → 2, 0x3C → 2 (community logs). Beyond those,
**do not hard-code a guess**. Take the address count n (1, 2 or 3) as the one for which the length
byte at offset 1 + 3n + 2 satisfies total message bytes = 3n + 5 + L. Reject the frame if no n fits.
For these four headers this gives the counts above.

**Device ID** (3 bytes, 24 bits): top 6 bits = device type, low 18 bits = serial. Written
conventionally as `TT:NNNNNN` in decimal: type 01 controller, 04 radiator valve (HR80/HR92), 07 hot-water
sensor (CS92), 10 OpenTherm bridge (R8810), 12 / 22 programmable thermostat (DTS92E), 13 relay box
(BDR91), 18 gateway (HGI80), 34 thermostat (T87RF), 63 null / broadcast. Example: `32 55 C1` = 12:153025.

**Validity**: exact `33 55 53` header, `35` footer, every Manchester pair valid, byte sum 0, and a
consistent length. No other integrity check exists.

## Payloads to decode (L = payload length; zone_idx 0x00–0x0B or domain 0xF9 heating, 0xFA hot water, 0xFC boiler/appliance)

| command | payload | report |
|---|---|---|
| **0008** relay heat demand (controller → relay) | L = 2: [0] zone/domain, [1] demand 0–200 | **relay demand % = value / 2** (0xC8 = 100 %) |
| **3150** zone heat demand (TRV/thermostat → controller) | L = 2 per entry: [0] zone/domain, [1] demand 0–200 (a controller may send several entries) | **heat demand % = value / 2** |
| **3EF0** actuator state | L = 3 (BDR91 relay): [1] state 0x00 off / 0xC8 on → % = value / 2, [2] 0xFF. L = 6 or 9 (OpenTherm bridge): [1] relative modulation level in **1 % steps** (0–0x64), [3] flags: bit 1 CH enabled, bit 2 DHW active, bit 3 flame on; (L = 9: [6] CH setpoint °C, [8] max modulation %) | relay state % or boiler modulation % + flame on/off |
| **2309** zone setpoint | 3 bytes per entry: [0] zone, [1–2] signed 16-bit BE / 100 °C. 0x7EFF / 0x7FFF = not set | setpoint °C per zone |
| **30C9** zone temperature | 3 bytes per entry: [0] zone, [1–2] signed 16-bit BE / 100 °C. 0x7FFF = no reading | temperature °C per zone |
| **3B00** actuator sync (TPI cycle) | L = 2: [0] domain (0xFC from the controller, 0x00 from the boiler relay), [1] 0x00 / 0xC8 | state % = value / 2 |
| **1100** boiler relay configuration | L = 5 or 8: [0] domain, [1] cycle rate × 4 (cycles/h), [2] minimum on × 4 (minutes), [3] minimum off × 4 (minutes), [4] unknown; L = 8: [5–6] proportional band BE / 100 °C (0x7FFF = unused), [7] unknown (01) | cycle rate, min on, min off, proportional band |
| 1030 mixing valve config | L = 16: [0] zone, then 5 × (parameter, 0x01, value): C8 max flow °C, C9 min flow °C, CA valve run time s, CB pump run time min, CC unknown | optional |
| 313F date/time | L = 1: a request. L = 9: [2] s, [3] min, [4] bits 4–0 hour (bits 7–5 weekday), [5] day, [6] month, [7–8] year BE | optional |
| 0009 relay failsafe | [0] domain, [1] failsafe enabled (0 / 1) | optional |
| 1FD4 OpenTherm ticker | [1–2] counter | optional |
| anything else | — | **name the command by its 4-hex-digit number** (as today) |

Bold rows are the ones VibeSDR decodes today. They must survive the rewrite with the same values. The
public wiki gives the 2309 / 30C9 scale as "/256" in places, but the documented examples (0x0729 =
18.33 °C, 0x07D0 = 20.00 °C) only work as /100. Use /100.

**3EF0 caution.** The relay form (L = 3) is in half-percent steps (0–200). The OpenTherm-bridge form
(L = 6/9) is in whole-percent steps per the wiki. Check which scale the current VibeSDR display uses
for the bridge form. If it differs, change it deliberately and tell Stuart. Do not let it drift
silently.

## Examples

| source | message bytes (decoded) | meaning |
|---|---|---|
| `honeywell_cm921/binding/g001_868M_1000k.cu8` (also installer/g002, g003; decoded by the spec writer) | `14 3255C1 0008 02 00 00 9A` | header 0x14, 1 address (12:153025, DTS92-class thermostat), relay heat demand: domain 0, **0 %** |
| `honeywell_cm921/binding/g002_868M_1000k.cu8` | `18 362402 362402 3EF0 03 00 00 FF 00` | 2 addresses (13:… relay box, twice), actuator state **0 %** |
| published example (binding) | `14 3255C1 2309 03 01 7EFF F7` | zone 1 setpoint 0x7EFF = not set (a thermostat sends this while binding) |
| published example | `18 28AD9A 884DD3 3150 02 00 C6 88` | zone 0 heat demand 198 / 2 = **99 %** |

All four sum to 0 mod 256.

## Acceptance

- Corpus: honeywell_cm921/binding/g001, g002, installer/g002, g003 — all `match` today. Keep them.
- **Pi 500 live**: about 580 evohome readings per day on 868.6 MHz centre (snapshot
  `~/VibeSDR-test-audio/ism-live-pi500/20261201-…-8cb7.txt`, `20261202-…-03af.txt`). The message kinds
  visible there are **heat demand (3150) "heat demand 7 %"** and **relay demand / state (0008 or 3EF0)
  "relay 0 %"**. These are summary lines (one per device). The day's full per-reading log was not in
  the snapshot. After the rewrite: run a day on the Pi 500 and compare the evohome reading count (it
  must be within normal day-to-day spread of 584 / day) and the values per kind against the old
  build, ideally side by side on the same capture. Ask for the full "every reading" log for
  2026-12-01 to get a per-command breakdown.

## Addendum (coordinator, 12-02): the Pi 500's full log for 2026-12-01
pi500-2026-12-01-every-reading.txt (this folder) — 189 evohome readings logged that day by today's decoder:
relay N % (96), heat demand N % (72), "command 3EF1" (20, decoded today only as a bare command id), zone (1).
After the rewrite these kinds and counts must still appear on the live box (3EF1 may become a proper reading if
the public RAMSES II description supports it — say so if you add it).
