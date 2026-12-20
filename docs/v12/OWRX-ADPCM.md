<!-- ★ CLEAN-ROOM RECORD (2026-12-02): this functional description was written by one agent, which could read OpenWebRX and
     the old VibeSDR decoder; src/services/owrxAdpcm.ts and the watch twin (spike/WristSDR/WristSDR/ImaAdpcm.swift) were
     then written from THIS document alone by an author who never read either implementation. The old decoder (a close
     copy of OpenWebRX AudioEngine.js, AGPL-3) was deleted. Proof of equivalence: scripts/test_owrx_adpcm.ts, bit-identical
     on real captures (tools/owrx-golden, trimmed; the full 20–25 s sessions were identical too). -->

# OpenWebRX compressed audio / FFT — wire format specification

Status: functional description of the byte stream only. Key words MUST / SHOULD / MAY as in RFC 2119.
Sources of facts: the server-side encoder behaviour (csdr), observed traffic from two live servers
(OpenWebRX v1.3.0-dev and OpenWebRX+ v1.2.131, captured 2026-12-02), and the golden outputs in §8.

## 1. Transport and negotiation

- The receiver connects a WebSocket to `<base>/ws/`. Text messages are handshake/JSON; binary
  messages carry data.
- Byte 0 of every binary message is a type code; the payload is bytes 1..end.

| Type | Content | Compressed form |
|---|---|---|
| 0x01 | main FFT row | FFT-ADPCM (§4) |
| 0x02 | audio at `output_rate` (receiver asks 12000) | audio ADPCM, mono (§3) |
| 0x03 | secondary (digimode) FFT row | FFT-ADPCM (§4) |
| 0x04 | "HD" audio at `hd_output_rate` (WFM etc., receiver asks 48000) | audio ADPCM, mono (§3) |
| 0x06 | OpenWebRX+ only: HD **stereo** audio | stereo ADPCM (§5) |

- Compression is announced in the JSON message of type `config`, keys `audio_compression` and
  `fft_compression`, each `"adpcm"` or `"none"`. Server default for both is `"adpcm"`. The keys may
  arrive in any later `config` message and MUST be applied from then on. `audio_compression`
  governs types 2, 4, 6; `fft_compression` governs types 1 and 3.
- Uncompressed forms: audio = signed 16-bit little-endian PCM (type 6: interleaved L,R);
  FFT = 32-bit little-endian floats, one per bin, already in dB.

## 2. Common ADPCM coding

- Standard IMA/DVI ADPCM: the standard 89-entry step-size table (7 … 32767) and the standard
  16-entry index-adjust table. Predictor is clamped to −32768…32767, step index to 0…88.
- Each byte carries two 4-bit codes. The **low nibble is the earlier sample**, high nibble the later.
- The server encoder is a textbook IMA encoder: for each code, the step size used is the table value
  at the step index current *before* that code, and the step index is adjusted *after* it. Its state
  starts at step index 0, predictor 0.

## 3. Audio stream (types 0x02, 0x04)

