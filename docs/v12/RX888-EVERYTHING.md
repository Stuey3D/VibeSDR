# Decode everything (TEST BUILD, branch `rx888-everything`)

Stuart, 2026-11-30, watching the RX888 live: *"i would love just for this test build a single button to enable
everything. I want to decode everything simultaneously. All band skimming, all wefax, all non amateur rtty, all hfdl,
all dsc, all ndb, all navtex, all sstv and anything else we can decode that I've forgotten".*

Branch `rx888-everything`, off `rx888-play` (the RX888 driver + Docker work). Experimental: only the checks the change
touches were run (feedback_rx888_fast_iteration), not the full suite. ★ If any of it is folded into a real release, the
full suite runs first.

## RESUME HERE

* **Built and measured on the Mac (synthetic capture only).** Not yet on the RX888. Next: deploy to the UberSDR box, tick
  it, and read the admin page's background line and the log (below) on a real evening.
* **Switch it on:** Setup → the RX888's tab → **Decoders & background** → **Background decoding** card → tick **Decode
  everything** → Save. (b101, 12-02: "(test build)" dropped — it is the RX888 onboarding's real option now, with a **Not
  recommended** badge from the benchmark.) Untick → the owner's own profiles run again exactly as they were.
* **b101 DECODE BY FAMILY (Stuart 12-02):** beside it, the families (all DSC / NAVTEX / band skimmers / HFDL / WEFAX /
  weather RTTY / NDB / SSTV) and, under each, single stations. The server makes the VFOs (`build(centre, rate, Select)`),
  for a locked radio's own window or, on an unlocked radio, the RF centre chosen there (`famCentre`). Stored as
  `families` / `skip` / `famCentre` beside `everything`; the page's live plan is `GET /vibeserver/bgplan`. Drawn wherever
  the radio reaches HF (`bgEverything.hf`), no longer only on a lock holding all of HF.
* **b101 RX888 ONBOARDING:** RX888 QUICK SETUP on the radio's tab (preset: locked, ADC 64.8 MS/s, 16.2 MHz, VibeAGC locked);
  the banner suggests it only where the WIDE benchmark (RX888 now wide-capable, 32.4 MS/s) kept up; 129.6 MS/s confirm.
  Tests: scripts/test-setup-rx888-onboard.mjs, scripts/test-setup-rx888-shots.mjs, test-bg-everything familyChecks.
* Open: the Band skimmers are still fed per bank block (see "Cost"); the app (React Native) and the Android server screen
  have no tick (web Setup page only — a test build); run the bench on the Lenovo/Ryzen for x86 figures.

## What it is

Not a second decoding system: `vibe_bg_everything.h` **writes a profile** — the same `vibe::bg::Profile` an owner builds by
hand — and the shim's `bgTick` runs it through the ordinary `BgRunner` (one channel per VFO off the radio's shared bank,
decoder slots, the box's CPU budget, the load ladder — depth drops before bands — easing for listeners, the registry).

* Stored as `"everything":true` inside the radio's `bgDecode` JSON (every save path carries it; absent = off).
* `Impl::bgEffectiveCfg()` (local_sdr_shim.cpp): ticked and offered → one all-day profile with the plan, the owner's wait
  and satellite passes; otherwise the owner's setting untouched. The plan is built once per lock centre + rate and logged.
* PSK Reporter stays as the owner set it (spots go to the same station store as any Band VFO).
* The ORDER is the priority (a slot or CPU shortage takes the LAST rows first): DSC, NAVTEX, Band ×12 (20, 40, 80, 30, 17,
  15, 160, 60, 12, 10, 630, 2200 m), HFDL, WEFAX, DWD RTTY, NDB, SSTV.

## The plan on the RX888 (0–32.4 MHz): 206 decoders in 56 VFOs (= 56 decoder slots)

