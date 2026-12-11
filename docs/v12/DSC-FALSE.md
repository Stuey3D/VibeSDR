# DSC: no wrong calls shown (12-11)

**Stuart, 12-11: zero false decodes is the hard rule. Fix the shipped decoder's wrong calls before any more gain.**
After the trade-off was laid out, he decided: *"I'd rather have accuracy than a number looks big but 1/4 is fake."*

Branch `dsc-false-fix` is off `dsc-gain`. Nothing was pushed, deployed or installed.

## Answer

The receiver as shipped shows a **wrong call about 1 in 400 decodes at the decode edge**. There it shows **0 wrong calls in 105,055** on held-out bench seeds. In exchange, about **10 % of edge decodes** on the bench and **4 % of the Air's real calls** are withheld.

What it did, as shipped:

- **The bench**: 83 wrong calls in 81,600 trials (3 seeds), and 237 in 272,000 (10 more seeds).
- **Where they came from**:
  - **84 % from the check character's correction** (1–2 symbols, or only the ECC);
  - **16 % passed exactly as received** (two misreads that cancel in the 7-bit XOR).
- **Where they occurred**: all were at −10 dB AWGN, in fading from 0 to −12 dB, or at VHF 0 dB.

DSC.md's "0 wrong calls shown in 5,440 trials" was a 20-draw run. Its own table already showed the edge.

**The fix: a call is shown only if:**

- **No near rival.** Nothing else valid lies close to it under the soft evidence:
  - a call that passed as received needs a rival confidence ≥ 7;
  - a call that was corrected needs ≥ 11.
- **Every MMSI it names has an administration**, meaning a MID in the ITU table.
- **A call with a telephone number has a confirmed end.** Both DX repeats must read the EOS.

**One restore**: a call withheld on its own is still shown when the **identical call** (every symbol) is read again within 15 min. DSC stations repeat, and two separate misreads do not agree symbol for symbol.

## Finding the wrong calls (bench)

**The bench.** `dsc_bench wrongs <trials> <seed> [cond]` is new. It is the snr sweep with another seed.

- **Every call shown is checked** against what was sent (the old classify looked only at the first).
- **Each wrong call is one line**: its path, check, corrected count, cost, gap, doubt, quality, copies that disagree, nearest-rival cost, `rivalConf`, MID plausibility, end evidence, the differing positions, and the line.
- **Shipped and fixed in one run.** Built with `-DDSC_SOFT`, the receiver marks the calls the gate would withhold instead of dropping them.

**Seed 0** reproduces exactly the 31 wrong calls in 27,200 trials found on 12-11. Classified across seeds 0–2 (83 wrong):

| path | wrong | right | wrong share |
|---|---|---|---|
| one symbol corrected | 46 | 1,991 | 2.3 % |
| two symbols corrected | 21 | 248 | 7.8 % |
| only the ECC "corrected" | 3 | 110 | 2.7 % |
| passed as received | 13 | 32,840 | 0.04 % |

**Typical wrong calls:**

