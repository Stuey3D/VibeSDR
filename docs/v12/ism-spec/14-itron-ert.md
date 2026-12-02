# Itron ERT utility-meter radios: SCM, SCM+ and IDM / NetIDM

Sources: **rtlamr protocol wiki** (github.com/bemasher/rtlamr/wiki/Protocol) and "Compatible meters"
page; Itron Centron technical guide (96-bit SCM); patent WO2007030826; the reveng CRC catalogue; the
corpus `values.txt` / READMEs; my own decoding and CRC checks.

## Physical layer (all three messages)

- 902–928 MHz (corpus at 912.6 MHz), OOK.
- Manchester at **32 768 chips/s** (30.5 µs per chip, 16 384 bit/s). **Chip pair "carrier then no
  carrier" (`10`) = 1, `01` = 0** (checked on the SCM+ recording).
- Meters transmit in frequency-hopping bursts. Each message is self-contained.

## SCM — Standard Consumption Message (96 bits)

| bits | width | meaning |
|---|---|---|
| 0–20 | 21 | preamble/sync `1 1111 0010 1010 0110 0000` (0x1F2A60) |
| 21–22 | 2 | meter ID, top 2 bits (bits 25–24 of a 26-bit ID) |
| 23 | 1 | reserved (0) |
| 24–25 | 2 | physical tamper flags |
| 26–29 | 4 | ERT type (meter kind; see the table at the end) |
| 30–31 | 2 | encoder tamper flags |
| 32–55 | 24 | consumption (register count, meter units) |
| 56–79 | 24 | meter ID, low 24 bits |
| 80–95 | 16 | check |

**Check:** a BCH code: CRC-16, polynomial **0x6F63**, MSB-first, initial value 0, no final XOR. Over
bytes 2–11 (the 80 bits from bit 16, including the check) the remainder is 0. Equivalently, the CRC
of bytes 2–9 equals bytes 10–11. Also reject an all-zero ID/consumption region.

Examples (**rebuilt by the spec writer from the reference readings in `ert/scm/01/values.txt`; the
CRC confirms each one**):

| recording | 12 bytes | values |
|---|---|---|
| `ert/scm/01/g001_912.6M_2400k.cu8` | `F95306F008951840EA0C101A` | ID 54585868, type 12, physical tamper 3, encoder tamper 0, consumption 562456 |
| `ert/scm/01/g002_912.6M_2400k.cu8` | `F95306B00B17EA5BEBC9DBFC` | ID 56355785, type 12, physical tamper 2, consumption 727018 |

Baseline: both `miss` (my demodulator did not lock onto these either; there is no other SCM in the
corpus).

## SCM+ (16 bytes)

| bytes | meaning |
|---|---|
| 0–1 | frame sync `16 A3` |
| 2 | protocol ID 0x1E |
| 3 | endpoint type. **Low nibble = ERT type, as in SCM** |
| 4–7 | endpoint (meter) ID, 32-bit BE |
| 8–11 | consumption, 32-bit BE |
| 12–13 | tamper flags, 16 bits |
| 14–15 | CRC, high byte first |

**CRC = CRC-16/GENIBUS** (poly 0x1021, init 0xFFFF, final XOR 0xFFFF, not reflected) over **bytes
2–13**. Some meters count in 1 kWh, others in 10 Wh. The frame does not say which.

Example (decoded by the spec writer): `scmplus/01/g002_912.6M_2359.3k.cu8` →
`16A3 1E AB 0410D35B 00001AE3 4900 39BE`. Endpoint type 0xAB (low nibble 11 = water), ID 68211547,
consumption 6883, tamper 0x4900, CRC 0x39BE. g003: consumption 6653, CRC 0xFA00.

Baseline: g002, g003 `match`. g005 has an empty key on purpose (truncated frame).

## IDM / NetIDM — Interval Data Message (92 bytes)

Frame sync `16 A3` then packet type **0x1C** (bytes 0–2); byte 3 = packet length (92). Layout per the
rtlamr wiki (byte offsets from the sync):

| bytes | meaning |
|---|---|
| 4 | Hamming code |
| 5 | application version |
| 6 | endpoint type (low nibble = ERT type) |
| 7–10 | endpoint ID, 32-bit BE |
| 11 | consumption interval count |
| 12 | module programming state |
| 13–18 | tamper counters |
| 19–20 | asynchronous counters (IDM) |
| 21–26 | power outage flags (IDM) |
| 27–30 | last consumption count, 32-bit BE (IDM) |
| 31–83 | 47 differential consumption intervals, 9 bits each, packed (IDM) |
| 84–85 | transmit time offset |
| 86–87 | meter-ID CRC |
| 88–89 | packet CRC, high byte first |

**Packet CRC = CRC-16/GENIBUS over bytes 2–87.** NetIDM (net-metering meters) shares the frame,
sync, type, length and CRC. Only the meaning of bytes 19–83 differs (generation counts instead of
outage flags / last consumption), and nothing in the frame distinguishes the two. VibeSDR today
reports endpoint type, ID and last consumption. Keep exactly that scope unless you deliberately
extend it.

Example values (from the corpus keys; **no hex frame recovered by the spec writer**):
`idm/IDM/g002…`: ID 11278109, ERT type 23 (0x17, electric), interval count 246, programming state
188, tamper counters 020100EF0900. `idm/IDM/g001…`: ID 1550406067, type 23, last consumption
7962940, packet CRC 21801 (0x5529).

Baseline: idm/IDM/g002 `match`; NetIDM/g010 `miss`; NetIDM/g011, g012 `decoded`.

## ERT type → meter kind (rtlamr "Compatible meters")

Low nibble 4, 5, 7, 8 = electric; 0, 1, 2, 9, 12 = gas; 3, 11, 13 = water; otherwise unknown.

## Reporting

Meter ID (VibeSDR shows the serial: Stuart 2026-10-25), meter kind, consumption (raw register count),
tamper flags. Name these yourself.