### 3.1 Logical stream
The payloads of all messages of one type, concatenated in arrival order, form one continuous byte
stream. Message boundaries carry no meaning: a receiver MUST treat each type as an unbroken stream
and MUST tolerate any structure (header, marker, data) being split across messages. (In captures the
server's message sizes varied widely and no header straddled a boundary, but nothing guarantees it.)
Types 0x02 and 0x04 are independent streams with independent codec state.

### 3.2 Block structure
The stream is a sequence of blocks, each exactly **1009 bytes**:

| Offset | Size | Meaning |
|---|---|---|
| 0 | 4 | ASCII marker `S` `Y` `N` `C` = `53 59 4E 43` |
| 4 | 2 | step index, signed 16-bit little-endian (observed 0…88) |
| 6 | 2 | predictor, signed 16-bit little-endian |
| 8 | 1001 | ADPCM data, 2 samples per byte → 2002 samples |

- The header values are the encoder's state immediately before the first code of the block, i.e. the
  state a decoder must hold to decode byte 8 onwards.
- The encoder starts with a header: the first block of a fresh stream begins at stream byte 0 with
  step index 0, predictor 0 (`53 59 4E 43 00 00 00 00`). Observed on both servers.
- Blocks are back-to-back; marker spacing was exactly 1009 bytes in every capture (≈1.2 k blocks).
- The encoder's state is continuous across blocks: a header normally repeats exactly the state a
  continuously-decoding receiver already has. Headers exist for joining/recovery.
- The encoder object may persist across demodulator changes on the same connection, so after a mode
  change the stream simply continues; the server does not necessarily restart at index 0.
- The last block of a session is simply truncated when the connection ends.

### 3.3 Receiver requirements
1. A receiver MUST start (and restart after a reset, e.g. a profile/SDR change) in a "searching"
   condition in which it emits no samples.
2. While searching, it MUST look for the 4-byte marker in the byte stream, carrying partial-match
   progress across message boundaries. Bytes before the marker are discarded without output.
3. On finding the marker, the next 4 bytes (possibly spanning messages) are the header fields. The
   receiver MUST load step index and predictor from them (clamping the index to 0…88) and MUST NOT
   output samples for header bytes.
4. The following 1001 bytes MUST be decoded unconditionally — a marker-like byte sequence inside data
   is data and MUST NOT be interpreted. (The marker is not escaped; it can legally occur in data.)
5. After the 1001st data byte the receiver MUST expect a new marker at the next byte. If the next
   bytes are not the marker, it returns to searching (rule 2) and outputs nothing until one is found.
6. Output per message = 2 samples per data byte consumed in that message, in order.

Marker matching detail (needed for bit-identity with §8): matching is a strict 4-byte comparison in
sequence; a byte that breaks a partial match is discarded, and that same byte is **not** re-tested as
a possible first byte of a new marker. (Consequence: `53 53 59 4E 43` is not recognised as a marker
starting at the second byte. Harmless in practice because headers arrive on the expected boundary.)

### 3.4 Step-size rule — two conformance profiles
**Exact-to-encoder (textbook) profile:** use the step size at the loaded step index for the first code
after a header. This reproduces the encoder's reconstruction exactly.

**Compatibility profile (the existing VibeSDR decoder and the OpenWebRX browser client; REQUIRED for
bit-identity with the golden files):** the step size applied to each code is the table value at the
step index that resulted from the *previous* code's adjustment, remembered across headers. Loading a
header replaces step index and predictor but does **not** change the step size applied to the next
code. Immediately after a reset there is no previous code and the applied step size is **0**.
Effects, both verified against the captures:
- The very first code of a session produces a difference of 0 instead of the textbook value, so the
  whole first block is offset by that amount (|offset| ≤ 11). The next header's predictor removes the
  offset; from the second block on, both profiles are identical.
- In mid-stream, because headers repeat the continuous state, the remembered step already equals the
  header's step; the profiles agree.

## 4. FFT rows (types 0x01, 0x03), `fft_compression = "adpcm"`

- One message = one complete row. No marker, no header.
- Payload length = 5 + N/2 bytes for an N-bin FFT (`fft_size`, sent in `config`). Captures: 2053 bytes
  for N = 4096.
- Codec state MUST be reset to step index 0, predictor 0 at the start of every row.
- Decoded length = 10 + N samples. The first **10 samples** (the 5 pad bytes; the constant is called
  COMPRESS_FFT_PAD_N, value 10) are the encoder warming up on repeated copies of bin 0 and MUST be
  discarded.
- Each remaining sample is a signed 16-bit value equal to dB × 100 (the encoder truncates
  dB × 100 toward zero to int16). Receiver value: dB = sample / 100.
- Compatibility profile as in §3.4: first code of each row uses step size 0. Because the first pad
  code in practice is 0xF, every bin decodes 0.11 dB higher than the textbook decode (verified: all
  bins of all rows differ by exactly that). The golden FFT files use the compatibility profile.

## 5. Stereo audio (type 0x06, OpenWebRX+ only)

From the OpenWebRX+ encoder (not exercised by our decoder; no golden data, WFM tests on both servers
produced type 0x04 only):
- Header 12 bytes: `SYNC`, then four signed 16-bit LE values: left step index, left predictor, right
  step index, right predictor.
- Data: alternating byte pairs `[L byte][R byte]`; each byte holds two consecutive samples of its
  channel, low nibble first. Two independent codec states.
- A block holds 1001 byte-pairs (2002 bytes, 2002 samples per channel), so blocks are 2014 bytes.
- Same receiver rules as §3.3 with these sizes; a pair can straddle messages and MUST be handled.

## 6. Version differences
- Types 1–4, the 1009-byte mono block and the FFT row format are identical in OpenWebRX v1.3.0-dev
  and OpenWebRX+ v1.2.131 (both captured; same encoder library).
- OpenWebRX+ adds type 0x06 (stereo); OpenWebRX does not send it.
- Uncompressed mode is configurable on both; then no markers appear.

## 7. Worked examples (real capture `owrx-1.3.0-dev-justjakob`, message 00001.bin)

Message bytes: `02 | 53 59 4E 43 00 00 00 00 F7 FF DF 98 8A 91 42 51 …`
- `02` = type 2 audio. Marker at payload offset 0; step index 0, predictor 0.
- Data byte `F7`: codes 7 then F. Byte `FF`: F, F. Byte `DF`: F, D. Byte `98`: 8, 9.
- Compatibility-profile output (golden): `0, -30, -93, -229, -522, -985, -1046, -1214, -1469, -1515 …`
- Textbook-profile output: `11, -19, -82, -218, -511, -974, -1035, -1203 …` (constant +11 until the next
  header at stream byte 1009, after which both agree).
  Check of the first codes (compatibility): code 7 with step 0 → 0, index → 8; code F with step 16
  → −(2+4+8+16) = −30, index → 16; code F with step 34 → −63 → −93.

FFT, message 00000.bin: `01 | FF FF FF FF 0A 08 08 08 08 88 00 …` (2053-byte payload). Bytes 1–5 are
the pad. Golden first bins: −74.63, −71.51, −74.35, −71.77, −74.11, −71.98 dB.

## 8. Golden captures (for bit-identity testing)

Folder: `tools/owrx-golden/ (trimmed to ~40 KB per session)`
- `index.json` — list of captures: URL, server version string, extra demod params, message counts,
  total decoded samples, FFT rows/bins.
- One sub-folder per capture: `owrx-1.3.0-dev-justjakob` (NFM, types 1+2, 25 s),
  `owrx-1.3.0-dev-justjakob-wfm` (types 1+4, 20 s), `owrxplus-1.2.131-ed3ybk` (NFM, types 1+2, 25 s),
  `owrxplus-1.2.131-ed3ybk-wfm` (types 1+4, 20 s).
- In each: `NNNNN.bin` = one WebSocket binary message exactly as received (byte 0 = type, frame
  boundaries preserved), numbered in arrival order; `index.json` = `messages[]` with seq, file,
  arrival ms, type, length; `text.json` = text messages (handshake, `config` incl. compression keys).
- `expected/` — output of the current decoder run as a black box:
  - `audio-type2.s16le` / `audio-type4.s16le`: int16 LE, one continuous decoder per type, every
    message of that type fed in seq order, outputs concatenated.
  - `fft-type1.f32le`: float32 LE dB, a fresh decode per type-1 message, 10 pad samples dropped,
    rows concatenated.
  - `manifest.json`: per-message input bytes and output sample count (audio) / bins (FFT), so a
    rewrite can be checked message by message, not only in total.
- A conforming rewrite in the compatibility profile MUST reproduce every file in `expected/` exactly,
  including per-message output counts.

## HD stereo, message type 6 (added 2026-12-20)

Seen on OpenWebRX+ 1.2.134 (1.2.131 still sent broadcast FM as type 4). Read from what the server's own page does with it; no
golden capture yet. Rate = `hd_output_rate`; sent in place of type 4 for broadcast FM; there is nothing to ask for.

- compressed: `SYNC` · left step index, left predictor, right step index, right predictor (int16 LE) · 1001 byte pairs, the
  left side's byte then the right's, two codes per byte, low nibble first. The compatibility step rule applies to each side.
- uncompressed: 16-bit little-endian samples, L R interleaved.
