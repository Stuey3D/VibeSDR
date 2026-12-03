// test-rtty-narrow.cpp — b101 (Stuart 2026-12-03): DWD DDH47 on 147.3 kHz longwave — 50 baud, 85 Hz shift, ITA2,
// 1.5 stop bits — which RTTY AUTO could never lock (no 85 in its search, and tone pairs under 100 Hz were not looked
// for) and the manual decoder could not read on Stuart's dial (USB 146.0 kHz puts the tones at ≈ 1257 / 1343 Hz; the
// clients send the manual decoder a fixed 1000 Hz centre). Covered:
//   · AUTO on synthetic DDH47 (both polarities, 20 / 6 / 0 dB in 3 kHz, at 1300 and 800 Hz) chooses 50 baud / 85 Hz and
//     prints the bulletin;
//   · AUTO on 170 Hz signals (45.45 and 50 baud, selective fading) still chooses 170 — 85 does not steal them; and on
//     DWD's 450 Hz, 450;
//   · manual 85 / 50 / 1.5 / reverse sent at 1000 Hz finds the tones at 1300 (RttyCentre, as the decoder host runs it)
//     and prints the bulletin; with the tones at 1000 it stays there;
//   · RttyCentre gives no centre on noise alone;
//   · (if present) the real DDH47 recording, ~/VibeSDR-test-audio/rtty-ddh47-147k3 (IQ, converted by the bench) — not
//     here: the IQ file is 57 MB and machine-local; tools/rtty-bench/ddh47_bench.sh and the doc carry that result.
#include "decoders/fsk_rx.h"
#include "decoders/rtty_auto.h"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

// ITA2 (ITU-T S.2, US figures — the test's own copy)
static const char* LT = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0";
static const char* FG = "\0" "3\n- \a87\r$4',!:(5\")2#6019?&\0./;\0";
static int codeOf(const char* t, char c) { for (int i = 1; i < 32; i++) if (t[i] == c) return i; return -1; }
static std::vector<int> encode(const std::string& text) {
    std::vector<int> v{ 31, 31 }; bool fig = false;
    for (char c : text) {
        const int l = codeOf(LT, c), f = codeOf(FG, c);
        if (c == ' ' || c == '\r' || c == '\n') v.push_back(l);
        else if (l >= 0) { if (fig) { v.push_back(31); fig = false; } v.push_back(l); }
        else if (f >= 0) { if (!fig) { v.push_back(27); fig = true; } v.push_back(f); }
    }
    return v;
}
struct Rng { uint64_t s; double u() { s = s * 6364136223846793005ULL + 1442695040888963407ULL; return ((s >> 11) + 0.5) / 9007199254740992.0; }
             double g() { return std::sqrt(-2 * std::log(u())) * std::cos(2 * M_PI * u()); } };

/** 48 kHz int16 FSK: `text` at `baud`, `shift` round `cf`, 1.5 stop; `inv` = mark the LOWER tone; SNR in 3 kHz; optional
 *  independent slow fades of the two tones (depth dB). */
