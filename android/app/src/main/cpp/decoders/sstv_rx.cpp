// sstv_rx.cpp — VibeSDR's own SSTV receiver (b101 SSTV v2). Design, sources and measurements: docs/v12/SSTV-V2.md.
//
// Written for VibeSDR. Sources: JL Barber (N7CXI), "Proposal for SSTV Mode Specifications", Dayton SSTV forum, 2000 (the
// calibration header and VIS code, and every mode's line below except where noted); M. Bruchanov (OK2MNM), "Image
// Communication on Short Waves" (the SSTV Handbook, 2012), chapter 4 (Martin M3/M4, Robot 24 colour, Robot B/W 8/12/24,
// Wraase SC-2 120); ITU-R BT.601 for the Y/R-Y/B-Y scaling (as Barber's Appendix B gives it). The DSP is textbook:
// a Kaiser-windowed analytic band-pass, the lag-product (one-sample autocorrelation) frequency estimator, integrate-and-
// dump at a fractional clock, maximum-likelihood decoding of the VIS over its valid codes, and a grid (Hough-style)
// search for the straight line through the sync-pulse train.
//
// THE SIGNAL PATH
//   int16 → float → analytic band-pass 600–2800 Hz (complex taps, decimating to ~12 kHz) → z
//   → lag products p[m] = z[m]·z*[m−1], normalised by a slow power average and kept as int16 pairs (4 bytes a sample)
//   → (a) 1 ms frame sums → the VIS search;  (b) a sync score q (≈ +1 on 1200 Hz, −1 on 1500 Hz and above, ~0 on noise)
//     kept as a prefix sum at a quarter of the rate → every sync-train question is two look-ups a line;
//     (c) the pixels: each pixel = the angle of Σp over exactly its own slice of the line (wherever the fitted line clock
//     puts it), so the picture can be re-laid at any time from what is stored, at any sub-sample offset.
#include "sstv_rx.h"
#include "sstv_kernels.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

namespace vibe {

namespace {

constexpr double kPi = 3.14159265358979323846;

// ── The modes ────────────────────────────────────────────────────────────────────────────────
enum class Enc : uint8_t { GBR, RGB, R36, R72, PD, BW };
struct ScanDef { double startMs, durMs; int npx; };
struct Mode {
    uint8_t index; const char* name; uint8_t vis; bool anyParity;
    int W, H, rows;                 // rows per sync line: 2 for PD (Y of two rows per line), else 1
    double lineMs, syncMs, syncOffMs, startExtraMs;   // a line starts at syncOffMs before its sync (Scottie: mid-line)
    Enc enc; int nScan; ScanDef scan[4];
    double sepMs;                   // Robot 36: its separator (1500 Hz = R-Y follows, 2300 Hz = B-Y)
    bool noVis;                     // may be started from its sync train alone (one per line clock)
    // ★ The line clock is read from the sync pulse's TRAILING edge (1200 → the 1500 Hz porch, the same on every line)
    //   wherever the pulse is not guarded by 1500 Hz on both sides: its leading edge follows the picture's last pixel,
    //   and how fast the frequency estimate crosses from white or from black differs by a sample — enough, on the bar
    //   card, to read a 3 ppm slant into a picture that has none. edgeMs = the porch length used (0: both edges).
    double edgeMs = 0;
};

std::vector<Mode> buildModes() {
    std::vector<Mode> v;
    auto martin = [&](uint8_t idx, const char* nm, uint8_t vis, double scan, int H, bool nv) {
        const double s = 4.862, p = 0.572;
        Mode m{idx, nm, vis, false, 320, H, 1, s + 4 * p + 3 * scan, s, 0, 0, Enc::GBR, 3,
               {{s + p, scan, 320}, {s + 2 * p + scan, scan, 320}, {s + 3 * p + 2 * scan, scan, 320}, {0, 0, 0}}, 0, nv};
        v.push_back(m);
    };
    auto scottie = [&](uint8_t idx, const char* nm, uint8_t vis, double scan) {
        // sep 1.5, G, sep 1.5, B, SYNC 9, porch 1.5, R — the line starts at the separator before green
        Mode m{idx, nm, vis, false, 320, 256, 1, 13.5 + 3 * scan, 9.0, 3.0 + 2 * scan, 9.0, Enc::GBR, 3,
               {{1.5, scan, 320}, {3.0 + scan, scan, 320}, {13.5 + 2 * scan, scan, 320}, {0, 0, 0}}, 0, true};
        v.push_back(m);
    };
    auto robot72 = [&](uint8_t idx, const char* nm, uint8_t vis, double y, int H) {
        const double c = y / 2;
        Mode m{idx, nm, vis, false, 320, H, 1, 24 + y + 2 * c, 9.0, 0, 0, Enc::R72, 3,
               {{12, y, 320}, {18 + y, c, 160}, {24 + y + c, c, 160}, {0, 0, 0}}, 0, true};
        v.push_back(m);
    };
    auto bw = [&](uint8_t idx, const char* nm, uint8_t vis, double sync, double scan, int H, bool anyPar, bool nv) {
        Mode m{idx, nm, vis, anyPar, 320, H, 1, sync + scan, sync, 0, 0, Enc::BW, 1,
               {{sync, scan, 320}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 0, nv};
        v.push_back(m);
    };
    auto pd = [&](uint8_t idx, const char* nm, uint8_t vis, double scan, int W, int H) {
        const double a = 22.08;
        Mode m{idx, nm, vis, false, W, H, 2, a + 4 * scan, 20.0, 0, 0, Enc::PD, 4,
               {{a, scan, W}, {a + scan, scan, W}, {a + 2 * scan, scan, W}, {a + 3 * scan, scan, W}}, 0, true};
        v.push_back(m);
    };
    auto pasokon = [&](uint8_t idx, const char* nm, uint8_t vis, double s, double p, double scan) {
        Mode m{idx, nm, vis, false, 640, 496, 1, s + 4 * p + 3 * scan, s, 0, 0, Enc::RGB, 3,
               {{s + p, scan, 640}, {s + 2 * p + scan, scan, 640}, {s + 3 * p + 2 * scan, scan, 640}, {0, 0, 0}}, 0, true};
        v.push_back(m);
    };
    auto wraase = [&](uint8_t idx, const char* nm, uint8_t vis, double r, double g) {
        const double a = 5.5225 + 0.5;
        Mode m{idx, nm, vis, false, 320, 256, 1, a + 2 * r + g, 5.5225, 0, 0, Enc::RGB, 3,
               {{a, r, 320}, {a + r, g, 320}, {a + r + g, r, 320}, {0, 0, 0}}, 0, true};
        v.push_back(m);
    };
    martin(1, "Martin M1", 44, 146.432, 256, true);
    martin(2, "Martin M2", 40, 73.216, 256, true);
    martin(3, "Martin M3", 36, 146.432, 128, false);     // Handbook table 4.4: M1's line, 128 lines
    martin(4, "Martin M4", 32, 73.216, 128, false);
    scottie(5, "Scottie S1", 60, 138.240);
    scottie(6, "Scottie S2", 56, 88.064);
    scottie(7, "Scottie DX", 76, 345.600);
    robot72(8, "Robot 72", 12, 138.0, 240);
    {   // Robot 36: sync 9, porch 3, Y 88, separator 4.5 (1500 = R-Y on this line, 2300 = B-Y), porch 1.5, chroma 44
        Mode m{9, "Robot 36", 8, false, 320, 240, 1, 150.0, 9.0, 0, 0, Enc::R36, 2,
               {{12, 88, 320}, {106, 44, 160}, {0, 0, 0}, {0, 0, 0}}, 100.0, true};
        v.push_back(m);
    }
    robot72(10, "Robot 24", 4, 88.0, 120);               // Handbook table 4.3: Robot 72's line at Y 88 / 44 / 44 ms
    bw(11, "Robot 24 B/W", 10, 7.0, 93.0, 240, false, false);   // Handbook table 4.1 (600 lpm)
    bw(12, "Robot 12 B/W", 6, 7.0, 93.0, 120, true, true);      // …taken with either parity
    bw(13, "Robot 8 B/W", 2, 10.0, 56.6667, 120, false, true);  // 900 lpm
    pd(14, "PD-50", 93, 91.520, 320, 256);
    pd(15, "PD-90", 99, 170.240, 320, 256);
    pd(16, "PD-120", 95, 121.600, 640, 496);
    pd(17, "PD-160", 98, 195.584, 512, 400);
    pd(18, "PD-180", 96, 183.040, 640, 496);
    pd(19, "PD-240", 97, 244.480, 640, 496);
    pd(20, "PD-290", 94, 228.800, 800, 616);
    pasokon(21, "Pasokon P3", 113, 5.208, 1.042, 133.333);
    pasokon(22, "Pasokon P5", 114, 7.813, 1.563, 200.000);
    pasokon(23, "Pasokon P7", 115, 10.417, 2.083, 266.666);
    wraase(24, "Wraase SC-2 120", 63, 117.3769, 234.7538);   // Handbook table 4.7: 126.175 lpm, R:G:B = 2:4:2
    wraase(25, "Wraase SC-2 180", 55, 235.0, 235.0);
    for (auto& m : v) {
        switch (m.enc) {
        case Enc::GBR: m.edgeMs = m.syncOffMs > 0 ? 1.0 : 0.0; break;   // Scottie: porch 1.5 after, blue before · Martin: 0.572 of 1500 both sides
        case Enc::RGB: m.edgeMs = m.syncMs < 5.4 ? 0.0 : 0.5; break;    // Pasokon: porch both sides · Wraase: porch 0.5 after
        case Enc::R36: case Enc::R72: case Enc::PD: m.edgeMs = 1.0; break;
        case Enc::BW: m.edgeMs = 0.0; break;
        }
    }
    return v;
}
const std::vector<Mode>& modes() { static const std::vector<Mode> m = buildModes(); return m; }

inline uint8_t clamp8(float v) { return (uint8_t)(v < 0.0f ? 0 : (v > 255.0f ? 255 : (int)(v + 0.5f))); }

// ── Tuning (see docs/v12/SSTV-V2.md: each was set on the synthetic matrix and the recordings) ───────────────
constexpr double kBandLo = 600.0, kBandHi = 2800.0;   // the analytic band-pass
constexpr double kAgcTau = 3.0;                       // s — the lag products' power normalisation
constexpr float  kPScale = 4096.0f;                   // int16 storage scale of a normalised lag product
#ifndef SSTV_QRATE
#define SSTV_QRATE 4
#endif
constexpr int    kQRate = SSTV_QRATE;                          // sync-score cells: one per 4 samples
constexpr float  kQUnit = 250.0f;                     // int units of q per sample in the prefix
constexpr double kSyncMid = 1350.0, kSyncSlope = 150.0;   // q: +1 at ≤ 1200 Hz, −1 at ≥ 1500 Hz
constexpr double kVisThresh = 0.40;                   // VIS header score to fire
constexpr double kConfirm = 0.30;                     // mean sync score over the first lines to start a picture
constexpr double kNoVisPeak = 0.45, kNoVisContrast = 0.35;   // a sync train with no VIS
constexpr double kEndMean = 0.08;                     // mean sync score under which a picture has ended
constexpr double kFitMin = 0.10;                      // the finished picture's fitted train must score this
constexpr double kHistoryS = 24.0;                    // audio kept while idle (the no-VIS search looks back over it)
constexpr double kNoVisWindowS = 14.0;

} // namespace

// ═════════════════════════════════════════════════════════════════════════════════════════════
struct SstvDecoder::Impl {
    SstvDecoder& o;
    double fsIn = 12000, fsI = 12000; int D = 1;
    bool autoSync = true, adaptive = true;

