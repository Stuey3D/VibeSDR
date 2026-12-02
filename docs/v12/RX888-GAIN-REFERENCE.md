# RX888 front-end gain and over-range: a reference (2026-12-02)

A clean-room, facts-only comparison. It covers how ka9q-radio's `radiod` and UberSDR set the RX888's front-end
gain and handle A/D over-range, set beside VibeSDR's own loop. It holds numbers, behaviours and design ideas in
our own words. **No code, identifiers or control flow from the GPL sources**: anyone implementing from this
reads this page, not those sources (see memory `feedback_clean_room_and_similarity_check`).

**UberSDR is RX888-only.** Every UberSDR runs an RX888, so its handling is the most directly comparable reference
for ours, and it is weighted that way below.

Sources read (all public):

| What | Where | Revision |
|---|---|---|
| ka9q-radio upstream (RX888 driver, docs, `control` display) | https://github.com/ka9q/ka9q-radio | `095ab864c4c7` (2026-11-17) |
| The upstream revision UberSDR's radiod image is built from | same repo | `486fca3641fd` (2026-10-17), recorded in ubersdr-radiod's upstream-ref file |
| UberSDR's radiod container (config + patches) | https://github.com/madpsy/ubersdr-radiod | `769887351be1` (2026-10-26), image 0.10.0 |
| UberSDR server + admin page | https://github.com/madpsy/ka9q_ubersdr | `8134b1fa5d98` (2026-11-27) |
| MadPsy's older ka9q-radio fork | https://github.com/madpsy/ka9q-radio | `77d0fbab81a1` (2026-07-21): same front-end loop as upstream |
| ka9q-radio RX888 doc page | https://github.com/ka9q/ka9q-radio/blob/main/docs/SDR/rx888.md | as above |
| wsprdaemon's copy of that guidance | https://wsprdaemon.readthedocs.io/en/3.3.1/configuration/radiod%40.conf/hardware.html | — |
| VibeSDR | `android/app/src/main/cpp/vibe_rx888_caps.h`, `vibe_rx888_dsp.h`, `rx888_source.cpp` | `b101-local3` @ `4c3486b74` |

---

## 1. ka9q-radio `radiod`: the RX888 driver (upstream)

