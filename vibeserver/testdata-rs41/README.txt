RS41 PTU clean-room acceptance data (2026-12-02, docs/v12/CLEAN-FINAL.md). Read by test-rs41 section 4b.

golden.csv              180 real frames: K1930308 (recording "a", 120 frames) and L1830070 ("b", 60 frames), RS41-SG.
                        Counts, module temperature, GPS height (the spec writer's own ECEF -> WGS-84) and the PTU
                        outputs of the decoder as it stood before the clean-room rewrite (black box). Tolerances:
                        T, Tu 0.01 degC; RH 0.1 %; ISA pressure 0.01 hPa; "nan" exactly where it was nan.
cal-K1930308.bin        the two sondes' complete 816-byte calibration blocks (51 x 16-byte fragments), as received.
cal-L1830070.bin
cal-synthetic-sgp.bin   K1930308's block renamed "RS41-SGP" with pressure floats s0..s17 = 100, 2, 0.5, 0.01, 0.001,
                        0.0001, 0.7, 0.3, 0.02, 0.003, 0.0004, 0.01, 0.002, 0.0003, 0.00004, 0.001, 0.0002, 0.00003
                        (synthetic: no RS41-SGP has been recorded yet; pressure is UNVERIFIED ON AIR).
rules-expected.txt      the behaviour-rule probes (seeded; generator in test-rs41.cpp ptuProbes()) as the pre-rewrite
                        decoder answered them, black box: 1000 pressure triples, 20000 temperature/humidity cases near
                        references and windows, ISA layer edges, dew-point limits, e_w, each fragment missing in turn,
                        and the model-name test.
The source recordings (20140717_402MHz.wav, rs41pre_20150802.wav) are test inputs only and are not shipped.
