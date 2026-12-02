# Keyed LFSR digest (the "LFSR digest" message check used by many 433/868 MHz sensors)

This is the shared helper in the weather kit. It has three forms: 8-bit "right-stepping", 8-bit
"left-stepping over the reversed message", and 16-bit right-stepping. Below is the mathematical
definition, my own test vectors, and the parameter sets the existing callers rely on. (Those callers
are not being rewritten; they just need the helper to stay bit-exact.)

## Definition

A digest is linear over GF(2). Each message bit position has a **key word**, and the digest is the
XOR of the key words of every position holding a 1. The key words come from a Galois LFSR started
at the key `K` and stepped once per message bit.

### Right-stepping form (8- or 16-bit; width W)

- Take the message bits in transmission order: bytes first to last, each byte MSB first. Call the
  t-th bit m_t (t = 0, 1, …).
- Key words: k₀ = K. Then k_{t+1} = (k_t » 1) XOR (G if the low bit of k_t is 1, else 0), all in W
  bits. G is the generator word.
- Digest = XOR over all t with m_t = 1 of k_t (W bits). An all-zero message gives 0.

### Left-stepping form over the reversed message (8-bit)

- Take the message bits in **reverse** order: bytes last to first, each byte LSB first.
- Key words: k₀ = K. Then k_{t+1} = (k_t « 1) XOR (G if the top bit of k_t was 1, else 0), kept to 8
  bits.
- Digest = XOR of k_t over the 1-bits, as above.

## Test vectors (computed by the spec writer from the definition)

| form | G | K | message | digest |
|---|---|---|---|---|
| right, 16 | 0x8810 | 0xBA95 | `80` | 0xBA95 |
| right, 16 | 0x8810 | 0xBA95 | `01` | 0x6DD8 |
| right, 16 | 0x8810 | 0xBA95 | `12 34 56` | 0xE9AF |
| right, 16 | 0x8810 | 0xBA95 | `A1 B2 C3 D4` | 0x110B |
| right, 16 | 0x8810 | 0x5412 | Bresser 6-in-1 corpus frame bytes 2–16, `188002C3 18 FA8FFB 2768 11 84 81 FF F0` | 0x5EAA (= that frame's bytes 0–1) |
| right, 8 | 0x98 | 0xF1 | `80` / `01` / `12 34 56` / `A1 B2 C3 D4` | 0xF1 / 0x9B / 0x76 / 0xD9 |
| right, 8 | 0x83 | 0xEC | `80` / `01` / `12 34 56` / `A1 B2 C3 D4` | 0xEC / 0x29 / 0x9D / 0xEF |
| left/reversed, 8 | 0x31 | 0xF4 | `80` / `01` / `12 34 56` / `A1 B2 C3 D4` | 0x23 / 0xF4 / 0x76 / 0x8C |
| left/reversed, 8 | 0x51 | 0x04 | `80` / `01` / `12 34 56` / `A1 B2 C3 D4` | 0xA2 / 0x04 / 0x2F / 0x15 |
| any | any | any | `00` | 0 |

## Parameter sets in use by existing callers (must keep working)

| caller (file) | form | G | K | over | compared with |
|---|---|---|---|---|---|
| Bresser 6-in-1 (weather10) | right 16 | 0x8810 | 0x5412 | bytes 2–16 | bytes 0–1 |
| Bresser 7-in-1 (weather10) | right 16 | 0x8810 | 0xBA95 | de-whitened bytes 2–24 | bytes 0–1, XOR 0x6DF1 |
| weather11 (TFA Drop family) | left 8 | 0x31 | 0xF4 | bytes 0–6 | byte 7 |
| weather15 (Marbella) | left 8 | 0x31 | 0x31 | bytes 0–6 | byte 7 |
| weather3 (La Crosse TX141) | left 8 | 0x31 | 0xF4 | bytes 0–3 | byte 4 |
| weather4 (AcuRite TX606) | right 8 | 0x98 | 0xF1 | bytes 0–2 | byte 3 |
| weather7 (Ambient F007TH) | right 8 | 0x98 | 0x3E | bytes 0–4 | byte 5, XOR 0x64 |
| weather6 (Auriol AFT77B2) | right 8 | 0x83 | 0xEC | bytes 0–5 | byte 7 |
| weather9 (ThermoPro family) | left 8 | 0x51 | 0x04 | bytes 0–3 or 0–2 | next byte |

Run each caller's corpus folder before and after swapping in the rewritten helper. The ISM bench
results must be identical.