    // ── front end ──
    int nTaps = 0;
    std::vector<float> tapRe, tapIm;      // tap[k] multiplies x[n − (nTaps−1) + k]
    std::vector<float> xin;               // input history (float), xin[0] = absolute input index xBase
    int64_t xBase = 0, nextOut = 0;       // nextOut: input index of the next decimated output
    float zPrev[2] = {0, 0};
    std::vector<float> zb, pb;            // block scratch
    double agcE = -1.0;
    // ★ THE NOISE'S OWN LAG PRODUCT. Band-passed noise is correlated from one sample to the next: its lag product
    //   averages to N·r, r = the filter's normalised lag-one autocorrelation (≈ 0.9 at the band centre, 1700 Hz). Summed
    //   with the signal's, it pulls every frequency reading toward 1700 Hz — a 10 dB picture loses ~7 % of its contrast,
    //   a 3 dB one half of it, and a weak sync pulse reads several hundred Hz high. So the noise power is measured as the
    //   picture comes in (the M2M4 moment estimator: a constant-envelope signal in complex Gaussian noise has
    //   E|z|⁴ = A² + 4AN + 2N², E|z|² = A + N) and N·r is taken off every window sum before its angle.
    std::complex<double> rN{0, 0};
    static constexpr int kNSeg = 128;
    std::vector<float> nseg, aseg, gseg; int64_t nBase = 0;   // noise power (input units) per segment, and the normalisation then
    double nA2 = 0, nA4 = 0; int nCnt = 0;

    // ── stores (absolute P index m; P[m] = z[m]·z*[m−1]) ──
    std::vector<int16_t> ps; int64_t pBase = 0;                 // lag products, interleaved int16
    int64_t pEnd() const { return pBase + (int64_t)(ps.size() / 2); }
    std::vector<int32_t> qp; int64_t qBase = 0;                 // prefix of q cells; qp[0] at cell qBase
    int64_t qNext = 0;                                          // next P index whose q is to be computed
    double qAcc = 0; int qAccN = 0;
    int Ws = 13, Wh = 6;                                        // the 1 ms window of the sync score
    double qDelta = 0;                                          // mistuning the sync score assumes

    // ── VIS: 1 ms frames of Σp and Σ|p| (cumulative), absolute frame index ──
    int F = 12;
    std::vector<double> cRe, cIm, cA; int64_t fBase = 0;       // cumulative to the START of frame fBase + i
    double fRe = 0, fIm = 0, fA = 0; int fN = 0; int64_t fCur = 0;
    double visBest = -1; int64_t visBestT = 0; double visBestDelta = 0; float visBestBits[8] = {0};
    int64_t visMuteUntil = 0;

    // ── state ──
    enum class St { Idle, Confirm, Play } st = St::Idle;
    int64_t historyFrom = 0;              // P index before which the no-VIS search does not look (last picture's end)
    int64_t nextNoVis = 0;

    struct Cand { const Mode* m; double prior; };
    std::vector<Cand> cands; double confPhi0 = 0; double confDelta = 0; int confTries = 0; bool confFromVis = true;

    struct Pic {
        const Mode* m = nullptr;
        double phi = 0, P = 0, P0 = 0;    // line l starts at phi + l·P (P index units)
        int nLines = 0, next = 0;         // sync lines in the frame; next line to render
        std::vector<double> liveT;        // where each line was drawn live
        std::vector<float> ev;            // each line's sync score
        double delta = 0; std::complex<double> syncAcc{0, 0};
        int rowsSent = 0;
        int64_t start = 0;
        int lastFit = 0;
        // Robot 36: every line's channels (Y, chroma) and which chroma it carries
        std::vector<std::vector<float>> r36y, r36c; std::vector<float> r36kind; double r36vote = 0;
        double snr = 99;
    } pic;

    // scratch
    std::vector<float> preRe, preIm, sRe, sIm, vals[4], tmpA;
    std::vector<uint8_t> rowBuf;

