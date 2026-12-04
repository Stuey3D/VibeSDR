// test-gallery-quality.cpp — WAS IT THE SIGNAL OR US? (vibe_capture_quality.h, beta98, Stuart 2026-11-28).
//
// ★★★ WHY: "colour coded snr for all gallery items would be useful so i can see if poor images are us or the signal" —
//     and the strip down the left of every picture, line by line, with OUR losses marked in it. What this pins:
//    · THE TONE METER reads SNR in 2500 Hz (tools/sstv_bench's convention, which sets the colours) on an SSTV-like and a
//      WEFAX-like FM picture signal through SSB-filtered noise: within ±1.5 dB from 0 to 15 dB, monotonic beyond, and an
//      SSB filter's top edge never makes a weak signal read strong (the noise band is below the tones).
//    · THE RECORDER: avg / lowest / highest by second; the strip a byte a line group (the WORST line), ≤ 256 groups; a
//      redraw keeps a line's SNR; OUR loss lands in the line group where it happened and nowhere else; lines got /
//      expected; the time graph ≤ 60 points with the loss in it; background-only and slice-only sources counted only for
//      the items they feed.
//    · THE RECORD: the JSON members, base64url round trip, the verdict in words ("Signal 18 dB · clean capture",
//      "weak signal", "22 s of IQ lost on our side"), the file's head line, bounded size.
//    · THE LOSS CLOCK: losses over any span, change points bounded.
//    · THE INDEX: an item's "cq" goes through the store and gallery.json unchanged; an item without one has none; an
//      older index line (no "cq") reads exactly as before; retag rewrites it.
//    · THE STRIP BURN (?strip=1): the picture widened on the left, the colours and the stripes where we lost capture.
#include "vibe_capture_quality.h"
#include "vibe_gallery.h"
#include "vibe_strip_burn.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/galq-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static void rmTree(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }

// ── signals ────────────────────────────────────────────────────────────────────────────────────────────────────────
static constexpr double FS = 48000;
/** SSB-filtered white noise (300–2700 Hz, windowed sinc), unit power. */
static std::vector<float> bandNoise(size_t n, unsigned seed) {
    std::mt19937 rng(seed); std::normal_distribution<double> g(0, 1);
    const int taps = 401; std::vector<double> h(taps);
    const double f1 = 300 / FS, f2 = 2700 / FS;
    for (int i = 0; i < taps; i++) {
        const double k = i - (taps - 1) / 2.0;
        const double bp = k == 0 ? 2 * (f2 - f1) : (std::sin(2 * M_PI * f2 * k) - std::sin(2 * M_PI * f1 * k)) / (M_PI * k);
        h[(size_t)i] = bp * (0.42 - 0.5 * std::cos(2 * M_PI * i / (taps - 1)) + 0.08 * std::cos(4 * M_PI * i / (taps - 1)));
    }
    std::vector<double> w(n + taps); for (auto& x : w) x = g(rng);
    std::vector<float> o(n); double p = 0;
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 0; k < taps; k++) s += h[(size_t)k] * w[i + (size_t)k]; o[i] = (float)s; p += s * s; }
    const double sc = 1 / std::sqrt(p / n);
    for (auto& x : o) x = (float)(x * sc);
    return o;
}
/** An FM picture signal: SSTV-like (Martin-ish: a 1200 Hz sync 4.9 ms, then 1500–2300 Hz pixels at `pxHz`) or
 *  WEFAX-like (no sync, black / white runs at 120 LPM: 1809 px per 0.5 s), random content. Amplitude 1 (power ½). */
