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
    // ★ may be started from its sync train alone (one per line clock). NOT the short-line modes (Robot 36 / 24, the B/W
    //   ones: 67–200 ms): band audio with a beat that short — NAVTEX's characters, FT8's symbols, RTTY — folds into a
    //   "train" of its own (measured: dozens of starts an hour on NAVTEX and FT8 recordings). A Robot picture needs its header.
    bool noVis;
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
    auto robot72 = [&](uint8_t idx, const char* nm, uint8_t vis, double y, int H, bool nv) {
        const double c = y / 2;
        Mode m{idx, nm, vis, false, 320, H, 1, 24 + y + 2 * c, 9.0, 0, 0, Enc::R72, 3,
               {{12, y, 320}, {18 + y, c, 160}, {24 + y + c, c, 160}, {0, 0, 0}}, 0, nv};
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
    robot72(8, "Robot 72", 12, 138.0, 240, true);
    {   // Robot 36: sync 9, porch 3, Y 88, separator 4.5 (1500 = R-Y on this line, 2300 = B-Y), porch 1.5, chroma 44
        Mode m{9, "Robot 36", 8, false, 320, 240, 1, 150.0, 9.0, 0, 0, Enc::R36, 2,
               {{12, 88, 320}, {106, 44, 160}, {0, 0, 0}, {0, 0, 0}}, 100.0, false};
        v.push_back(m);
    }
    robot72(10, "Robot 24", 4, 88.0, 120, false);               // Handbook table 4.3: Robot 72's line at Y 88 / 44 / 44 ms
    bw(11, "Robot 24 B/W", 10, 7.0, 93.0, 240, false, false);   // Handbook table 4.1 (600 lpm)
    bw(12, "Robot 12 B/W", 6, 7.0, 93.0, 120, true, false);      // …taken with either parity
    bw(13, "Robot 8 B/W", 2, 10.0, 56.6667, 120, false, false);  // 900 lpm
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
        case Enc::RGB: m.edgeMs = 0.0; break;   // Pasokon: porch both sides · Wraase: 0.5 ms of porch is too short to time by (measured: the whole pulse is closer)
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
constexpr float  kZScale = 8192.0f;                   // int16 storage scale of the normalised analytic signal
constexpr int    kQLag = 4;                           // the sync score's lag: 1200 vs 1500 Hz is 0.63 rad apart
constexpr int    kQRate = 4;                          // sync-score cells: one per 4 samples
constexpr float  kQUnit = 250.0f;                     // int units of q per sample in the prefix
constexpr double kSyncMid = 1350.0, kSyncSlope = 150.0;   // q: +1 at ≤ 1200 Hz, −1 at ≥ 1500 Hz
constexpr double kVisThresh = 0.10;                   // VIS header score to fire (share of energy in its tones)
constexpr double kConfirmZ = 6.0;                     // the first lines' sync train, in standard deviations of the rest
constexpr double kVisLoud = 0.25, kConfirmZLoud = 4.0;   // a header read loud and clear needs less of its train
constexpr int    kConfirmTries = 9;                   // …over the first ~2 s of lines, ~4 s, … up to ~18 s
constexpr double kNoVisVideo = 0.75;                  // …and the share of its lines' signal in the picture band
constexpr double kNoVisZ = 7.5;                       // a sync train with no VIS: its fold's peak, in SDs of the rest
constexpr double kBankSnr = 18.0;                     // dB: under it, every pixel is also read against the tone bank
constexpr double kBankClamp = 50.0;                   // Hz: the lag-product value kept this close to the bank's
constexpr int    kBankK = 20;                         // the bank: 20 tones 50 Hz apart, centred on 1900 Hz
constexpr double kBankDf = 50.0;
constexpr double kChromaSnr = 20.0, kChromaSpan = 20.0;   // colour smoothing: none above 20 dB, full at 0 dB
constexpr double kLumaMedSnr = 10.0;                  // brightness: a 3-point median under this (a 5-point one lost the fine detail)
constexpr double kChromaR = 4.0, kChromaV = 0.5;          // …full = a radius-4 triangle (per 320 px) twice, half the line above
constexpr double kWin0 = 26.0, kWin1 = 0.5, kWinA = 0.03;   // the pixel window's widening with falling SNR (dB, samples/dB, /dB)
// The tracing below (stderr) is for the bench and the harness: SSTV_RX_DEBUG=1, read once.
static bool dbg() { static const bool d = std::getenv("SSTV_RX_DEBUG") != nullptr; return d; }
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
    std::complex<double> rN{0, 0}, rNq{0, 0};   // at lag 1 and at the sync score's lag
    static constexpr int kNSeg = 128;
    std::vector<float> nseg, aseg, gseg; int64_t nBase = 0;   // noise power (input units) per segment, and the normalisation then
    double nA2 = 0, nA4 = 0; int nCnt = 0;

    // ── stores (absolute sample index m at the internal rate; P[m] = z[m]·z*[m−1], the lag product) ──
    std::vector<int16_t> zs; int64_t pBase = 0;                 // z, normalised to unit mean power, interleaved int16
    int64_t pEnd() const { return pBase + (int64_t)(zs.size() / 2); }
    std::vector<float> zf;                                      // scratch
    // ★ TWO sync scores: DETECTION (a 2 ms window — the quieter, for finding and holding a weak train) and TIMING (1 ms —
    //   inside Martin's 0.572 ms of porch either side of the pulse, so the picture's own pixels never move the edge)
    struct QStream { std::vector<int32_t> qp; double acc = 0; int accN = 0; int Wh = 6; };
    QStream qs[2];                                              // [0] detection, [1] timing
    int64_t qBase = 0;                                          // qs[*].qp[0] is at cell qBase
    int64_t qNext = 0;                                          // next index whose q is to be computed
    int Wh = 12;                                                // the widest sync-score half-window
    double qDelta = 0;                                          // mistuning the sync score assumes

    // ── VIS: per 1 ms frame, the DFT of the signal at every tone the header can use (a 20 Hz grid, 940–2060 Hz), and
    //    its energy — cumulative, so any element's tone energy is two look-ups (absolute frame index) ──
    static constexpr int kNF = 57;            // tone grid: 940 + 20·j Hz
    static constexpr double kF0 = 940.0, kDF = 20.0;
    int F = 12, R = 4, nW = 3;                // samples a frame; mixed-down samples summed per DFT input; inputs a frame
    std::vector<std::complex<double>> cT;     // [frame][kNF] cumulative DFT
    std::vector<double> cE;                   // cumulative energy of the DFT inputs
    int64_t fBase = 0, fCur = 0; int fN = 0;
    static constexpr int kNF4 = 60;           // the bank padded to a multiple of 4 lanes
    float fEn = 0; std::complex<float> wAcc{0, 0}; int wN = 0; int64_t wIdx = 0;
    std::complex<double> mixOsc{1, 0}, mixStep{1, 0};
    float tRr[kNF4], tRi[kNF4], tSr[kNF4], tSi[kNF4], fAr[kNF4], fAi[kNF4];   // tone phasors, steps, this frame's sums
    double visBest = -1; int64_t visBestT = 0; double visBestDelta = 0; float visBestBits[8] = {0};
    int64_t visMuteUntil = 0;

    // ── state ──
    enum class St { Idle, Confirm, Play } st = St::Idle;
    int64_t historyFrom = 0;              // P index before which the no-VIS search does not look (last picture's end)
    int64_t nextNoVis = 0;
    bool holdProbe = false;            // ★★ 12-22 the no-VIS search run over a held-open picture's tail (holdStep)

    struct Cand { const Mode* m; double prior; };
    std::vector<Cand> cands; double confPhi0 = 0; double confDelta = 0; int confTries = 0; bool confFromVis = true;
    bool confStrongVis = false, confAnnounced = false; double confVisScore = 0;
          // a header read cleanly: its sync train need only stand out, not dominate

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
        bool wasStrong = false;
        std::vector<float> prevC[2];      // the last colour-difference rows (chromaClean)
        int minGood = 0;                  // lines known to be the picture's when it started (confirmed / found)
        bool fromVis = false;             // ★★ 12-22 started from a header (only those are held open past an end)
        int rejoinAt = -1;                // ★★ 12-22 the train came back here (held open) — taken back only if it holds
        int provEnd = -1;                 // ★★ 12-22 judged over after this line — closed only at the mode's full length
    } pic;

    // scratch
    std::vector<float> preRe, preIm, sRe, sIm, vals[4], tmpA, pq, bre, bim, tmpS, cr, cb, yl;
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
            num = 0; for (int j = 0; j < nTaps; j++) if (j - kQLag * D >= 0) num += h(j) * std::conj(h(j - kQLag * D));
            rNq = num / den;
        }
        xin.assign(nTaps - 1, 0.0f); xBase = -(nTaps - 1); nextOut = 0;
        F = std::max(1, (int)std::lround(fsI / 1000.0));
        qs[0].Wh = std::max(1, (int)std::lround(fsI * 1.0e-3));   // 2 ms
        qs[1].Wh = std::max(1, (int)std::lround(fsI * 0.5e-3));   // 1 ms
        Wh = qs[0].Wh;
        R = (F % 4 == 0) ? 4 : (F % 3 == 0) ? 3 : (F % 2 == 0) ? 2 : 1; nW = F / R;
        cT.assign(kNF, std::complex<double>(0, 0)); cE.assign(1, 0.0);
        mixStep = std::polar(1.0, -2 * kPi * 1500.0 / fsI);
        for (int j = 0; j < kNF4; j++) {
            const double w = 2 * kPi * (kF0 + kDF * j - 1500.0) * R / fsI;
            tRr[j] = 1.0f; tRi[j] = 0.0f; tSr[j] = (float)std::cos(w); tSi[j] = (float)-std::sin(w); fAr[j] = fAi[j] = 0.0f;
        }
        for (auto& q : qs) q.qp.assign(1, 0);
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
        const float g = (float)(1.0 / agcE), gz = (float)std::sqrt(g) * kZScale;
        const size_t s0 = zs.size();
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
        zs.resize(s0 + (size_t)nz * 2);
        for (int i = 0; i < nz * 2; i++) {
            const float v = zb[2 + i] * gz;
            zs[s0 + i] = (int16_t)(v > 32767.f ? 32767 : (v < -32767.f ? -32767 : (int)std::lrint(v)));
        }
        // VIS: mix the (normalised) signal down by 1500 Hz, sum R samples, and take each DFT input into every tone's sum
        const float gn = (float)std::sqrt(g);
        for (int i = 0; i < nz; i++) {
            const std::complex<double> v = std::complex<double>(zb[2 * i + 2] * gn, zb[2 * i + 3] * gn) * mixOsc;
            mixOsc *= mixStep;
            wAcc += std::complex<float>((float)v.real(), (float)v.imag());
            if (++wN == R) {
                fEn += std::norm(wAcc);
                sstvk::toneStep(wAcc.real(), wAcc.imag(), tRr, tRi, tSr, tSi, fAr, fAi, kNF4);
                wAcc = 0; wN = 0; wIdx++;
            }
            if (++fN == F) {
                const size_t base = cT.size() - kNF;
                for (int j = 0; j < kNF; j++) { cT.push_back(cT[base + j] + std::complex<double>(fAr[j], fAi[j])); fAr[j] = fAi[j] = 0.0f; }
                cE.push_back(cE.back() + fEn); fEn = 0;
                fN = 0; fCur++;
                if ((fCur & 255) == 0) {   // keep the oscillators on the unit circle
                    mixOsc /= std::abs(mixOsc);
                    sstvk::toneRenorm(tRr, tRi, kNF4);
                }
                onFrame();
            }
        }
        advanceQ();
    }

    /** Lag-L products z[k]·z*[k−L] for k ∈ [lo, hi), normalised units, into out (interleaved); zero off the store. */
    void products(int64_t lo, int64_t hi, int L, float* out) {
        const int n = (int)(hi - lo);
        zf.assign((size_t)(n + L) * 2, 0.0f);
        const int64_t a = std::max(lo - L, pBase), b = std::min(hi, pEnd());
        if (b > a) sstvk::i16ToF32(&zs[(size_t)(a - pBase) * 2], &zf[(size_t)(a - (lo - L)) * 2], (int)(b - a) * 2, 1.0f / kZScale);
        sstvk::lagProduct(zf.data(), out, n, L);
    }

    // ── the sync score q, its prefix by cells of kQRate samples ──
    void advanceQ() {
        constexpr int kH = kQLag / 2;            // a lag-L product z[k]·z*[k−L] is centred on k − L/2
        const int64_t hi = pEnd() - Wh - kH;     // q[i] needs z up to i + Wh + L/2
        if (hi <= qNext) return;
        const int64_t lo = qNext;
        const int n = (int)(hi - lo);
        // window sums over [i − Wh, i + Wh] from a local prefix
        const int64_t a0 = std::max(pBase, lo - Wh + kH);
        const int m = (int)(hi + Wh + kH - a0);
        preRe.resize(m + 1); preIm.resize(m + 1); tmpA.resize(m + 1);
        pq.resize((size_t)m * 2);
        products(a0, a0 + m, kQLag, pq.data());
        // the magnitude reference: (|z[k]|² + |z[k−L]|²)/2, from the same span
        double r = 0, im = 0, ab = 0;
        preRe[0] = preIm[0] = tmpA[0] = 0;
        for (int k = 0; k < m; k++) {
            const float x = pq[2 * k], y = pq[2 * k + 1];
            const float* z1 = &zf[(size_t)(k + kQLag) * 2]; const float* z0 = &zf[(size_t)k * 2];
            r += x; im += y; ab += 0.5 * (z1[0] * z1[0] + z1[1] * z1[1] + z0[0] * z0[0] + z0[1] * z0[1]);
            preRe[k + 1] = (float)r; preIm[k + 1] = (float)im; tmpA[k + 1] = (float)ab;
        }
        sRe.resize(n); sIm.resize(n); vals[0].resize(n); vals[1].resize(n);
        const double nNow = noiseAt((double)lo, 0.5 * fsI), nAbs = nNow + 1e-6;
        const std::complex<double> nb = nNow * rNq;
        // the products' angle is measured from the band centre (1700 Hz) so the lag-4 angle cannot wrap
        const std::complex<float> rot = std::polar(1.0f, (float)(-2 * kPi * 1700.0 * kQLag / fsI));
        for (auto& q : qs) {
            const int wh = q.Wh;
            for (int i = 0; i < n; i++) {
                const int64_t c = lo + i;
                const int a = (int)(std::max(a0, c - wh + kH) - a0), b = (int)(std::min(a0 + m, c + wh + kH + 1) - a0);
                const std::complex<float> sv = std::complex<float>(preRe[b] - preRe[a] - (float)((b - a) * nb.real()),
                                                                   preIm[b] - preIm[a] - (float)((b - a) * nb.imag())) * rot;
                sRe[i] = sv.real(); sIm[i] = sv.imag();
                vals[1][i] = tmpA[b] - tmpA[a] + (float)((b - a) * nAbs);   // + the noise's own: silence or noise scores ~0, not ±1
            }
            sstvk::syncScore(sRe.data(), sIm.data(), vals[1].data(), vals[0].data(), n,
                             (float)(fsI / (2 * kPi * kQLag)), (float)(kSyncMid + qDelta - 1700.0), (float)(1.0 / kSyncSlope));
            for (int i = 0; i < n; i++) {
                q.acc += vals[0][i];
                if (++q.accN == kQRate) {
                    q.qp.push_back(q.qp.back() + (int32_t)std::lround(q.acc * kQUnit));
                    q.acc = 0; q.accN = 0;
                }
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
        double sum = 0; for (int64_t k = a; k < b; k++) sum += nseg[(size_t)k];
        // in the lag products' units at t (the normalisation may have moved since: a picture out of quiet noise)
        const int64_t c = std::max<int64_t>(0, std::min<int64_t>((int64_t)gseg.size() - 1, (int64_t)std::floor(t / kNSeg) - nBase));
        return sum / (double)(b - a) * gseg[(size_t)c];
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
    inline double Qf(double t, int w = 0) const {
        const std::vector<int32_t>& qp = qs[w].qp;
        const double c = t / kQRate;
        double j = std::floor(c);
        int64_t jr = (int64_t)j - qBase;
        const int64_t nc = (int64_t)qp.size() - 1;
        if (jr < 0) return qp[0];
        if (jr >= nc) return qp[(size_t)nc];
        return qp[(size_t)jr] + (c - j) * (qp[(size_t)jr + 1] - qp[(size_t)jr]);
    }
    /** The sync score of a pulse of `len` samples starting at t: −1 … +1. */
    inline double eAt(double t, double len, int w = 0) const { return (Qf(t + len, w) - Qf(t, w)) / (kQUnit * len); }
    /** The line-clock template: the second half of the pulse against the porch after it (edge > 0), or the whole pulse. */
    inline double eSync(double t, double len, double edge, int w = 0) const {
        if (edge <= 0) return eAt(t, len, w);
        const double h = 0.5 * len;
        return (Qf(t + len, w) - Qf(t + h, w) - (Qf(t + len + edge, w) - Qf(t + len, w))) / (kQUnit * (h + edge));
    }
    double qAvailable() const { return (double)(qBase + (int64_t)qs[0].qp.size() - 1) * kQRate; }

    double ms2s(double ms) const { return ms * 1e-3 * fsI; }

    // ═══ VIS ════════════════════════════════════════════════════════════════════════════════
    /** The share of frames [a, b)'s energy at grid tone j: 1 for a pure tone there, ~1/n on noise (n DFT inputs). */
    double toneFrac(int64_t a, int64_t b, int j) const {
        const int64_t ia = a - fBase, ib = b - fBase;
        if (ia < 0 || ib >= (int64_t)cE.size() || ib <= ia || j < 0 || j >= kNF) return 0;
        const double E = cE[(size_t)ib] - cE[(size_t)ia];
        if (E <= 0) return 0;
        const std::complex<double> c = cT[(size_t)ib * kNF + j] - cT[(size_t)ia * kNF + j];
        return std::norm(c) / (E * (double)((b - a) * nW));
    }
    /** The header score with its start bit at frame T (1 ms frames), at the best mistuning on the 20 Hz grid: the
     *  share of energy at 1900 Hz over the leader (30 ms blocks, added — the leader is too long for one coherent sum at
     *  an unknown offset), at 1200 Hz over the start and stop bits, and at 1100 or 1300 Hz over each bit — each the
     *  matched filter (a DFT over the element) of its tone, so the header is still found well below 0 dB. */
    double visScore(int64_t T, double& delta, float bits[8]) const {
        double best = -1; int bd = 0;
        const int j19 = (int)std::lround((1900.0 - kF0) / kDF), j12 = (int)std::lround((1200.0 - kF0) / kDF);
        const int j11 = (int)std::lround((1100.0 - kF0) / kDF), j13 = (int)std::lround((1300.0 - kF0) / kDF);
        double lead[15] = {0}, lmax = 0;
        for (int d = -7; d <= 7; d++) {
            double L = 0;
            for (int k = 0; k < 9; k++) L += toneFrac(T - 285 + 30 * k, T - 285 + 30 * (k + 1), j19 + d);
            lead[d + 7] = L / 9; lmax = std::max(lmax, lead[d + 7]);
        }
        if (lmax < kVisThresh) return lmax;   // the score is at most the leader's: on band noise, no further work
        for (int d = -7; d <= 7; d++) {
            const double L = lead[d + 7];
            const double st = toneFrac(T + 3, T + 27, j12 + d), sp = toneFrac(T + 273, T + 297, j12 + d), ss = 0.5 * (st + sp);
            double bt = 0;
            for (int k = 0; k < 8; k++) {
                const int64_t a = T + 33 + 30 * k, b = a + 24;
                bt += std::max(toneFrac(a, b, j11 + d), toneFrac(a, b, j13 + d));
            }
            bt /= 8;
            // ★ the weakest part: every part of the header must be there, as strong as the leader says the signal is —
            //   a leader alone (the header read a bit, or nine, early) scores nothing
            double sc = std::min({L, ss, bt});
            if (st < 0.3 * L || sp < 0.3 * L) sc = 0;
            if (sc > best) { best = sc; bd = d; }
        }
        // the mistuning: the grid step, refined on the leader's energy (a parabola through its three best)
        double frac = 0;
        if (bd > -7 && bd < 7) {
            const double y0 = lead[bd + 6], y1 = lead[bd + 7], y2 = lead[bd + 8], den = y0 - 2 * y1 + y2;
            if (den < 0) frac = std::max(-0.5, std::min(0.5, 0.5 * (y0 - y2) / den));
        }
        delta = kDF * (bd + frac);
        for (int k = 0; k < 8; k++) {   // soft bits: + = a one (1100 Hz)
            const int64_t a = T + 33 + 30 * k, b = a + 24;
            bits[k] = (float)(toneFrac(a, b, j11 + bd) - toneFrac(a, b, j13 + bd));
        }
        return best;
    }
    void onFrame() {
        // keep ~1.4 s of frames
        if ((int64_t)cE.size() > 2600) {
            const size_t k = cE.size() - 1400;
            cE.erase(cE.begin(), cE.begin() + k); cT.erase(cT.begin(), cT.begin() + k * kNF);
            fBase += (int64_t)k;
        }
        const int64_t T = fCur - 300;
        if (T - 285 < fBase || T < visMuteUntil) { tick(); return; }
        double delta = 0; float bits[8];
        const double s = visScore(T, delta, bits);
        if (s >= kVisThresh && s > visBest) { visBest = s; visBestT = T; visBestDelta = delta; std::memcpy(visBestBits, bits, sizeof bits); }
        if (visBest >= kVisThresh && T - visBestT > 45) {   // past the next bit's alignment
            const int64_t t = visBestT; const double dl = visBestDelta; float b[8]; std::memcpy(b, visBestBits, sizeof b);
            const double sc = visBest;
            visBest = -1; visMuteUntil = t + 400;
            onVis(t, dl, b, sc);
        }
        tick();
    }

    // ═══ Mode candidates from a VIS (soft, over the valid codes) ═══════════════════════════════
    void onVis(int64_t T, double delta, const float bits[8], double visSc) {
        const int64_t tP = T * F;                            // the start bit, P index
        if (st == St::Play) {
            // ★ A header mid-picture ends it — if it is a header: read cleanly (picture content can pass for a faint one:
            //   a checker in a fade did, and cut a 6 dB picture in half), and the picture's own train does not run
            //   straight through it (its lines there still stand clear of their other phases)
            double tot = 0; for (int k = 0; k < 8; k++) tot += std::fabs(bits[k]);
            if (visSc < 0.15 || tot < 1.6) return;
            const Mode& m = *pic.m;
            const double so = ms2s(m.syncOffMs) * (pic.P / pic.P0), Ls = ms2s(m.syncMs);
            double sum = 0; int n = 0, a = -1, b = -1;
            for (int l = 0; l < pic.next; l++) {
                const double t = pic.phi + l * pic.P + so;
                if (t < tP - ms2s(600) || t > tP + ms2s(290)) continue;
                if (t + Ls > qAvailable()) break;
                sum += eSync(t, Ls, ms2s(m.edgeMs)); n++;
                if (a < 0) a = l;
                b = l + 1;
            }
            if (n && sum / n > 0.25) return;
            if (n >= 2) { double mu, sd; if (recentZ(a, b, sum / n, mu, sd) >= 3.0) return; }
            finishPicture((int64_t)(tP - ms2s(610)));
        } else if (st == St::Confirm) {
            // a newer header supersedes one still waiting for its sync train (the weak one is held up to ~18 s)
            if (confAnnounced && !cands.empty()) status(std::string("ignored a ") + cands[0].m->name + " VIS \xe2\x80\x94 no picture followed");
            st = St::Idle;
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
        // ★ the bits must spell a mode: a steady 1100 or 1300 Hz tone through all eight slots (an FT8 or RTTY signal
        //   where the header would be) reads as "all zeros", and the nearest mode to that agrees with only part of it
        if (sc.empty() || tot <= 0 || sc[0].metric < 0.7 * tot) return;
        for (auto& s : sc) {
            if ((int)cands.size() >= 4) break;
            bool dup = false; for (auto& c : cands) if (c.m == s.m) dup = true;
            if (dup) continue;
            if (!cands.empty() && s.metric < sc[0].metric - 0.8 * tot) break;
            cands.push_back({s.m, (s.metric - sc[0].metric) / std::max(1e-6, tot)});
        }
        if (cands.empty()) return;
        {   // how clearly the header named its mode: the best code against the next different mode, in bit-metric units
            double second = -1e9;
            for (auto& x : sc) if (x.m != sc[0].m) { second = x.metric; break; }
            confStrongVis = visSc >= 0.15 && (sc[0].metric - second) >= 0.25 * tot;
        }
        // ★ a header read cleanly is announced at once (the listener sees the mode while the first lines are checked);
        //   a faint one only when its picture's sync train confirms it — no "mode … ignored" flicker on band noise
        confAnnounced = confStrongVis; confVisScore = visSc;
        if (confAnnounced) {
            if (o.onMode) o.onMode(cands[0].m->index, cands[0].m->name);
            status(std::string("Decoding ") + cands[0].m->name + "...");
        }
        if (dbg()) std::fprintf(stderr, "VIS at %.2f s: %s score %.3f delta %.1f snr %.1f strong %d bits %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f\n", tP / fsI, cands[0].m->name, visSc, delta, snrAt((double)tP, 0.3 * fsI), (int)confStrongVis, bits[0], bits[1], bits[2], bits[3], bits[4], bits[5], bits[6], bits[7]);
        confPhi0 = (double)tP + ms2s(300.0); confDelta = delta; confTries = 0; confFromVis = true;
        st = St::Confirm;
        if (std::fabs(delta - qDelta) > 15) { qDelta = delta; }
    }

    // ═══ Line-clock fitting: the straight line through the sync-pulse train ══════════════════════
    /** Mean sync score of lines [a, b) for line 0 at phi, period P — over the whole pulse, or (edge) the template that
     *  times the pulse by its trailing edge (see Mode::edgeMs). */
    double train(const Mode& m, double phi, double P, double P0, int a, int b, bool edge = false) const {
        const double sc = P / P0, so = ms2s(m.syncOffMs) * sc, Ls = ms2s(m.syncMs) * sc, ed = edge ? ms2s(m.edgeMs) * sc : 0.0;
        const int w = edge ? 1 : 0;
        double s = 0;
        for (int l = a; l < b; l++) s += eSync(phi + l * P + so, Ls, ed, w);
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
        {
            // the fine timing on the 1 ms score (the trailing edge where there is a porch): a local grid (one sample,
            // ±2 period steps), then halving
            const double rE = ms2s(std::max(m.edgeMs, 0.5)) + ms2s(1.0);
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
        if (st == St::Play) holdStep();
        if (st == St::Idle) idleStep();
    }

    /* ★★★ 12-22 A HELD-OPEN PICTURE MUST NOT BLIND THE RECEIVER (the 14.230 replay, 08:30–09:30: a Pasokon P7 false start held
     *  open swallowed a COMPLETE Scottie S2 that followed it with no header, and a held S2 stub a Martin M2 — a VIS cuts a
     *  held picture (onVis), but the search for a picture WITHOUT one ran only when idle). While a picture is judged over and
     *  waits for its full length, the no-VIS search runs as it would idle, over the audio after its last good line only: a
     *  train found there that is not the picture's own (another mode, or the same mode off its line clock) closes the held
     *  picture at that line and hands over to the idle search at once (it starts the new one as it would have). The
     *  picture's OWN train found there (same mode, on its clock) takes the end back, the clock re-timed to it. Only pictures
     *  that began with a header are ever held (playStep). */
    void holdStep() {
        if (pic.provEnd < 0 || pic.rejoinAt >= 0) return;
        if (pEnd() < nextNoVis) return;
        nextNoVis = pEnd() + (int64_t)(2.5 * fsI);
        const int64_t save = historyFrom;
        historyFrom = std::max(historyFrom, (int64_t)(pic.phi + (pic.provEnd + 1) * pic.P));
        holdProbe = true;
        noVisSearch();
        holdProbe = false;
        if (st == St::Play && pic.provEnd >= 0) historyFrom = save;
    }

    /** The train score s at phi against the same lines at 24 other phases across the line (away from the pulse). */
    double zScore(const Mode& m, double phi, double P0, int K, double s) const {
        double sum = 0, sum2 = 0; int n = 0;
        const double Ls = ms2s(m.syncMs);
        for (int k = 1; k < 25; k++) {
            const double d = P0 * k / 25.0;
            if (d < 2 * Ls || P0 - d < 2 * Ls) continue;
            const double v = train(m, phi + d, P0, P0, 1, K);
            sum += v; sum2 += v * v; n++;
        }
        if (n < 4) return 0;
        const double mu = sum / n, sd = std::sqrt(std::max(1e-12, sum2 / n - mu * mu));
        return (s - mu) / std::max(sd, 0.01);
    }
    /** Lines [a, b) of the picture: the z-score of their mean sync score sm against 12 other phases of the same lines. */
    double recentZ(int a, int b, double sm, double& mu, double& sd) const {
        const Mode& m = *pic.m;
        const double Ls = ms2s(m.syncMs) * (pic.P / pic.P0);
        double sum = 0, sum2 = 0; int n = 0;
        for (int k = 1; k < 13; k++) {
            const double d = pic.P * k / 13.0;
            if (d < 2 * Ls || pic.P - d < 2 * Ls) continue;
            const double v = train(m, pic.phi + d, pic.P, pic.P0, a, b, true);
            sum += v; sum2 += v * v; n++;
        }
        if (n < 4) { mu = 0; sd = 1; return 99; }
        mu = sum / n; sd = std::sqrt(std::max(1e-12, sum2 / n - mu * mu));
        return (sm - mu) / std::max(sd, 0.005);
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
        double best = -1e9, bPhi = 0, bZ = 0, bS = 0; const Mode* bm = nullptr;
        for (auto& c : cands) {
            const Mode& m = *c.m;
            const int K = confirmLines(m) * (confTries + 1);
            const double P0 = ms2s(m.lineMs);
            double phi = confPhi0 + ms2s(m.startExtraMs), P = P0;
            const double s = fit(m, phi, P, P0, 0, K, ms2s(40.0), 0, true);
            // ★ how far the train stands above the same lines read at any other phase: a z-score, so the test is the
            //   same at 30 dB and at 0 dB (where even the true pulses score only ~0.1)
            const double z = zScore(m, phi, P0, K, train(m, phi, P0, P0, 1, K));   // line 0 is every mode's: the header's end
            const double total = std::min(z, 12.0) / 12.0 + 0.5 * std::max(-1.0, std::min(1.0, s)) + 1.0 * c.prior;
            if (dbg()) std::fprintf(stderr, "  cand %s s %.3f z %.1f prior %.2f\n", m.name, s, z, c.prior);
            if (total > best) { best = total; bPhi = phi; bm = &m; bZ = z; bS = s; }
        }
        if (dbg()) std::fprintf(stderr, "confirm: phi0 %.0f (%.3f s) best %.3f phi %.0f (%.3f s) %s\n", confPhi0, confPhi0 / fsI, best, bPhi, bPhi / fsI, bm ? bm->name : "-");
        // ★ a weak picture is not started on a weak train: its lines are held while more come in (up to ~18 s) until the
        //   train stands clear (z ≥ 6) — a picture begun on less, on 20 m, faded back into the noise within lines and
        //   left the gallery a black frame
        //   …except after a header read loud and clear (score ≥ 0.25, the mode beyond doubt): then a train at z ≥ 4 will do
        //   (a −3 dB Martin M1, whose 4.9 ms pulses build z slowly, otherwise waits past its first 40 lines)
        const bool loud = confVisScore >= kVisLoud && confStrongVis && bm == cands[0].m;
        bool resync = false;   // ★★ b101 the sync train overruled the header's mode (syncRecheck)
        if (bm && bS > 0.0 && (bZ >= kConfirmZ || (loud && bZ >= kConfirmZLoud))) {
            // ★★ b101 A HEADER MODE WHOSE LINE IS A MULTIPLE OF THE REAL ONE (Robot 72's 300 ms over Robot 36's 150): every
            //    other pulse of the real train lands on the claimed one's, so it "confirms" — and draws garbage. If a mode
            //    with half or a third of its line fits the same train as well, the train is that mode's.
            double hPhi = 0;
            if (const Mode* h = shorterTrain(*bm, bZ, bS, hPhi)) { bm = h; bPhi = hPhi; resync = true; }
        } else if (confTries >= 1) {
            // ★★ b101 A MISREAD HEADER (a bit lost in a fade names the wrong mode, and its candidates' trains never confirm):
            //    from the second look, every mode with a DIFFERENT line is tried against the sync train after the header —
            //    the line period, not the header, names it (the shortest that fits: a train also fits twice its period)
            double z2 = 0, s2 = 0, phi2 = 0;
            if (const Mode* r = syncRecheck(z2, s2, phi2)) { bm = r; bZ = z2; bS = s2; bPhi = phi2; resync = true; }
        }
        if (resync && bm) {
            if (dbg()) std::fprintf(stderr, "confirm: the sync train says %s (the header said %s)\n", bm->name, cands[0].m->name);
            status(std::string("the header said ") + cands[0].m->name + ", the sync says " + bm->name);
        }
        if (bm && bS > 0.0 && (bZ >= kConfirmZ || (loud && bZ >= kConfirmZLoud) || resync)) {
            if (bm != cands[0].m || !confAnnounced) {   // (or the sync spacing overruled the header's first reading)
                if (o.onMode) o.onMode(bm->index, bm->name);
                status(std::string("Decoding ") + bm->name + "...");
            }
            startPicture(*bm, bPhi, ms2s(bm->lineMs), confirmLines(*bm) * (confTries + 1), confDelta, confFromVis);
            return;
        }
        if (++confTries >= kConfirmTries) {
            if (confAnnounced) status(std::string("ignored a ") + cands[0].m->name + " VIS \xe2\x80\x94 no picture followed");
            st = St::Idle;
        }
    }

    /** ★★ b101 Fit mode m's train after the header (its first K lines): the phase, the whole-pulse score and its z. False
     *  when its K lines are not all in the sync score yet. */
    bool trainAfterHeader(const Mode& m, int K, double& phi, double& s, double& z) const {
        const double P0 = ms2s(m.lineMs);
        if (qAvailable() < confPhi0 + ms2s(m.startExtraMs + 45.0) + K * P0 + ms2s(m.syncMs)) return false;
        phi = confPhi0 + ms2s(m.startExtraMs); double P = P0;
        s = fit(m, phi, P, P0, 0, K, ms2s(40.0), 0, true);
        z = zScore(m, phi, P0, K, train(m, phi, P0, P0, 1, K));
        return true;
    }
    static bool samePeriod(const Mode& a, const Mode& b) { return std::fabs(a.lineMs - b.lineMs) <= 0.01 * std::max(a.lineMs, b.lineMs); }
    /** ★★ b101 A mode whose line is 1/2 or 1/3 of `m`'s and whose train after the header is as clear (z ≥ 0.85×, score ≥
     *  0.7× — the claimed mode's own picture puts only every other pulse on the shorter train, ~half its score). */
    const Mode* shorterTrain(const Mode& m, double z, double sc, double& phiOut) const {
        const Mode* best = nullptr; double bestZ = 0;
        for (const Mode& c : modes()) {
            if (samePeriod(c, m)) continue;
            bool sub = false;
            for (int k = 2; k <= 3; k++) if (std::fabs(c.lineMs * k - m.lineMs) <= 0.01 * m.lineMs) sub = true;
            if (!sub) continue;
            double phi, s2, z2;
            if (!trainAfterHeader(c, confirmLines(c) * (confTries + 1), phi, s2, z2)) continue;
            if (z2 >= 0.85 * z && s2 >= 0.7 * sc && s2 > 0 && z2 > bestZ) { best = &c; bestZ = z2; phiOut = phi; }
        }
        return best;
    }
    /** ★★ b101 Every mode whose line differs from all the header's candidates, against the train after the header: those
     *  that fit (score > 0, z ≥ kConfirmZ + 1 — a little stricter than a header's own candidate), the SHORTEST line among
     *  them that is nearly as clear as the clearest (a train also fits twice its own period). */
    const Mode* syncRecheck(double& zOut, double& sOut, double& phiOut) const {
        struct Hit { const Mode* m; double z, s, phi; };
        std::vector<Hit> hits;
        double zMax = 0;
        for (const Mode& m : modes()) {
            bool known = false;
            for (const auto& c : cands) if (samePeriod(*c.m, m)) known = true;
            if (known) continue;
            double phi, s, z;
            if (!trainAfterHeader(m, confirmLines(m) * (confTries + 1), phi, s, z)) continue;
            if (dbg()) std::fprintf(stderr, "  recheck %s s %.3f z %.1f\n", m.name, s, z);
            if (s > 0.0 && z >= kConfirmZ + 1.0) { hits.push_back({&m, z, s, phi}); zMax = std::max(zMax, z); }
        }
        const Hit* best = nullptr;
        for (const Hit& h : hits) if (h.z >= 0.85 * zMax && (!best || h.m->lineMs < best->m->lineMs - 1e-9)) best = &h;
        if (!best) return nullptr;
        zOut = best->z; sOut = best->s; phiOut = best->phi;
        return best->m;
    }

    // ═══ No VIS: a picture found by its sync train ═════════════════════════════════════════════
    void idleStep() {
        // keep the history bounded
        const int64_t keep = pEnd() - (int64_t)(kHistoryS * fsI);
        if (keep > pBase + (int64_t)(8 * fsI)) trimBefore(keep);
        if (pEnd() < nextNoVis) return;
        nextNoVis = pEnd() + (int64_t)(2.5 * fsI);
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
        double bestScore = 0, bPeak = 0; const Mode* bm = nullptr; double bPhase = 0, bP = 0; int bLines = 0;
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
                // ★ the fold's peak against the rest of the line (a z-score: the same test at 30 dB and at −3 dB), and
                //   against the next-highest elsewhere (a train at half this period folds into two equal peaks)
                const int guard = (int)std::ceil(2.0 * Ls / step) + 2;
                double second = -1e9, mu = 0, mu2 = 0; int cnt = 0;
                for (int b = 0; b < nb; b++) {
                    int d = std::abs(b - pk); d = std::min(d, nb - d);
                    if (d <= guard) continue;
                    const double v = (double)fold[b] / nL;
                    second = std::max(second, v); mu += v; mu2 += v * v; cnt++;
                }
                if (cnt < 8) continue;
                mu /= cnt; const double sd = std::sqrt(std::max(1e-12, mu2 / cnt - mu * mu));
                const double zp = (peak - mu) / sd, zs = (second - mu) / sd;
                if (zp >= kNoVisZ && zp - zs >= 3.0 && peak > 0.02) {
                    if (zp > bestScore) { bestScore = zp; bm = &m; bPhase = tStart + pk * step; bP = P; bLines = nL; bPeak = peak; }
                }
            }
        }
        if (!bm) return;
        if (videoShare(*bm, bPhase - ms2s(bm->syncOffMs), bP, bLines, tStart) < kNoVisVideo) return;
        const Mode& m = *bm;
        const double P0 = ms2s(m.lineMs), so = ms2s(m.syncOffMs), Ls = ms2s(m.syncMs);
        // the train's line clock over the window, then walk back to where the picture began
        double phi = bPhase - so, P = bP;           // line 0 = the first line in the window
        fit(m, phi, P, P0, 0, bLines, Ls, 1500, false);
        int back = 0;
        for (; bPeak >= 0.25;) {   // (a weak train: from the window's start — single lines say too little)
            const double t = phi - (back + 1) * P + so;
            if (t < std::max((double)historyFrom, (double)pBase + Wh)) break;
            const double e1 = eAt(t, Ls), e2 = (t - P >= historyFrom) ? eAt(t - P, Ls) : -1;
            if (!(e1 >= 0.25 || (e1 > -0.3 && e2 >= 0.35))) break;   // a pulse, or one faded pulse in a train that goes on
            back++;
        }
        phi -= back * P;
        // …and forward past lines with no pulse (the window may begin before the transmission did)
        if (!back && bPeak >= 0.25) {
            int fwd = 0;
            while (fwd < bLines - 2) {
                const double t = phi + fwd * P + so;
                if (eAt(t, Ls) >= 0.25 && eAt(t + P, Ls) >= 0.25) break;
                fwd++;
            }
            phi += fwd * P;
            if (dbg()) std::fprintf(stderr, "novis fwd %d\n", fwd);
        }
        if (dbg()) { std::fprintf(stderr, "novis %s back %d phi %.3f s P %.2f (P0 %.2f) tStart %.3f\n", m.name, back, phi / fsI, P, P0, tStart / fsI);
            for (int k = -3; k < 4; k++) std::fprintf(stderr, "  line %d e %.3f\n", k, eAt(phi + k * P + so, Ls)); }
        if (holdProbe) {
            // the held picture's own train, on its own clock: not a new picture (playStep decides whether it is back)
            if (&m == pic.m) {
                double d = std::fmod(phi - pic.phi, pic.P); if (d < 0) d += pic.P;
                if (std::min(d, pic.P - d) < 0.05 * pic.P) {
                    // ★★ 12-22 the held picture's own train, on its own clock, standing out over ~14 s (z ≥ 7.5 and the video in
                    //   band): it IS back — the end taken back here (IT9JFO's S1, 09:31 replay: the 8 s rejoin test never got
                    //   there, and the picture was cut in two when its clock drifted past this test 20 s later)
                    if (dbg()) std::fprintf(stderr, "held %s (over after line %d): its own train found again \xe2\x80\x94 the end taken back\n", pic.m->name, pic.provEnd);
                    // …on the train's clock: the period through line 0 and the line found (the held picture's clock had drifted
                    //   off it — scored on it, the lines since the end showed no pulses and ended it again at once), and the
                    //   lines since the end scored again on it
                    const long k = std::lround((phi - pic.phi) / pic.P);
                    if (k > 0) {
                        const double nP = (phi - pic.phi) / (double)k;
                        if (std::fabs(nP / pic.P - 1.0) < 0.002) {
                            pic.P = nP;
                            const double sc = pic.P / pic.P0, Lsc = ms2s(m.syncMs) * sc;
                            for (int l = pic.provEnd + 1; l < pic.next; l++)
                                pic.ev[l] = (float)eSync(pic.phi + l * pic.P + ms2s(m.syncOffMs) * sc, Lsc, ms2s(m.edgeMs) * sc);
                        }
                    }
                    pic.provEnd = -1; pic.rejoinAt = -1; pic.lastFit = pic.next;
                    return;
                }
            }
            // another picture: the held one closes at its end, and the search that starts pictures when idle takes the new one
            //   from there, at once (its own walk to the start — a picture started from this probe began late or early)
            if (dbg()) std::fprintf(stderr, "held %s (over after line %d) closed: %s found after it\n", pic.m->name, pic.provEnd, m.name);
            finishPicture(-1, pic.provEnd + 1);
            nextNoVis = 0;
            return;
        }
        if (o.onMode) o.onMode(m.index, m.name);
        status(std::string("Decoding ") + m.name + "...");
        startPicture(m, phi, P, std::max(0, (int)((tEnd - phi) / P) - 1), 0.0);
    }

    /** ★ Is it SSTV? Between the pulses of a found train, the share of the signal (weighted by its coherence, so noise
     *  counts for little) whose frequency lies in the picture's band, 1450–2350 Hz — near 1 for a picture, low for the
     *  data modes whose beat can fold into a train (NAVTEX's or RTTY's two tones, a CW note). 4 ms blocks, lag 4. */
    double videoShare(const Mode& m, double phi, double P, int nL, double tFrom) {
        const double blk = ms2s(4.0), Ls = ms2s(m.syncMs);
        const std::complex<float> rot = std::polar(1.0f, (float)(-2 * kPi * 1700.0 * kQLag / fsI));
        double in = 0, all = 0;
        std::vector<float> pr((size_t)std::ceil(blk) * 2 + 8);
        for (int l = 0; l < nL; l++) {
            const double t0 = phi + l * P;
            if (t0 < tFrom) continue;
            for (double t = t0 + ms2s(m.syncOffMs) + Ls + ms2s(3.0); t + blk < t0 + P + ms2s(m.syncOffMs) - ms2s(1.0); t += blk) {
                const int64_t a = (int64_t)t, b = a + (int64_t)blk;
                if (a - kQLag < pBase || b > pEnd()) continue;
                products(a, b, kQLag, pr.data());
                std::complex<float> S(0, 0); double A = 0;
                for (int64_t k = 0; k < b - a; k++) { S += std::complex<float>(pr[2 * k], pr[2 * k + 1]); A += std::abs(std::complex<float>(pr[2 * k], pr[2 * k + 1])); }
                if (A <= 0) continue;
                const double w = std::norm(S) / (A * A), f = 1700.0 + std::arg(S * rot) * fsI / (2 * kPi * kQLag);
                all += w; if (f > 1450 && f < 2350) in += w;
            }
        }
        return all > 0 ? in / all : 0;
    }

    // ═══ The picture ═══════════════════════════════════════════════════════════════════════════
    void startPicture(const Mode& m, double phi, double P, int known, double delta, bool fromVis = false) {
        pic = Pic();
        pic.fromVis = fromVis;
        pic.minGood = known;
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
        if (b <= a) return {0, 0};
        std::vector<float> pr((size_t)(b - a) * 2);
        const_cast<Impl*>(this)->products(a, b, 1, pr.data());
        double re = 0, im = 0;
        for (int64_t k = 0; k < b - a; k++) { re += pr[(size_t)k * 2]; im += pr[(size_t)k * 2 + 1]; }
        const std::complex<double> nb = noiseAt(t, 0.5 * fsI) * rN * (double)(b - a);
        return {re - nb.real(), im - nb.imag()};
    }

    /** Render one scan: npx pixels spread over [t0, t0 + dur), into out (frequency mapped 1500→0, 2300→255). */
    void renderScan(double t0, double dur, int npx, double ext, float* out) {
        t0 += 0.5;   // the lag product P[k] = z[k]·z*[k−1] belongs to k − ½
        const int64_t lo = (int64_t)std::floor(t0 - ext) - 1, hi = (int64_t)std::ceil(t0 + dur + ext) + 1;
        const int m = (int)(hi - lo);
        preRe.resize(m + 1); preIm.resize(m + 1); tmpA.resize((size_t)m * 2);
        // the lag products over the span (zero outside the store)
        products(lo, hi, 1, tmpA.data());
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
        if (pic.snr < kBankSnr) bankScan(t0 - 0.5, dur, npx, ext, lo, m, out);
    }
    /** ★★ THE WEAK-SIGNAL PIXEL. Below ~18 dB the angle of a pixel's lag products is sometimes nowhere near the truth
     *  (the FM threshold: noise takes the phase for a sample or two and the estimate lands anywhere, a speckle at full
     *  black or white). So each pixel is also read against a bank of tones, 1400–2350 Hz every 50 Hz: the energy of
     *  its window at each is the likelihood of that frequency (a tone of unknown phase in white noise: ln L = |C(f)|² /
     *  (n·N)), and the pixel is the posterior MEAN over the bank — the least-squares estimate for a picture whose pixels
     *  could be anything in range. Where the likelihood is sharp that is the lag-product value anyway (kept within
     *  ±kBankClamp of the posterior mean, which keeps its full resolution); where it is broad the pixel is drawn toward
     *  what its window as a whole says instead of jumping to an extreme. z for [lo, lo + m) is in zf + 2 (products()). */
    void bankScan(double t0, double dur, int npx, double ext, int64_t lo, int m, float* out) {
        constexpr int K = kBankK;
        const double f0 = 1900.0 - kBankDf * (K - 1) / 2.0 + pic.delta, df = kBankDf;
        bre.resize((size_t)(m + 1) * K); bim.resize((size_t)(m + 1) * K);
        sstvk::toneBank(zf.data() + 2, m, (float)(2 * kPi * f0 / fsI), (float)(2 * kPi * df / fsI), K, bre.data(), bim.data());
        const double N = std::max(1e-6, noiseAt(t0 + 0.5 * dur, 0.5 * fsI));
        const double dp = dur / npx;
        const float vScale = 255.0f / 800.0f, cl = (float)(kBankClamp * vScale);
        float cr[K], ci[K], L[K];
        auto row = [&](double x, int k, float& r, float& i) {
            x -= lo; if (x < 0) x = 0; if (x > m) x = m;
            const int q = std::min(m - 1, (int)x); const float f = (float)(x - q);
            const size_t a = (size_t)q * K + k, b = a + K;
            r = bre[a] + f * (bre[b] - bre[a]); i = bim[a] + f * (bim[b] - bim[a]);
        };
        for (int p = 0; p < npx; p++) {
            const double a = t0 + p * dp - ext, b = t0 + (p + 1) * dp + ext;
            const float inv = (float)(1.0 / ((b - a) * N));
            float lmax = -1e30f;
            for (int k = 0; k < K; k++) {
                float r0, i0, r1, i1; row(a, k, r0, i0); row(b, k, r1, i1);
                cr[k] = r1 - r0; ci[k] = i1 - i0;
                L[k] = (cr[k] * cr[k] + ci[k] * ci[k]) * inv;
                lmax = std::max(lmax, L[k]);
            }
            float sw = 0, sf = 0;
            for (int k = 0; k < K; k++) { const float w = sstvk::expNeg(L[k] - lmax); sw += w; sf += w * (float)k; }
            const float vmm = (float)((f0 + df * sf / sw - 1500.0 - pic.delta) * vScale);
            const float d = out[p] - vmm;
            out[p] = vmm + (d > cl ? cl : (d < -cl ? -cl : d));
        }
    }
    /** The window widening for a weak picture (adaptive): 0 … 0.5 pixel each side. */
    double extFor(double dp) const {
        if (!adaptive) return 0;
        const double k0 = kWin0, k1 = kWin1, ka = kWinA;
        double wmin = std::max(0.0, (k0 - pic.snr) * k1) * (fsI / 12000.0);
        // ★ PD-120 and Pasokon P3 send pixels shorter (≤ 0.21 ms) than the SSB channel can carry as FM; a window under
        //   ~0.33 ms adds noise and no detail (measured: no loss at 30 dB, the bar colours 8.6 → <8 levels at 20 dB)
        if (dp < 2.6 * fsI / 12000.0) wmin = std::max(wmin, 4.0 * fsI / 12000.0);
        const double alpha = 1.0 + std::max(0.0, (k0 - pic.snr) * ka);
        const double w = std::max({dp, wmin, dp * alpha});
        return 0.5 * (w - dp);
    }

    /** ★★ CHROMA NOISE (Stuart 12-02: the new pixels are sharper but weak pictures carry heavy colour speckle). The eye
     *  takes its detail from brightness and forgives blurred colour — analogue TV's trick: so under ~20 dB the COLOUR
     *  (R-Y and B-Y, sent as such by Robot and PD, or taken out of R, G, B for Martin, Scottie, Pasokon and Wraase) is
     *  smoothed along the line and down the picture, harder as the SNR falls; brightness stays as sharp as it came. */
    double chromaStrength() const { return std::max(0.0, std::min(1.0, (kChromaSnr - pic.snr) / kChromaSpan)); }
    /** ★ Brightness under ~10 dB: a 3-point median along the line — it takes out the single-pixel spikes the FM threshold
     *  leaves (a lone black or white dot) and leaves every edge where it was. */
    void lumaClean(float* y, int n) {
        if (pic.snr >= kLumaMedSnr || n < 3) return;
        tmpS.assign(y, y + n);
        for (int i = 1; i + 1 < n; i++) {
            const float a = tmpS[i - 1], b = tmpS[i], c = tmpS[i + 1];
            y[i] = std::max(std::min(a, b), std::min(std::max(a, b), c));
        }
    }
    /** Two passes of a box of radius r (a triangle), in place. */
    void boxSmooth(float* c, int n, int r) {
        if (r <= 0 || n < 3) return;
        tmpS.resize((size_t)n + 1);
        for (int pass = 0; pass < 2; pass++) {
            tmpS[0] = 0; for (int i = 0; i < n; i++) tmpS[i + 1] = tmpS[i] + c[i];
            for (int i = 0; i < n; i++) { const int a = std::max(0, i - r), b = std::min(n, i + r + 1); c[i] = (tmpS[b] - tmpS[a]) / (float)(b - a); }
        }
    }
    /** Smooth one colour-difference row: along the line (radius scaled to its width) and toward the line above (slot). */
    void chromaClean(float* c, int n, int slot, double st) {
        if (st <= 0) { pic.prevC[slot].clear(); return; }
        const int r = (int)std::lround(st * kChromaR * n / 320.0);
        boxSmooth(c, n, r);
        auto& pv = pic.prevC[slot];
        if ((int)pv.size() == n) {
            const float a = (float)(kChromaV * st);
            for (int i = 0; i < n; i++) c[i] = c[i] * (1 - a) + pv[i] * a;
        }
        pv.assign(c, c + n);
    }
    /** RGB modes: the two colour differences from R, G, B (BT.601 luma weights), cleaned, and back. */
    void rgbClean(float* R, float* G, float* B, int n) {
        const double st = chromaStrength();
        if (st <= 0) { pic.prevC[0].clear(); pic.prevC[1].clear(); return; }
        cr.resize(n); cb.resize(n); yl.resize(n);
        for (int i = 0; i < n; i++) { yl[i] = 0.299f * R[i] + 0.587f * G[i] + 0.114f * B[i]; cr[i] = R[i] - yl[i]; cb[i] = B[i] - yl[i]; }
        chromaClean(cr.data(), n, 0, st); chromaClean(cb.data(), n, 1, st);
        lumaClean(yl.data(), n);
        for (int i = 0; i < n; i++) { R[i] = yl[i] + cr[i]; B[i] = yl[i] + cb[i]; G[i] = (yl[i] - 0.299f * R[i] - 0.114f * B[i]) / 0.587f; }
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
            rgbClean(vals[2].data(), vals[0].data(), vals[1].data(), W);
            for (int x = 0; x < W; x++) { rowBuf[x*3] = clamp8(vals[2][x]); rowBuf[x*3+1] = clamp8(vals[0][x]); rowBuf[x*3+2] = clamp8(vals[1][x]); }
            emit(l); break;
        case Enc::RGB:
            rgbClean(vals[0].data(), vals[1].data(), vals[2].data(), W);
            for (int x = 0; x < W; x++) { rowBuf[x*3] = clamp8(vals[0][x]); rowBuf[x*3+1] = clamp8(vals[1][x]); rowBuf[x*3+2] = clamp8(vals[2][x]); }
            emit(l); break;
        case Enc::BW:
            lumaClean(vals[0].data(), W);
            for (int x = 0; x < W; x++) rowBuf[x*3] = rowBuf[x*3+1] = rowBuf[x*3+2] = clamp8(vals[0][x]);
            emit(l); break;
        case Enc::R72:
            lumaClean(vals[0].data(), W);
            chromaClean(vals[1].data(), m.scan[1].npx, 0, chromaStrength()); chromaClean(vals[2].data(), m.scan[2].npx, 1, chromaStrength());
            yuvRow(vals[0].data(), vals[1].data(), vals[2].data(), m.scan[1].npx); emit(l); break;
        case Enc::PD:
            lumaClean(vals[0].data(), W); lumaClean(vals[3].data(), W);
            chromaClean(vals[1].data(), W, 0, chromaStrength()); chromaClean(vals[2].data(), W, 1, chromaStrength());
            yuvRow(vals[0].data(), vals[1].data(), vals[2].data(), W); emit(2 * l);
            yuvRow(vals[3].data(), vals[1].data(), vals[2].data(), W); emit(2 * l + 1); break;
        case Enc::R36: {
            // which chroma this line carries: its separator's tone (1500 → R-Y, 2300 → B-Y), voted over the picture
            float sep;
            renderScan(t + ms2s(m.sepMs + 0.5) * sc, ms2s(3.5) * sc, 1, 0, &sep);
            const double w = std::min(1.0, std::fabs(sep - 127.5) / 127.5);
            pic.r36vote += ((sep > 127.5) == (bool)(l & 1)) ? w : -w;   // + : odd lines carry B-Y (the standard)
            pic.r36kind[l] = sep > 127.5 ? 1.0f : 0.0f;
            lumaClean(vals[0].data(), W);
            chromaClean(vals[1].data(), m.scan[1].npx, pic.r36kind[l] > 0.5f ? 1 : 0, chromaStrength());   // per chroma kind
            pic.r36y[l] = vals[0]; pic.r36c[l] = vals[1];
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
            if (dbg() && (l % 16) == 0) std::fprintf(stderr, "%s line %d delta %.1f snr %.1f ext %.2f (dp %.2f)\n", m.name, l, pic.delta, pic.snr, extFor(ms2s(m.scan[0].durMs) / m.scan[0].npx), ms2s(m.scan[0].durMs) / m.scan[0].npx);
            drawLine(l, pic.phi, pic.P);
            if (o.onLineQuality) for (int r = 0; r < m.rows; r++) o.onLineQuality(l * m.rows + r, pic.ev[l], (float)pic.snr);   // ★★ b101
            pic.next = l + 1;
            // the line clock, re-fitted to the whole train so far
            if (pic.provEnd < 0 && pic.next >= 12 && pic.next - pic.lastFit >= (pic.next < 64 ? 8 : 16)) {   // never fitted to the noise after an end
                double phi = pic.phi, P = pic.P;
                const double s = fit(m, phi, P, pic.P0, 0, pic.next, ms2s(m.syncMs) * 0.5, pic.lastFit ? 800 : 2500, false);
                if (s > 0.02) { pic.phi = phi; pic.P = P; }
                pic.lastFit = pic.next;
            }
            // ★ HAS IT ENDED? Its sync train over the last stretch against the same lines read at other phases (a z-score:
            //   a −3 dB picture's pulses score only ~0.05, but still stand clear of the rest of their line). A picture whose
            //   pulses stood clear (mean ≥ 0.3) ends when ~8 s are without them (z < 2). A weak one wanders in and out, and
            //   ending it early splits it in pieces: it ends when ~8 s show nothing at all (z < 0.5) or ~16 s too little
            //   (z < 1.5) — a picture really over costs only the wait (the rows after its last line are blanked by the redraw).
            //   ★★ 12-08 (Stuart: the Air's gallery, "a load that are clean then suddenly cut off"): the strong picture's
            //   window was ~3 s, and 20 m's QSB takes a strong signal fully under for 3-6 s mid-picture — it ended there,
            //   and the rest came out as a second fragment once the signal returned (74 of 390 pictures on the Air's
            //   14.230 cut with a new one ≤8 s later). A synthetic 3-7 s full fade now keeps ONE picture with a noise band
            //   (test-sstv-quality fade rows); a sender that stops is still ended at its last line, ~5 s later than before.
            //   A new header still ends it at once (the mid-picture header check: its train is gone).
            double before = 0; int nb4 = 0;
            for (int k = std::max(0, pic.next - 40); k < pic.next; k++) { before += pic.ev[k]; nb4++; }
            if (nb4 >= 8 && before / nb4 >= 0.3) pic.wasStrong = true;
            const double lineS = m.lineMs * 1e-3;
            const int N8 = std::max(6, (int)std::ceil(8.0 / lineS)),
                      N16 = std::max(10, (int)std::ceil(16.0 / lineS));
            auto zOver = [&](int n, double& sm) {
                sm = 0; for (int k = pic.next - n; k < pic.next; k++) sm += pic.ev[k];
                sm /= n;
                double mu, sd;
                return sm >= 0.3 ? 99.0 : recentZ(pic.next - n, pic.next, sm, mu, sd);
            };
            bool ended = false; double sm = 0;
            if (pic.wasStrong && pic.next >= N8) ended = zOver(N8, sm) < 2.0;
            if (!ended && pic.next >= N8) { const double z8 = zOver(N8, sm); ended = z8 < 0.5 || sm < -0.05; }
            if (!ended && !pic.wasStrong && pic.next >= N16) ended = zOver(N16, sm) < 1.5;
            if (dbg() && (ended || (l % 8) == 0)) std::fprintf(stderr, "line %d ev %.3f sm %.3f strong %d ended %d\n", l, pic.ev[l], sm, (int)pic.wasStrong, (int)ended);
            /* ★★★ 12-22 AN END IS PROVISIONAL UNTIL THE MODE'S FULL LENGTH (Stuart 12-21: "entries upon entries of just a thin
             *  bar of noise"; vs UberSDR on 14.230 the Air saved 238 part pictures to its 0 — 115 of them the SAME mode starting
             *  again inside the picture's own time: a fade longer than the end rule split one picture into pieces). The verdict
             *  marks the last good line; the picture stays open. Its train standing clear again (8 s: pulses ≥ 0.3, or z ≥ 4) takes the mark
             *  back — one picture. A new header still cuts it at once (onVis). Reaching the full length with the mark still set
             *  closes it there, the rows below blanked (finishPicture) — never a noise tail, the WEFAX lesson.
             *  ★★★ 12-22 REAL BAND NOISE (the 14.230 replay, a false no-VIS Scottie DX at 07:41): its train reached z 4.59 in a hold
             *  and took the end back — 116 rows of noise where the old decoder kept 16. Synthetic noise never passed 3.91 (8 seeds ×
             *  18 cases), real noise 4.68; a train that is really back climbs (z 8 → 25 within lines). So z ≥ 8 (or pulses ≥ 0.3) takes
             *  the end back at once; z 4–8 only if it HOLDS — ~8 s more never ended and z ≥ 2 throughout (the noise fell to 1.65
             *  within 6). */
            if (pic.provEnd >= 0) {
                if (pic.next >= N8) {
                    const double z = ended ? 0.0 : zOver(N8, sm);
                    if (pic.rejoinAt >= 0) {
                        if (ended || (sm < 0.3 && z < 2.0)) {
                            if (dbg()) std::fprintf(stderr, "line %d: the train came back at %d but did not hold (z %.2f)\n", l, pic.rejoinAt, z);
                            pic.rejoinAt = -1;
                        } else if (l - pic.rejoinAt >= N8 || sm >= 0.3 || z >= 8.0) {
                            if (dbg()) std::fprintf(stderr, "line %d: the train is back since %d \xe2\x80\x94 the end at %d taken back\n", l, pic.rejoinAt, pic.provEnd);
                            pic.provEnd = -1; pic.rejoinAt = -1; pic.lastFit = pic.next;
                        }
                    } else if (!ended && (sm >= 0.3 || z >= 8.0)) {
                        if (dbg()) std::fprintf(stderr, "line %d: the train is back (z %.2f) \xe2\x80\x94 the end at %d taken back\n", l, z, pic.provEnd);
                        pic.provEnd = -1; pic.lastFit = pic.next;
                    } else if (!ended && z >= 4.0) pic.rejoinAt = l;
                }
                continue;
            }
            if (ended) {
                // the last line of signal: the end of the last ~2 s stretch whose train still stands clear (z ≥ 2.5)
                const int W = std::max(8, (int)std::ceil(4.0 / lineS));
                int last = pic.minGood - 1;   // never short of the lines that started it
                for (int e = pic.next; e >= W && e - 1 > last; e--) {
                    double s2 = 0; for (int k = e - W; k < e; k++) s2 += pic.ev[k];
                    s2 /= W;
                    double mu, sd;
                    if (s2 >= 0.3 || recentZ(e - W, e, s2, mu, sd) >= 2.0) { last = e - 1; break; }
                }
                // ★★★ 12-22 (the 14.230 replay 09:31–10:31) only a picture that began with a HEADER is held open: a train found
                //   without one that ends at once is a false start far more often than a picture in a fade (noise PD-240 /
                //   PD-290 "pictures" of 7–11 lines, each held open, chained into one another through the hold search and cut a
                //   real Scottie S1 to pieces). Every split joined so far began with a header. Those end here, as before.
                if (!pic.fromVis) { finishPicture(-1, last + 1); return; }
                pic.provEnd = last;
                if (dbg()) std::fprintf(stderr, "line %d: judged over after line %d \xe2\x80\x94 held open to the full length\n", l, last);
                continue;
            }
        }
        if (pic.next >= pic.nLines) finishPicture(-1, pic.provEnd >= 0 ? pic.provEnd + 1 : pic.nLines);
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
        if (pic.provEnd >= 0) nGood = std::min(nGood, pic.provEnd + 1);   // ★★ 12-22 a header after a held-open end: the end
        const bool ended = nGood < pic.nLines;
        bool redraw = false, sheared = false; double ppm = 0;
        double phi = pic.phi, P = pic.P;
        if (autoSync && nGood >= 8) {
            fit(m, phi, P, pic.P0, 0, nGood, ms2s(m.syncMs) * 0.75, 2000, false);
            if (zScore(m, phi, P, nGood, train(m, phi, P, pic.P0, 0, nGood)) < 4.0) {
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
            pic.prevC[0].clear(); pic.prevC[1].clear();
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
        // ★★ 12-22 rows drawn live past the end are noise — blanked even when the alignment was skipped (no redraw)
        if (!redraw && ended && pic.rowsSent > nGood * m.rows) {
            rowBuf.assign((size_t)m.W * 3, 0);
            for (int y = nGood * m.rows; y < std::min(pic.rowsSent, m.H); y++) if (o.onLine) o.onLine(y, m.W, rowBuf.data());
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
        m = std::min(m, (qBase + (int64_t)qs[0].qp.size() - 1) * kQRate);
        if (m <= pBase) return;
        const size_t k = (size_t)(m - pBase);
        zs.erase(zs.begin(), zs.begin() + std::min(zs.size(), k * 2));
        {   const int64_t sgi = m / kNSeg - nBase - 2;
            if (sgi > 0 && sgi < (int64_t)nseg.size()) { nseg.erase(nseg.begin(), nseg.begin() + sgi); aseg.erase(aseg.begin(), aseg.begin() + sgi); gseg.erase(gseg.begin(), gseg.begin() + sgi); nBase += sgi; } }
        pBase = m;
        const int64_t c = m / kQRate - qBase;
        if (c > 0 && c < (int64_t)qs[0].qp.size()) {
            for (auto& q : qs) {
                const int32_t base = q.qp[(size_t)c];
                q.qp.erase(q.qp.begin(), q.qp.begin() + c);
                for (auto& v : q.qp) v -= base;
            }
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
