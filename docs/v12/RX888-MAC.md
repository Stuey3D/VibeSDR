# RX888 MkII on the Mac VibeServer + the USB link check (b101, 2026-12-05)

Branch `b101-rx888-all`. Stuart: *"VibeServer on all platforms gets RX888 support including the mac server."*
Driver background: `RX888.md`. Android plan (not built): `RX888-ANDROID.md`.

## ★★ b101-rate-step (2026-12-05) — ALL FOUR RATES ON USB 3, AND WARN OR STEP DOWN: THE OWNER's CHOICE

Branch `b101-rate-step`. Stuart's answers to the two open decisions below:
1. *"yes offer all rates for the rx888"* — 16.2 / 8.1 MS/s are also offered on USB 3 (and unknown speed), as CPU savers.
2. *"Make it a setting if a SDR drops samples at the set rate do you want it to drop to a lower rate automatically?"*,
   *"Make it an owner toggle"*, and *"so either warn users SDR is dropping samples with a breathing USB Icon in the health
   card … or automatically drop sample rate for stability"*.

### RESUME HERE (rate-step)

* **Built, unit-tested, NOT run against a radio** (none on this Mac). Checklist additions: items 22–27 at the bottom.
* **Rates.** USB 3 / unknown: **64.8 (default), 129.6, 16.2, 8.1** MS/s ADC, in that order (`rx888::linkPlan` appends
  `reducedAdcRates()` when the link is not limited). USB 2: only 16.2 / 8.1 (`limited`) — 64.8 / 129.6 are absent
  because USB 2 cannot carry them at all; the Setup card and the Mac window say so. A reduced rate CHOSEN on USB 3 gets
  the link-neutral words (`rx888::reducedRateNote`: span, alias, 8 / 4 MHz low-pass, "chosen to save CPU") in hwinfo
  `rateNote`, the log, the Mac window; the status line reads `ADC 16.2 MS/s, 0–8.1 MHz (CPU saver) · …`. Labels: "ADC
  16.2 MS/s (CPU saver; needs an 8 MHz low-pass filter)" (Setup + Mac). Quick setup is unchanged (the 0–32.4 preset on
  USB 3; the top reduced rate only when `linkLimited`). hwinfo `rates` now lists **every** offered rate (the shim wrote
  two at most).
* **The setting.** `RadioConfig.autoStepDown` (and `Config.autoStepDown`), **OFF by default**, per radio, live
  (`LocalSdrShim::setUsbAutoStepDown` from main.cpp at start + every save; `VsConfig.autoStepDown` for Mac Simple).
  Setup row on the **RX888 and USRP cards only** (`autoStepDownHtml`), exact wording:
  * label: **"If this radio drops samples at the set rate, drop to a lower rate automatically"**
  * hint: "Lost samples are gaps in the signal — clicks in the audio, streaks in the waterfall, failed decodes. A lower
    rate gives up span for a clean stream. Stepping down restarts the radio for a few seconds. Unticked (the default),
    VibeServer never restarts it: it warns instead — the USB icon in the health card lights (and breathes while it keeps
    losing samples) and this card says what it saw."
  * Mac Simple: the same label as a Toggle in the RX888 section (`@AppStorage rx888AutoStepDown`).
  * OWNER-ONLY: written by the Setup page and the Mac window; the shim never parses the key from any socket; not in the
    web client or the app; not in Android's settingsPatch (`NOT_ON_ANDROID`: "RX888/USRP have no Android driver").