    Impl(SstvDecoder& owner, double fs, bool as, bool ad) : o(owner), fsIn(fs > 1000 ? fs : 12000), autoSync(as), adaptive(ad) {
        D = std::max(1, (int)std::lround(fsIn / 12000.0));
        fsI = fsIn / D;
        // Kaiser-windowed analytic band-pass (β 6, ~4 ms), centred on the SSTV band
        nTaps = (int)std::lround(fsIn * 0.004) | 1;
        const double fc = 0.5 * (kBandLo + kBandHi), bw = 0.5 * (kBandHi - kBandLo), beta = 6.0;
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        const double c = (nTaps - 1) / 2.0;
        tapRe.resize(nTaps); tapIm.resize(nTaps);
        double g = 0;
        std::vector<double> lp(nTaps);
        for (int j = 0; j < nTaps; j++) {
            const double k = j - c, r = k / c;
            const double w = i0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / i0(beta);
            lp[j] = w * (k == 0 ? 2 * bw / fsIn : std::sin(2 * kPi * bw / fsIn * k) / (kPi * k));
            g += lp[j];
        }
        for (int j = 0; j < nTaps; j++) {   // h[j] (multiplies x[n−j]) = lp · e^{jω(j−c)}; stored reversed
            const double ph = 2 * kPi * fc / fsIn * (j - c);
            tapRe[nTaps - 1 - j] = (float)(lp[j] / g * std::cos(ph));
            tapIm[nTaps - 1 - j] = (float)(lp[j] / g * std::sin(ph));
        }
        {   // the band-pass's lag-one (D input samples) noise autocorrelation, normalised
            std::complex<double> num(0, 0); double den = 0;
            auto h = [&](int j) { return std::complex<double>(tapRe[nTaps - 1 - j], tapIm[nTaps - 1 - j]); };
            for (int j = 0; j < nTaps; j++) { den += std::norm(h(j)); if (j - D >= 0) num += h(j) * std::conj(h(j - D)); }
            rN = num / den;
        }
        xin.assign(nTaps - 1, 0.0f); xBase = -(nTaps - 1); nextOut = 0;
        F = std::max(1, (int)std::lround(fsI / 1000.0));
        Ws = std::max(3, (int)std::lround(fsI * 0.001) | 1); Wh = (Ws - 1) / 2;
        cRe.assign(1, 0.0); cIm.assign(1, 0.0); cA.assign(1, 0.0);
        qp.assign(1, 0);
        status("Waiting for signal...");
    }

    void status(const std::string& s) { if (o.onStatus) o.onStatus(s); }

    // ═══ Front end ═══════════════════════════════════════════════════════════════════════════
    void feed(const int16_t* pcm, int n) {
        const size_t old = xin.size();
        xin.resize(old + n);
        for (int i = 0; i < n; i++) xin[old + i] = pcm[i] * (1.0f / 32768.0f);
        const int64_t xEnd = xBase + (int64_t)xin.size();
        // outputs at nextOut, nextOut + D, … while the window is complete
        zb.resize(2);
        zb[0] = zPrev[0]; zb[1] = zPrev[1];
        while (nextOut < xEnd) {
            const int64_t off = nextOut - (nTaps - 1) - xBase;
            const float* x = &xin[(size_t)off];
            zb.push_back(vibedsp::dotReal(tapRe.data(), x, nTaps));
            zb.push_back(vibedsp::dotReal(tapIm.data(), x, nTaps));
            nextOut += D;
        }
        // drop consumed input
        const int64_t keepFrom = nextOut - (nTaps - 1);
        if (keepFrom > xBase) { const size_t k = (size_t)(keepFrom - xBase); xin.erase(xin.begin(), xin.begin() + std::min(k, xin.size())); xBase = keepFrom; }
        const int nz = (int)zb.size() / 2 - 1;
        if (nz <= 0) return;
        pb.resize((size_t)nz * 2);
        const float e = sstvk::lagProduct(zb.data(), pb.data(), nz);
        zPrev[0] = zb[(size_t)nz * 2]; zPrev[1] = zb[(size_t)nz * 2 + 1];
        // slow power normalisation: |p| ≈ |z|² / mean|z|²
        const double eb = e / nz + 1e-30;
        // ★ fast up (20 ms), slow down (kAgcTau): a picture arriving out of quiet band noise is 20–30 dB up on it, and
        //   the int16 store would clip its products for seconds while a slow average caught up
        if (agcE < 0) agcE = eb;
        else agcE += (1.0 - std::exp(-nz / ((eb > agcE ? 0.02 : kAgcTau) * fsI))) * (eb - agcE);
        const float g = (float)(1.0 / agcE);
        const size_t s0 = ps.size();
        for (int i = 0; i < nz; i++) {   // the noise power, by M2M4 over each kNSeg samples
            const double a = (zb[2 * i + 2] * zb[2 * i + 2] + zb[2 * i + 3] * zb[2 * i + 3]);
            nA2 += a; nA4 += a * a;
            if (++nCnt == kNSeg) {
                const double m2 = nA2 / kNSeg, m4 = nA4 / kNSeg;
                const double A = std::sqrt(std::max(0.0, 2 * m2 * m2 - m4));
                nseg.push_back((float)std::max(0.0, m2 - A)); aseg.push_back((float)A); gseg.push_back(g);
                nA2 = nA4 = 0; nCnt = 0;
            }
        }
        ps.resize(s0 + (size_t)nz * 2);
        for (int i = 0; i < nz * 2; i++) {
            const float v = pb[i] * g * kPScale;
            ps[s0 + i] = (int16_t)(v > 32767.f ? 32767 : (v < -32767.f ? -32767 : (int)std::lrint(v)));
        }
        // VIS frames (from the quantised values, as everything else sees them)
        for (int i = 0; i < nz; i++) {
            const float re = ps[s0 + 2 * i] * (1.0f / kPScale), im = ps[s0 + 2 * i + 1] * (1.0f / kPScale);
            fRe += re; fIm += im; fA += std::sqrt(re * re + im * im);
            if (++fN == F) {
                cRe.push_back(cRe.back() + fRe); cIm.push_back(cIm.back() + fIm); cA.push_back(cA.back() + fA);
                fRe = fIm = fA = 0; fN = 0; fCur++;
                onFrame();
            }
        }
        advanceQ();
    }

    // ── the sync score q, its prefix by cells of kQRate samples ──
    void advanceQ() {
        const int64_t hi = pEnd() - Wh;          // q[i] needs p up to i + Wh
        if (hi <= qNext) return;
        const int64_t lo = qNext;
        const int n = (int)(hi - lo);
        // window sums over [i − Wh, i + Wh] from a local prefix
        const int64_t a0 = std::max(pBase, lo - Wh);
        const int m = (int)(hi + Wh - a0);
        preRe.resize(m + 1); preIm.resize(m + 1); tmpA.resize(m + 1);
        double r = 0, im = 0, ab = 0;
        preRe[0] = preIm[0] = tmpA[0] = 0;
        for (int k = 0; k < m; k++) {
            const size_t j = (size_t)(a0 - pBase + k) * 2;
            const float x = ps[j] * (1.0f / kPScale), y = ps[j + 1] * (1.0f / kPScale);
            r += x; im += y; ab += std::sqrt(x * x + y * y);
            preRe[k + 1] = (float)r; preIm[k + 1] = (float)im; tmpA[k + 1] = (float)ab;
        }
        sRe.resize(n); sIm.resize(n); vals[0].resize(n); vals[1].resize(n);
        const double nNow = noiseAt((double)lo, 0.5 * fsI), nAbs = nNow + 1e-6;
        const std::complex<double> nb = nNow * rN;
        for (int i = 0; i < n; i++) {
            const int64_t c = lo + i;
            const int a = (int)(std::max(a0, c - Wh) - a0), b = (int)(std::min(hi + Wh, c + Wh + 1) - a0);
            sRe[i] = preRe[b] - preRe[a] - (float)((b - a) * nb.real()); sIm[i] = preIm[b] - preIm[a] - (float)((b - a) * nb.imag());
            vals[1][i] = tmpA[b] - tmpA[a] + (float)((b - a) * nAbs);   // + the noise's own: silence or noise scores ~0, not ±1
        }
        sstvk::syncScore(sRe.data(), sIm.data(), vals[1].data(), vals[0].data(), n,
                         (float)(fsI / (2 * kPi)), (float)(kSyncMid + qDelta), (float)(1.0 / kSyncSlope));
        for (int i = 0; i < n; i++) {
            qAcc += vals[0][i];
            if (++qAccN == kQRate) {
                qp.push_back(qp.back() + (int32_t)std::lround(qAcc * kQUnit));
                qAcc = 0; qAccN = 0;
            }
        }
        qNext = hi;
    }

