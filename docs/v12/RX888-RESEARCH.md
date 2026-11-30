# RX888 MkII — research for a VibeServer driver (V12, 2026-11-30)

Read-only research for an RX888 MkII driver in VibeServer. Nothing was changed on the live box. Sources:

- Stuart's UberSDR box, `192.168.86.11`, read without changing anything: `lsusb`, `docker inspect/logs/top`, the
  radiod config volume, `/proc` and `/sys`, and a 60 s CPU sample from `/proc` and the cgroups.
- ka9q-radio at upstream `095ab86` (2026-11-17), cloned to read. The box runs `486fca3`. GPL-3: **read for facts only,
  no code copied.**
- ExtIO_sddc (IK1XPV). Its host code and `Interface.h` are MIT.
- The `ringof/rx888-firmware` documentation (API reference, licence analysis, scope).

Context: Stuart's brief from 11-29 is in the memory notes. The defaults are a locked 0–30 MHz range at 64.8 MS/s, a
0–60 MHz mode as an advanced option, and a separate VHF mode. Background decoding is a switchboard. VibeAGC drives the
attenuator and VGA. The work is experimental, for this box only, until Stuart says otherwise. It runs inside the
VibeServer Docker image, so the box can go straight back to UberSDR afterwards.

---

## 1. The radio on this box

| | |
|---|---|
| Model | **RX888 MkII.** Product string `RX888mk2`, manufacturer `sdr prototypes`, serial `0009070201012B2F`. TESTFX3 reports hardware model **0x04 = RX888r2** |
| USB IDs | **`04b4:00f3`** = Cypress FX3 ROM bootloader (no firmware loaded). **`04b4:00f1`** = after firmware load, re-enumerated with the true serial |
| Interface | One vendor-class interface (255) with **one endpoint: EP 0x81 bulk IN**. wMaxPacketSize 1024, **bMaxBurst 15 (16 packets)**, bcdUSB 3.00, so a "packet" is 16 KB |
| Link | SuperSpeed **5 Gb/s**, bus 4 port 2, `usbfs` (libusb) |
| Firmware reported | **2.2** (TESTFX3 bytes 1–2), in radiod's start-up log |

### Firmware images in the `ka9q-radio` container (`/usr/local/share/ka9q-radio/`)

| File | Bytes | sha256 (first 16) | What it is |
|---|---|---|---|
| **`W1EUJ_0.1.0_FX3.img`** | 128 744 | `f1c682293c5cb171` | **The image configured.** `/etc/radio/rx888_bootfile.conf: FIRMWARE=W1EUJ_0.1.0_FX3.img`, and also ka9q-radio's `DEFAULT_IMAGE_FILE` since 1.1.4 (2026-05-30). Strings: "R828D detected. RX888r2 detected." Appears to be the `ringof/rx888-firmware` v0.1.0 build (HF only, no R82xx tuner code) |
| `SDDC_FX3.img` | 146 028 | `824c575fd00ef0fa` | ExtIO_sddc-derived image (knows R820T / R828D / RD5812). This build differs from ExtIO_sddc's own `SDDC_FX3.img` (`d5cefa94…`) |
| `20s/60s/120s_watchdog.img`, `120s_failure.img` | ~151 KB | — | SDDC-derived builds tagged "v1.0.3 N second watchdog timeout". Shipped by ka9q-radio for experiments |

The same six files ship in ka9q-radio's `share/`, and their hashes match the container byte for byte.

**How and when it is loaded.** Upstream ka9q-radio loads the firmware in a separate small program, `rx888_boot`. It is
started by a udev rule when a `04b4:00f3` appears, and writes the image to FX3 RAM through the bootloader. The device
then drops off the bus and comes back as `00f1`. radiod itself only opens `00f1`. The UberSDR container has no udev or
systemd, so its entrypoint (`start-radiod.sh`, step 3) runs `rx888_boot $FIRMWARE` itself before radiod. The script
then polls `/sys/bus/usb/devices` for up to 10 s until `00f1` appears. On a restart where the device is already
programmed, this step does nothing.

★ **The resident firmware is not necessarily the configured one.** The FX3 holds its firmware in RAM for as long as it
has USB power, and a warm reboot keeps it. dmesg shows the device as `00f1` 1.36 s into this boot, before any container
ran, so nothing was loaded this boot. It reports **2.2**. ExtIO_sddc's `Interface.h` declares 2.2. The ringof v0.1.0
release notes say "bump firmware to 2.3". So the image actually running is **probably the older SDDC build**, loaded
some time before the bootfile was set to W1EUJ. This is an inference. Confirm it with TESTFX3 after a real power cycle
(see §7).