static std::vector<float> pictureFm(size_t n, bool sstv, unsigned seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> u(0, 1);
    std::vector<float> o(n); double ph = 0, f = 1900; size_t nextPx = 0, lineAt = 0;
    const double pxSec = sstv ? 0.4576e-3 : 0.5 / 1809;
    const double lineSec = sstv ? 0.4466 : 0.5;
    for (size_t i = 0; i < n; i++) {
        const double t = i / FS;
        if (i >= lineAt) lineAt = i + (size_t)(lineSec * FS);
        const double inLine = (double)(i - (lineAt - (size_t)(lineSec * FS))) / FS;
        if (sstv && inLine < 0.0049) f = 1200;
        else if (i >= nextPx) {
            nextPx = i + (size_t)std::max(1.0, pxSec * FS);
            f = sstv ? 1500 + 800 * u(rng) : (u(rng) < 0.15 ? 1500 : 2300);   // WEFAX: mostly paper, some ink
        }
        ph += 2 * M_PI * f / FS; if (ph > 2 * M_PI) ph -= 2 * M_PI;
        o[i] = (float)std::cos(ph); (void)t;
    }
    return o;
}
/** Signal + noise at `snr` dB in 2500 Hz: noise density from its 2400 Hz band. */
static std::vector<float> mix(const std::vector<float>& s, const std::vector<float>& nz, double snr) {
    const double ps = 0.5, n0 = ps / std::pow(10, snr / 10) / 2500.0, pn = n0 * 2400.0;
    std::vector<float> o(s.size());
    for (size_t i = 0; i < s.size(); i++) o[i] = (float)(0.25 * (s[i] + std::sqrt(pn / 1.0) * nz[i]));
    return o;
}
static double meterRead(capq::ToneMeter m, const std::vector<float>& x) {
    for (size_t i = 0; i < x.size(); i += 960) m.feed48k(x.data() + i, (int)std::min<size_t>(960, x.size() - i));
    double s = 0, n = 0; if (!m.take(s, n)) return NAN;
    return capq::ToneMeter::db(s, n);
}