| Category | Decoders | VFOs | Source |
|---|---|---|---|
| DSC | 6 | 6 | vibe_decoder_reach.h (ITU RR App. 15): 2187.5, 4207.5, 6312, 8414.5, 12577, 16804.5 kHz |
| NAVTEX | 4 | 4 | vibe_navtex_stations.h: 518, 490, 4209.5, 424 kHz |
| Band skimmers | 12 | 12 | digi_bands.h: 2200 m … 10 m — FT8, FT4, WSPR, FST4/FST4W, JS8, FT2, JTTY, PSK + the CW / RTTY / wide-PSK chips |
| HFDL | 105 | 13 | **added:** dumphfdl `etc/systable.conf` v52 (facts only, every ground station); one VFO per aeronautical band |
| WEFAX | 67 | 9 | vibe_wefax_stations.h (NWS worldwide schedule), ≤ 8 a VFO |
| Weather RTTY | 6 | 6 | **added to the server:** DWD 147.3, 4583, 7646, 10100.8, 11039, 14467.3 kHz (the client's knownSignals.ts) |
| NDB | 1 | 1 | the skimmer's band, 190–535 kHz |
| SSTV | 5 | 5 | **added:** 3735 / 7171 LSB, 14230 / 21340 / 28680 USB |

Left out, and why (the Setup card and the log say the same):
separate CW/RTTY/PSK skimmer VFOs (the Band chips already read those segments — a second skimmer double-spots); Q65 /
MSK144 / VHF dials (all 6 m and up); satellites (SATELLITES mode only); time signals (need an AM/CW demodulator a
background VFO lacks, and nothing is kept); ALE, SELCAL (no frequency list on the server, no background record of their
output); SITOR-A, HF APRS (no list of where they are); VOLMET (speech); DRM (not a background decoder); lightning (no
decoder).

## New in the runner

* **HFDL stations VFO** (`dec "hfdl-stations"`, frequencies in `Vfo::fax`, made only by this plan — the save refuses it by
  hand, the Android editor's list leaves it out): ONE slice over its band into `vibehfdl::Receiver` (the decoder's own
  many-channels front end) on a `vibe-bghfdl` thread; messages into `vibeavi::sharedTracker()` (HFDL map, /addon/hfdl,
  message log) as a listener's HFDL. 105 frequencies as 105 RxPipeline + HfdlRun cost 4.4 M5 cores on noise; this 0.18.
* **Batched slices** (`feedBatched`, 25 ms): every non-Band channel's slice is gathered before it wakes its demodulator.
  At 1318 bank blocks a second the per-block hand-over spent most of the CPU waking threads.

## Cost (M5 Pro, `VIBE_EV_BENCH=30 test-bg-everything`, real time, quiet synthetic capture)

Shared bank blocks are made before the clock starts (the bank is the radio's cost, bench-rx888 rx-front).

| Run | Process CPU (% of one core) | of which kernel |
|---|---|---|
| WEFAX 67 (9 VFOs) | 41 (was 280 before batching) | 8 |
| HFDL 105 (13 VFOs) | 18 (was 443 as single VFOs) | 2 |
| DSC + NAVTEX + RTTY + NDB + SSTV (22) | 17 | 4 |
| Band ×12 | 106 | 62 |
| **Everything (56 VFOs)** | **207** | 107 |

0 IQ dropped, all 56 VFOs decoding, 128 slots (16 GB). A quiet capture: the Band engines' activity gate decodes little on
noise, so a busy band adds what a listener's Band costs (11-29 measured ≈ 8 % of a Zen 3 core a band on the Pi 500's
profile; MadPsy's deep skimmer ≈ 16.5 %).

## Tests

`VIBE_TESTS=test-bg-everything scripts/run-tests.sh` — 24 checks (the plan; the owner's setting round trip; a hand-made
HFDL stations VFO refused; an HFDL stations VFO decoding 3 of 3 synthetic bursts into the aircraft table).
`VIBE_EV_BENCH=<s>` adds the real-time bench, `VIBE_EV_ONLY=band,hfdl,…` one category.