    /** The noise power (normalised units) around P index t: the mean of the segments within ±half. */
    double noiseAt(double t, double half) const {
        if (nseg.empty()) return 0;
        int64_t a = (int64_t)std::floor((t - half) / kNSeg) - nBase, b = (int64_t)std::floor((t + half) / kNSeg) - nBase + 1;
        a = std::max<int64_t>(0, a); b = std::min<int64_t>((int64_t)nseg.size(), b);
        if (b <= a) { a = std::max<int64_t>(0, (int64_t)nseg.size() - 8); b = (int64_t)nseg.size(); }
        double s = 0; for (int64_t k = a; k < b; k++) s += nseg[(size_t)k];
        // in the lag products' units at t (the normalisation may have moved since: a picture out of quiet noise)
        const int64_t c = std::max<int64_t>(0, std::min<int64_t>((int64_t)gseg.size() - 1, (int64_t)std::floor(t / kNSeg) - nBase));
        return s / (double)(b - a) * gseg[(size_t)c];
    }
    /** The signal-to-noise ratio (dB, in the band-pass) around t: mean signal power over mean noise power, ±half. */
    double snrAt(double t, double half) const {
        if (nseg.empty()) return 99;
        int64_t a = std::max<int64_t>(0, (int64_t)std::floor((t - half) / kNSeg) - nBase);
        int64_t b = std::min<int64_t>((int64_t)nseg.size(), (int64_t)std::floor((t + half) / kNSeg) - nBase + 1);
        if (b <= a) return 99;
        double A = 0, N = 0; for (int64_t k = a; k < b; k++) { A += aseg[(size_t)k]; N += nseg[(size_t)k]; }
        return N > 0 ? 10.0 * std::log10(std::max(1e-3, A / N)) : 99;
    }
    /** ∫q from the store's start to t (P index units, fractional), in q·samples·kQUnit. */
    inline double Qf(double t) const {
        const double c = t / kQRate;
        double j = std::floor(c);
        int64_t jr = (int64_t)j - qBase;
        const int64_t nc = (int64_t)qp.size() - 1;
        if (jr < 0) return qp[0];
        if (jr >= nc) return qp[(size_t)nc];
        return qp[(size_t)jr] + (c - j) * (qp[(size_t)jr + 1] - qp[(size_t)jr]);
    }
    /** The sync score of a pulse of `len` samples starting at t: −1 … +1. */
    inline double eAt(double t, double len) const { return (Qf(t + len) - Qf(t)) / (kQUnit * len); }
    /** The line-clock template: the second half of the pulse against the porch after it (edge > 0), or the whole pulse. */
    inline double eSync(double t, double len, double edge) const {
        if (edge <= 0) return eAt(t, len);
        const double h = 0.5 * len;
        return (Qf(t + len) - Qf(t + h) - (Qf(t + len + edge) - Qf(t + len))) / (kQUnit * (h + edge));
    }
    double qAvailable() const { return (double)(qBase + (int64_t)qp.size() - 1) * kQRate; }

    double ms2s(double ms) const { return ms * 1e-3 * fsI; }

    // ═══ VIS ════════════════════════════════════════════════════════════════════════════════
    struct El { double f, rho; };
    El frames(int64_t a, int64_t b) const {   // absolute frames [a, b)
        const int64_t ia = a - fBase, ib = b - fBase;
        if (ia < 0 || ib >= (int64_t)cRe.size() || ib <= ia) return {0, 0};
        const std::complex<double> nb = noiseAt(0.5 * (a + b) * F, 0.5 * fsI) * rN * (double)((b - a) * F);
        const double re = cRe[ib] - cRe[ia] - nb.real(), im = cIm[ib] - cIm[ia] - nb.imag(), A = cA[ib] - cA[ia];
        return { std::atan2(im, re) * fsI / (2 * kPi), A > 0 ? std::sqrt(re * re + im * im) / A : 0 };
    }
    /** The header score with its start bit at frame T (1 ms frames). */
    double visScore(int64_t T, double& delta, float bits[8]) const {
        const El L = frames(T - 285, T - 15);
        if (L.rho < 0.25) return -1;
        delta = L.f - 1900.0;
        if (std::fabs(delta) > 250) return -1;
        double s = L.rho;
        auto near = [&](const El& e, double target) {
            const double err = (e.f - delta - target) / 70.0;
            return e.rho * (1.0 - std::min(2.0, err * err));
        };
        const El st = frames(T + 5, T + 25), sp = frames(T + 275, T + 295);
        s += 2.0 * (near(st, 1200) + near(sp, 1200));   // the start and stop bits pin the timing: a header read one bit
                                                         // early or late still finds 1100/1300 Hz in every bit slot
        for (int k = 0; k < 8; k++) {
            const El b = frames(T + 35 + 30 * k, T + 55 + 30 * k);
            const double d = b.f - delta - 1200.0;                 // −100 = a one (1100 Hz), +100 = a zero
            const double err = (std::fabs(d) - 100.0) / 70.0;
            s += b.rho * (1.0 - std::min(2.0, err * err));
            bits[k] = (float)(b.rho * std::max(-1.5, std::min(1.5, -d / 100.0)));
        }
        return s / 13.0;
    }
    void onFrame() {
        // keep ~1.4 s of frames
        if ((int64_t)cRe.size() > 2600) {
            const size_t k = cRe.size() - 1400;
            cRe.erase(cRe.begin(), cRe.begin() + k); cIm.erase(cIm.begin(), cIm.begin() + k); cA.erase(cA.begin(), cA.begin() + k);
            fBase += (int64_t)k;
        }
        const int64_t T = fCur - 300;
        if (T - 285 < fBase || T < visMuteUntil) { tick(); return; }
        double delta = 0; float bits[8];
        const double s = visScore(T, delta, bits);
        if (s >= kVisThresh && s > visBest) { visBest = s; visBestT = T; visBestDelta = delta; std::memcpy(visBestBits, bits, sizeof bits); }
        if (visBest >= kVisThresh && T - visBestT > 45) {   // past the next bit's alignment
            const int64_t t = visBestT; const double dl = visBestDelta; float b[8]; std::memcpy(b, visBestBits, sizeof b);
            visBest = -1; visMuteUntil = t + 400;
            onVis(t, dl, b);
        }
        tick();
    }

    // ═══ Mode candidates from a VIS (soft, over the valid codes) ═══════════════════════════════
    void onVis(int64_t T, double delta, const float bits[8]) {
        const int64_t tP = T * F;                            // the start bit, P index
        if (st == St::Play) {
            // A header mid-picture ends it — unless the picture's own sync train runs straight through it (then the
            // "header" was picture content).
            const Mode& m = *pic.m;
            const double so = ms2s(m.syncOffMs) * (pic.P / pic.P0), Ls = ms2s(m.syncMs);
            double sum = 0; int n = 0;
            for (int l = 0; l < pic.nLines; l++) {
                const double t = pic.phi + l * pic.P + so;
                if (t < tP - ms2s(600) || t > tP + ms2s(290)) continue;
                if (t + Ls > qAvailable()) break;
                sum += eSync(t, Ls, ms2s(m.edgeMs)); n++;
            }
            if (n && sum / n > 0.25) return;
            finishPicture((int64_t)(tP - ms2s(610)));
        } else if (st == St::Confirm) {
            if (!confFromVis) { st = St::Idle; }
            else return;
        }
        struct Sc { const Mode* m; double metric; };
        std::vector<Sc> sc;
        for (auto& m : modes()) {
            for (int par = 0; par < 2; par++) {
                int ones = 0;
                for (int k = 0; k < 7; k++) ones += (m.vis >> k) & 1;
                int pbit = ones & 1;                          // even parity
                if (par) { if (!m.anyParity) continue; pbit ^= 1; }
                double met = 0;
                for (int k = 0; k < 7; k++) met += bits[k] * (((m.vis >> k) & 1) ? 1.0 : -1.0);
                met += bits[7] * (pbit ? 1.0 : -1.0);
                sc.push_back({&m, met});
            }
        }
        std::sort(sc.begin(), sc.end(), [](const Sc& a, const Sc& b) { return a.metric > b.metric; });
        cands.clear();
        double tot = 0; for (int k = 0; k < 8; k++) tot += std::fabs(bits[k]);
        for (auto& s : sc) {
            if ((int)cands.size() >= 4) break;
            bool dup = false; for (auto& c : cands) if (c.m == s.m) dup = true;
            if (dup) continue;
            if (!cands.empty() && s.metric < sc[0].metric - 0.8 * tot) break;
            cands.push_back({s.m, (s.metric - sc[0].metric) / std::max(1e-6, tot)});
        }
        if (cands.empty()) return;
        if (o.onMode) o.onMode(cands[0].m->index, cands[0].m->name);
        status(std::string("Decoding ") + cands[0].m->name + "...");
        confPhi0 = (double)tP + ms2s(300.0); confDelta = delta; confTries = 0; confFromVis = true;
        st = St::Confirm;
        if (std::fabs(delta - qDelta) > 15) { qDelta = delta; }
    }

