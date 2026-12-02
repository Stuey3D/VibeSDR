# Fixed-code gate / garage remotes and key-finder tags (11 formats)

## Common facts

All eleven formats are OOK pulse-width coded. Each bit is one mark and one space of two possible
widths. A message is a fixed number of bits, and the remote repeats it while the button is held.
**No format has a check field.** A receiver has only the bit count, the pulse widths, fixed lead bits
(where a format has them) and repetition to tell a real message from noise. These facts come from
the corpus READMEs (Flipper Zero transmissions recorded on an RTL-SDR) and the public format
descriptions they cite. The widths are the manufacturers' nominal timings. In the corpus a Flipper Zero
replays them at 433.92 MHz even where the real remote uses 300 / 318 MHz.

**Tolerances are not given on purpose.** Derive acceptance windows, gap limits and the
inter-message gap that ends a message by measuring the recordings listed under each format. The
measured values below are offered as a cross-check of the nominal widths, not as windows. Where two
formats overlap (similar widths and lengths), the exact bit count and the fixed lead bit are the
discriminators. Choose them so that every corpus file below decodes as its own format only.

Three-position DIP switches (Clemsa, Allstar, BETT) are sent as 2 bits per switch:
`11` = "+", `10` = "0", `00` = "−".

The code is the remote's key. Treat it as secret in any display, in line with existing VibeSDR
privacy practice. Showing a button number is fine.

---

## 1. Clemsa (fixed code)

- 433.92 MHz. 18 bits, MSB first.
- Bit 1 = 2695 µs mark + 385 µs space. Bit 0 = 385 µs mark + 2695 µs space.
- Bits 0–15: eight three-position DIP switches, 2 bits each. Bits 16–17: button (0–3).
- Message repeated after a gap of about 19–22 ms.
- Measured: short 360–396 µs, long 2668–2704 µs; repeat gap 19.2–21.6 ms; 4 messages per file.

| recording | decoded (18 bits, right-aligned) | expected |
|---|---|---|
| `clemsa/01/clemsa_32cb1_433.92M_250k.cu8` | `110010110010110001` = 0x32CB1 | switches value 0xCB2C (52012), button 1 |
| `clemsa/01/clemsa_0ce2c_433.92M_250k.cu8` | `001100111000101100` = 0x0CE2C | switches 0x338B (13195), button 0 |

Baseline: both `match`.

## 2. Clemsa MasterCode (MV1, MV12)

- 36 bits, MSB first. Bit 1 = 2145 µs mark + 1072 µs space. Bit 0 = 1072 µs mark + 2145 µs space.
- Bits 16–31: eight DIP switches (2 bits each, as above). Bits 32–33: button. The other bits are
  fixed per remote.
- Message repeated after about 15–16 ms.
- Measured: short 1052–1088 µs, long 2140–2176 µs; repeat gap 15.0–16.1 ms.

| recording | decoded (36 bits) | expected |
|---|---|---|
| `clemsa/01/mastercode_0c102cb29_433.92M_250k.cu8` | 0x0C102CB29 | switches 0x2CB2 (11442), button 2 |
| `clemsa/01/mastercode_5a30e38e4_433.92M_250k.cu8` | 0x5A30E38E4 | switches 0xE38E (58254), button 1 |

Baseline: both `match`.

## 3. Allstar Firefly (e.g. 318ALD31K, Supertex ED-9 encoder)

- Real remotes 318 MHz. 18 bits: nine trinary switches, 2 bits each.
- Bit 1 = 4000 µs mark + 600 µs space. Bit 0 = 600 µs mark + 4000 µs space. Repeated after about 30 ms.
- Measured: short 592–628 µs, long 3984–4024 µs; repeat gap 30.4 ms; 5 messages per file.

| recording | switches | decoded (18 bits) | expected code |
|---|---|---|---|
| `allstar/firefly/01/firefly_00000000m_433.92M_250k.cu8` | `00000000-` | `101010101010101000` | 0x2AAA8 (174760) |
| `allstar/firefly/01/firefly_0pm0pm0pm_433.92M_250k.cu8` | `0+-0+-0+-` | `101100101100101100` | 0x2CB2C (183084) |
| `allstar/firefly/01/firefly_pmm000ppm_433.92M_250k.cu8` | `+--000++-` | `110000101010111100` | 0x30ABC (199356) |