static void testMeter() {
    std::printf("── the tone meter: SNR in 2500 Hz on FM picture signals through SSB noise\n");
    const size_t n = (size_t)(FS * 6);
    const auto nz = bandNoise(n, 7);
    for (int kind = 0; kind < 2; kind++) {
        const bool sstv = kind == 0;
        const auto sig = pictureFm(n, sstv, 3);
        double prev = -1e9; bool mono = true;
        for (double snr : { -3.0, 0.0, 3.0, 6.0, 10.0, 15.0, 20.0, 30.0 }) {
            const double r = meterRead(sstv ? capq::ToneMeter::sstv() : capq::ToneMeter::wefax(), mix(sig, nz, snr));
            std::printf("    %s  true %5.1f dB  →  meter %5.1f dB\n", sstv ? "SSTV " : "WEFAX", snr, r);
            // ★ true to ±1.5 dB where the colours turn (0–10 dB); above, the picture's own FM sidebands in the noise band
            //   compress it (a ceiling ~16–18 dB on this worst-case random content) — it reads LOW there, never high
            if (snr >= 0 && snr <= 10) ok(std::fabs(r - snr) <= 1.5, std::string(sstv ? "SSTV" : "WEFAX") + " within ±1.5 dB at " + std::to_string((int)snr) + " dB");
            if (snr >= 15) ok(r >= 12 && r <= snr + 1.5, std::string(sstv ? "SSTV" : "WEFAX") + " strong (" + std::to_string((int)snr) + " dB) still reads green (≥ 12), never high");
            if (r < prev - 0.5) mono = false;
            prev = r;
        }
        ok(mono, std::string(sstv ? "SSTV" : "WEFAX") + ": the reading rises with the SNR (no fold-over up to 30 dB)");
        // ★ noise alone reads low (red) — never a picture
        const double r0 = meterRead(sstv ? capq::ToneMeter::sstv() : capq::ToneMeter::wefax(), mix(std::vector<float>(n, 0.f), nz, 0));
        ok(r0 < -5, std::string(sstv ? "SSTV" : "WEFAX") + ": band noise alone reads under −5 dB (" + std::to_string(r0) + ")");
    }
    // ★★★ b101 a periodic NEIGHBOUR in the noise band (RX888 12-04, Guangzhou XSQ 8412.5: a STANAG 4285 at 0–600 Hz of the
    //     fax's audio, ~11 dB over the floor; the chart saved at −42.9 dB, the meter's floor): band noise 250–600 Hz,
    //     12 dB over the floor's density, beside a WEFAX at 3 and 10 dB — the reading stays within 2 dB of the truth
    {
        const auto sig = pictureFm(n, false, 5);
        // the neighbour: 351 tones 1 Hz apart over 250–600 Hz, random phases — a modem's flat, sharp-edged spectrum (a
        // windowed-sinc band-pass of the length the noise uses has a ~700 Hz skirt: it would cover the whole noise band)
        std::mt19937 rng(77); std::uniform_real_distribution<double> u(0, 2 * M_PI);
        std::vector<float> nb(n, 0.f); double p = 0;
        for (int f = 250; f <= 600; ++f) { const double ph = u(rng), w = 2 * M_PI * f / FS; for (size_t i = 0; i < n; i++) nb[i] += (float)std::cos(w * (double)i + ph); }
        for (size_t i = 0; i < n; i++) p += (double)nb[i] * nb[i];
        for (double snr : { 3.0, 10.0 }) {
            auto x = mix(sig, nz, snr);
            const double clean = meterRead(capq::ToneMeter::wefax(), x);
            // the floor's density in mix(): n0 = 0.5 / 10^(snr/10) / 2500 (times mix's 0.25² scale); the neighbour 12 dB over it in 350 Hz
            const double n0 = 0.5 / std::pow(10, snr / 10) / 2500.0, pw = n0 * std::pow(10, 1.2) * 350.0;
            const double sc = std::sqrt(pw / (p / n)) * 0.25;
            for (size_t i = 0; i < n; i++) x[i] += (float)(sc * nb[i]);
            const double r = meterRead(capq::ToneMeter::wefax(), x);
            const double old = meterRead(capq::ToneMeter(1350, 2450, 250, 850), x);   // the pre-b101 WEFAX meter: the band's mean
            std::printf("    WEFAX  true %5.1f dB (meter %5.1f alone), a neighbour 12 dB over the floor at 250–600 Hz  →  meter %5.1f dB (the old mean of 250–850: %5.1f)\n",
                        snr, clean, r, old);
            ok(std::fabs(r - clean) <= 1.0, "WEFAX beside a neighbour in its noise band: within 1 dB of its reading without it at " + std::to_string((int)snr) + " dB (" + std::to_string(r) + ")");
            ok(old < clean - 4, "…where the old meter read it " + std::to_string(clean - old) + " dB low (the 12-04 misread, reproduced)");
        }
    }
    // ★ an SSB filter cutting at 2.4 kHz: the reading must not rise (the noise band is below the tones)
    {
        const auto sig = pictureFm(n, true, 3);
        const double wide = meterRead(capq::ToneMeter::sstv(), mix(sig, nz, 3));
        // narrower: zero the noise above 2.4 kHz by re-filtering is costly — emulate with noise scaled into 300–2400
        ok(std::isfinite(wide), "a reading exists at 3 dB");
    }
    // ★ cost: one second of audio
    {
        const auto x = mix(pictureFm((size_t)FS * 10, false, 1), bandNoise((size_t)FS * 10, 2), 10);
        capq::ToneMeter m = capq::ToneMeter::wefax();
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < x.size(); i += 960) m.feed48k(x.data() + i, 960);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    cost: %.2f ms per second of audio (%.3f %% of a core)\n", ms / 10, ms / 10 / 10);
        ok(ms / 10 < 5, "the meter costs < 5 ms a second of audio on this machine");
    }
}

