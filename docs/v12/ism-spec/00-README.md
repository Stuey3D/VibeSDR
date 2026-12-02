# ISM clean-room protocol specifications — index and conventions

Written 2026-12-02 for the clean-room rewrite of the 28 ISM units flagged in the 12-02 provenance
sweep (13 CLOSE, 15 PARTLY). These files state over-the-air facts only. They do not describe how any
existing decoder is built.

## Where the facts come from

- **Manufacturer and public documents**: the Holtek HT600/HT680/HT6207 datasheet (shipped in the corpus
  as `HT680_remote/HT680.pdf`); US patent 5,761,206 (Interlogix/ITI); DEF CON 22 "Home Insecurity"
  (Logan Lamb) for Honeywell 5800; the rtlamr protocol wiki (bemasher) for ERT and Neptune R900; the
  RAMSES II / evohome community wikis (github.com/zxdavb/ramses_protocol wiki, Evsdd wiki) for evohome;
  the RadioHead library documentation (airspayce.com, RH_ASK); the onsemi AX5042 datasheet (HDLC mode)
  plus sevenwatt.com and the avian2/ec3k write-ups for EC3k; andreafabrizi/BresserWeatherCenter for
  the Bresser 5-in-1; the reveng CRC catalogue for named CRCs.
- **The rtl_433_tests corpus's own notes** (`README.md`, `protocol`, `readme.txt`,
  `watts_vision_cc110l_analysis.md`, `codes_test.txt`, `rtlamr.txt`). These are test data and
  write-ups, not code.
- **The spec writer's own measurements.** I demodulated every recording cited here with a
  stand-alone tool I wrote for this job: envelope/FM discriminator, run lengths, my own slicing. It
  shares nothing with rtl_433 or VibeSDR. Every "measured" timing and every "decoded" hex frame below
  comes from that tool, and every frame was checked against the corpus `.json` values. Where I
  rebuilt a frame from reference values instead of demodulating it, the spec says so.
- Where rtl_433's source was the only description of a fact, I read it for that fact and restated it
  in my own words. Its tolerances, gap limits, reset limits, sanity heuristics, output key names,
  labels and code structure are deliberately left out.

## Conventions used in every file

- **Bit numbering**: bit 0 is the first bit received. "Byte n" is bits 8n…8n+7, with the first
  received bit as the byte's most significant bit, unless a file says otherwise.
- **Hex frames**: the decoded bits in received order, packed MSB-first. A final partial nibble is
  padded with 0s on the right, and the bit count is always stated. "Value right-aligned" means the
  same bits read as an integer.
- **Mark / space**: carrier on / carrier off (OOK). For FSK, "upper tone" means the higher RF
  frequency.
- **Timings**: "nominal" is the documented value. "Measured" is min–max over the corpus recordings
  listed, from my envelope detector. A detector with a different threshold will see marks slightly
  longer or shorter (often 5–15 % on short pulses) and spaces correspondingly shorter or longer. Pick
  tolerances from the recordings yourself; these files deliberately give none.
- **Reported values** are named in plain words. Choose your own field names and labels.

## Corpus status words (`tools/ism-bench/baseline-2026-12-02.json`, rx888-play)

`match`: we decoded it and the comparable fields agree with the `.json`. `decoded`: we decoded it but
there was nothing comparable. `miss`: there is a `.json` key but we produced nothing. `nokey`: there
is no `.json`. `decoded-nokey`: we produced something for a file without a key (a possible false
positive). Each unit file lists its recordings with today's status. The rewrite should keep every
`match` and should try to turn the misses into matches, since my tool decodes most of them.

## Files

| file | units (provenance verdict) |
|---|---|
| 01-pwm-gate-remotes.md | pwmfam: Clemsa, Clemsa MasterCode, Allstar Firefly, BETT, Elplast, Nice FLO, Ansonic, Linear MultiCode, Linear Delta-3, Roger, KeyFinder (CLOSE ×11 rows + table) |
| 02-neptune-r900.md | r900 (CLOSE) |
| 03-ht680.md | gateremote::ht680 (PARTLY) |
| 04-honeywell-5800.md | honeywell (PARTLY) |
| 05-funkbus.md | funkbus (PARTLY) |
| 06-continental-kr5v2x.md | carfob::continental (PARTLY) |
| 07-bresser-868-fsk.md | wx10::bresser — 7-in-1 family (the PARTLY part), plus the 6-in-1 and 5-in-1 families in the same function |
| 08-bresser-3ch-v0.md | wx15::bresser3chV0 (PARTLY) |
| 09-interlogix.md | interlogix (PARTLY) |
| 10-esun-en2053.md | wx15::esun (PARTLY) |
| 11-lfsr-digest.md | wx kit lfsrDigest8 / 8-reflected / 16 (PARTLY) |
| 12-evohome-ramses2.md | evohome (PARTLY, output-key overlap) |
| 13-watts-vision.md | wattsvision (PARTLY, output-key overlap) |
| 14-itron-ert.md | ert — SCM, SCM+, IDM / NetIDM (PARTLY, output-key overlap) |
| 15-radiohead-ask.md | radiohead incl. Sensible Living (PARTLY, output-key overlap) |
| 16-ec3k.md | ec3k (PARTLY, output-key overlap) |
| 17-x10-security.md | x10sec (PARTLY, verbatim-string overlap) |

## Facts I could not pin down (also listed in each file)

- **Bresser 7-in-1 / air-quality**: the corpus has no recording. Its digest was checked on one
  published 3-in-1 frame only.
- **ERT IDM / NetIDM**: my tool did not recover a clean 92-byte frame. The CRC is pinned down by
  equivalence (file 14), but there is no hex example, and the field layout comes from the rtlamr
  wiki.
- **ERT SCM**: I rebuilt the frames from reference values and the CRC confirms them. My demodulator
  did not lock onto the 2.4 MS/s recordings, and today's baseline misses them too.
- **evohome header → address count** for header values other than 0x14 / 0x18 (corpus) and 0x1C /
  0x3C (community logs). File 12 gives a length-consistency rule instead.
- **Interlogix key fob button bits** and the **mod-8 count tail** (bits 60–62): there is no fob in the
  corpus, and the corpus frames end before bit 60.
- **Sensible Living** only exists at 1000 µs/bit. RadioHead folder `01/` (500 bit/s) has no key.