    // ═══ Line-clock fitting: the straight line through the sync-pulse train ══════════════════════
    /** Mean sync score of lines [a, b) for line 0 at phi, period P — over the whole pulse, or (edge) the template that
     *  times the pulse by its trailing edge (see Mode::edgeMs). */
    double train(const Mode& m, double phi, double P, double P0, int a, int b, bool edge = false) const {
        const double sc = P / P0, so = ms2s(m.syncOffMs) * sc, Ls = ms2s(m.syncMs) * sc, ed = edge ? ms2s(m.edgeMs) * sc : 0.0;
        double s = 0;
        for (int l = a; l < b; l++) s += eSync(phi + l * P + so, Ls, ed);
        return b > a ? s / (b - a) : -1;
    }
    /** The straight line through the sync-pulse train of lines [a, b): a grid search over (phase, period) — a Hough
     *  transform of the train, with the phase taken at the middle line so the two are nearly independent — on the whole-
     *  pulse score (a basin as wide as the pulse), refined by halving steps; then, where the mode has a porch to time
     *  it by, the same on the trailing-edge template from there. t_mid ∈ ±rT, P ∈ ±rPppm of P0 around the start. Returns
     *  the whole-pulse score (what the thresholds are set on). */
    double fit(const Mode& m, double& phi, double& P, double P0, int a, int b, double rT, double rPppm, bool fixP) const {
        const double Ls = ms2s(m.syncMs);
        const double lm = 0.5 * (a + b - 1);
        double tMid = phi + lm * P, Pc = P;
        const double rP = fixP ? 0 : P0 * rPppm * 1e-6;
        const double dP0 = fixP ? 0 : std::max(1e-4, Ls / (4.0 * std::max(1, b - a)));
        double dT = std::max(0.5, Ls / 4), dP = dP0;
        double best = -1e9, bT = tMid, bP = Pc;
        auto eval = [&](double tm, double Pp, bool edge) { return train(m, tm - lm * Pp, Pp, P0, a, b, edge); };
        const int nT = (int)std::ceil(rT / dT), nP = fixP ? 0 : (int)std::ceil(rP / dP);
        for (int i = -nP; i <= nP; i++) for (int j = -nT; j <= nT; j++) {
            const double Pp = Pc + i * dP, tm = tMid + j * dT;
            const double s = eval(tm, Pp, false);
            if (s > best) { best = s; bT = tm; bP = Pp; }
        }
        auto refine = [&](double& sc, int iters, bool edge) {
            for (int it = 0; it < iters; it++) {
                dT *= 0.5; dP *= 0.5;
                double nb = sc, nT2 = bT, nP2 = bP;
                for (int i = (fixP ? 0 : -1); i <= (fixP ? 0 : 1); i++) for (int j = -1; j <= 1; j++) {
                    if (!i && !j) continue;
                    const double s = eval(bT + j * dT, bP + i * dP, edge);
                    if (s > nb) { nb = s; nT2 = bT + j * dT; nP2 = bP + i * dP; }
                }
                sc = nb; bT = nT2; bP = nP2;
            }
        };
        refine(best, 6, false);
        const double boxScore = best;
        if (m.edgeMs > 0) {
            // the trailing edge: a local grid (one sample, ±2 period steps), then halving
            const double rE = ms2s(m.edgeMs) + ms2s(1.0);
            const double cT = bT, cP = bP;
            double eb = -1e9;
            const int nE = (int)std::ceil(rE), nQ = fixP ? 0 : 2;
            for (int i = -nQ; i <= nQ; i++) for (int j = -nE; j <= nE; j++) {
                const double s = eval(cT + j, cP + i * dP0, true);
                if (s > eb) { eb = s; bT = cT + j; bP = cP + i * dP0; }
            }
            dT = 1.0; dP = dP0;
            refine(eb, 6, true);
        }
        P = bP; phi = bT - lm * bP;
        return boxScore;
    }

    // ═══ The main state machine, after every frame ═══════════════════════════════════════════
    void tick() {
        if (st == St::Confirm) confirmStep();
        if (st == St::Play) playStep();
        if (st == St::Idle) idleStep();
    }

    int confirmLines(const Mode& m) const { return std::max(4, std::min(12, (int)std::ceil(2.0 / (m.lineMs * 1e-3)))); }

    void confirmStep() {
        // every candidate's first lines must be in the sync score
        double need = 0;
        for (auto& c : cands) {
            const int K = confirmLines(*c.m) * (confTries + 1);
            need = std::max(need, confPhi0 + ms2s(c.m->startExtraMs + 45.0) + K * ms2s(c.m->lineMs) + ms2s(c.m->syncMs));
        }
        if (qAvailable() < need) return;
        double best = -1e9, bPhi = 0; const Mode* bm = nullptr;
        for (auto& c : cands) {
            const Mode& m = *c.m;
            const int K = confirmLines(m) * (confTries + 1);
            const double P0 = ms2s(m.lineMs);
            double phi = confPhi0 + ms2s(m.startExtraMs), P = P0;
            const double s = fit(m, phi, P, P0, 0, K, ms2s(40.0), 0, true);
            const double total = s + 1.0 * c.prior;
            if (total > best) { best = total; bPhi = phi; bm = &m; }
        }
        if (std::getenv("SSTV_RX_DEBUG")) std::fprintf(stderr, "confirm: phi0 %.0f (%.3f s) best %.3f phi %.0f (%.3f s) %s\n", confPhi0, confPhi0 / fsI, best, bPhi, bPhi / fsI, bm ? bm->name : "-");
        if (bm && best >= kConfirm) {
            if (bm != cands[0].m) {   // the sync spacing overruled the header's first reading (a bit read wrong)
                if (o.onMode) o.onMode(bm->index, bm->name);
                status(std::string("Decoding ") + bm->name + "...");
            }
            startPicture(*bm, bPhi, ms2s(bm->lineMs), 0, confDelta);
            return;
        }
        if (++confTries >= 2) {
            status(std::string("ignored a ") + cands[0].m->name + " VIS \xe2\x80\x94 no picture followed");
            st = St::Idle;
        }
    }