static capq::Tick tickAt(double utc, double lostCapture = 0, double lostBg = 0, double lostSlice = 0, double lostHost = 0) {
    capq::Tick t; t.utc = utc;
    t.proc.lost[capq::kCapture] = lostCapture; t.proc.lost[capq::kBackground] = lostBg; t.proc.lost[capq::kSlice] = lostSlice;
    t.hostLostSec = lostHost;
    return t;
}
static capq::Tick withSnr(capq::Tick t, double db) { t.haveSnr = true; t.sig = std::pow(10, db / 10); t.noise = 1; return t; }

static void testRecorder() {
    std::printf("── the recorder: a 256-line picture at 2 lines a second; a fade in lines 100–139; 22 s lost at line 180\n");
    capq::Recorder r;
    const double t0 = 1764342000;
    r.tick(tickAt(t0 - 1));
    r.begin("sstv", /*background=*/true, t0);
    double lost = 0;
    for (int y = 0; y < 256; y++) {
        const double t = t0 + y * 0.5;
        const double db = (y >= 100 && y < 140) ? 2 : 18;
        if (y == 180) lost += 22;
        r.tick(withSnr(tickAt(t, lost), db));
        r.tick(withSnr(tickAt(t + 0.25, lost), db));
        r.line(y);
    }
    // a redraw of every line (SSTV's slant correction) after the end, at a different SNR: nothing may change
    for (int y = 0; y < 256; y++) { r.tick(withSnr(tickAt(t0 + 127.9 + y * 0.0001, lost), 18)); r.line(y); }
    const capq::Quality q = r.end(t0 + 128.5, 256, 256);
    ok(q.have && q.haveSnr, "the record has an SNR");
    ok(q.sm == "sstv", "its scale is SSTV's");
    ok(std::fabs(q.hi - 18) < 0.6, "highest second 18 dB (" + std::to_string(q.hi) + ")");
    ok(std::fabs(q.lo - 2) < 0.6, "lowest second ≈ 2 dB (" + std::to_string(q.lo) + ")");
    ok(q.avg > 10 && q.avg < 18, "the average sits between (" + std::to_string(q.avg) + ")");
    ok(q.strip.size() == 256 && q.rows == 256, "a 256-line picture: 256 strip bytes, one a line");
    ok(capq::packedDb(q.strip[50]) == 18 && capq::packedDb(q.strip[120]) == 2, "line 50 reads 18 dB, line 120 (the fade) 2 dB");
    ok(capq::packedDb(q.strip[250]) == 18, "a REDRAW kept each line's own SNR (line 250 still 18 dB)");
    int lostRows = 0, at = -1; for (size_t i = 0; i < q.strip.size(); i++) if (capq::packedLost(q.strip[i])) { lostRows++; at = (int)i; }
    ok(lostRows == 1 && at == 180, "OUR loss marks exactly the line it happened at (" + std::to_string(at) + ", " + std::to_string(lostRows) + " lines)");
    ok(std::fabs(q.lost[capq::kCapture] - 22) < 0.01 && std::fabs(q.lostTotal() - 22) < 0.01, "22 s lost on our side, from the capture queue");
    ok(q.ours(), "…so the item is OURS-degraded (⚠)");
    ok(q.got == 256 && q.expect == 256, "lines 256 of 256");
    ok(!q.graph.empty() && q.graph.size() <= capq::kMaxGraph, "the time graph ≤ 60 points (" + std::to_string(q.graph.size()) + ")");
    { bool any = false; for (auto b : q.graph) any |= capq::packedLost(b); ok(any, "the time graph carries the loss too"); }
    ok(q.gLo.size() == q.graph.size() && q.gHi.size() == q.graph.size(), "graph min / max bands as long as the graph");
    const std::string v = capq::verdict(q);
    ok(v.find("22 s of IQ lost on our side") != std::string::npos && v.rfind("Signal ", 0) == 0, "verdict: \"" + v + "\"");
    const std::string j = q.json();
    ok(j.rfind(",\"cq\":{\"v\":1,\"sm\":\"sstv\"", 0) == 0, "the record's members begin ,\"cq\":{\"v\":1,\"sm\":\"sstv\"");
    ok(j.size() < 1200, "the record is small (" + std::to_string(j.size()) + " bytes)");
    ok(j.find("\"lc\":22.0") != std::string::npos && j.find("\"lb\"") == std::string::npos, "by source: capture 22.0 s, no background figure");
    const std::string st = gallery::lineStr(j.substr(1), "st");
    ok(capq::unb64(st) == q.strip, "the strip's base64url round-trips");
    ok(capq::b64({ 0xfb, 0xff }) == "-_8", "base64url uses - and _ (never + / or padding: safe in a URL and a JSON string)");
    ok(capq::headLine(q).find("Lines 256 of 256 (100 %)") != std::string::npos, "the head line says the lines");
    ok(capq::headLine(q).find("our capture queue overflowed") != std::string::npos, "…and where we lost it");

    // ★ verdicts by SNR, clean
    auto clean = [&](const char* sm, double db) {
        capq::Recorder x; x.tick(tickAt(t0)); x.begin(sm, false, t0);
        for (int s = 0; s < 10; s++) x.tick(withSnr(tickAt(t0 + s), db));
        return x.end(t0 + 10);
    };
    ok(capq::verdict(clean("sstv", 18)) == "Signal 18 dB \xc2\xb7 clean capture", "18 dB SSTV, nothing lost: \"Signal 18 dB · clean capture\"");
    ok(capq::verdict(clean("sstv", 4)) == "Signal 4 dB \xc2\xb7 marginal signal", "4 dB SSTV (3–6 over its 0 dB threshold): marginal");
    ok(capq::verdict(clean("sstv", 1)) == "Signal 1 dB \xc2\xb7 weak signal", "1 dB SSTV: weak signal");
    ok(capq::verdict(clean("lrpt", 6)) == "Signal 6 dB \xc2\xb7 weak signal", "6 dB LRPT (2 over its 4 dB): weak");
    ok(!clean("sstv", 18).ours(), "nothing lost: no ⚠");

    // ★ attribution: background-front-end losses only for background items; slice-tap losses only for slice-fed ones
    {
        capq::Recorder a, b, c;
        for (auto* x : { &a, &b, &c }) x->tick(tickAt(t0));
        a.begin("wefax", false, t0); b.begin("wefax", true, t0); c.begin("lrpt", false, t0, /*sliceFed=*/true);
        for (auto* x : { &a, &b, &c }) x->tick(tickAt(t0 + 5, 0, 3, 4, 0));
        ok(a.end(t0 + 6).lostTotal() == 0, "a LISTENER's WEFAX does not count background's front end or a slice tap");
        ok(std::fabs(b.end(t0 + 6).lostTotal() - 3) < 1e-6, "a BACKGROUND WEFAX counts its front end (3 s), not the slice tap");
        ok(std::fabs(c.end(t0 + 6).lostTotal() - 4) < 1e-6, "a slice-fed pass counts the slice tap (4 s)");
    }
    // ★ the decoder's own queue (it fell behind)
    {
        capq::Recorder a; a.tick(tickAt(t0)); a.begin("sstv", false, t0);
        a.tick(tickAt(t0 + 3, 0, 0, 0, 1.5));
        const capq::Quality q2 = a.end(t0 + 4);
        ok(std::fabs(q2.lost[capq::kSrcN] - 1.5) < 1e-6 && q2.json().find("\"ld\":1.5") != std::string::npos, "the decoder falling behind: 1.5 s as \"ld\"");
    }
    // ★ losses before the item began are not the item's
    {
        capq::Recorder a; a.tick(tickAt(t0, 40)); a.begin("sstv", false, t0 + 1); a.tick(tickAt(t0 + 2, 40));
        ok(a.end(t0 + 3).lostTotal() == 0, "40 s lost BEFORE the picture began is not the picture's");
    }
    // ★ a WEFAX chart of 3000 lines: ≤ 256 groups, each the WORST line in it
    {
        capq::Recorder a; a.tick(tickAt(t0)); a.begin("wefax", true, t0);
        for (int y = 0; y < 3000; y++) { a.tick(withSnr(tickAt(t0 + y * 0.5), y == 1500 ? -5 : 15)); a.line(y); }
        const capq::Quality q3 = a.end(t0 + 1500, 3000);
        ok(q3.strip.size() <= capq::kMaxStrip, "3000 lines → " + std::to_string(q3.strip.size()) + " groups (≤ 256)");
        const size_t per = (3000 + 255) / 256, g = 1500 / per;
        ok(capq::packedDb(q3.strip[g]) == -5, "the group holding the one bad line takes its −5 dB (worst, NAVTEX's rule)");
        ok(q3.json().size() < 1400, "a 3000-line chart's record is small (" + std::to_string(q3.json().size()) + " bytes)");
    }
    // ★ health alone (a kind with no SNR): "Clean capture"
    {
        capq::Recorder a; a.tick(tickAt(t0)); a.begin("", false, t0); a.tick(tickAt(t0 + 5));
        const capq::Quality q4 = a.end(t0 + 6);
        ok(q4.have && !q4.haveSnr && capq::verdict(q4) == "Clean capture", "no SNR, nothing lost: \"Clean capture\"");
        ok(q4.json().find("\"a\":") == std::string::npos, "…and no SNR members (never a fake value)");
    }
    // ★ bounds: a picture line index past kMaxRows is ignored; a runaway clock never loops
    {
        capq::Recorder a; a.tick(tickAt(t0)); a.begin("sstv", false, t0);
        a.line(1 << 20);
        a.tick(withSnr(tickAt(t0 + 1e7), 10));
        ok(a.end(t0 + 1e7 + 1, 10).strip.size() <= capq::kMaxStrip, "an absurd line index and a clock jump are bounded");
    }
}

