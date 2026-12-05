# RX888 MkII on the Mac VibeServer + the USB link check (b101, 2026-12-05)

Branch `b101-rx888-all`. Stuart: *"VibeServer on all platforms gets RX888 support including the mac server."*
Driver background: `RX888.md`. Android plan (not built): `RX888-ANDROID.md`.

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