Baseline: all three `miss`.

## 4. BETT (Berner, Elka, Tedsen, Teletaster)

- 433.92 MHz. 18 bits: nine trinary switches.
- Bit 1 = 2000 µs mark + 340 µs space. Bit 0 = 340 µs mark + 2000 µs space. Repeated after about 16 ms.
- Measured: short 328–364 µs, long 1976–2012 µs; repeat gap 14.3–16.0 ms (14.3 ms when every bit is
  1).

| recording | decoded (18 bits) | expected code |
|---|---|---|
| `bett/01/bett_38e38_433.92M_250k.cu8` | 0x38E38 (`+0-+0-+0-`) | 233016 |
| `bett/01/bett_0e38e_433.92M_250k.cu8` | 0x0E38E | 58254 |
| `bett/01/bett_3ffff_433.92M_250k.cu8` | 0x3FFFF (every mark long) | 262143 |

Baseline: 0e38e and 38e38 `decoded`, 3ffff `miss`. That file is all long marks: there are no short
marks to calibrate from.

## 5. Elplast (P-11B, 3BK, E.C.A)

- 433.92 MHz. 18 bits. Bit 1 = 1550 µs mark + 230 µs space. Bit 0 = 230 µs mark + 1550 µs space.
  Repeated after about 12 ms.
- Measured: short 196–232 µs, long 1548–1584 µs; repeat gap 12.4 ms.

| recording | decoded | expected code |
|---|---|---|
| `elplast/01/elplast_1a5c6_433.92M_250k.cu8` | 0x1A5C6 | 107974 |
| `elplast/01/elplast_2b3d4_433.92M_250k.cu8` | 0x2B3D4 | 177108 |
| `elplast/01/elplast_3ffff_433.92M_250k.cu8` | 0x3FFFF (all long marks) | 262143 |

Baseline: 1a5c6 and 2b3d4 `decoded`, 3ffff `miss`.

## 6. Nice FLO (FLO2, FLO4; fixed code)

- 433.92 MHz. Base time 700 µs. Each bit is a space then a mark: bit 1 = 1400 µs space + 700 µs mark;
  bit 0 = 700 µs space + 1400 µs mark. **A short mark is a 1.**
- A message is a 700 µs start mark (reads as a 1), then a 12-bit or a 24-bit code. It is preceded by
  about 25 ms of silence and repeated.
- Measured: short marks 692–728 µs, long marks 1384–1420 µs.

| recording | marks (start + code), 1 = short | expected |
|---|---|---|
| `nice_flo/01/code_12bit_433.92M_250k.cu8` | `1` + `011010110011` | code 0x6B3 (1715) |
| `nice_flo/01/code_24bit_a_433.92M_250k.cu8` | `1` + 0x4E92C7 | code 5149383 |
| `nice_flo/01/code_24bit_b_433.92M_250k.cu8` | `1` + 0x9135A8 | code 9516456 |

Each file has a single message. Baseline: the 12-bit file `decoded`, both 24-bit files `miss`. Nice
FloR-S rolling-code remotes are a different protocol and are out of scope here.

## 7. Ansonic (SF 433)

- 433.92 MHz (some 434.075 MHz). Each bit is a space then a mark: bit 1 = 555 µs space + 1111 µs mark;
  bit 0 = 1111 µs space + 555 µs mark. **A long mark is a 1.**
- A message is a 555 µs start mark (reads as 0) and a 12-bit code. It follows a gap of about 19 ms
  and is repeated.
- Code bits 1–2, counted from the last bit (bit 0 = last), are the button. The rest are DIP switches.
- Measured: short 524–564 µs, long 1084–1124 µs; message gap 19.4 ms.

| recording | marks (start + code), 1 = long | expected |
|---|---|---|
| `ansonic/01/ansonic_3c2_433.92M_250k.cu8` | `0` + `001111000010` | code 0x3C2 (962), button 1 |
| `ansonic/01/ansonic_5a6_433.92M_250k.cu8` | `0` + `010110100110` | code 0x5A6 (1446), button 3 |
| `ansonic/01/ansonic_9b4_433.92M_250k.cu8` | `0` + `100110110100` | code 0x9B4 (2484), button 2 |