static std::vector<int16_t> synth(const std::string& text, double baud, double shift, double cf, bool inv, double snrDb,
                                  double secs, uint64_t seed, double fadeDb = 0) {
    const int FS = 48000; const size_t N = (size_t)(secs * FS);
    std::vector<int> codes = encode(text);
    std::vector<uint8_t> mark(N, 1);
    double pos = FS * 0.5;   // half a second of idle mark first
    for (size_t k = 0; pos < N; k++) {
        const int c = codes[k % codes.size()];
        auto put = [&](bool m, double el) { const size_t a = (size_t)pos, b = std::min(N, (size_t)(pos + el * FS / baud)); for (size_t i = a; i < b; i++) mark[i] = m; pos += el * FS / baud; };
        put(false, 1); for (int b = 0; b < 5; b++) put((c >> b) & 1, 1); put(true, 1.5);
    }
    Rng r{ seed * 7919 + 1 };
    const double fm = cf + (inv ? -shift / 2 : shift / 2), fs = cf - (inv ? -shift / 2 : shift / 2);
    const double nAmp = std::sqrt(0.5) * std::pow(10.0, -snrDb / 20) * std::sqrt(FS / 3000.0);
    std::vector<double> y(N); double ph = 0, peak = 0;
    double fa = 0, fb = 0, ta = r.g(), tb = r.g();
    for (size_t i = 0; i < N; i++) {
        if (fadeDb > 0 && i % 4800 == 0) { ta = r.g(); tb = r.g(); }
        fa += (ta - fa) * 0.0002; fb += (tb - fb) * 0.0002;   // ~1.5 s smoothing
        const double ga = fadeDb > 0 ? std::pow(10.0, -fadeDb * (0.5 + 0.35 * fa) / 20) : 1, gb = fadeDb > 0 ? std::pow(10.0, -fadeDb * (0.5 + 0.35 * fb) / 20) : 1;
        ph += 2 * M_PI * (mark[i] ? fm : fs) / FS;
        y[i] = (mark[i] ? ga : gb) * std::cos(ph) + nAmp * r.g();
        peak = std::max(peak, std::fabs(y[i]));
    }
    std::vector<int16_t> o(N);
    for (size_t i = 0; i < N; i++) o[i] = (int16_t)std::lround(y[i] / peak * 0.8 * 32767);
    return o;
}
static std::string trimNl(std::string s) { std::string o; for (char c : s) if (c != '\n') o += c; return o; }
static std::string runAuto(const std::vector<int16_t>& a, std::string& chose) {
    RttyAuto ra(48000); std::string out;
    ra.onChar = [&](char32_t c) { if (c != U'\r' && c < 128) out += (char)c; };
    for (size_t i = 0; i < a.size(); i += 960) ra.process(&a[i], (int)std::min<size_t>(960, a.size() - i));
    chose = ra.chosen(); return out;
}
static std::string runManual(const std::vector<int16_t>& a, double cf, double sh, double baud, bool inv, double& endCentre) {
    FskDecoder d(48000, cf, sh, baud, "5N1.5", "ITA2", inv); RttyCentre rc(48000, sh); std::string out;
    d.onChar = [&](char32_t c) { if (c != U'\r' && c < 128) out += (char)c; };
    for (size_t i = 0; i < a.size(); i += 960) {
        const int n = (int)std::min<size_t>(960, a.size() - i);
        const double c = rc.process(&a[i], n); if (c > 0 && std::fabs(c - d.centreHz()) > 8) d.retune(c);   // ★ as vibe_decoder_host.h
        d.process(&a[i], n);
    }
    endCentre = d.centreHz(); return out;
}
static int count(const std::string& h, const std::string& n) { int k = 0; for (size_t p = h.find(n); p != std::string::npos; p = h.find(n, p + 1)) k++; return k; }