## 2. How radiod drives it on this box

The config is `ubersdr_radiod-config` → `/etc/ka9q-radio/radiod@ubersdr.conf`, modified 2026-08-31:

```
[global]  hardware = rx888, samprate = 12000 (channel default), mode = usb, blocktime = 0.02, overlap = 5, fft-threads = 1
[rx888]   device = rx888, samprate = 64800000, reference = 27000000.000
          (gainmode / gain / att commented out → AGC on)
```

What radiod logged at start-up (unchanged across today's restarts):

- **Sample rate 64.8 MS/s.** Si5351 PLL: VCO = 27 MHz × (28 + 4/5) = 777.6 MHz. Output divider 2 × 6 = 12, an integer,
  so MS_INT is set. 64.8 MS/s comes cleanly from a 27 MHz reference, which is why it is ka9q-radio's default.
  `reference` is the nominal 27 MHz, so there is no calibration and no external reference. A Leo Bodnar helper
  container exists but is "unhealthy", and no Leo Bodnar device is on the USB bus.
- **Gain:** AGC on. The nominal VGA gain is 10 dB, with the attenuator at 0 dB and a gain calibration of +1.4 dBm.
  **Dither off and randomiser off** (both default off).
- **USB: queue depth 16, request size 32 × 16 KB = 512 KB a transfer (4.05 ms each), 8 MB in flight.** These are
  ka9q's defaults. `queuedepth` may be 1–64 and `reqsize` 1–64.
- The int16 → float conversion uses AVX2 ("avx2 vectorized callback with cached stores").
- **The front-end FFT is a real-input forward FFT of N = 1 620 000 points** (`rof1620000` in its FFTW wisdom). Each
  20 ms block is L = 1 296 000 new samples with an overlap of 324 000 (20 %), on one FFT thread with FFTW 3.3.10
  sse2-avx. `mirror_alloc_huge` fails, because the host has no hugepages, and radiod carries on without them.
- The AGC is the `agc_rx888` thread. From the source: once a second it checks the whole-ADC average level. Outside the
  range −26 … −15 dBFS, it moves the VGA to aim for the middle of that range, capped at +34 dB. Setting gain or att
  explicitly in the config turns the AGC off. No gain changes are logged.

### CPU — 60 s live sample, 11:47 UTC on 11-30 (radiod up 9 h 50 m, about 40 channels open)

radiod per thread, as % of one core:

| Role | Threads | % |
|---|---|---|
| `fft`: the 1.62 M-point real forward FFT | 1 | **18.3** |
| `proc_rx888`: the USB callback (int16 → float, energy, clip count) | 1 | **9.4** |
| `linear_*`: per-channel demodulators | 40 | 70.8 (≈1.8 each) |
| `spectrum_*`: spectrum channels | 13 | 10.7 |
| `agc_rx888`, `libusb_event`, `radio_stat`, main | 4 | ≈0 |
| **Total** | 59 | **109.2** |

**So the RX888 front end itself (USB intake, conversion and the big FFT) costs ≈ 28 % of one Zen 3 core at 64.8 MS/s.**
The rest of radiod scales with the channels and spectra clients open. radiod's RSS is 88 MB.

Containers over the same minute (cgroup `usage_usec`, % of one core): ka9q-radio 108 · skimmer 151 · ka9q_ubersdr 54
· hfdl 43 · ndb 3.7 · packet 2.6 · sstv 2.1 · lightning 1.8 · wefax 1.8 · navtex 1.5 · ubersdr-dsp 0.2. Load average
was 7–13.

## 3. The host

| | |
|---|---|
| CPU | AMD **Ryzen 5 5500**: Zen 3, 6 cores / 12 threads, up to 4.27 GHz, AVX2 (no AVX-512) |
| RAM | 16 GB (about 10 GB available), 4 GB swap unused |
| OS / kernel | Ubuntu 24.04.5 LTS, **6.8.0-151-generic**, PREEMPT_DYNAMIC, default cmdline. Docker 29.10.1 |
| Governor | `performance` on all cores. **tuned profile `throughput-performance`** is active |
| USB | The RX888 is the **only device on bus 4**: xHCI `0000:08:00.3`, AMD Renoir/Cezanne USB 3.1 `[1022:1639]` on the CPU's own USB (the 10 Gb/s root hub, linked at 5 Gb/s). A second CPU controller (`08:00.4`, buses 5/6) and the chipset controller (`02:00.0`, `[1022:43bc]`, buses 1/2) are free for RTLs. Runtime PM on the RX888 is `on` (no autosuspend) |
| `usbfs_memory_mb` | **16 (the kernel default).** radiod keeps 8 MB in flight, so **our driver must stay ≤ 16 MB in flight**, or the host parameter must change. That is a host change, so avoid it |
| Hugepages | none configured (HugePages_Total 0, AnonHugePages 0) |
| GPU | GTX 1650 (TU117), driver **580.178.04**, 9 MiB used, 0 %, 32 °C — effectively free |
| Container model | `ka9q-radio` is **privileged**, binds `/dev/bus/usb`, and is on the `ubersdr_sdr-network` bridge |

## 4. Public protocol facts (for our own driver)

All of these come from published or permissively licensed material: ExtIO_sddc's MIT `Interface.h`, the ringof
firmware API reference, and the chip datasheets. Where ka9q-radio's GPL source was read, it only confirmed the same
facts.

### Vendor control requests

All are bmRequestType *vendor, device*. Data words are 32-bit little-endian.

| bRequest | Name | Dir | Use |
|---|---|---|---|
| 0xAA | STARTFX3 | OUT, 4 B (ringof: 0 B) | Start GPIF and the stream on EP 0x81. **The ADC clock must already be running** |
| 0xAB | STOPFX3 | OUT | Stop GPIF and drain DMA |
| 0xAC | TESTFX3 | IN, 4 B | [hardware model, fw major, fw minor, request counter]. 0x04 = RX888r2 |
| 0xAD | GPIOFX3 | OUT, 4 B | The **whole** GPIO word each time (keep every bit that should stay set) |
| 0xAE / 0xAF | I2CWFX3 / I2CRFX3 | OUT / IN, ≤ 64 B | I2C passthrough. **wIndex = 8-bit slave address, wValue = register** |
| 0xB1 | RESETFX3 | OUT | Back to the ROM bootloader (`00f3`). The firmware must be reloaded |
| 0xB2 | STARTADC | OUT, 4 B | Firmware sets the Si5351 ADC clock to N Hz (the alternative to host-side I2C programming) |
| 0xB3 | GETSTATS | IN, ≤ 64 B | ringof firmware only: DMA count, GPIF state, PIB/I2C/streaming error counts, Si5351 status… |
| 0xB4 / 0xB5 / 0xB8 | TUNERINIT / TUNERTUNE / TUNERSTDBY | OUT | R82xx tuner. **SDDC firmware only. Removed in the ringof/W1EUJ image** |
| 0xB6 | SETARGFX3 | OUT | **wIndex = argument id, wValue = value**, payload ignored |
| 0xBA | READINFODEBUG | IN | Debug text |

SETARGFX3 ids on the RX888r2:

- **10 = DAT31_ATT**: 0–63 = 0–31.5 dB in 0.5 dB steps.
- **11 = AD8370_VGA**: raw register. Bit 7 = high-gain mode, bits 0–6 = gain code.
- ringof firmware only: 14 = WDG_MAX_RECOV and 15 = WDG_RESET_ESCALATE (watchdog policy).
- SDDC firmware only: 1–4 (R82xx LNA/mixer, VGA, sideband, harmonic) and 13 (VHF attenuator).
- Unknown ids STALL on ringof.

**AD8370 gain** (datasheet): linear gain = code × 0.055744 × (7.079458 in high-gain mode), so roughly −8 … +34 dB in
high mode and −25 … +17 dB in low mode.

GPIO bits on the RX888r2:

| Bit | Name | Use |
|---|---|---|
| 5 | SHDWN | Front-end shutdown |
| 6 | DITH | LTC2208 dither |
| 7 | RAND | LTC2208 output randomiser. The host must undo it: if LSB = 1, XOR the other 15 bits |
| 8 | BIAS_HF | HF bias-tee |
| 9 | BIAS_VHF | VHF bias-tee |
| 10–12 | LEDs | |
| 13–14 | ATT_SEL0/1 | Attenuator bank select |
| 15 | **VHF_EN** | Route the R828D path |
| 16 | PGA_EN | Active-low, inverted by the firmware |

### The other parts

- **Sample stream:** 16-bit signed little-endian **real** samples from the LTC2208 (16-bit ADC, rated 1–130 MS/s).
  ka9q-radio treats 0.47 × fs as the top of the usable band. At 64.8 MS/s that is about 30.5 MHz, the 0–30 MHz mode.
  At 129.6 MS/s it is about 61 MHz, the 0–60 MHz mode, at **259 MB/s over USB**.
- **Clock:** a Si5351 at I2C **0x60** (wIndex 0xC0), with a 27 MHz crystal and CLK0 → ADC. Registers per Silicon Labs
  **AN619**:
  1. PLLA = ref × (a + b/c).
  2. MultiSynth0 integer divider, plus MS_INT when the divider is even.
  3. CLK0 control: MS source, PLLA, 8 mA drive.
  4. PLL reset.

  Host-side programming is what allows **reference correction** (ppm). STARTADC is simpler but takes only a frequency.
- **VHF tuner:** an R828D on the FX3's I2C bus. The SDDC firmware drives it itself, through TUNERINIT and TUNERTUNE.
  **The ringof/W1EUJ firmware has no tuner code**: the GPL R82xx driver was removed for licence reasons. VHF needs a
  **host-side R828D driver** over I2C passthrough. ka9q-radio's own VHF path is `#if 0` ("does not work yet").
- **Firmware load:** the Cypress FX3 ROM bootloader protocol, as published by Cypress/Infineon (AN76405 "EZ-USB FX3
  Boot Options" and the FX3 Programmer's Manual):
  1. The image starts with `"CY"`, an image-control byte and image type 0xB0.
  2. Then come sections of { length in 32-bit words, load address, data }. A zero length ends the list and is followed
     by the entry address and a checksum.
  3. Each section is written to RAM with vendor request **0xA0**, with the address split across wValue/wIndex in
     chunks of up to 4 KB.
  4. A final 0xA0 with a zero length jumps to the entry point.
  5. The device re-enumerates as `00f1`.

  We write our own loader from the Cypress documents. ka9q's `ezusb.c` is GPL-2+ (fxload-derived) and was not used.
- **USB transfers:** async bulk on EP 0x81. One "packet" = 1024 × 16 = 16 KB. ka9q's working point on this box is
  16 transfers × 512 KB (4 ms each, 8 MB in flight), which is comfortably inside `usbfs_memory_mb` 16.

### Firmware licences

- **ringof/rx888-firmware (W1EUJ_0.1.0 / v0.1.0):**
  - The application code is MIT (© Oscar Steila IK1XPV 2017–20, David Goncalves 2024–26).
  - It is linked with the Cypress FX3 SDK and the ThreadX RTOS inside the SDK libraries. Both come under the
    **Cypress Software License Agreement**, which lets the object code be redistributed royalty-free, in object-code
    form, for use with a Cypress IC.
  - It contains **no GPL code** (the R82xx driver was removed to make that so).
  - The project's own analysis notes that "strictly interpreted, no single license can cleanly cover the combined
    binary", but it treats the image as distributable on those terms.
- **ExtIO_sddc's SDDC_FX3.img:** MIT application code, plus the Cypress SDK, **plus a GPL R82xx tuner driver**.
- **VibeServer:**
  - Using the **ringof image** is the clean choice. Ship it with its MIT and Cypress SLA notices in
    `/usr/share/vibeserver/rx888/` (as the B2xx images are shipped), or **fetch it at install** from
    `github.com/ringof/rx888-firmware/releases`, pinned by sha256. Fetching keeps the binary out of our packages, but
    makes a first install depend on GitHub.
  - Either way, record the source URL, the version and the hash.
  - An owner override directory, as for the USRP images, would let someone run a different image (SDDC with tuner,
    watchdog builds).

## 5. What VibeServer needs

### Where it plugs in

Drivers live in `android/app/src/main/cpp/*_source.{h,cpp}` (rtl via librtlsdr, `airspyhf_source`, `airspy_source`,
`sdrplay_source`, `hackrf_source`, `usrp_source`, `icom_source`). Each hands **interleaved complex float32** to the shim
through an `IqSink`. `local_sdr_shim.cpp` picks a radio with `isX()` / `useX()` and names it in hwinfo
(`"driver": … "usrp" : "rtl"`). **The USRP is the template**: added 2026-11-02 in `f87c3ed4a`, as a policy header
(`vibe_usrp_caps.h`), shipped images (`vibe_usrp_images.h`), build wiring (`VIBE_HAVE_USRP`) and an inline stub on the
other builds. Adding `rx888` touched these files for the USRP:

- shim: `local_sdr_shim.{h,cpp}` (177 USRP mentions)
- C++ headers: `vibe_radio_caps.h`, `vibe_setup_page.h`, `vibe_bands.h`, `vibe_afc.h`, `vibe_bench_profiles.h`,
  `vibe_benchmark_hw.h`
- server: `vibeserver/{radios.cpp,radios.h,main.cpp,vibeserver_config.cpp,handheld.cpp}`,
  `vibeserver/linux/99-vibeserver-sdr.rules`
- handheld UI: `handheld-ui/src/sec_sdr.h`
- web client: `web/client/src/main.ts`
- tests: `test-*.cpp`

libusb is already linked statically into the Linux builds (`VIBE_LINUX_DEPS`), so the driver adds no dependency.

### Proposed driver plan

**`Rx888Source`:** Linux amd64 (and arm64 later). An inline stub everywhere else, so no other build offers it.

1. **Enumerate and load.** List `04b4:00f3` / `00f1` by descriptor walk.
   - On `00f3`: run our own FX3 RAM loader (from the Cypress documents) with the ringof image, then wait for `00f1` by
     serial (up to 10 s).
   - Confirm with TESTFX3: model 0x04, plus a firmware version check.
   - Docker: `--device /dev/bus/usb` plus a device-cgroup rule for major 189, because re-enumeration changes the device
     node.
2. **Clock.** Program the Si5351 ourselves over I2CWFX3 (AN619). That allows a ppm/reference correction, and shared
   calibration with AUTO-PPM later. STARTADC is the fallback.
   - Rates: **64.8 MS/s** (0–30 MHz, default) and **129.6 MS/s** (0–60 MHz, advanced, with a heat note).
   - The VHF mode's own lower rate is TBD.
3. **Stream.** Async bulk at about 16 × 512 KB (≤ 16 MB in flight), on a libusb event thread at Network/Audio priority.
   - Convert int16 → float with SSE2 (AVX2 where present) and NEON.
   - De-randomise when RAND is on.
   - Count clipped samples per transfer. These are the overload input VibeAGC needs, and the radio has no hardware AGC.
4. **Real → complex.** This is the one new DSP stage. Two options:
   - **(a) First: fs/4 shift plus half-band ÷2.** Multiply by 1, −j, −1, +j: sign changes and I/Q swaps only. Then one
     polyphase half-band (`halfband.h` shape, SIMD) gives **complex 32.4 MS/s centred on 16.2 MHz, covering
     0–32.4 MHz**. Everything after it is unchanged: the IqSink, `Channelizer`, locked range, `vibe_band_slice`/BgRunner
     slices, the wide waterfall row and DAB-style banks.
   - **(b) Later, only if measured necessary: a real-input Channelizer** (pffft `PFFFT_REAL`). The FFT of a real block
     yields the positive-frequency bins directly. That saves the half-band and about half the FFT work, but it touches
     the live channeliser.
5. **Wide front end at 32.4 MS/s complex.** The existing locked-range path already runs 30.72–32 MS/s on the USRP
   (`docs/v12/USRP.md`, *Wide rates*): one shared forward FFT (`fftSizeForRate` caps at **32 768 points**, about
   989 Hz a bin here), the block posted to each listener's own thread, `Channelizer::extract` per channel, and
   background slices cut off the same transform.
   - The bin size does not limit listening: zoom spectra come from the channel, and HF SSB/CW channels are 32–64 bins.
   - It does set the waterfall's coarsest full-span row.
   - Raise the 32 768 cap only if a test asks for it.
6. **Gain.** ATT (DAT-31, 0–31.5 dB) and VGA (AD8370 high/low) exposed as the radio's own **gain steps**. VibeAGC
   drives them in its shared-front-end mode, as on the locked RSP. That control is headroom-based on ADC clip counts and
   peak level, not a 1 s average.
   - RX888-only controls: dither, randomiser, HF bias-tee and (VHF) bias-tee. They are drawn only for
     `driver == "rx888"`, per AGENTS.md.
7. **Background: the switchboard** from Stuart's 11-29 brief. One switch per decoder covering all of HF (FT8, FT4,
   WSPR, JS8, CW, RTTY and PSK to PSKR; all-band HFDL; NAVTEX; DSC 2187.5 + HF DSC; WEFAX; SSTV). Each is a slice off
   the shared FFT, using frequencies from our own tables, and nothing retunes.
8. **VHF mode (later, rarely used):** VHF_EN plus a host-side R828D driver over I2C passthrough, sampling the tuner's
   IF. This needs our own R828D code, because the firmware has none and ka9q's path is disabled (§6 Q3).

### CPU estimate on the Ryzen 5 5500 (to be measured, §7)

| Stage | Estimate, % of one core | Basis |
|---|---|---|
| USB intake + int16→float + clip count | 10–15 | radiod's `proc_rx888` measures 9.4 % with AVX2 on this CPU |
| fs/4 + half-band ÷2 to 32.4 MS/s complex | 10–20 | ~16 multiply-adds a complex output, SSE2, at 32.4 M outputs/s |
| Shared forward FFT, 32 768 points at 32.4 MS/s (~1 320 a second), plus block assembly | 30–45 | 22.7 % on an M5 Pro P-core at 30.72 MS/s (USRP bench), with a Zen 3 core at roughly 0.6–0.75 of that for this pffft/SSE2 code |
| **Front end, total** | **≈ 50–80 % of a core, split over 2–3 threads** | Hottest thread: the FFT, ≈ 30–45 %, inside the bench's 70 % gate |
| Each HF listener (extract + SSB/AM pipeline + Opus) | 1–3 | |
| All-band skimming, all bands | ~0.8 core (+0.8 dig-deeper) | 11-29 budget, from the Pi 500's per-band cost |

Compare the measured radiod front end of ≈ 28 % (§2). That number is the target to measure against, not a claim.

If the FFT thread is the limit: the USRP.md idea of two FFT workers taking alternate overlap-save blocks (block index
travels with the block), or option 4(b). The GTX 1650 (VkFFT) remains an optional accelerator; the CPU path comes first
and must always be complete.

## 6. Open questions for Stuart

1. **Firmware delivery.** Ship the ringof v0.1.0 image (MIT plus the Cypress SLA object-code grant, no GPL) in the
   package, or **download it at install**, pinned by sha256? Also: offer an owner override folder for other images?
2. **Which firmware to standardise on.** ringof (HF only, watchdog, GETSTATS) is the clean licence. The SDDC image has
   the on-board R828D driver but contains GPL code. Recommendation: ringof.
3. **VHF mode** needs our own R828D driver on the host (datasheet / register-level, written ourselves). Is it worth it
   for a mode you called rarely used, or is HF 0–30 / 0–60 enough for the first release?
4. **Reference.** The RX888 runs on its own 27 MHz crystal with no correction. Is a GPSDO or 27 MHz external reference
   planned? (There is a Leo Bodnar helper container, but no Leo Bodnar device on the USB bus.) Otherwise: per-radio ppm
   correction via the Si5351, with AUTO-PPM later?
5. **Test window.** The steps in §7 need UberSDR paused. That takes STUEY3D off PSK Reporter for the duration.
6. **0–60 MHz mode** at 129.6 MS/s (259 MB/s, more heat). Keep it as an advanced option with a heat warning, as in the
   brief?

## 7. Needs the radio itself (only once UberSDR is paused)

1. **Which firmware is resident.** Read TESTFX3. Then, after a **real power cycle** (unplug), confirm the load path
   `00f3` → our loader → `00f1` and the version the ringof image reports (expected 2.3).
2. **The clock:** our Si5351 programming at 64.8 and 129.6 MS/s, against STARTADC. Check the rate with a known carrier
   (WWV / DCF77 / a broadcaster).
3. **USB stability** over hours at 64.8 MS/s with our transfer shape, inside the container (≤ 16 MB in flight). Count
   drops via a sample counter and GETSTATS.
4. **Gain mapping:** ATT and VGA steps against dBFS, the +1.4 dBm calibration, clip behaviour, and VibeAGC's settling
   on a contest evening.
5. **Spurs** with dither and randomiser on and off.
6. **CPU on this Ryzen, thread by thread**, against §2's radiod figures. This includes the full switchboard against
   UberSDR's 11-29 baseline. The front-end bench (synthetic 64.8 MS/s int16) can run earlier on the Mac or the Lenovo,
   without the radio.
7. **VHF path** (if pursued): VHF_EN, R828D I2C response, and the IF rate.

Afterwards: `docker compose down` for VibeServer, then bring UberSDR back up. **Do not leave a different firmware image
resident without saying so.** radiod opens whatever `00f1` it finds, and its entrypoint skips loading when the device
is already programmed. Before handing back, power-cycle the RX888 (or RESETFX3), so that UberSDR's own `rx888_boot`
loads its configured image.
