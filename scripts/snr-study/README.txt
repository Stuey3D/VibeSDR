# b101 channel-SNR noise-term study (12-02). IQ: M9PSY iq96 captures in ~/VibeSDR-ml/m9iq, cut to 60 s cf32 with
#   MAXF=18000 SKIPF=60000 node zfcut.mjs <file.zf> <dir>/iq/<name>.cf32   (names: cw7020, q18080, tb1830)
# then: python run2.py <dir>   (real bands + injected tones at a known SNR)
#       python run3.py <dir>   (crowded: 40–400 keyed CW / 12–30 SSB neighbours added)