| Aspect | Behaviour (our words) | Evidence |
|---|---|---|
| Gain hardware used by the loop | **The VGA (AD8370) only.** The automatic loop never moves the step attenuator, which stays at its configured value (default 0 dB, 0–31.5 dB in 0.5 dB steps). The VGA's low- and high-gain modes are picked from the sign of the requested gain (below 0 dB = low mode). | `src/rx888.c` @ 095ab864 (attenuator and gain setters, the gain-to-code mapping) |
| What the loop measures | **Mean power (RMS) of the raw A/D words**, DC removed, computed per USB transfer and exponentially smoothed with a **100 ms time constant**. It is converted to dBFS. | `src/rx888.c` @ 095ab864 (USB callback, smoothing constants) |
| Over-range detection | A sample counts as over-range when its magnitude is **above 32766** (so within about 1 code of either rail). The driver keeps a **cumulative count** and a **samples-since-last-over-range** counter, both sent in status. | same file (convert routines, callback) |
| Does over-range drive the gain? | **No.** The over-range count is reported but plays no part in the gain decision. Only the smoothed RMS does. | same file (the front-end loop reads power only) |
| Loop interval | **Once per second.** | same file (loop interval constant) |
| Thresholds / hysteresis | It acts only when the RMS is **above −15 dBFS or below −26 dBFS**: an 11 dB dead band. Both edges can be changed in the config. | same file (two limit constants, config overrides) |
| Step size | **One jump to the middle of the band.** When outside the dead band, it changes gain by the whole error to land on the midpoint (**−20.5 dBFS** with the defaults). There is no fixed step. It does nothing if the VGA code would not change. | same file |
| Attack / decay | Symmetric: the same 1 s cadence and the same "jump to midpoint" rule both up and down. In practice attack is the 100 ms smoothing plus up to 1 s of loop latency. After a change it rescales its smoothed power to the predicted new level, so the next second does not see stale power and overshoot. | same file |
| Target level / headroom | Midpoint −20.5 dBFS RMS. The older doc advice was to set gain by hand for **−20 to −25 dBFS RMS**, and the author uses **+10 dB** of gain. Peak headroom is left to the signal's crest factor. | `docs/SDR/rx888.md`; wsprdaemon copy |
| Min / max gain | Upper cap **34 dB** in the loop. The VGA code is clamped to its own range; there is no separate lower floor in the loop. The config comment UberSDR carries gives the VGA ranges as **−25 to +17 dB (low mode)** and **−8 to +34 dB (high mode)**. | `src/rx888.c`; ka9q_ubersdr `radiod-rx888.conf` |
| Starting point | VGA **10 dB**, attenuator **0 dB**. | `src/rx888.c` |
| Automatic by default? | **Yes.** The loop is on unless the config gives a fixed gain or attenuation. **Setting either one (in the config or by a live command) turns the loop off.** | same file |
| Dither / randomiser | **Both off by default.** The doc says dither is not needed because antenna noise far exceeds the 16-bit quantisation floor. The randomiser's benefit is "not measured". When it is on, the driver undoes it on the host. | `docs/SDR/rx888.md` |
| Over-range blanking | Optional ad-hoc impulse blanker, **off by default**. After an over-range it zeroes the next N input samples (in 16-sample units). It was added for one user. | `src/rx888.c` @ 095ab864 / 486fca36 |
| Level calibration | A gain calibration of **+1.4 dBm gives 0 dBFS** at 0 dB gain and 0 dB attenuation (measured on several units by WA2ZKD). This lets the status turn power into input dBm. | `src/rx888.c` |
| What the operator sees | The `control` program shows the **total over-range count** and **time since the last over-range**. With verbose logging, radiod logs each **new input-power high-water mark** and **each gain change**. The high-water mark is reset when the loop changes gain. | `src/control.c`, `src/rx888.c` |
| Documented rationale | The doc page still says "no front-end AGC in hardware or software (yet), set gain with care". **That is stale**: the code has had the loop on by default since before both revisions read here (exact date unknown, see section 5). | `docs/SDR/rx888.md` vs `src/rx888.c` |
| Community rule of thumb | Over-ranges should stay at or below **about 0.1 % of all samples** (Rob Robinett, ka9q-radio list, June 2024). **Unverified:** this came from a search summary and I did not open the thread to confirm the wording or the exact thread. | https://groups.google.com/g/ka9q-radio (thread not pinned) |

## 2. UberSDR (RX888-only: the closest comparison)

UberSDR does not run a gain loop of its own. It runs **upstream ka9q-radio radiod** in a container and reads
radiod's status. Its RX888 behaviour therefore *is* section 1's loop, with these settings and this display:

| Aspect | Behaviour | Evidence |
|---|---|---|
| Gain mode actually shipped | In the container config, **the gain and attenuator lines are commented out**, so radiod's **automatic loop is ON** with its defaults (−15/−26 dBFS RMS, 1 s, VGA-only, 34 dB cap, start 10 dB, attenuator 0). Sample rate is **64.8 MHz**. Dither and randomiser are not set, so both are **off**. | ubersdr-radiod `config/radiod@ubersdr.conf` @ 769887351be1 (history from 930022d, 2026-08-21) |
| Legacy config | The older top-level RX888 config in the server repo still sets **gain 10, attenuator 0**. That turns the loop **off** (fixed gain). **Uncertain:** whether any current install still uses that file; the Docker image uses the container config above. | ka9q_ubersdr `radiod-rx888.conf` @ 7cb75b8 (2026-11-06) |
| What is measured | radiod's status: **RF gain, attenuation, front-end loop on/off, IF power (dBFS), cumulative over-range count, samples since the last over-range**, and the input sample rate. | ka9q_ubersdr `radiod_status.go` |
| Over-range rate | **Count delta ÷ time delta, sampled every 1 s**, giving over-ranges per second. | ka9q_ubersdr `frontend_history.go` |
| History kept | **1 s samples, last 60.** Each minute they are averaged into a **minute record** (mean gain, mean IF power, mean over-range rate, last cumulative count), **last 60 kept (1 h)**. Each hour gives an **hourly record**, **last 24 kept (24 h)**. All in memory. | same file |
| The graph (the one Stuart remembers) | Admin "SDR Frontend Status" uses Chart.js with **two y-axes: RF gain and IF power as lines, over-range rate (/s) as bars**. There is one chart for the last hour (per minute) and one for the last 24 h (per hour). | ka9q_ubersdr `static/admin.html` |
| Readouts | **"A/D Overranges" shown as *seconds' worth*: total count ÷ input sample rate** (for example 64.8 M over-ranges = 1.0 s), with the raw total underneath. **"Stable for"** = time since the last over-range (from samples-since-over ÷ rate). Input level in **dBm = IF power − (gain − attenuation + calibration)**. The same figures go to the Telegram bot and the public instance report. | ka9q_ubersdr `admin.go`, `telegram_bot_sdr.go`, `instance_reporter.go` |
| Health policy | **Over-ranges are informational only.** They never affect the health status and are always drawn in the neutral colour. | `admin.go` (comment and logic), `admin.html` |
| Documented rationale (admin note) | Over-ranges are **expected** while the automatic gain runs. The loop's hysteresis lets some through before it adjusts. **What matters is that they stay under control, not that they are zero.** | `static/admin.html` |
| Operator control | No gain UI of its own was found in the server. Gain is whatever radiod is configured for (or set with radiod's own control tools). **Uncertain:** I did not search every admin panel for a live gain command. | grep of ka9q_ubersdr Go sources |

## 3. VibeSDR (ours, `b101-local3` @ `4c3486b74`)

| Aspect | Behaviour | Where |
|---|---|---|
| Gain hardware | **One 0–34 dB ladder in 1 dB steps (nominal datasheet dB, not calibrated).** At +17 dB and above, only the VGA moves (high mode) and the attenuator sits at 0. Below +17 dB, the VGA holds at +17 dB and the 0.5 dB attenuator takes the rest, because the VGA's codes are coarser than 1 dB down there. | `vibe_rx888_caps.h` (gain ladder) |
| What is measured | Per window of **~100 ms of A/D samples** (sample rate × 0.1): the **count of samples within 8 codes of a rail** (above 32760 or below −32761), the **sample count**, and the **peak \|x\|** in dBFS. Measured after de-randomising, with SIMD (SSE2/AVX2/NEON). **No RMS.** | `vibe_rx888_dsp.h`, `rx888_source.cpp` |
| Over-range threshold | **One clipped sample in a window is enough to act.** | `Agc` in `vibe_rx888_caps.h` |
| Attack | On any clip: **down 3 dB at once**, or **6 dB** when clipped samples exceed **1 in 100 000 (1e-5)** of the window. Then **no climbing for 10 s**. Also, a peak **above −2 dBFS** without a clip gives **down 1 dB**. | same |
| Decay (climb) | **Up 1 dB** only after **3 s** of windows whose highest peak stayed at or below **−10 dBFS** (target −6, minus 3 dB margin, minus the 1 dB step). | same |
| Target / headroom | Peaks may sit at **−6 dBFS**. A climb must leave them at least 3 dB under that. | same |
| Start | AUTO starts at about **+11 dB** (VGA at +17 dB, 6 dB of attenuation) and climbs. | same |
| Automatic by default? | **Yes.** A negative gain request means AUTO; any fixed gain turns AUTO off. | `rx888_source.cpp` |
| Dither / randomiser | **Randomiser on** (undone on the host), **dither off** (owner/test toggle). | `vibe_rx888_caps.h` |
| What is shown | hwinfo/Setup: cumulative **clips**, last window's **peak dBFS**, **attenuator and VGA dB**, AUTO on/off, USB and converter drops. No history graph found in this revision. | `capsJson` in `vibe_rx888_caps.h` |
| Rationale (own comment) | The radio has no AGC of its own, and a clipped 16-bit ADC throws spurs across the **whole band, every listener's**, so the loop backs off fast and climbs slowly on purpose. | same |

(A separate `b101-ovl-debounce` branch exists. It was not read, so this table describes `b101-local3` only.)

---

## 4. Differences from VibeSDR

1. **What we steer on.** ka9q and UberSDR steer on **RMS (−20.5 dBFS midpoint, 11 dB dead band)** and only *count*
   over-ranges. We steer on **peak and clip count**, with no RMS. On a busy HF band, an RMS near −20 dBFS leaves
   the rare crest to hit the rail, and they accept that. Our peak target means our RMS sits lower. My estimate is
   roughly 10–15 dB lower on a busy band, assuming a typical 15–18 dB HF crest factor. **This is not measured;
   measure it with the hwinfo figures before relying on it.**
2. **Tolerance for over-range.** Theirs: **unlimited between 1 s decisions**, and over-ranges alone never move the
   gain. UberSDR calls them expected and informational. Ours: **one sample in 100 ms means −3 dB**. At 64.8 MS/s,
   one clip per 100 ms is about **1.5 × 10⁻⁷ of samples**. That is nearly four orders of magnitude below the
   unverified "≤ 0.1 %" rule of thumb. So our loop backs off for events the others ignore.
3. **Step shape.** Theirs: **one jump to target, symmetric, once a second**, plus a rescaled power estimate so it
   does not overshoot. Ours: **asymmetric**, 3/6 dB fast down (every 100 ms), 1 dB per 3 s up, 10 s hold after a
   clip.
4. **Attenuator.** Theirs: the loop is **VGA-only**, and the attenuator is a fixed operator setting. Ours: one ladder
   that **uses the attenuator below +17 dB**, so the loop can go about 17 dB lower before it runs out of range.
5. **Over-range test.** Theirs: |x| above 32766. Ours: within 8 codes of a rail. This is a small difference; ours
   is slightly more eager.
6. **Randomiser.** Theirs is off by default; ours is on. Neither side has measured a benefit (their doc says so).
7. **What the operator sees.** UberSDR has the **gain + IF power + over-range-rate graph at 1 h and 24 h**,
   **"over-range seconds"**, **"stable for"** and **input dBm**. We show cumulative clips and the current peak only.
8. **Blanking.** ka9q has an optional (off by default) zero-the-next-N-samples blanker after an over-range. We have
   none.

## 5. Design ideas (ours, for discussion; no decision implied)

- **Rate budget, not a single sample.** Act on **over-ranges per second** against a budget, for example
  "more than N per second, or more than X × 10⁻⁶ of samples, over the last second or two". A lone impulse
  (lightning, a nearby switch) should not cost the whole band 3 dB for 10 s. Keep the fast path for *sustained*
  clipping, which is what really spreads spurs.
- **Add RMS as a second sensor.** Climb on RMS (it is steadier than a windowed peak on a busy band) and back off
  on the over-range rate. This also lets us report a level comparable to theirs (dBFS RMS), and **input dBm**
  using a calibration figure.
- **Converge in one move.** When the band changes a lot (antenna switch, sunrise), jump by the measured error
  rather than 1 dB per 3 s. From +11 dB to the right level could otherwise take a minute.
- **Graph like UberSDR's, because the operator trusts what they can see.** Gain and level as lines, over-range
  rate as bars, at 1 s / 1 min / 1 h tiers kept in small fixed rings. That is about 60 + 60 + 24 records: bounded
  and potato-safe. Add an **"over-range seconds"** and **"stable for"** readout. Show it only for the RX888
  (AGENTS.md: a control or readout built for one radio appears only on that radio).
- **Say clearly that a few over-ranges are normal** in the Setup copy, as UberSDR does. Otherwise owners chase
  zero and set the gain too low.
- **An optional post-clip blank** (a few µs zeroed after an over-range) is cheap in the SIMD convert. Decide it on
  measurement, off by default, and RX888-only.
- **Record the randomiser choice** with a quick A/B spur measurement on Stuart's own unit. Nobody has published
  one.

## 6. Uncertain or not verified

- The 0.1 % rule of thumb: from a search summary of a ka9q-radio list post; the thread was not opened.
- When upstream turned the RX888 front-end loop on by default: before 2026-07-21 (MadPsy's fork already has it).
  The exact commit was not found because the clones were shallow.
- Whether any live UberSDR still runs the legacy fixed-gain-10 config.
- The RMS-vs-peak level gap in difference 1 is an estimate, not a measurement.