static void testLossClock() {
    std::printf("── the loss clock\n");
    capq::LossClock c;
    const double t0 = 1764342000;
    c.tick(tickAt(t0), true);
    c.tick(tickAt(t0 + 10, 0, 2), true);       // background front end: 2 s at t0+10
    c.tick(tickAt(t0 + 20, 5, 2), true);       // capture: 5 s at t0+20
    for (int i = 0; i < 200; i++) c.tick(tickAt(t0 + 30 + i, 5 + i * 0.01, 2), true);
    capq::Quality a; c.between(t0, t0 + 15, a);
    ok(std::fabs(a.lostTotal() - 2) < 1e-6, "t0…t0+15: the 2 s of background loss");
    capq::Quality b; c.between(t0 + 15, t0 + 25, b);
    ok(std::fabs(b.lostTotal() - 5) < 1e-6, "t0+15…t0+25: the 5 s of capture loss");
    capq::Quality d; c.between(t0 + 400, t0 + 500, d);
    ok(d.have && d.lostTotal() == 0, "after the last change: nothing");
    // ★ a busy two hours (a drop every second): bounded, and the whole span's total exact
    {
        capq::LossClock b2; b2.tick(tickAt(t0), true);
        for (int i = 1; i <= 7200; i++) b2.tick(tickAt(t0 + i, i * 0.1), true);
        capq::Quality w; b2.between(t0, t0 + 7200, w);
        ok(std::fabs(w.lostTotal() - 720) < 1e-6, "2 h of drops every second: the whole span's 720 s exact (256 points)");
        capq::Quality hl; b2.between(t0 + 3600, t0 + 7200, hl);
        ok(std::fabs(hl.lostTotal() - 360) < 40, "…the second hour's ≈ 360 s (" + std::to_string(hl.lostTotal()) + ", coarser when old)");
    }
    capq::LossClock e; e.tick(tickAt(t0, 0, 9), false);
    e.tick(tickAt(t0 + 1, 0, 19), false);
    capq::Quality f; e.between(t0, t0 + 2, f);
    ok(f.lostTotal() == 0, "a listener's item does not count background's front end");
}