    // ═══ No VIS: a picture found by its sync train ═════════════════════════════════════════════
    void idleStep() {
        // keep the history bounded
        const int64_t keep = pEnd() - (int64_t)(kHistoryS * fsI);
        if (keep > pBase + (int64_t)(8 * fsI)) trimBefore(keep);
        if (pEnd() < nextNoVis) return;
        nextNoVis = pEnd() + (int64_t)(1.5 * fsI);
        noVisSearch();
    }
    void noVisSearch() {
        const double tEnd = std::min(qAvailable(), (double)pEnd()) - ms2s(25);
        const double tStart = std::max({tEnd - kNoVisWindowS * fsI, (double)historyFrom, (double)pBase + ms2s(30)});
        if (tEnd - tStart < 4.0 * fsI) return;
        // the sync score on a 1 ms grid, per pulse length
        const double step = fsI / 1000.0;
        const int nG = (int)((tEnd - tStart) / step);
        struct Gr { double Ls; std::vector<float> e; };
        std::vector<Gr> grids;
        auto gridFor = [&](double Ls) -> const std::vector<float>& {
            for (auto& g : grids) if (std::fabs(g.Ls - Ls) < 0.5) return g.e;
            grids.push_back({Ls, std::vector<float>(nG)});
            auto& e = grids.back().e;
            for (int i = 0; i < nG; i++) e[i] = (float)eAt(tStart + i * step, Ls);
            return e;
        };
        // a quick gate: any sync-like pulses at all?
        {
            const auto& e = gridFor(ms2s(4.862));
            int hits = 0; for (int i = 0; i < nG; i += 3) if (e[i] > 0.4f) hits++;
            if (hits < 6) return;
        }
        double bestScore = 0; const Mode* bm = nullptr; double bPhase = 0, bP = 0; int bLines = 0;
        for (auto& m : modes()) {
            if (!m.noVis) continue;
            const double Ls = ms2s(m.syncMs), P0 = ms2s(m.lineMs);
            const int nL = (int)((tEnd - tStart - Ls) / P0);
            const int minL = std::max(6, (int)std::ceil(4.0 * fsI / P0));
            if (nL < minL) continue;
            const auto& e = gridFor(Ls);
            for (int ei = -2; ei <= 2; ei++) {
                const double P = P0 * (1.0 - ei * 600e-6);
                const int nb = (int)(P / step);
                std::vector<float> fold(nb, 0.0f);
                for (int l = 0; l < nL; l++) {
                    const int off = (int)std::lround(l * P / step);
                    const int lim = std::min(nb, nG - off);
                    const float* src = &e[off];
                    for (int b = 0; b < lim; b++) fold[b] += src[b];
                }
                int pk = 0; for (int b = 1; b < nb; b++) if (fold[b] > fold[pk]) pk = b;
                const double peak = fold[pk] / nL;
                const int guard = (int)std::ceil(2.0 * Ls / step) + 2;
                double second = -1;
                for (int b = 0; b < nb; b++) {
                    int d = std::abs(b - pk); d = std::min(d, nb - d);
                    if (d > guard) second = std::max(second, (double)fold[b] / nL);
                }
                if (peak >= kNoVisPeak && peak - second >= kNoVisContrast) {
                    const double score = (peak - std::max(0.0, second)) * std::sqrt((double)nL);
                    if (score > bestScore) { bestScore = score; bm = &m; bPhase = tStart + pk * step; bP = P; bLines = nL; }
                }
            }
        }
        if (!bm) return;
        const Mode& m = *bm;
        const double P0 = ms2s(m.lineMs), so = ms2s(m.syncOffMs), Ls = ms2s(m.syncMs);
        // the train's line clock over the window, then walk back to where the picture began
        double phi = bPhase - so, P = bP;           // line 0 = the first line in the window
        fit(m, phi, P, P0, 0, bLines, Ls, 1500, false);
        int back = 0;
        for (;;) {
            const double t = phi - (back + 1) * P + so;
            if (t < std::max((double)historyFrom, (double)pBase + Wh)) break;
            const double e1 = eAt(t, Ls), e2 = (t - P >= historyFrom) ? eAt(t - P, Ls) : -1;
            if (!(e1 >= 0.25 || (e1 > -0.3 && e2 >= 0.35))) break;   // a pulse, or one faded pulse in a train that goes on
            back++;
        }
        phi -= back * P;
        // …and forward past lines with no pulse (the window may begin before the transmission did)
        if (!back) {
            int fwd = 0;
            while (fwd < bLines - 2) {
                const double t = phi + fwd * P + so;
                if (eAt(t, Ls) >= 0.25 && eAt(t + P, Ls) >= 0.25) break;
                fwd++;
            }
            phi += fwd * P;
            if (std::getenv("SSTV_RX_DEBUG")) std::fprintf(stderr, "novis fwd %d\n", fwd);
        }
        if (std::getenv("SSTV_RX_DEBUG")) { std::fprintf(stderr, "novis %s back %d phi %.3f s P %.2f (P0 %.2f) tStart %.3f\n", m.name, back, phi / fsI, P, P0, tStart / fsI);
            for (int k = -3; k < 4; k++) std::fprintf(stderr, "  line %d e %.3f\n", k, eAt(phi + k * P + so, Ls)); }
        if (o.onMode) o.onMode(m.index, m.name);
        status(std::string("Decoding ") + m.name + "...");
        startPicture(m, phi, P, 0, 0.0);
    }

    // ═══ The picture ═══════════════════════════════════════════════════════════════════════════
    void startPicture(const Mode& m, double phi, double P, int, double delta) {
        pic = Pic();
        pic.m = &m; pic.phi = phi; pic.P = P; pic.P0 = ms2s(m.lineMs);
        pic.nLines = m.H / m.rows; pic.delta = delta;
        pic.liveT.assign(pic.nLines, 0); pic.ev.assign(pic.nLines, -1);
        pic.start = (int64_t)phi;
        if (m.enc == Enc::R36) { pic.r36y.resize(pic.nLines); pic.r36c.resize(pic.nLines); pic.r36kind.assign(pic.nLines, -1); }
        // the mistuning from the first lines' sync pulses
        {
            std::complex<double> acc(0, 0);
            const int K = std::min(pic.nLines, confirmLines(m));
            for (int l = 0; l < K; l++) acc += syncSum(l, phi, P);
            if (std::abs(acc) > 0) {
                const double d = std::arg(acc) * fsI / (2 * kPi) - 1200.0;
                if (std::fabs(d) < 250) pic.delta = d;
                pic.syncAcc = acc;
            }
        }
        st = St::Play;
        if (o.onSync) o.onSync();
        if (o.onImageStart) o.onImageStart(m.W, m.H);
        playStep();
    }
    /** Σp over the middle of line l's sync pulse — its frequency is 1200 Hz plus the mistuning. */
    std::complex<double> syncSum(int l, double phi, double P) const {
        const Mode& m = *pic.m;
        const double sc = P / pic.P0, t = phi + l * P + ms2s(m.syncOffMs) * sc, Ls = ms2s(m.syncMs) * sc;
        const int64_t a = (int64_t)std::ceil(t + 0.25 * Ls), b = (int64_t)std::floor(t + 0.75 * Ls);
        double re = 0, im = 0;
        int64_t n = 0;
        for (int64_t k = std::max(a, pBase); k < std::min(b, pEnd()); k++) { re += ps[(size_t)(k - pBase) * 2]; im += ps[(size_t)(k - pBase) * 2 + 1]; n++; }
        const std::complex<double> nb = noiseAt(t, 0.5 * fsI) * rN * (double)n * (double)kPScale;
        return {re - nb.real(), im - nb.imag()};
    }