int main() {
    const std::string ddh = "RYRYRYRYRYRY\r\nDDH47 147.3 KHZ DDK2 DDH7 DDK9\r\nSEEWETTERBERICHT FUER NORD- UND OSTSEE (DWD HAMBURG)\r\n"
                            "DEUTSCHE BUCHT: SUEDWEST 5 BIS 6, SPAETER WEST 7. SEEGANG 2,5 METER.\r\n";
    const std::string ham = "CQ CQ CQ DE G4ABC G4ABC PSE K\r\nG4ABC DE DL1XYZ UR 599 599 NAME HANS QTH BERLIN KN\r\n";
    std::printf("RTTY AUTO, DDH47 (50 Bd, 85 Hz, 1.5 stop):\n");
    struct C { double cf; bool inv; double snr; uint64_t seed; };
    for (const C& c : { C{ 1300, true, 20, 1 }, C{ 1300, false, 20, 2 }, C{ 1300, true, 6, 3 }, C{ 1300, true, 0, 4 }, C{ 800, true, 10, 5 } }) {
        std::string chose; const std::string t = runAuto(synth(ddh, 50, 85, c.cf, c.inv, c.snr, 75, c.seed), chose);
        char w[160]; std::snprintf(w, sizeof w, "%.0f Hz %s, %.0f dB: chose \"%s\", %d bulletin lines", c.cf, c.inv ? "reverse" : "normal", c.snr,
                                   trimNl(chose).c_str(), count(t, "SEEWETTERBERICHT FUER NORD"));
        ok(chose.find("50 baud, 85 Hz shift") != std::string::npos && count(t, "SEEWETTERBERICHT FUER NORD") >= 2, w);
    }
    std::printf("RTTY AUTO, 170 Hz stays 170 (and 450 stays 450):\n");
    struct H { double baud, shift; double fade, snr; uint64_t seed; };
    for (const H& h : { H{ 45.45, 170, 0, 15, 11 }, H{ 45.45, 170, 20, 12, 12 }, H{ 45.45, 170, 20, 12, 13 }, H{ 50, 170, 20, 10, 14 }, H{ 50, 450, 20, 10, 15 } }) {
        std::string chose; runAuto(synth(ham, h.baud, h.shift, 1500, false, h.snr, 75, h.seed, h.fade), chose);
        char want[32]; std::snprintf(want, sizeof want, " %.0f Hz shift", h.shift);
        char w[160]; std::snprintf(w, sizeof w, "%.2f Bd / %.0f Hz, fade %.0f dB at %.0f dB: chose \"%s\"", h.baud, h.shift, h.fade, h.snr, trimNl(chose).c_str());
        ok(!chose.empty() && chose.find(want) != std::string::npos && chose.find(" 85 Hz") == std::string::npos, w);
    }
    std::printf("Manual 85 / 50 / 1.5 / reverse, sent at 1000 Hz (as the clients send it):\n");
    {
        double end = 0; const std::string t = runManual(synth(ddh, 50, 85, 1300, true, 10, 60, 21), 1000, 85, 50, true, end);
        char w[160]; std::snprintf(w, sizeof w, "tones at 1300 Hz: decoder moved to %.0f Hz, %d bulletin lines", end, count(t, "SEEWETTERBERICHT FUER NORD"));
        ok(std::fabs(end - 1300) < 8 && count(t, "SEEWETTERBERICHT FUER NORD") >= 2, w);
        const std::string t2 = runManual(synth(ddh, 50, 85, 1000, true, 10, 60, 22), 1000, 85, 50, true, end);
        std::snprintf(w, sizeof w, "tones at 1000 Hz: decoder at %.0f Hz, %d bulletin lines", end, count(t2, "SEEWETTERBERICHT FUER NORD"));
        ok(std::fabs(end - 1000) < 8 && count(t2, "SEEWETTERBERICHT FUER NORD") >= 2, w);
        const std::string t3 = runManual(synth(ham, 45.45, 170, 1700, false, 12, 60, 23), 1000, 170, 45.45, false, end);
        std::snprintf(w, sizeof w, "45/170 at 1700 Hz, manual 170: decoder at %.0f Hz, %d calls", end, count(t3, "DL1XYZ"));
        ok(std::fabs(end - 1700) < 8 && count(t3, "DL1XYZ") >= 4, w);
    }
    std::printf("RttyCentre on noise:\n");
    {
        Rng r{ 99 }; std::vector<int16_t> n(48000 * 60); for (auto& s : n) s = (int16_t)std::lround(3000 * r.g());
        RttyCentre rc(48000, 85); double got = 0;
        for (size_t i = 0; i < n.size(); i += 960) { const double c = rc.process(&n[i], 960); if (c > 0) got = c; }
        ok(got == 0, "60 s of noise: no centre");
    }
    std::printf(fails ? "test-rtty-narrow: %d FAILED\n" : "test-rtty-narrow: all passed\n", fails);
    return fails ? 1 : 0;
}