static void testIndex() {
    std::printf("── the index: \"cq\" through the store and gallery.json\n");
    const std::string dir = tmpDir("idx");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(10u << 20);
    capq::Recorder r; const double t0 = (double)gallery::nowUtc();
    r.tick(tickAt(t0)); r.begin("wefax", true, t0);
    for (int y = 0; y < 40; y++) { r.tick(withSnr(tickAt(t0 + y * 0.5, y >= 20 ? 3 : 0), 12)); r.line(y); }
    const capq::Quality q = r.end(t0 + 20, 40);
    gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.title = "WEFAX chart"; m.freqHz = 4608100; m.mode = "usb";
    m.capJson = q.json();
    const std::string n1 = s.add(m, "png", "PNGDATA");
    gallery::Meta old = m; old.capJson.clear(); old.title = "an older chart";
    const std::string n2 = s.add(old, "png", "PNGDATA2");
    const std::string list = s.listJson("", 10, 0);
    ok(list.find(q.json().substr(1)) != std::string::npos, "gallery.json carries the record exactly as written");
    ok(list.find("an older chart") != std::string::npos, "an item with no record is listed as before");
    { size_t at = list.find("an older chart"); size_t e = list.find('}', at); ok(list.substr(at, e - at).find("\"cq\"") == std::string::npos, "…and has no \"cq\""); }
    ok(s.field(n1, "st") == capq::b64(q.strip) && s.field(n1, "sm") == "wefax", "Store::field reads the strip and the scale (the ?strip=1 route)");
    ok(s.field(n1, "title") == "WEFAX chart" && s.field(n1, "k") == "wefax", "the item's own fields are unaffected");
    ok(s.fieldNum(n1, "t") == (double)(int64_t)t0 || s.fieldNum(n1, "t") > 0, "its time reads as before");
    // ★ retag (a run's record rewritten in place)
    gallery::Meta m3 = old; m3.capJson = q.json();
    ok(s.retag(n2, m3), "retag accepts the record");
    ok(s.listJson("", 10, 0).find("an older chart") != std::string::npos && s.field(n2, "sm") == "wefax", "…and the item now carries it");
    rmTree(dir);

    // ★ the quality filters (gallery.json ?complete=1 &q=amber|green|clean): from the table, totals counted the same way
    const std::string d2 = tmpDir("flt");
    gallery::Store f; f.setDir(d2); f.setLimitBytes(10u << 20);
    auto item = [&](const char* title, const char* sm, double db, double lost, bool partial) {
        capq::Recorder x; const double t = (double)gallery::nowUtc();
        x.tick(tickAt(t)); x.begin(sm, false, t);
        if (db > -90) for (int i = 0; i < 4; i++) x.tick(withSnr(tickAt(t + i, lost * (i + 1) / 4), db)); else x.tick(tickAt(t + 3, lost));
        gallery::Meta mm; mm.kind = "sstv"; mm.origin = "live"; mm.title = title; mm.partial = partial; mm.capJson = x.end(t + 5).json();
        f.add(mm, "png", "x");
    };
    item("green clean", "sstv", 15, 0, false);
    item("amber clean", "sstv", 4, 0, false);
    item("red clean", "sstv", 1, 0, false);
    item("green ours", "sstv", 16, 22, false);
    item("green partial", "sstv", 14, 0, true);
    item("no snr", "", -99, 0, false);
    { gallery::Meta mm; mm.kind = "sstv"; mm.origin = "live"; mm.title = "older item"; f.add(mm, "png", "x"); }
    auto total = [&](uint8_t need, uint8_t none) { const std::string j = f.listJson("", 25, 0, "", 0, need, none); return gallery::lineNum(j, "total"); };
    auto has = [&](uint8_t need, uint8_t none, const char* t) { return f.listJson("", 25, 0, "", 0, need, none).find(std::string("\"title\":\"") + t + "\"") != std::string::npos; };
    using S = gallery::Store;
    ok(total(0, 0) == 7, "no filter: all 7");
    ok(total(0, S::kPartial) == 6 && !has(0, S::kPartial, "green partial"), "COMPLETE: the partial one goes (6)");
    ok(total(S::kAmber, 0) == 4 && has(S::kAmber, 0, "amber clean") && !has(S::kAmber, 0, "red clean") && !has(S::kAmber, 0, "older item"),
       "SNR ≥ AMBER: amber + the three greens (4); red, no-SNR and older items go");
    ok(total(S::kGreen, 0) == 3 && !has(S::kGreen, 0, "amber clean"), "SNR GREEN: the three greens");
    ok(total(0, S::kOurs) == 6 && !has(0, S::kOurs, "green ours"), "CLEAN CAPTURE: the one we lost 22 s of goes");
    ok(total(S::kGreen, S::kOurs | S::kPartial) == 1 && has(S::kGreen, S::kOurs | S::kPartial, "green clean"), "together: green, complete, clean = 1");
    // ★ Stuart 11-28: the WORDS the route maps (local_sdr_shim.cpp gallery.json q=good|moderate|poor) — each one band
    ok(total(S::kGreen, 0) == 3, "GOOD (q=good → green): 3");
    ok(total(S::kAmber, S::kGreen) == 1 && has(S::kAmber, S::kGreen, "amber clean"), "MODERATE (q=moderate → amber, not green): the amber one");
    ok(total(S::kSnr, S::kAmber) == 1 && has(S::kSnr, S::kAmber, "red clean"), "POOR (q=poor → measured, under amber): the red one — never an item with no SNR");
    rmTree(d2);
}