    /** Render one scan: npx pixels spread over [t0, t0 + dur), into out (frequency mapped 1500→0, 2300→255). */
    void renderScan(double t0, double dur, int npx, double ext, float* out) {
        const int64_t lo = (int64_t)std::floor(t0 - ext) - 1, hi = (int64_t)std::ceil(t0 + dur + ext) + 1;
        const int m = (int)(hi - lo);
        preRe.resize(m + 1); preIm.resize(m + 1); tmpA.resize((size_t)m * 2);
        // the stored products over the span (zero outside the store)
        const int64_t a = std::max(lo, pBase), b = std::min(hi, pEnd());
        std::fill(tmpA.begin(), tmpA.end(), 0.0f);
        if (b > a) sstvk::i16ToF32(&ps[(size_t)(a - pBase) * 2], &tmpA[(size_t)(a - lo) * 2], (int)(b - a) * 2, 1.0f / kPScale);
        float r = 0, im = 0; preRe[0] = preIm[0] = 0;
        for (int k = 0; k < m; k++) { r += tmpA[2 * k]; im += tmpA[2 * k + 1]; preRe[k + 1] = r; preIm[k + 1] = im; }
        auto pre = [&](double x, float& pr, float& pi) {   // ∫ from lo to x
            x -= lo; if (x < 0) x = 0; if (x > m) x = m;
            const int k = std::min(m - 1, (int)x); const float f = (float)(x - k);
            pr = preRe[k] + f * tmpA[2 * k]; pi = preIm[k] + f * tmpA[2 * k + 1];
        };
        sRe.resize(npx); sIm.resize(npx);
        const double dp = dur / npx;
        const std::complex<double> nbs = noiseAt(t0 + 0.5 * dur, 0.5 * fsI) * rN;
        const float nRe = (float)nbs.real(), nIm = (float)nbs.imag(), wl = (float)(dp + 2 * ext);
        float ar, ai; pre(t0 - ext, ar, ai);
        for (int i = 0; i < npx; i++) {
            float br, bi, cr, ci;
            pre(t0 + (i + 1) * dp + ext, br, bi);
            if (ext > 0) pre(t0 + i * dp - ext, cr, ci); else { cr = ar; ci = ai; }
            sRe[i] = br - cr - wl * nRe; sIm[i] = bi - ci - wl * nIm;
            ar = br; ai = bi;
            if (ext > 0) pre(t0 + (i + 1) * dp - ext, ar, ai);
        }
        sstvk::pixelValues(sRe.data(), sIm.data(), out, npx, (float)(fsI / (2 * kPi)), (float)(1500.0 + pic.delta), 255.0f / 800.0f);
    }
    /** The window widening for a weak picture (adaptive): 0 … 0.5 pixel each side. */
    double extFor(double dp) const {
        if (!adaptive) return 0;
        static const double k0 = std::getenv("SSTV_K0") ? std::atof(std::getenv("SSTV_K0")) : 26.0;
        static const double k1 = std::getenv("SSTV_K1") ? std::atof(std::getenv("SSTV_K1")) : 0.5;
        static const double ka = std::getenv("SSTV_KA") ? std::atof(std::getenv("SSTV_KA")) : 0.03;
        double wmin = std::max(0.0, (k0 - pic.snr) * k1) * (fsI / 12000.0);
        // ★ PD-120 and Pasokon P3 send pixels shorter (≤ 0.21 ms) than the SSB channel can carry as FM; a window under
        //   ~0.33 ms adds noise and no detail (measured: no loss at 30 dB, the bar colours 8.6 → <8 levels at 20 dB)
        if (dp < 2.6 * fsI / 12000.0) wmin = std::max(wmin, 4.0 * fsI / 12000.0);
        const double alpha = 1.0 + std::max(0.0, (k0 - pic.snr) * ka);
        const double w = std::max({dp, wmin, dp * alpha});
        return 0.5 * (w - dp);
    }

    /** Draw line l with line 0 at phi, period P: channels into vals[], then the rows out. */
    void drawLine(int l, double phi, double P) {
        const Mode& m = *pic.m;
        const double sc = P / pic.P0, t = phi + l * P;
        for (int s = 0; s < m.nScan; s++) {
            vals[s].resize(m.scan[s].npx);
            const double dur = ms2s(m.scan[s].durMs) * sc;
            renderScan(t + ms2s(m.scan[s].startMs) * sc, dur, m.scan[s].npx, extFor(dur / m.scan[s].npx), vals[s].data());
        }
        const int W = m.W;
        rowBuf.resize((size_t)W * 3);
        auto emit = [&](int y) { if (y >= 0 && y < m.H && o.onLine) o.onLine(y, W, rowBuf.data()); if (y + 1 > pic.rowsSent) pic.rowsSent = y + 1; };
        auto yuvRow = [&](const float* Y, const float* V, const float* U, int cw) {   // cw: chroma samples per row
            for (int x = 0; x < W; x++) {
                float vv, uu;
                if (cw == W) { vv = V[x]; uu = U[x]; }
                else {   // half-width chroma, linear between sample centres
                    const float pos = (x + 0.5f) * cw / W - 0.5f; int k = (int)std::floor(pos); float f = pos - k;
                    const int k0 = std::max(0, std::min(cw - 1, k)), k1 = std::max(0, std::min(cw - 1, k + 1));
                    vv = V[k0] + f * (V[k1] - V[k0]); uu = U[k0] + f * (U[k1] - U[k0]);
                }
                const float y = 298.082f * (Y[x] - 16.0f);
                rowBuf[x * 3]     = clamp8(0.003906f * (y + 408.583f * (vv - 128.0f)));
                rowBuf[x * 3 + 1] = clamp8(0.003906f * (y - 100.291f * (uu - 128.0f) - 208.12f * (vv - 128.0f)));
                rowBuf[x * 3 + 2] = clamp8(0.003906f * (y + 516.411f * (uu - 128.0f)));
            }
        };
        switch (m.enc) {
        case Enc::GBR:
            for (int x = 0; x < W; x++) { rowBuf[x*3] = clamp8(vals[2][x]); rowBuf[x*3+1] = clamp8(vals[0][x]); rowBuf[x*3+2] = clamp8(vals[1][x]); }
            emit(l); break;
        case Enc::RGB:
            for (int x = 0; x < W; x++) { rowBuf[x*3] = clamp8(vals[0][x]); rowBuf[x*3+1] = clamp8(vals[1][x]); rowBuf[x*3+2] = clamp8(vals[2][x]); }
            emit(l); break;
        case Enc::BW:
            for (int x = 0; x < W; x++) rowBuf[x*3] = rowBuf[x*3+1] = rowBuf[x*3+2] = clamp8(vals[0][x]);
            emit(l); break;
        case Enc::R72:
            yuvRow(vals[0].data(), vals[1].data(), vals[2].data(), m.scan[1].npx); emit(l); break;
        case Enc::PD:
            yuvRow(vals[0].data(), vals[1].data(), vals[2].data(), W); emit(2 * l);
            yuvRow(vals[3].data(), vals[1].data(), vals[2].data(), W); emit(2 * l + 1); break;
        case Enc::R36: {
            // which chroma this line carries: its separator's tone (1500 → R-Y, 2300 → B-Y), voted over the picture
            float sep;
            renderScan(t + ms2s(m.sepMs + 0.5) * sc, ms2s(3.5) * sc, 1, 0, &sep);
            const double w = std::min(1.0, std::fabs(sep - 127.5) / 127.5);
            pic.r36vote += ((sep > 127.5) == (bool)(l & 1)) ? w : -w;   // + : odd lines carry B-Y (the standard)
            pic.r36y[l] = vals[0]; pic.r36c[l] = vals[1]; pic.r36kind[l] = sep > 127.5 ? 1.0f : 0.0f;
            // rows up to l−1 can be finished now (a row needs its pair partner)
            if (l >= 1) r36Row(l - 1);
            if (l == pic.nLines - 1) r36Row(l);
            break;
        }
        }
    }
    int r36Kind(int l) const {
        if (std::fabs(pic.r36vote) >= 2.0) return ((l & 1) ^ (pic.r36vote > 0 ? 0 : 1)) ? 1 : 0;
        return pic.r36kind[l] > 0.5f ? 1 : 0;
    }
    void r36Row(int y) {
        const Mode& m = *pic.m;
        if (y < 0 || y >= pic.nLines || pic.r36y[y].empty()) return;
        const int k = r36Kind(y);
        // the partner: the line beside it carrying the other chroma (the pair first, then the other neighbour)
        int p = -1;
        const int pref = (k == 0) ? y + 1 : y - 1, alt = (k == 0) ? y - 1 : y + 1;
        for (int c : {pref, alt}) if (c >= 0 && c < pic.nLines && !pic.r36c[c].empty() && r36Kind(c) != k) { p = c; break; }
        const std::vector<float>& own = pic.r36c[y];
        std::vector<float> neutral;
        const std::vector<float>* other = nullptr;
        if (p >= 0) other = &pic.r36c[p]; else { neutral.assign(own.size(), 128.0f); other = &neutral; }
        const float* V = k == 0 ? own.data() : other->data();
        const float* U = k == 0 ? other->data() : own.data();
        const int W = m.W, cw = m.scan[1].npx;
        rowBuf.resize((size_t)W * 3);
        const float* Y = pic.r36y[y].data();
        for (int x = 0; x < W; x++) {
            const float pos = (x + 0.5f) * cw / W - 0.5f; int kk = (int)std::floor(pos); float f = pos - kk;
            const int k0 = std::max(0, std::min(cw - 1, kk)), k1 = std::max(0, std::min(cw - 1, kk + 1));
            const float vv = V[k0] + f * (V[k1] - V[k0]), uu = U[k0] + f * (U[k1] - U[k0]);
            const float yy = 298.082f * (Y[x] - 16.0f);
            rowBuf[x * 3]     = clamp8(0.003906f * (yy + 408.583f * (vv - 128.0f)));
            rowBuf[x * 3 + 1] = clamp8(0.003906f * (yy - 100.291f * (uu - 128.0f) - 208.12f * (vv - 128.0f)));
            rowBuf[x * 3 + 2] = clamp8(0.003906f * (yy + 516.411f * (uu - 128.0f)));
        }
        if (o.onLine) o.onLine(y, W, rowBuf.data());
        if (y + 1 > pic.rowsSent) pic.rowsSent = y + 1;
    }

