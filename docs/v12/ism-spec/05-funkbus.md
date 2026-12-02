# Funkbus / Instafunk wall and hand remotes (Insta GmbH; sold by Berker, Gira, Jung …)

Sources: the Insta "instafunk RX/TX-Modul" notes as published in the community (the field list was
first written up by Markus Sattler, 2021), the corpus, and my own decoding. **The check-nibble
definition below is my own linear-algebra restatement, verified on every corpus frame.**

## Physical layer

- 433.42 MHz, OOK.
- Start: one long mark of about 4 ms. Data starts at the end of that mark.
- Data is **biphase-mark coded** (differential Manchester): the level changes at every bit boundary.
  A **0** is one full-bit run (no change mid-bit, about 1000 µs). A **1** is two half-bit runs (an
  extra change mid-bit, about 500 µs each). Polarity carries no information.
- Measured (2 MS/s corpus): half-bit runs 481–528 µs, full-bit runs about 1000–1180 µs.
- 48 bits per message. A gap of about 1.5 ms or more with no change ends a message.

## Message (bit 0 = first bit after the start mark)

**Every field is sent LSB first**: field value = Σ bitᵢ·2ⁱ over its bits in received order.

| bits | width | meaning |
|---|---|---|
| 0–3 | 4 | type (4 = remote) |
| 4–7 | 4 | subtype (3 for the remotes in the corpus) |
| 8–27 | 20 | serial number |
| 28–29 | 2 | unknown |
| 30 | 1 | battery low (1 = low) |
| 31–32 | 2 | unknown |
| 33–35 | 3 | button (command) number on the remote |
| 36–37 | 2 | channel group: 0–2 = groups A–C (switches), 3 = light scenes |
| 38 | 1 | unknown |
| 39–40 | 2 | action: 0 stop, 1 off, 2 on, 3 scene |
| 41 | 1 | repeat (1 = not the first transmission of this press) |
| 42 | 1 | long press (dimming / scene learning) |
| 43 | 1 | parity |
| 44–47 | 4 | check |

Only type 4 / subtype 3 (remotes) is in scope. Other types exist but are not described here.

## Integrity

Let s₀…s₄₂ be the first 43 received bits.

- **Parity bit** (bit 43) = s₀ ⊕ s₁ ⊕ … ⊕ s₄₂ (even parity over bits 0–43).
- **Check nibble.** Fold the 43 bits by position mod 4:
  - x₃ = ⊕ sᵢ for i ≡ 0 (mod 4)
  - x₂ = ⊕ sᵢ for i ≡ 1 (mod 4)
  - x₁ = ⊕ sᵢ for i ≡ 2 (mod 4)
  - x₀ = ⊕ sᵢ for i ≡ 3 (mod 4)

  Then compute
  - c₃ = x₃ ⊕ x₁
  - c₂ = x₃
  - c₁ = x₂ ⊕ x₀
  - c₀ = x₀

  The check bits **as received** (bits 44, 45, 46, 47) must equal c₃, c₂, c₁, c₀ in that order.
  Read as the LSB-first field value, that is the nibble c₀c₁c₂c₃.
- Together with the fixed type and subtype this is about a 13-bit check. Weigh that before accepting
  a single frame. Remotes repeat (the repeat bit), so seeing the frame twice is a reasonable bar.

## Reported values

Serial, battery state, button number, group (A/B/C or scenes), action, repeat flag, long-press flag.
Existing privacy practice: the serial switches lights and doors, so treat it as secret in public
displays.

## Examples (decoded by the spec writer; 48 bits in received order)

| recording | frame | expected |
|---|---|---|
| `funkbus/remote/01/g001_433.92M_2000k.cu8` | `2C6BE4601D97` | serial 403414, battery ok, button 4, group 3, action 3, repeat 0, long 0 |
| `funkbus/remote/01/g013_433.92M_2000k.cu8` | `2C6BE4601D97` | same |
| `funkbus/remote/01/g002_433.92M_2000k.cu8` | `2C6BE4601DC5` | same but repeat 1 |
| `funkbus/remote/01/g019_433.92M_2000k.cu8` | `2C6BE4601DFD` | repeat 1, long press 1 |

Worked check for `2C6BE4601D97`: parity bit = 1, check bits received = `0111`. Both agree with the
rule above.

## Recordings and baseline

g001, g002, g013, g016, g019 (`funkbus/remote/01/`, 2 MS/s): all `match`.