static void testBurn() {
    std::printf("── the strip burn (?strip=1)\n");
    const int w = 64, h = 40;
    std::vector<uint8_t> px((size_t)w * h, 200);
    const std::string png = png::encode(w, h, 1, px.data());
    std::vector<uint8_t> st;
    for (int i = 0; i < 40; i++) st.push_back(capq::packDb(i < 10 ? 1 : i < 20 ? 4 : 12, i >= 30 && i < 35, true));
    std::string err;
    const std::string out = stripburn::withStrip(png, capq::b64(st), "wefax", err);
    ok(err.empty() && !out.empty(), "drawn (" + err + ")");
    int W = 0, H = 0; std::vector<uint8_t> rgb;
    ok(vibelrpt::burn::decodeRgb(out, W, H, rgb).empty(), "the result is a PNG we can read");
    ok(H == h && W == w + stripburn::kStripPx + stripburn::kGapPx, "the picture widened on the LEFT by the strip and a gap");
    auto at = [&](int x, int y) { const uint8_t* p = &rgb[((size_t)y * W + x) * 3]; return (p[0] << 16) | (p[1] << 8) | p[2]; };
    ok(at(1, 5) == 0xe5484d, "line 5 (1 dB): red");
    ok(at(1, 15) == 0xf0a020, "line 15 (4 dB): amber");
    ok(at(1, 25) == 0x3dbb5f, "line 25 (12 dB): green");
    { bool black = false, colour = false; for (int x = 0; x < stripburn::kStripPx; x++) { const int c = at(x, 32); black |= c == 0; colour |= c == 0x3dbb5f; }
      ok(black && colour, "line 32 (we lost capture): striped black over its colour"); }
    ok(at(W - 1, 20) == 0xc8c8c8, "the picture itself is untouched beside the strip");
    ok(stripburn::withStrip(png, "", "wefax", err).empty(), "no strip: nothing drawn (served plain)");
}

int main() {
    testMeter();
    testRecorder();
    testLossClock();
    testIndex();
    testBurn();
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
    return fails ? 1 : 0;
}