* **When the judge fires** (`usblink::onDrops`, pure): **OFF** → `kAdvise`: never restart; the radio's hwinfo
  `stepNote` = `adviseNote` ("It is losing samples at X MS/s (why). A lower rate (Y MS/s) would cure it - choose one
  above, or tick '…drop to a lower rate automatically'.") with `dropping:true`; the Setup card says **Losing samples:**
  (never "Stepped down:"); rx888stat `dropping` → status line `LOSING SAMPLES ·` amber; the Mac window's orange words
  (polled once a second via `vs_rx888_note` + `LocalSdrShim::usbDropWarning`); logged. **ON** → `kStep` on ANY link (the
  link-bound requirement is gone once opted in: a lower rate cures a busy host too), the cap file + restart as before.
  At the lowest rate → `kNothingLower` either way (`stillDroppingNote`, link-aware now: USB 3 never blames USB 2).
* **The health pill's USB slot (the WARN half).** Existing glyph, no new indicator: `vibehealth::UsbWatch` over
  `g_usbReportedEvents`. Buffer drops (RX888) and UHD overflows (USRP) were already reported holes. The gap was the
  judge's under-delivery case (the FX3 FIFO overflowing — no buffer counted): `DropJudge.shortSamples` now marks every
  settled second that delivered < 95 % of the rate (fired or not), and the shim calls `noteUsbDrop(short, 1)` — one
  reported hole a second. Sustained = 60 a minute = **CRIT, the breathing icon**; a few = WARM/HIGH; the words
  ("lost samples once or twice / often / constantly") fit. ±2.5 % transfer wobble never counts (tested).
* **Now judged:** the RX888 on any link while it streams (was: USB 2 only); the USRP on any link (was: USB 2). The USRP's
  cap applies on the link speed it was made on (`usrpcaps::linkCapSpeed` / `linkCapApplies`, `usblink::readCapAnySpeed`
  — UHD tells the speed only at open; `usrpcaps::openSpeed` for the host's cap file). Not compiled here (no UHD).
* **A reduced rate saved on USB 2 and then moved to USB 3 now RUNS there** (it is offered), with the CPU-saver words
  ("Choose 64.8 MS/s for all of HF"). Before, it fell back to 64.8. One-line decision for Stuart if that is unwanted.
* **web/client is NOT changed, but `src/utils/rx888Status.ts` is shared by the web page** → **`build-web` is owed**
  (not run here). Setup page changes are in `vibe_setup_page.h` (compiled into the server, no build-web needed).
* **Tests:** test-rx888 **184/0** (was 157), test-usrp-caps **176/0** (was 167), test-setup-rx888-onboard **84/0** (was
  65), test_rx888_status **18/0** (was 14), check-setup-page ok (660 ids), check-remote-keys **695/0**,
  check-android-settings-parity **273/0**, check-usrp-options ok.

## ★ b101-usb3-rates (2026-12-05) — REDUCED RATES ON USB 2 (RX888 + USRP) AND THE RX888 IN MAC SIMPLE MODE

Branch `b101-usb3-rates`. Stuart: *"RX888 offer limited rates same for the B210 and other USB 3 WideBand SDR's"* and
*"RX888 could be used in Simple mode as this is the Mac equivalent of Android's local hardware mode"*. This **replaces**
the "USB 2 is refused" decision recorded further down (kept for the history).

### RESUME HERE (usb3-rates)

* **Built, unit-tested, NOT run against a radio** (none attached to this Mac). The on-air checklist additions are at the
  bottom ("USB 2 + Simple checklist").
* **What runs where now:**
  * RX888 on USB 3 / unknown speed: unchanged (64.8 default, 129.6 advanced).
  * RX888 on **USB 2**: a **reduced 16.2 MS/s** (0–8.1 MHz) by default, **8.1 MS/s** (0–4.05 MHz) when 16.2 lost samples.
    Said on the Setup tab, in the radio status line (web + app), in the log, and in the Mac Simple window.
  * RX888 on USB 1.1: refused with words (nothing fits ~1 MB/s).
  * USRP B2xx on USB 2: rates ≤ 8 MS/s (as before, now derived from the shared rule), said on its Setup card
    (`usbNote`), stepped down (8 → 5 MS/s) if it overflows at a link-bound rate.
  * **Mac Simple**: an RX888 is listed (last in the flat device list, after the USRP — no index moves) and served as a
    locked range of its span. The window replaces "Capture width" with an RX888 section: Span (the link's rates), Keep
    VibeAGC on (default on = the quick-setup preset's lock), and the link's words in orange.
* **Other USB 3 wideband radios:** none. Searched the drivers: RTL-SDR, Airspy HF+, Airspy R2/Mini, HackRF, SDRplay RSP
  are all USB 2 devices; Icom and SpyServer/rtl_tcp are not USB IQ. Only the RX888 and the USRP B2xx are USB 3.
* **Open decisions for Stuart — ANSWERED 12-05, see b101-rate-step above:** 16.2 / 8.1 are offered on USB 3 too; the
  step-down is the owner's setting (OFF = warn).

### The rate tables chosen, and why

| Link | RX888 ADC rates offered (default first) | span | bytes/s | share of the link |
|---|---|---|---|---|
| USB 3 (5/10/20 Gb/s), unknown | 64.8, 129.6, ★ rate-step: + 16.2, 8.1 (CPU savers) | 0–32.4 / 0–64.8 (/ 0–8.1 / 0–4.05) MHz | 130 / 259 MB/s | 37 % / 74 % of 350 MB/s |
| USB 2 (480 Mb/s) | **16.2**, 8.1 | 0–8.1 / 0–4.05 MHz | 32.4 / 16.2 MB/s | 93 % / 46 % of 35 MB/s |
| USB 1.1 | none — refused | | | |

* **Budget = 35 MB/s sustained bulk on USB 2** (`vibe_usb_link.h kHighSpeedBytesPerSec`): 53 MB/s is the theoretical
  bulk figure (UHD's b200 uses it), 35–40 MB/s is what real hosts sustain with other devices on the controller.
* **Why 16.2 and 8.1**: a quarter and an eighth of the default, so the clock is the same 648 MHz VCO (27 MHz × 24) ÷ 40
  / ÷ 80 — integer PLL and even-integer MultiSynth, the Si5351's lowest-jitter mode (tested: `si5351Plan`, ppm exact).
  The LTC2208 is specified from 1 MS/s. The firmware's STARTADC is asked for the frequency exactly as at 64.8.
* **The converter chain** (fs/4 + half-band ÷2) is rate-relative: complex 8.1 MS/s on 4.05 MHz (or 4.05 on 2.025), image
  rejection scaled (≥ 70 dB over 0.19–7.9 MHz at 16.2). Transfers stay 512 KB (whole 512-byte USB 2 packets): 16 / 32 ms
  each, 16 in flight = 259 / 518 ms queued.
* **The alias**: the MkII's input filter is built for ~60 MHz. At 16.2 MS/s everything 8.1–60 MHz folds back, mirrored.
  So the words always carry the span and "fit an 8 MHz low-pass filter" (4 MHz at 8.1 MS/s).
* **USRP**: sc16 = 4 bytes a sample → 8 MS/s = 32 MB/s fits, 10 does not; the old typed 8 MS/s top is now derived.
* **Which rate runs** (`usblink::pick`): the saved rate if the link offers it, else the highest offered below it (64.8
  saved on USB 2 → 16.2), else the link's default (a reduced rate saved on USB 2, then moved to USB 3 → 64.8). One saved
  setting works on both links.

### Never silently drop samples — the judge and the step-down

* `usblink::DropJudge`, fed once a second by the shim's watchdog for an RX888 / USRP **on USB 2 only**: fires when ≥ 3
  buffers are lost in a minute, or fewer than 98 % of the expected samples arrive over 10 s (an FX3 overflow loses data
  without any USB error), after 20 s of settling. A gap or a reopen restarts it.
* It steps down only a **link-bound** rate (> 50 % of the link): 16.2 → 8.1 on the RX888, 8 → 5 on the USRP. Below that
  a drop is the host's (CPU, a shared port) — the radio's hwinfo says so (`stillDroppingNote`), nothing restarts.
* The step: the host writes `rx888-rate-cap-<serial>` / `usrp-rate-cap-<serial>` beside the config (Mac Simple: in
  `~/Library/Application Support/VibeServer/`) holding `cap from linkSpeed savedRate`, and restarts **this radio** through
  the normal restart path (`g_restartRequested`: exit for systemd / vsd-unit, execv where nothing supervises; the Mac
  Simple window does stop + start via `vs_restart_wanted`). The cap applies only on the same link speed with the same
  saved rate — moving to USB 3 or saving another rate forgets it.

### Files

| File | What |
|---|---|
| `android/app/src/main/cpp/vibe_usb_link.h` (new) | the shared rule: speeds, budgets, `plan`, `pick`, `stepDown`, `linkBound`, `DropJudge`, the cap file |
| `vibe_rx888_caps.h` | reduced rates, `linkPlan`, `ratePlan`, `usbRateNote` / `stepDownNote` / `stillDroppingNote`, `capPath`, hwinfo `adcRates` per link + `linkLimited` / `rateNote` / `stepNote`; `linkVerdict` now refuses only USB 1.1 |
| `rx888_source.{h,cpp}` | `Dev.speed`, `linkSpeedFor()` (loads a cold board's firmware to read the real speed), the link plan at open, `offeredAdcRates`, `setStepNote`, the primed-firmware source kept |
| `vibe_usrp_caps.h`, `usrp_source.{h,cpp}` | the USB 2 top from the shared rule, `linkCap`, `usbNote`, `overflowsTotal`, `rateHz` (**not compiled here — no UHD on the Mac**; small, reviewed by eye) |
| `local_sdr_shim.{h,cpp}` | the judge in the watchdog, `setUsbStepDownHook`, `setUsbStepNote`, rx888stat `linkLimited` / `adcRate` / `stepped`, USRP hwinfo notes |
| `vibeserver/main.cpp` | the RX888's rate from the link before the open, the caps, the step-down hook |
| `vibe_benchmark_hw.h` | the offline benchmark row for an RX888 on USB 2 (complex 8.1 MS/s) |
| `vibe_setup_page.h` | reduced-rate labels, the preset takes the link's top reduced rate, the notes on the RX888 / USRP cards, the copy |
| `src/utils/rx888Status.ts` | the status line starts "USB 2 · ADC 16.2 MS/s, 0–8.1 MHz", amber when stepped down |
| `vibeserver/vibeserver_api.{h,cpp}`, `mac/VibeServerApp.swift` | the RX888 in Simple (see above) |
| `src/components/AboutOverlay.tsx` | the b101 RX888 note rewritten (no longer "refused" / "not in Simple") |

`website/index.html` lists neither the RX888 nor the USRP — nothing to correct.

### Tested, how

* `test-rx888` (standalone clang and the CMake target): **157 checks, 0 failed** — link → rates for every libusb speed,
  the plan for every saved rate on each link, the words (ASCII, span, alias, filter, fix), Si5351 at 16.2 / 8.1 (+ppm),
  transfer shapes, the cap file (applies / forgotten), the step ladder, link-bound, the judge (clean, settling, 3 drops,
  2 a minute, 95 % / 99 % delivery, a reopen), hwinfo on USB 2 and 3.
* `test-usrp-caps` **167/0** (USB 2 top derived, `usbNote`, `linkCap`, hwinfo notes), `test-bench-wide` **76/0**.
* `scripts/test-setup-rx888-onboard.mjs` **65/0** (limited preset, labels, notes), `scripts/check-setup-page.mjs` ok,
  `scripts/test_rx888_status.ts` **14/0**.
* Mac build via the lock (arm64, minos from MACOS_MINIMUM, the deps prefix; STRICT off — no UHD): `vibeserver`,
  `vibeserver_core`, `test-rx888`, `rx888-probe`: rc 0, no warnings from the changed files; the CMake `test-rx888` 157/0; `rx888-probe --list` and `vibeserver --list-radios` run clean with nothing attached; the new strings and `linkSpeedFor` are in the engine. `swiftc -typecheck` of the five app sources: clean.
* NOT done: the full `.app` (`build-app.sh`); Linux debs; the USRP files compiled (needs UHD — Lenovo).

## RESUME HERE

* **Built and linked on the Mac, NOT YET RUN AGAINST A RADIO ON A MAC.** No RX888 is attached to this Mac. The
  on-air checklist below is what Stuart runs when he plugs one in.
* **Done:**
  * CMake builds the driver on APPLE (64-bit).
  * The Mac app links it: it is part of `vibeserver_core.a`, which `build-app.sh` already links, so no new reader of
    the radio list was needed.
  * macOS USB differences are handled: no kernel-driver detach; 32/48 transfers in flight; the "one new 00f1" rule
    after a firmware load.
  * The USB link check runs on every platform.
  * The Setup page names this host's firmware folder and the USB link, and shows the refusal sentence
    (`rx888Status`).
  * The Mac Full-mode empty-state text names the RX888. AboutOverlay has a release note.
* **Not done / by design:**
  * Mac **Simple** mode does not list an RX888. `vs_device_count` leaves it out, because an RX888 is always a locked
    range and Simple has none. It is Full-mode only, so there is no dead entry.
  * `rx888-probe` is not in the Mac bundle. To hand back, unplug and replug the radio.
  * Android: plan only.
  * Windows: not attempted.
  * `website/index.html` names neither the USRP nor the RX888 (experimental, not advertised), so there was nothing to
    correct.

## What changed

| Where | What |
|---|---|
| `vibeserver/CMakeLists.txt` | The RX888 gate is now `Linux 64-bit x86_64/aarch64` **OR** `APPLE AND 64-bit` (OR `VIBE_RX888_FORCE`). A STRICT release build that cannot find `libusb.h` under the deps prefix stops with a configure error instead of quietly dropping the driver. armhf is unchanged (still excluded). |
| `vibe_rx888_caps.h` | `kHostUsbfsCap` (false on Apple). `xfersInFlight(adc, usbfsCap)`: Linux stays 16 / 24, the Mac gets 32 / 48 × 512 KB. `linkVerdict(libusbSpeed)` and `linkSpeedName`. hwinfo `radio.rx888` gains `usbLink` and `fwDir`. |
| `rx888_source.cpp` | Calls `libusb_get_device_speed` on the **firmware** device before it is opened (the bootloader is always USB 2), then `linkVerdict`. Below USB 3 it refuses with the sentence. Unknown speed is allowed and logged. No `libusb_set_auto_detach_kernel_driver` on Apple. `waitForFirmware(…, before, …)`: the exact port-path match first, else the single NEW 00f1. The macOS access-error hint. The log line names the link and the in-flight count. |
| `vibeserver/main.cpp` | The front door emits `rx888Status` (the status-file words) beside `usrpStatus`. |
| `vibe_setup_page.h` | The RX888 card: "Linux 64-bit and the Mac", the USB 3 advice, "This one is connected at …", "This radio is not running: …", and the owner's firmware folder from `fwDir`. |
| `vibeserver/mac/VibeServerApp.swift` | Full mode's "Plug an SDR in" line names the RX888 MkII on a USB 3 port. |
| `vibeserver/test-rx888.cpp` | Link verdict for speeds 0–6, the sentence (one sentence; names USB 2 and the fix), Linux transfer shape unchanged, Mac shape ≥ ~100 ms, hwinfo `usbLink` / `fwDir`. |

### Each platform's CMake decision (a `cmake -P` simulation of the exact condition)

```
Linux x86_64 (8-byte ptr): RX888 BUILT      ← amd64 deb, unchanged
Linux aarch64 (8-byte ptr): RX888 BUILT     ← arm64 deb, unchanged
Linux armv7l (4-byte ptr): not built        ← armhf deb, unchanged
Linux armv6l (4-byte ptr): not built
Darwin arm64 (8-byte ptr): RX888 BUILT      ← the Mac app (build-app.sh: arm64)
Darwin x86_64 (8-byte ptr): RX888 BUILT     ← an Intel / universal configure would take it too
Windows AMD64 (8-byte ptr): not built
```

**On Linux the only behaviour change is the link check.** A radio on USB 2 is now refused with a sentence instead
of streaming with drops. Stuart's UberSDR box is SuperSpeed (bus 4, 5 Gb/s, RX888-RESEARCH.md), so it passes. If a
container hides sysfs and libusb cannot read the speed, the speed is "unknown" and the radio is allowed. The
firmware wait tries the old exact port-path rule first.

## Why these choices

* **No reduced USB 2 rate.** USB 2 carries ~35–40 MB/s in practice, so the ADC would have to run at ≤ ~16–18 MS/s.
  STARTADC would clock it there, and the LTC2208 is rated from 1 MS/s. But the MkII's input filter is built for
  the 129.6 MS/s Nyquist (~60 MHz), so at 16.2 MS/s everything from 8.1 MHz to 60 MHz would fold, mirrored, onto
  0–8.1 MHz. That would look like a broken receiver, not a reduced one. It would also be a third span through the
  locked range, the benchmark, the band plan and background decoding. Refusing with one honest sentence keeps to
  Stuart's rule ("never silently drop samples") without shipping a radio that looks faulty.
* **Transfers on macOS.**
  * Same 512 KB size: a whole number of the FX3's 16 KB bursts, and the size proven on Linux.
  * Twice the queue: 32 at 64.8 MS/s (16 MB, 129 ms) and 48 at 129.6 MS/s (24 MB, 97 ms).
  * macOS has no usbfs cap. A completion takes one more hop (IOKit → libusb's darwin run-loop thread → our reaper),
    and the FX3's own buffers last well under a millisecond at 130 MB/s.
  * Developers report that macOS IOUSBHost may split a large bulk request into ~36 KB pieces internally (Apple
    developer forum 710621). That costs per-request overhead, not correctness, and a deeper queue covers it.
  * FX3 users report ~100 MB/s on a Mac with 4 MB buffers.
  * Measuring `usbDrops` on a real radio is the deciding test. If drops appear, try 1 MB transfers next (one
    constant, `kXferBytes`).
* **No detach on macOS.** No kernel driver binds the FX3's vendor-class interface. libusb's darwin "detach" is a
  *capture* re-enumeration that needs root or an entitlement, so asking for it could only cause trouble.
* **Re-enumeration on macOS.** On Linux the bootloader (USB 2 bus) and the firmware device (USB 3 bus) share a
  port number. IOKit gives a USB 3 port's High-Speed and SuperSpeed halves different location IDs, and a USB 3 hub is
  two hubs, so the port path will not match on a Mac. The board is then the single 00f1 that was not on the bus
  before the load. With two new ones at once nothing is guessed, and the wait times out with words.
* **Firmware folders** were already Mac-aware: owner folder `~/Library/Application Support/VibeServer/rx888-firmware`,
  cache `~/Library/Caches/VibeServer/rx888`. `curl` is `/usr/bin/curl` on every Mac.

## What was tested, how

* `test-rx888` (Mac, clang, NEON): **128 checks, 0 failed**, built standalone and as the CMake target.
* Mac configure + build via the build lock, the way `build-app.sh` configures it: arm64, deployment target 14.0, the
  `VIBE_MAC_DEPS` prefix (libusb 1.0.30); STRICT was off because this prefix has no UHD.
  * configure: `RX888 MkII (EXPERIMENTAL): built (libusb …/mac/deps/prefix/include/libusb-1.0)`
  * build: `vibeserver` (the engine Full mode runs), `vibeserver_core`, `rx888-probe` and `test-rx888`, rc 0, with
    no warnings from the RX888 files.
  * The engine is Mach-O arm64 with minos 14.0. It has 87 `Rx888Source` symbols and `libusb_get_device_speed`, and
    libusb is static (no libusb dylib in `otool -L`). The new Setup-page strings are in the binary.
* `rx888-probe --fetch-firmware` on this Mac (with `VIBE_RX888_CACHE_DIR` pointed at scratch): it downloaded ringof
  v0.1.0 through posix_spawn'd curl, 128744 bytes, and the sha256 matched the pin. Scratch was deleted afterwards.
* `rx888-probe --list` and `vibeserver --list-radios` on this Mac: 0 RX888 and no hang (nothing attached).
* Setup page: `scripts/check-setup-page.mjs` (658 ids, all present), `scripts/test-setup-rx888-onboard.mjs`
  53/53, and the page script parses.
* NOT done here: the full `.app` (`build-app.sh` also builds OpenRSP and signs; the core and engine it links are
  what changed); Linux deb builds (Lenovo, not touched: the gate simulation above shows them unchanged).

## ON-AIR CHECKLIST — Stuart, when an RX888 is plugged into the Mac

1. **Build the app as usual** (`vibeserver/mac/build-app.sh`). `vibeserver/build/mac-logs/configure.log` must say
   `RX888 MkII (EXPERIMENTAL): built`.
2. **Plug it straight into a USB 3 / Thunderbolt port** on the Mac, with the RX888's own USB 3 cable. Do not use a
   keyboard or monitor pass-through, or a USB 2 hub.
   * System Information → USB first shows a Cypress device 04b4:00f3 at **480 Mb/s**. That is normal: it is the
     bootloader.
3. **Full mode** (not Simple). The radio list shows **"RX888 (firmware loads when this radio starts)"**. Tick it,
   then Start.
4. **Firmware.** `~/Library/Caches/VibeServer/rx888/SDDC_FX3-ringof-v0.1.0.img` appears (128744 bytes).
   * In System Information the device becomes **04b4:00f1 at 5 Gb/s** (or 10 Gb/s).
   * ★ Watch for the log line *"firmware: the board came back on a different port path … taken as the one new
     RX888"*. That is the Mac re-enumeration rule working.
   * If you get *"did not come back within 10 s of its firmware load"* instead, tell me what System Information shows.
5. **Setup page → the RX888's tab.** It should say *"This one is connected at **USB 3 (5 Gb/s)**"* and name the
   firmware folder as `~/Library/Application Support/VibeServer/rx888-firmware/`. Press **RX888 quick setup**
   (64.8 MS/s, 0–32.4 MHz).
6. **10 minutes of listening.** The RX888 status line / `radio.rx888` must keep **`usbDrops` 0 and `convDrops` 0**.
   * Check the engine log for *"only N of 32 USB transfers could be submitted"* (it should never appear).
   * Note the engine's CPU in Activity Monitor (`vibeserver-engine`).
   * If drops appear, note when (idle, with listeners, with the Mac busy). The next try is 1 MB transfers.
7. **VibeAGC and gain.** AUTO settles. A manual gain step does not drop IQ (the converter and gain worker behave as
   on Linux).
8. **Aliases (same as Linux).** With the Flamingo FM band-stop back in, check 10 m and 12 m for mirrored signals and
   look for the 28.022 / 30.83 MHz phantoms.
9. **Negative test: USB 2.** Plug it into a USB 2 port or hub. The tab must show *"This radio is not running: This
   RX888 is connected at USB 2 speed, which cannot carry its 130 MB/s stream - plug it into a USB 3 port …"*, and
   nothing must stream.
10. **Unplug / replug** while it is serving: the radio comes back as on Linux (status "not found", then running).
11. **Hand-back to another program:** quit VibeServer, then unplug and replug the RX888. The Mac bundle has no
    `rx888-probe`. The bootloader comes back and the other program loads its own firmware.
12. Optional, briefly: 129.6 MS/s (heat warning confirm) at 48 transfers in flight. Check `usbDrops` again.
13. **Never enable the bias-T on Stuart's filtered aerial.**

## USB 2 + Simple checklist (b101-usb3-rates) — Stuart, when an RX888 is plugged into the Mac

14. **USB 2, Full mode.** Plug it into a USB 2 port or hub (System Information shows 04b4:00f1 at **480 Mb/s** after the
    firmware). Start. The log says `RX888 — USB 2, ADC 16.2 MS/s, a locked range of 8.10 MS/s on 4.050 MHz (0 - 8.10 MHz)
    — REDUCED for a USB 2 link` and the note. The Setup tab shows **Reduced rate:** with the 8 MHz low-pass advice; the
    rate list offers "0–8.1 MHz — ADC 16.2 MS/s (USB 2; fit an 8 MHz low-pass)" and "0–4.05 MHz". The web SDR HARDWARE
    status line starts `USB 2 · ADC 16.2 MS/s, 0–8.1 MHz`. The waterfall spans 0–8.1 MHz.
15. **Does the FX3 firmware stream at High Speed at all?** (the one unverified fact: ringof's descriptors for USB 2).
    If nothing streams on USB 2 (no samples, the radio drops back to 00f3), say so — then USB 2 must go back to a refusal.
16. **10 minutes at 16.2 MS/s on USB 2:** `usbDrops` / `convDrops` stay 0? The delivered rate is judged too: watch the
    log for `RX888: losing samples at 16.2 MS/s`. If it fires: the radio restarts at 8.1 MS/s, the tab says
    **Stepped down:**, the status line says "(stepped down)" in amber, and `~/Library/Application Support/VibeServer/
    rx888-rate-cap-<serial>` (Full mode: beside config.json) exists. Choosing another rate in Setup forgets it.
17. **Alias check at 16.2 MS/s without a filter:** tune 6.0–8.0 MHz and look for mirrored 20 m / 31 m broadcast (a
    signal at f > 8.1 MHz lands at 16.2 − f). With an 8 MHz low-pass in, they go.
18. **Back to USB 3** without touching Setup: 64.8 MS/s again, no note, the cap file gone.
19. **Simple mode, USB 3.** Switch to Simple, choose the RX888 as the receiver. The window shows **RX888 MkII** (Span,
    Keep VibeAGC on) instead of Capture width. Start: a browser on another machine on the LAN gets 0–32.4 MHz, tunes
    7.074 USB. VibeAGC stays on (the gain control is held to AUTO while Keep VibeAGC on is ticked). Untick it, Start
    again: the listener can set the gain.
20. **Simple mode, USB 2:** the orange note appears under the RX888 section after Start, and Span offers only the two
    reduced rates. From outside the LAN (a tunnel, mobile data) it is refused, as Simple always is.
21. **Simple mode, 129.6 MS/s** (optional, briefly): Span → 0–64.8 MHz, Start; heat warning is in the caption.

## Rate-step checklist (b101-rate-step) — Stuart, with an RX888 (and later a USRP)

22. **USB 3, the rate list** (Setup tab, or Mac Simple Span): four entries — 0–32.4 (recommended), 0–64.8 (runs very hot),
    0–8.1 "CPU saver; needs an 8 MHz low-pass filter", 0–4.05 "…4 MHz…". Choose 0–8.1, save: the tab says **Reduced
    rate:** "…chosen to save CPU…fit an 8 MHz low-pass…"; the status line starts `ADC 16.2 MS/s, 0–8.1 MHz (CPU saver)`;
    no "USB 2" anywhere. The CPU of the front end drops to about a quarter.
23. **USB 2, the rate list:** only the two reduced rates, and the card's paragraph says why 64.8 / 129.6 are absent.
24. **The new row**, on the RX888 card (and the USRP card) only — never on an RTL / RSP / HF+ card: "If this radio drops
    samples at the set rate, drop to a lower rate automatically", unticked on a fresh config. Survives a save + reload.
25. **WARN (unticked), provoke drops** (USB 2 at 16.2 on a busy hub, or `nice`-starve the host): within ~30 s the health
    pill shows the USB icon, breathing while the loss continues; hover says "Radio USB link: losing samples constantly";
    the tab says **Losing samples:** "…A lower rate (8.1 MS/s) would cure it - choose one above, or tick…"; the status
    line says `LOSING SAMPLES` in amber; the log says "— warned (automatic step-down is off)". **Nothing restarts**
    (listeners stay connected). Mac Simple: the orange words appear under the RX888 section within a second.
26. **STEP (ticked), same provocation:** the radio restarts at the next rate down (on USB 3: 64.8 → 16.2), the tab says
    **Stepped down:**, the cap file exists; choosing another rate forgets it. Ticking the box while a warning is showing
    re-arms the judge (the next fire steps).
27. **USRP (Lenovo, UHD):** compile `usrp_source.cpp` (not compiled on the Mac — `linkCapApplies`, `openSpeed`); an
    overflowing B210 on USB 3 with the box ticked steps 16 → 12.5 MS/s and the cap applies only on USB 3.