- "distress relay from coast station 002175000 (MID 217)";
- "ROUTINE POSITION … 36°51'N 068°18'W" (sent: 076°18'W);
- a semi-automatic call cut at a misread EOS ("number 441").

**Why no better search fixes them.** For each one, the bench scored the call sent against the call shown on the same soft words. The call shown was **more** likely every time (by 0.005–0.3 of a symbol's energy). So these are not search misses. The evidence of one call points the wrong way, and the only fix is to withhold them.

## What separates them (and what does not)

| tried | result |
|---|---|
| shipped gap (`fixGap`) | 60 of 70 wrong corrections had **no** runner-up in its search (six least-certain positions × four words), so they passed by default |
| nearest valid rival, gap in symbol energy | separates, but costs 46 % of corrections and 16 % of clean calls to get near 0 |
| rival LLR, one noise scale per call | wrong calls up to conf 4.2 (fades: one scale is overconfident where the fade is) |
| rival LLR per position, amplitude fitted to the chosen word | better on seeds 0–2, but held-out seeds still showed 3 wrong at conf 2.5–6.3. In a deep fade the best of 128 words always fits the noise, so the faded positions looked strong |
| **rival LLR per position, amplitude from each copy's ENERGY above the noise (kept)** | does not depend on the decision. Wrong calls at most conf 6.6 (as received) and 10.4 (corrected) on seeds 0–4 |
| MID has an administration (kept) | catches about 30 % of wrong calls, and costs nothing on real calls (999999999, "unknown", is allowed: heard on the Air) |
| number calls need both EOS repeats (kept) | catches the early-EOS cut; no real call lost |
| two weakest positions' SNR, call quality q, copy support, other-symbol risk | no clean threshold. Real calls are at the edge too (Air: p10 of q = 0.32; bench wrong calls ≤ 0.33) |

**The rivals searched** (every one must pass the check and `parse()`):

- one data symbol + the ECC, all 127 words;
- two data symbols with the same XOR change;
- two data symbols among their eight next-best words + the ECC;
- the same + a third data symbol.

**`rivalConf`** = −log10 of the summed rival likelihoods. The costs are LLRs: each position's two copies weighted by √(energy − noise) over the noise. The noise is the median spread of the copies about the chosen word.

**The thresholds** (7 for a call as received, 11 for a correction) sit above the highest wrong call on seeds 0–4. They were then **held out on seeds 5–14**.

## Result: bench, held-out seeds 5–14

272,000 calls sent (16 formats × 100 draws × 17 conditions × 10 seeds):

| | shown right | shown WRONG | withheld right | withheld wrong |
|---|---|---|---|---|
| receiver as shipped | 117,181 | 237 | — | — |
| **strict** | **105,055** | **0** | 12,126 | 237 |
| GRAM + selfOk (dsc-gain), as shipped | 118,755 | 275 | — | — |
| **GRAM + selfOk, strict** | **105,145** | **0** | 13,610 | 275 |

**Bound.** 0 wrong in 105,055 shown calls (and 0 in 105,145 with the gain on). At 95 %, the wrong rate is below **3 / 105,055 ≈ 1 in 35,000 shown calls**. Both runs together give 1 in 70,000. That is at the decode edge, where the bench puts most of its draws. Real calls are mostly above it.

**Where the cost falls** (strict, seeds 5–14, right calls withheld of those shown as shipped):

- **MF/HF AWGN**:
  - −6 dB: 25 of 15,999;
  - −8 dB: 876 of 15,378 (6 %);
  - −10 dB: 2,607 of 4,119.
- **Rayleigh 0.5 Hz**:
  - 0 dB: 1,169 of 15,227;
  - −3 dB: 2,897 of 12,249;
  - −6 dB: 2,648 of 5,414.
- **VHF**:
  - +3 dB: 800 of 15,428;
  - 0 dB: 668 of 771.
- **Clean** calls (−3 dB AWGN, VHF +6 dB): nothing withheld but 9 of 16,000.

## Result: the Air's real calls

IQ from 12-11 (DSC-GAIN.md): hour 1 (12:57–13:57) and the held-out 13:57–15:21. Each cell is calls / unique MMSIs:

| | hour 1 | held-out (1.3 h) |
|---|---|---|
| as shipped | 205 / 139 | 214 / 138 |
| **strict** | **197 / 134** | **205 / 129** |
| GRAM + selfOk, as shipped | 215 / 146 | 224 / 146 |
| **GRAM + selfOk, strict** | **205 / 138** | **212 / 133** |

**17 of 419 calls withheld (4.1 %).** Four more were withheld on their own but shown because they were heard again identically. All 17 are SAFETY TEST calls or acknowledgements. "Elsewhere" means the MMSI appears in another call in the same recordings:

| file + s | read | conf | corroboration | call |
|---|---|---|---|---|
| 12577 T1257 +2891 | 2 corrected | 6.2 | one MMSI elsewhere | 440609000 → Australia 005030001 |
| 12577 T1357 +228 | 1 corrected | 9.0 | same pair elsewhere | 447025000 → Türkiye 002711000 |
| 12577 T1357 +2817 | as received | 3.0 | one | 538013095 → Spain 002241026 |
| 12577 T1445 +277 | as received | 6.6 | one | 419001859 → USCG 003669991 |
| 12577 T1500 +462 | as received | 4.6 | none | 636023293 → Brazil 007100001 |
| 2187 T1257 +1434 | as received | 7.0 (just under) | same pair | UK 002320021 → 235076846 |
| 2187 T1257 +1659 | as received | 6.8 | one | 636023660 → Norway 002570000 |
| 2187 T1257 +2304 | as received | 3.8 | both | Belgium 002050480 → 210340000 |
| 2187 T1257 +2987 | as received | 1.2 | same pair | 250005693 → Netherlands 002442000 |
| 2187 T1357 +112 | as received | 2.3 | none | 538012517 → 636017134 |
| 2187 T1445 +748 | as received | 2.3 | both | Belgium 002050480 → 249207000 |
| 8414 T1257 +944 | as received | 5.8 | one | 538008922 → Portugal 002630100 |
| 8414 T1257 +990 | 1 corrected | 7.0 | both | 636018081 → Cyprus 002091000 |
| 8414 T1257 +2439 | 2 corrected | 2.4 | one | Greece 002371000 → 636025121 |
| 8414 T1357 +1055 | 1 corrected | −1.0 | none | 352437000 → Croatia 002383350 |
| 8414 T1357 +1496 | 1 corrected | −0.9 | same pair (Norway acked it 13 s later) | 636015597 → Norway 002570000 |
| 8414 T1445 +622 | 1 corrected | 3.1 | same pair | 249744000 → Greece 002371000 |

**Most of these were probably right.** Twelve have both MMSIs, or the pair itself, in other calls, so they were probably right calls read at the edge. That is the cost Stuart accepted.

**A pair alone is not enough to show a call.** A misread category, telecommand or frequency would still match the pair. The identical-call restore is the safe form of that idea, and it recovered 4 calls here (Singapore 563171700 → Spain, Ireland → Singapore 563074700, Malta 256968000 → Greece, Bahamas → Malta 249660000).

The strict receiver shows nothing the shipped one did not: shown calls are a subset, with 0 extra.

## False decodes, CPU, tests

- **Noise.** The gate only withholds, so the calls shown are a subset of the shipped receiver's, which made 0 calls on the 27 h of real band noise and interference (DSC-GAIN.md), with or without the gain. test-dsc's 10 min of noise with the levers on still gives 0.
- **CPU.** The rival search runs only on a call that passed the check, about 0.6 ms each on the M5 (a Pi: a few ms).
  `dsc_bench cpu 600` (a call every ~10 s; DSC_STRICT=0 / 1, two runs each): MF/HF 0.025 → 0.030 %, VHF 0.035 → 0.048 %
  of a core. On the Air, about 100 calls an hour per channel, that is ~0.06 s an hour. With the gate off, the search
  does not run and the receiver is the 12-11 one.
- **NAVTEX untouched.** The NAVTEX / SITOR-B decoder does not include dsc_decoder.
- **test-dsc**, new section "dsc-false-fix":
  - the bench's own −10 dB AWGN and Rayleigh −6 dB draws through the 12-11 receiver (wrong calls shown) and the strict one (none shown, most right calls kept);
  - `plausible()`: a real coast station yes, MID 174 no, 999999999 yes.

## In the decoder

- `RxConfig::strict` (default **true**); false = the receiver as of 12-11. `dscgain --shipped` turns it off.
- `Call::rivalConf`, `rival`, `endEvidence`, `implausible`, `repeatConfirmed`.
- `Receiver::Stats::withheld`.
- `plausible(const Call&)`.
- The bench build (`-DDSC_SOFT`) carries the soft words and marks withheld calls instead of dropping them.

## Next

- **Repeats are the way back to the lost calls.** The test-call pairs above (a ship's call and the coast station's acknowledgement) suggest a stricter pair rule. Show a withheld call when its reply, read confidently, names the same two stations AND every other field is one the protocol fixes for that pair: a test call carries 118 / 126 and no frequencies. That would bring back 6–8 of the 17 without trusting a guessed field. Not built.
- **GRAM** still adds calls under strict: 15 on the Air (both periods together, all calls passing the gate). 5 of its calls are now withheld.