Baseline: all `match`. An all-zero code is only short marks and can be confused with other devices.

## 8. Linear MultiCode (usually 300 MHz)

- 10 bits. Bit 1 = 1500 µs mark + 500 µs space. Bit 0 = 500 µs mark + 1500 µs space. Repeated after about 21 ms.
- Measured: short 492–528 µs, long 1480–1516 µs; repeat gap 21.0–22.0 ms.

| recording | decoded (10 bits) | expected |
|---|---|---|
| `linear/01/multicode_15a_433.92M_250k.cu8` | 0x15A | 346 |
| `linear/01/multicode_2a5_433.92M_250k.cu8` | 0x2A5 | 677 |

Baseline: both `decoded`.

## 9. Linear Delta-3 (usually 318 MHz)

- 8 bits. **Bit 1 = 500 µs mark + 3500 µs space. Bit 0 = 2000 µs mark + 2000 µs space.** The bit
  period is 4000 µs either way. Repeated after about 35 ms.
- Measured: marks 492–528 / 1976–2012 µs; spaces 1976–2012 / 3492–3524 µs; repeat gap 35.0–36.5 ms.

| recording | marks, 1 = short | expected |
|---|---|---|
| `linear/01/delta3_5a_433.92M_250k.cu8` | 0x5A | 90 |
| `linear/01/delta3_c3_433.92M_250k.cu8` | 0xC3 | 195 |

Baseline: both `miss`.

## 10. Roger Technology (fixed code)

- 433.92 MHz. Base time 500 µs. Bit 1 = 1000 µs mark + 500 µs space. Bit 0 = 500 µs mark + 1000 µs
  space. 28 bits, MSB first, followed by a 9.5 ms gap and repeated.
- Bits 0–15: 16-bit serial. Bits 16–19: button, one bit per button (1, 2, 4, 8). Bits 20–27: "end
  code", usually the button again. 0x20 and 0x23 have been seen on some remotes.
- Measured: short 492–528 µs, long 988–1024 µs; one message per file.

| recording | decoded (28 bits) | expected |
|---|---|---|
| `roger/01/button_1_433.92M_250k.cu8` | 0x3C71101 | serial 0x3C71, button 1, end 0x01 |
| `roger/01/button_2_433.92M_250k.cu8` | 0x3C71202 | serial 0x3C71, button 2, end 0x02 |
| `roger/01/end_23_433.92M_250k.cu8` | 0x9E2B223 | serial 0x9E2B, button 2, end 0x23 |

Baseline: end_23 `match`; button_1 and button_2 `miss`.

## 11. KeyFinder tags

- 433.92 MHz. **Bit 1 = 400 µs mark + 1200 µs space. Bit 0 = 1200 µs mark + 400 µs space.**
- 28 bits: bits 0–19 serial, bits 20–23 button, bits 24–27 always `1111`. A 4 ms gap follows, and the
  message repeats. The corpus files hold 6 messages.
- (Public description: Flipper Zero firmware notes.) Measured: short 392–432 µs, long 1184–1220 µs,
  inter-message gap 3984–4020 µs.
- A Roger message (1000 µs long marks) is the closest look-alike in the corpus.

| recording | decoded (28 bits, 1 = short) | expected |
|---|---|---|
| `keyfinder/01/keyfinder_1a2b3_b1_433.92M_250k.cu8` | 0x1A2B31F | serial 0x1A2B3 (107187), button 1 |
| `keyfinder/01/keyfinder_1a2b3_b2_433.92M_250k.cu8` | 0x1A2B32F | serial 0x1A2B3, button 2 |
| `keyfinder/01/keyfinder_c0ffe_b4_433.92M_250k.cu8` | 0xC0FFE4F | serial 0xC0FFE (790526), button 4 |

Baseline: all `match`.

## Acceptance

Every file above must decode as its own format and as no other. Note which files only `miss` or are
`decoded` today. An all-short or all-long code (BETT / Elplast 3FFFF) has only one width to measure.
Your discrimination must still accept it, using that format's known long or short width.
