# RX888 MkII on an Android VibeServer — PLAN ONLY (b101, 2026-12-05)

Not built. Stuart's b101 scope puts the RX888 on every *VibeServer* platform; the Android server is the one
place where that costs real work (2–4 days of code plus device time). This is the plan from the server audit
(`VibeSDR-b101-audits/audit-servers.md`, section A, item 8), checked against the tree on 12-05.

## RESUME HERE

* Nothing is wired on Android. `rx888_source.cpp` is not in the `vibelocalsdr` source list
  (`android/app/src/main/cpp/CMakeLists.txt`), so `rx888_source.h` compiles to its inline stub there: zero devices,
  no dead control. Leave it that way until the steps below land together.
* Lite stays out for good: armeabi-v7a only, TV-box hardware, almost never USB 3.
* The USB link check (`vibe_rx888_caps.h` `linkVerdict`, b101) already exists and is unit-tested. Android only has
  to feed it a speed (step 5).

## Reality check first

* 64.8 MS/s × 2 bytes = **130 MB/s sustained** over usbfs, a real→complex converter at 64.8 MS/s and the
  locked-range FFT, all on a phone.
* Most phones' USB-C ports are **USB 2 only** (480 Mb/s, ~40 MB/s), which cannot carry even the default rate.
  b101 decided against a reduced USB 2 rate: the MkII's input filter is built for the 129.6 MS/s Nyquist (~60 MHz),
  so a USB-2-sized ADC rate (≤ ~16 MS/s) would fold most of HF onto the span (see `linkVerdict`'s note).
* The RX888 needs more power than a phone port gives, so it needs a **powered USB 3 hub**. Expect thermal
  throttling under sustained load.
* Practical only on a few flagship phones and tablets, and on arm64 TV boxes with a USB 3 host. **Value is low until
  a real user has the kit.**

## What already exists that makes it plausible

* **fd-wrap.** `libusb_wrap_sys_device` on a UsbManager fd is the mature pattern: RTL (librtlsdr-android.patch),
  Airspy, HackRF (`libhackrf/hackrf.c` `hackrf_open_fd`), Icom (`icom_transport.cpp`, with
  `LIBUSB_OPTION_NO_DEVICE_DISCOVERY`).
* **A firmware-upload-then-re-enumerate device** is already handled: the RSP (`VibeRsp.kt`). FX3 00f3 → 00f1 has
  the same shape.
* arm64-v8a is built for the main app (`android/gradle.properties`).
* libusb 1.0.26 from sdr-kit is already linked.

## The work, in order

1. **`openFd()` for both FX3 stages.** `rx888_source.cpp` assumes discovery everywhere: `libusb_init` +
   `libusb_get_device_list` in `walk` / `findDevice` / `list` / `primeColdDevices` / `resetToBootloader` / `open`,
   and `libusb_open` by device. Android forbids enumeration. Add:
   * `Rx888Source::openFd(int fdBoot_or_fw, …)`: wrap the fd. If it is 00f3, load the firmware over it with
     `loadIntoBoot`'s body taking a handle.
   * After the load, return "re-enumerating". Kotlin waits for the **new** `UsbDevice` 04b4:00f1 (a new fd, and very
     likely a **second permission prompt**), then calls `openFd` again with that fd.
   * `waitForFirmware`'s "the one new 00f1" rule (b101, written for the Mac) is the Kotlin side's rule too. Port paths
     mean nothing there.
   * Init the context with `LIBUSB_OPTION_NO_DEVICE_DISCOVERY` (as Icom does).
   * `resetToBootloader` takes the open handle.
2. **Firmware fetch without curl.** Replace `runCurl` with the `setFetcher` / VibeHttp transport pattern that
   radiodns / satcat use (see the comments in `android/.../CMakeLists.txt`). Give it the app's data dir:
   `firmwareCacheDir()` / `ownerFirmwareDir()` gain an Android branch set from Kotlin (`filesDir/rx888`), not
   `/var/lib`. Keep the sha256 pin exactly as it is.
3. **`device_filter.xml`.** Add 04b4:00f3 and 04b4:00f1 (vendor 1204, products 243 / 241). There are TWO files,
   `res/xml/device_filter.xml` and `res/xml-v26/device_filter.xml`; Lite shares the first and must NOT match
   (filter by flavour, or check in code and ignore). 0x04b4 is Cypress's generic VID, and 00f3 is *every* FX3
   board's bootloader. After the firmware the driver must check TESTFX3's model = 0x04, as `open()` already does,
   and say "not an RX888" for anything else.
4. **A driver id `rx888` end to end.** `VibeRadioIds.kt`, ServerModeScreen, and `vibe_android_setup.h`:
   `driverBit()` returns `D_RTL` for any unknown driver, so an RX888 would be drawn with **RTL gain rows** (dead
   controls, AGENTS.md). Add `D_RX888` and give the control table its rows: the gain ladder + VibeAGC, randomiser,
   dither, ppm, and no IF filter (as `vibe_radio_caps.h` already says for `rx888`).
5. **USB 3 detection.** Feed `rx888::linkVerdict` a speed. Either path works:
   * **Kotlin, public API:** `UsbEndpoint.getMaxPacketSize()` on the bulk-IN endpoint 0x81 is **1024 on
     SuperSpeed, 512 on High-Speed**. The raw descriptor (`UsbDeviceConnection.getRawDescriptors()`) also gives
     bcdUSB 0x0300 vs 0x0210. No API-level problem. Map to libusb's enum (4 / 3) and pass it in.
   * **Native:** libusb 1.0.26 on a wrapped fd fills the speed from the `USBDEVFS_GET_SPEED` ioctl when sysfs is
     unreadable, so `libusb_get_device_speed()` should work after the wrap. Verify on a device; if it reports 0
     (unknown), use the Kotlin figure.
   * The verdict's sentence is the one the phone page shows. On USB 2 the radio is refused, never run with gaps.
6. **Build + gate.** Add `rx888_source.cpp` to the arm64-v8a `vibelocalsdr` sources only, with `VIBE_HAVE_RX888`.
   It needs libusb's async API through the wrapped handle (the reaper thread already uses
   `libusb_handle_events_timeout_completed`). usbfs on Android is the kernel default 16 MB, which the Linux
   transfer shape (16 / 24 × 512 KB) already respects: `kHostUsbfsCap` is true there.

## What to measure on a device

* `rx888-probe`-equivalent figures: samples/s against 64.8 M, `usbDrops`, `convDrops` over 10 minutes, and the
  converter's CPU per core.
* Temperature after 30 minutes. Note whether the phone throttles.
* Whether the 00f1 re-enumeration needs a second permission prompt every time, or only the first.
