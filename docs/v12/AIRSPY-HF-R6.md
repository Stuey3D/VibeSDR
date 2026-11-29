# Airspy HF+ firmware R6.0.0: what VibeServer does, and how to check it on a radio

Written 2026-11-29 for b100. Branch `b100-hfr6`.

**Confirmed on hardware so far** (the owner's HF+ Discovery, flashed R5.0.1-CD → R6.0.0-CD on the evening of 2026-11-29, read
through libairspyhf):

- The version string is exactly `R6.0.0-CD`. It was `R5.0.1-CD`.
- The rate lists, in the radio's order:
  - R6: 1475000, 1024000, 768000, 650000, 512000, 256000, 192000
  - R5: 912000, 768000, 650000, 456000, 384000, 228000, 192000
- R6 drops 912, 456, 384 and 228. `vibeserver/test-airspyhf-fw.cpp` and `test-airspyhf-restart.cpp` use these exact lists.
- Calibration reads 0 ppb on both firmwares, so the flash does not touch it.

**Not yet run on hardware:** VibeServer itself with this branch on R6, which covers the span, the edges, the tuning, the CPU
and Meteor. The checks below are how that gets done.

## What changed in the firmware (Airspy's changelog, R6.0.0, 2026-11-28)

- "New sample rates with 80% alias-free pass band: 1475, 1024, 768, 650, 512, 256 and 192 ksps." The list has **no 912 ksps**,
  which was the old firmware's top rate and the only rate VibeServer has run an HF+ at since August.
- Gap-free streaming on same-band retunes and drags. A cleaner resampler and DDC, and a flat noise floor.
- "The samples go to USB by optimized DMA since the processing moved to the DSP."
- AGC: "better gain curves, stability improvements, no clicks at the synthesizer switches".
- "The HF+ Dual Port (BB tuner) gets the same features, but some old BB dies may not be smooth at the highest sample rate."
- Airspy ship the update as `airspyhf_flash.exe`. The owner flashed his radio from macOS. VibeServer does no flashing.

The firmware images carry `R6.0.0-CD` (HF+ Discovery, STA709 CD tuner) and `R6.0.0-BB` (Dual Port and early Discoveries).
The radio should report the same string.

## What VibeServer does (`vibe_airspyhf_fw.h`)

At every open it reads the radio's version string (`airspyhf_version_string_read`) and parses the `R<major>.<minor>.<patch>`
part. The `-CD` / `-BB` suffix is kept as the tuner die.

| | Older firmware, or a version it cannot read | R6.0.0 or later |
|---|---|---|
| Rate | the radio's top rate (912 kS/s), whatever the config says. **Unchanged.** | chosen. See below. |
| Crop (dead edges removed from the display) | the old table, unchanged to the hertz: 912 → 72 kHz per side, **768 kHz shown** | Airspy's 80 %: **10 % off each side at every rate** |
| Setup page Span list | one rate, no choice (as before) | Automatic, 1475, 1024, 768 |

Spans shown on R6:

| Rate | Cut per side | Shown | Front-end work against 912 |
|---|---|---|---|
| 1475 kS/s | 147.5 kHz | **1180 kHz** | +62 % |
| 1024 kS/s | 102.4 kHz | **819 kHz** (the old firmware showed 768) | +12 % |
| 768 kS/s | 76.8 kHz | **614 kHz** | −16 % |

**Automatic** is the default. The setup page saves it as `rate` 912000, which is what every existing HF+ config already
holds, so a radio flashed to R6 comes up on Automatic without any change to its config. Any saved rate outside the R6 offer
is read as Automatic. Automatic means:

- **1475 kS/s** when the saved benchmark projects the hottest DSP thread below 70 % of one core at 1475 (below 50 % on a
  single-core host). The projection takes the narrow-mode rows (NFM/AM/SSB, which run at the HF+'s own rate) and the WFM
  rate rows, scales each by 1475 k / its rate, and uses the worst one.
- **1024 kS/s** otherwise. That includes the case where no benchmark has been run, and **any `-BB` radio**, because of
  Airspy's warning about old BB dies. The owner can still pick 1475.

The rate is chosen once per open. A listener's rate request never re-rates an HF+, and a new choice in Setup takes effect
the next time the radio starts. 650, 512, 256 and 192 are not offered: nobody has measured them on R6, and the narrow rates
are where the old firmware had its unexplained 7.8 kHz error at 228.

## The tuning question (medium wave): what the library does

- libairspyhf decides Zero-IF or Low-IF **per rate, from a table the radio sends**: `AIRSPYHF_GET_SAMPLERATE_ARCHITECTURES`,
  read at open into `samplerate_architectures[]`, and indexed by rate in `airspyhf_set_samplerate`. Zero-IF turns on the
  library's 5 kHz IF shift and its IQ balancer. Low-IF turns both off. Nothing in the library is fixed per rate, so R6's
  rates use whatever R6 reports.
- **That read had a heap overflow.** It asked for 4 bytes per rate into a buffer of 1 byte per rate. Upstream fixed it on
  2026-11-24 (057f287, four days before R6). Our vendored copy now has the same fix, plus a **zeroed** buffer. A short reply
  used to leave garbage bytes, which read as Low-IF and turned off the IF shift. The version-string read is now zeroed and
  bounded too.
- **The 15 kHz MW error in August was not the rate.** Commit 7bdf9369e blamed 768 kHz. Eleven hours later 9882df1b3 found
  the real cause: the dongle's 15 kHz offset tuning was being applied to every radio, at every rate. The 7.8 kHz error at
  228 kS/s on old firmware is still unexplained, which is one reason that rate is not offered.
- So R6 needs the raster check below at **each** offered rate. That check is how the August error was found.

## Why the HF+ costs more CPU than an RTL at 2.4 MS/s: the library's host DSP

### Baseline (measured)

The owner's Samsung XCover, an Android VibeServer, running beta99 (that is, before this branch) on R6.0.0-CD. It opened at
**1475 kS/s**, with one listener plus VDL2:

| Thread | What it is | CPU |
|---|---|---|
| **`vibe-ahf-iq`** | libairspyhf's consumer thread: int16 → float, the host DSP below, then our `streamCb` | **53 % of one core** |
| **`vibe-ahf-usb`** | libusb's event thread: completes and resubmits the 16 bulk transfers | **20 % of one core** |

The core is a Cortex-A53 at 1.59 GHz. The whole server process used 173 % of 800 %. The display was still cropped to
768 kHz, because beta99 has the old rule. Both thread names are set by our hook (`airspyhf_set_thread_hook`, `vibe_thread.h`).

### What `vibe-ahf-iq` does per sample (vendored `libairspyhf/airspyhf.c` `convert_samples`, `iqbalancer.c`)

1. **int16 → float:** two multiplies per sample, always.
2. **Only when `enable_dsp` (we set it) and the rate is Zero-IF**, as the radio reports in its per-rate architecture table:
   the **IQ balancer** (`iq_balancer_process`):
   - DC removal: a one-pole average on I and Q, about 4 multiply-adds per sample.
   - A copy into a 12 288-sample working buffer.
   - The **phase/amplitude correction** on every sample, linearly interpolated across the buffer: about 10 flops per sample.
   - The **imbalance search**: every second working buffer (`BuffersToSkip` 1), `compute_corr` runs twice. Each run does
     `FFTIntegration` (4) windowed 4096-point FFTs, so **8 scalar radix-2 FFTs per 24 576 samples**, or about 16 butterflies
     per sample. At 1475 kS/s that is about 24 M butterflies a second, in plain C with no SIMD.
     - **Android gets the heavy settings.** `iqbalancer.h` chooses the light ones (`BuffersToSkip` 4, `FFTIntegration` 2,
       `FFTOverlap` 1, `CorrelationIntegration` 4) only `#if defined(__arm__)`, which is 32-bit ARM. Our override to the
       light settings (`airspyhf_source.cpp`) is for 64-bit ARM *Linux* only. So an arm64 phone like the XCover runs the
       desktop workload.
3. **Fine tuning:** whenever the tuned frequency is not on the 1 kHz LO grid (almost always), one complex rotator step and
   one complex multiply per sample, about 12 flops. This runs on Zero-IF and Low-IF rates alike.
4. On Zero-IF rates the **5 kHz IF shift** is folded into the LO and that rotation. It adds no extra work.

An RTL at 2.4 MS/s hands us 8-bit samples with none of this, which is why it costs less per sample.

### What the radio reports

At every open, on every HF+, the log now prints each rate's architecture as the firmware reports it:

`airspyhf: firmware "R6.0.0-CD" reports each rate's architecture: 1475k zero-IF, 1024k …`

**If R6 reports Low-IF**, the IQ balancer is already off for that rate, and the cost is items 1 and 3 only. **If it
reports Zero-IF**, the balancer runs, and the question is whether R6's own DSP has made it redundant. That is the A/B
below. **Send this line.**

### The developer switch (R6 only; the default stays ON)

`airspyhf_set_iq_correction` is our addition to the vendored library. It switches off **only** the IQ balancer.
`airspyhf_set_lib_dsp(0)` would also drop the IF shift and the fine tuning, and so mis-tune by up to 5.5 kHz. The switch
is refused on older firmware.

- **Desktop / Linux:** `VIBE_AHF_HOST_IQ=0` in the radio process's environment, read at every open. For example, a
  systemd `Environment=` line on the radio's unit, then restart it.
- **Any server, including the Android one:** sign in as the admin on the receiver page opened with **`#ahfhostiq=off`**
  (or `=on`) at the end of the URL. The page sends `{"type":"ahf_control","hostIq":0}` once admin is granted. It lasts
  until the radio process restarts (a reopen keeps it). The current state is in hwinfo's `radio.hostIq`, and the log says
  `host IQ correction OFF`.

### The A/B to run (the R6 default is decided from these numbers)

At 1475 kS/s, with the same listener load each time, run each test with the correction **ON**, then **OFF**:

1. **CPU:** `vibe-ahf-iq` and `vibe-ahf-usb` in `top -H`, averaged over a minute.
2. **Image rejection:** tune a strong steady carrier off the centre. For example, an MW or SW broadcaster about +200 kHz
   from the dial: put the dial 200 kHz below it so it sits at +200 kHz in the capture. Read its level and the level at the
   mirror frequency (centre − 200 kHz), both in dB on the waterfall or with `scripts/probe-mw-carrier.mjs` (`--freq` at
   the mirror). **Report carrier − mirror in dB.** Repeat at about ±400 kHz. Make sure the mirror slot is otherwise empty
   (check it with the carrier's side of the dial moved away).
3. **The MW 9 kHz raster check** (below) at 1475, with the correction on and off.

If OFF costs no image rejection worth having (the mirror stays under the noise, or within a few dB of ON) and the raster
check is unchanged, R6's default becomes OFF. Otherwise it stays ON, and the arm64-Android balancer settings get the light
treatment instead (a separate, measured change).

## Checks after flashing (the server's owner, not a listener)

1. **The log line at open.** `journalctl -u vibeserver | grep 'airspyhf: open ok'` (or the radio's own unit). Expect:
   `airspyhf: open ok — firmware "R6.0.0-CD" (R6+ rules), rate 1024000 Hz: R6 firmware: 1024 kS/s, …; crop 102400 Hz per
   side, 819200 Hz shown; zero-IF; radio lists [192000,256000,…]`
   **Send the whole line.** It shows the exact version string, the rates the radio lists (the owner's CD unit lists exactly
   1475000; a BB unit is not confirmed yet), and the Zero-IF / Low-IF architecture it reported for the rate in use.
2. **Setup → This radio's hardware.** The Span list should read Automatic / 1475 / 1024 / 768. The line under it shows the
   firmware, the rate, the reason and the span. On old firmware there is no list, only the one rate.
3. **The span on screen.** The waterfall should be about 1180 / 819 / 614 kHz wide. Look at both edges. Is there a dead
   strip still showing, or has the crop eaten real signal? If 10 % is wrong, it is one line in `edgeCutoffHz`. Screenshots
   of both edges help.
4. **The MW 9 kHz raster check, at each rate (1475, 1024, 768).** With nobody listening (it takes the dial):
   `node scripts/probe-airspy-alignment.mjs <host>:<port> 648000,1215000 9000`
   It reads the strongest MW carriers and reports their median offset from the 9 kHz raster. **Expect ±0.1 kHz or less, with
   most peaks agreeing.** A shared offset in kHz means a tuning error (send it). The same offset in ppm means calibration.
   Repeat on HF with a 5 kHz raster:
   `node scripts/probe-airspy-alignment.mjs <host>:<port> 6100000 5000`
   To change rate between runs, pick it in Setup, save, and restart the radio.
5. **CPU.** On the host, run `top -H -p $(pgrep -f vibeserver | head -1)` (or the admin page's threads) for one listener
   at each rate. Note the hottest thread (`vibe-dsp`, `vibe-ahf-iq`). On a Pi, say which model and whether it is 32- or
   64-bit.
6. **USB drops.** `/vibeserver.json` → `usbDropSamples` should stay at 0 over ten minutes at 1475, especially on a **BB** unit.
7. **Retunes.** Drag the waterfall within a band and type a far frequency in the same band. R6 promises no stream gap. The
   log should show no `stream restarted after a stall`.

## Meteor on R6 (137 MHz, inside the Discovery's 60–260 MHz window)

The owner is most interested in R6's AGC changes for Meteor-M LRPT. **Nothing in the satellite gain behaviour changes
until these results are in.** The HF+-on-R6 satellite default (hardware AGC on, or a fixed attenuation) will be set from
them, and **on R6 only**.

How it works today:

- **No satellite gain hold runs on an HF+.** The radio's own AGC and attenuator stay where the owner set them, and the pass
  summary says so (`gain: Airspy HF+: no satellite gain hold on this radio …`). Use the receiver page's HF+ **AGC** button
  (AUTO / MANUAL) and its attenuator slider. These are `airspyhf_set_hf_agc` / `airspyhf_set_hf_att`.
- **Doppler is followed digitally, inside the capture.** The radio's centre is not retuned for it. A locked listener's
  channel NCO, or the shared dial's shift, moves at 25 Hz with the phase continuous (`satApplyClient`, `satSharedShift_`),
  and the LRPT demodulator's own carrier loop tracks the rest. The dial stays on the nominal frequency. **So R6's gap-free
  retune does not affect Doppler.** It only matters if someone drags or retunes the radio during a pass.

Per pass, record both setups. Alternate them across passes of similar elevation:

- **A**: hardware AGC **ON** (AUTO).
- **B**: AGC **OFF** (MANUAL) at a fixed attenuation. Start at 0 dB. Note the figure.

Send, for each pass, the **`lrpt pass summary`** log line (`journalctl -u vibeserver | grep 'lrpt pass summary'`). It gives:
duration · peak SNR (and what a decode needs) · seconds at or above it · symbol rate · **carrier lock seconds, sync
seconds** · **frames (failed)** · **picture lines** · the verdict · the gain note. Also send the pass's **gaps** from the
gallery (the "lines of no signal" in the picture's gap list) and the pass record filed with the pictures. The constellation
health there shows sync, Viterbi and RS per block. Add the pass's max elevation and the aerial.

What decides the default: if A matches or beats B on sync seconds, failed frames and gap lines, with no gain-step dropouts
mid-pass (gaps that line up with AGC moves), AGC on becomes the R6 default for satellites. If B is clearly cleaner, the
fixed attenuation becomes the default. Old firmware keeps today's behaviour either way.

## What to send back (one message)

1. The `airspyhf: open ok` line, with the firmware string and the rate list.
2. Setup page screenshots: the Span list and the line under it.
3. Waterfall edge screenshots at the rate in use.
4. Raster probe output at 1475, 1024 and 768 (MW and HF).
5. Hottest-thread CPU at each rate, the host model and the OS bitness.
6. `usbDropSamples` after ten minutes at 1475, and whether the unit is CD or BB.
7. Meteor: the `lrpt pass summary` lines for the A and B passes, with elevation and attenuation.
8. The `reports each rate's architecture` log line, and the host-IQ A/B: CPU, carrier − mirror in dB, and the raster check,
   with the correction on and off.

## If something is wrong

- **Wrong span or edges.** Change `edgeCutoffHz`'s R6 line in `vibe_airspyhf_fw.h`. The old-firmware figures are guarded by
  `vibeserver/test-airspyhf-fw.cpp`.
- **Version not recognised** (the log says "unreadable"). The radio runs exactly as on old firmware, at its top rate (which
  on R6 is 1475) with the old crop. Send the raw string and the parser gets a case for it.
- **1475 not smooth.** Pick 1024 in Setup. If it is a whole class of unit, the auto rule gets a line.