    void playStep() {
        const Mode& m = *pic.m;
        const double margin = ms2s(3.0) + Wh + 2;
        while (pic.next < pic.nLines) {
            const int l = pic.next;
            const double t = pic.phi + l * pic.P;
            if (t + pic.P + margin > qAvailable() || t + pic.P + margin > (double)pEnd()) return;
            // the line's own sync score, where the clock puts it
            const double sc = pic.P / pic.P0, Ls = ms2s(m.syncMs) * sc;
            pic.ev[l] = (float)eSync(t + ms2s(m.syncOffMs) * sc, Ls, ms2s(m.edgeMs) * sc);
            if (pic.ev[l] > 0.3f) {   // mistuning: follow the sync tone
                pic.syncAcc = 0.85 * pic.syncAcc + syncSum(l, pic.phi, pic.P);
                const double d = std::arg(pic.syncAcc) * fsI / (2 * kPi) - 1200.0;
                if (std::fabs(d) < 250) pic.delta = d;
            }
            pic.liveT[l] = t;
            pic.snr = snrAt(t + 0.5 * pic.P, 1.0 * fsI);
            drawLine(l, pic.phi, pic.P);
            pic.next = l + 1;
            // the line clock, re-fitted to the whole train so far
            if (pic.next >= 12 && pic.next - pic.lastFit >= (pic.next < 64 ? 8 : 16)) {
                double phi = pic.phi, P = pic.P;
                const double s = fit(m, phi, P, pic.P0, 0, pic.next, ms2s(m.syncMs) * 0.5, pic.lastFit ? 800 : 2500, false);
                if (s > 0.15) { pic.phi = phi; pic.P = P; }
                pic.lastFit = pic.next;
            }
            // has it ended? the mean sync score over the last stretch
            const int Nd = std::max(6, (int)std::ceil(3.0 / (m.lineMs * 1e-3)));   // ~3 s without its sync train
            if (pic.next >= Nd) {
                double s = 0; for (int k = pic.next - Nd; k < pic.next; k++) s += pic.ev[k];
                if (std::getenv("SSTV_RX_DEBUG")) std::fprintf(stderr, "line %d ev %.3f mean%d %.3f\n", l, pic.ev[l], Nd, s / Nd);
                if (s / Nd < kEndMean) {
                    int last = pic.next - Nd;   // the last line of signal: walk back from where the dead stretch began
                    for (int k = pic.next - 1; k >= 1; k--) {
                        const double a = pic.ev[k], b = pic.ev[k - 1];
                        if (a + b > 0.4) { last = k; break; }
                    }
                    finishPicture(-1, last + 1);
                    return;
                }
            }
        }
        if (pic.next >= pic.nLines) finishPicture(-1, pic.nLines);
    }

    /** End the picture: fit its whole line clock, re-lay it if that moves anything, then `complete`, once.
     *  cutAt ≥ 0: a new header began there (lines past it are not the picture's). */
    void finishPicture(int64_t cutAt, int nGood = -1) {
        if (st != St::Play) return;
        const Mode& m = *pic.m;
        if (nGood < 0) {
            nGood = pic.next;
            if (cutAt >= 0) while (nGood > 0 && pic.phi + nGood * pic.P > (double)cutAt) nGood--;
        }
        nGood = std::min(nGood, pic.next);
        const bool ended = nGood < pic.nLines;
        bool redraw = false, sheared = false; double ppm = 0;
        double phi = pic.phi, P = pic.P;
        if (autoSync && nGood >= 8) {
            double s = fit(m, phi, P, pic.P0, 0, nGood, ms2s(m.syncMs) * 0.75, 2000, false);
            if (s < kFitMin) {
                status("alignment skipped \xe2\x80\x94 sync too weak");
                phi = pic.phi; P = pic.P;
            } else {
                const double pxS = ms2s(m.scan[0].durMs) / m.scan[0].npx;
                const double drift = std::fabs(P - pic.P0) * nGood / pxS;
                if (drift < 0.5) {   // no clock error worth a shear: lay it on the nominal clock, shifted only
                    P = pic.P0; phi = pic.phi;
                    fit(m, phi, P, pic.P0, 0, nGood, ms2s(m.syncMs) * 0.75, 0, true);
                } else { sheared = true; ppm = (pic.P0 / P - 1.0) * 1e6; }
                double maxMove = 0;
                for (int l = 0; l < nGood; l++) maxMove = std::max(maxMove, std::fabs(phi + l * P - pic.liveT[l]) / pxS);
                redraw = maxMove > 0.3 || (ended && pic.rowsSent > nGood * m.rows);
            }
        }
        if (redraw) {
            if (sheared) status("Correcting slant...");
            if (o.onRedrawStart) o.onRedrawStart();
            const int sent = pic.rowsSent;
            if (m.enc == Enc::R36) { for (int l = 0; l < pic.nLines; l++) { pic.r36y[l].clear(); pic.r36c[l].clear(); } pic.r36vote = 0; }
            const int saveN = pic.nLines;
            pic.nLines = nGood;                  // R36 pairs stop at the last line of signal
            for (int l = 0; l < nGood; l++) { pic.snr = snrAt(phi + (l + 0.5) * P, 1.0 * fsI); drawLine(l, phi, P); }
            pic.nLines = saveN;
            // rows past the end of the signal were noise: blank them
            rowBuf.assign((size_t)m.W * 3, 0);
            for (int y = nGood * m.rows; y < std::min(sent, m.H); y++) if (o.onLine) o.onLine(y, m.W, rowBuf.data());
            if (sheared) {
                char b[96]; std::snprintf(b, sizeof b, "slant corrected \xe2\x80\x94 sender's clock %+.0f ppm", ppm);
                status(b);
            }
        }
        if (ended) status("aligned \xe2\x80\x94 signal ended");
        if (o.onComplete) o.onComplete();
        // back to listening; the search for a picture without a header starts after this one
        const int64_t endP = (int64_t)(phi + nGood * P);
        historyFrom = std::max(historyFrom, std::min(endP, pEnd()));
        nextNoVis = pEnd() + (int64_t)(2 * fsI);
        st = St::Idle; qDelta = 0;
        pic.r36y.clear(); pic.r36c.clear();
        status("Waiting for signal...");
    }

    void trimBefore(int64_t m) {
        m -= m % kQRate;
        if (m <= pBase) return;
        // never past what the q prefix has consumed
        m = std::min(m, (qBase + (int64_t)qp.size() - 1) * kQRate);
        if (m <= pBase) return;
        const size_t k = (size_t)(m - pBase);
        ps.erase(ps.begin(), ps.begin() + std::min(ps.size(), k * 2));
        {   const int64_t sgi = m / kNSeg - nBase - 2;
            if (sgi > 0 && sgi < (int64_t)nseg.size()) { nseg.erase(nseg.begin(), nseg.begin() + sgi); aseg.erase(aseg.begin(), aseg.begin() + sgi); gseg.erase(gseg.begin(), gseg.begin() + sgi); nBase += sgi; } }
        pBase = m;
        const int64_t c = m / kQRate - qBase;
        if (c > 0 && c < (int64_t)qp.size()) {
            const int32_t base = qp[(size_t)c];
            qp.erase(qp.begin(), qp.begin() + c);
            for (auto& v : qp) v -= base;
            qBase += c;
        }
    }

    void process(const int16_t* pcm, int n) {
        while (n > 0) {
            const int k = std::min(n, 4096);
            feed(pcm, k);
            pcm += k; n -= k;
        }
    }
};

SstvDecoder::SstvDecoder(double sampleRate, bool autoSync, bool adaptive) : d_(new Impl(*this, sampleRate, autoSync, adaptive)) {}
SstvDecoder::~SstvDecoder() = default;
void SstvDecoder::process(const int16_t* pcm, int n) { if (pcm && n > 0) d_->process(pcm, n); }

} // namespace vibe
