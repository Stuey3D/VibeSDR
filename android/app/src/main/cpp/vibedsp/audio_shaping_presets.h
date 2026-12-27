// audio_shaping_presets.h — ★★★ 12-24 THE AUDIO SHAPING PRESETS (Stuart 12-07 / 12-22 / 12-24: "SSB voice, AM music, FM/DAB
// music, NFM voice etc"). 15 gains on the analyser's columns (AudioShaper::kHz: 25 40 63 100 160 250 400 630 1k 1.6k 2.5k 4k
// 6.3k 10k 16k) and a TRIM that level-matches the preset (so picking one never simply sounds louder). ONE table for every
// client — the app reads it through the C API, the web through its wasm, so a preset cannot differ between them.
// ★ The listener picks; nothing is chosen by mode (Stuart: "the preset is the user's choice").
// ★★ Trims are MEASURED, not guessed: test-audio-shaping renders each preset on programme-shaped noise limited to the
//    mode's filter and sets the trim so the K-weighted loudness (ITU-R BS.1770) equals Flat's. Re-run it after a curve
//    changes and paste its table here.
// Starting shapes (to be tuned on air):
//   SSB Voice  — nothing under 250 Hz (rumble), the body 300 Hz–1 kHz flat, +3 dB presence 1.2–2.5 kHz (the consonants), the
//                hiss above the 2.7 kHz filter rolled off (Stuart's 14.254 USB analyser reading, 12-22).
//   CW         — a window on the usual 500–900 Hz beat note; everything either side down.
//   NFM Voice  — CTCSS's 67–250 Hz tones cut hard, a small lift where speech is understood, the discriminator's treble hiss down.
//   AM Voice   — the bass a speech station does not need trimmed, a little presence.
//   AM Music   — a little warmth and a gentle lift up to the filter edge, nothing above it (only hiss lives there).
//   FM/DAB Voice — a gentle bass trim, a small 2–4 kHz lift.
//   FM/DAB Music — a subtle V.
#pragma once

namespace vibedsp {

struct ShapingPreset { const char* id; const char* name; float db[15]; float trimDb; };

//                                                      25    40    63   100   160   250   400   630    1k  1.6k  2.5k    4k  6.3k   10k   16k
static const ShapingPreset kShapingPresets[] = {
    { "flat",      "Flat",          {   0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0 },  0.0f },
    { "ssbvoice",  "SSB Voice",     { -12,  -12,  -12,  -10,   -6,   -2,    0,    0,    1,    3,    3,   -4,  -10,  -12,  -12 },  -0.4f },
    { "cw",        "CW",            { -12,  -12,  -12,  -12,  -10,   -6,   -1,    2,    0,   -6,  -10,  -12,  -12,  -12,  -12 },  -1.1f },
    { "nfmvoice",  "NFM Voice",     { -12,  -12,  -12,  -12,  -10,   -5,    0,    1,    2,    3,    2,   -3,   -8,  -12,  -12 },  -0.9f },
    { "amvoice",   "AM Voice",      {  -8,   -8,   -6,   -3,   -1,    0,    0,    0,    0,    2,    3,    1,    0,    0,    0 },  0.3f },
    { "ammusic",   "AM Music",      {  -6,    0,    2,    2,    1,    0,    0,    0,    0,    1,    2,    2,    0,    0,    0 },  -1.0f },
    { "fmvoice",   "FM/DAB Voice",  {  -4,   -3,   -2,   -1,    0,    0,    0,    0,    0,    1,    2,    2,    1,    0,    0 },  0.3f },
    { "fmmusic",   "FM/DAB Music",  {   1,    2,  2.5f,   2,    1,    0, -0.5f,  -1,   -1, -0.5f,   0,    1, 1.5f,    2, 1.5f },  -0.7f },
};
static constexpr int kShapingPresetCount = (int)(sizeof(kShapingPresets) / sizeof(kShapingPresets[0]));

}  // namespace vibedsp
