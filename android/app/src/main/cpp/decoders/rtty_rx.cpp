// decoders/rtty_rx.cpp — see rtty_rx.h. Written for VibeSDR (clean room, docs/v12/CLEAN-FSK.md).
#include "rtty_rx.h"
#include <algorithm>
#include <cmath>

namespace vibe {

// ★ Constants, each chosen by measurement (tools/rtty-bench synthetic rows, the DWD and PBB recordings):
constexpr double kSearchRange = 0.15;   // the per-frame timing refinement: ± this share of an element…
constexpr int kSub = 8;                 // the soft decision's constants are refreshed every this many samples
constexpr int kSearch = 4;              // …in this many steps each side
constexpr double kStopLead = 0.3;       // hunting: a start element must follow (stop − this) elements of mark
constexpr int kAfcN = 4;                // AFC: this many windows in a row must agree…
constexpr double kAfcDead = 3.0;        // …each more than this far out (Hz)…
constexpr double kAfcWin = 1.0;         // …each window this long (s)
constexpr float kEdgeFrac = 0.1f;       // a start / stop element must read at least this share of the typical element
constexpr double kAtcAmp = 0.6, kAtcNoise = 0.08;   // the trackers' weights per element

// ── ITA2 (ITU-T S.2), by code value 0..31. Figures as on US teleprinters (S = bell, J = apostrophe, D = $ …); a bell
//    prints as an apostrophe (the ITU figure for that key), never as a raw control byte. ─────────────────────────────
static const char kLetters[33] = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0";
static const char kFigures[33] = "\0" "3\n- '87\r$4',!:(5\")2#6019?&\0./;\0";

char Ita2::letterOf(int c) { return c >= 0 && c < 32 ? kLetters[c] : 0; }
char Ita2::figureOf(int c) { return c >= 0 && c < 32 ? kFigures[c] : 0; }

char32_t Ita2::code(int c) {
    c &= 31;
    if (c == kLtrs) { fig_ = false; prov_ = false; return 0; }
    if (c == kFigs) { fig_ = true; prov_ = false; return 0; }
    if (c == 0) return 0;
    const char l = kLetters[c], f = kFigures[c];
    if (c == 4 || c == 2 || c == 8) {             // space, LF, CR: the same in both shifts; decide nothing
        if (c == 4 && usos_ && fig_ && !prov_) fig_ = false;
        return (char32_t)(unsigned char)l;
    }
    if (fig_ && prov_) {
        // ★ the first printing character after a short loss settles a kept FIGURES shift
        const bool numeric = (f >= '0' && f <= '9') || f == '/' || f == '.' || f == '-';
        prov_ = false;
        if (!numeric) fig_ = false;
    }
    return (char32_t)(unsigned char)(fig_ ? f : l);
}

// ── the receiver ───────────────────────────────────────────────────────────────────────────────────────────────────
RttyRx::RttyRx(const RttyConfig& c)
    : cfg_(c), front_(c.fs, c.centre, c.shift, c.baud), level_(c.fs > 0 ? c.fs : 48000) {
    P_ = front_.samplesPerBit();
    nominal_ = front_.centre();
    if (cfg_.bits < 5 || cfg_.bits > 8) cfg_.bits = 5;
    if (!(cfg_.stop >= 1.0 && cfg_.stop <= 2.5)) cfg_.stop = 1.5;
    // ★ the amplitude and noise trackers' weights per sample (per element ÷ samples per element), tuned on the
    //   synthetic fading rows and the DWD recording
    atc_.configure((float)(kAtcAmp / P_), (float)(kAtcNoise / P_));
}

void RttyRx::retune(double c) {
    if (!std::isfinite(c)) return;
    nominal_ = c; afcOff_ = 0; afcN_ = 0;
    front_.setCentre(c);
}

void RttyRx::setState_(int s) {
    if (s == state_) return;
    state_ = s;
    if (onState) onState(s);
}

// ★ In pieces of at most a quarter of the history ring (at the final rate): a caller may hand over seconds at once (the
//   balloon bank replays its six-second history into a new decoder), and the UART reads back up to a frame.
int RttyRx::chunk_() const { return std::max(64, (int)(kRing / 4 * front_.inputRate() / front_.rate())); }

void RttyRx::process(const int16_t* x, int n) {
    if (n <= 0 || !x) return;
    for (int at = 0, c = chunk_(); at < n; at += c) {
        const int m = std::min(c, n - at);
        level_.addS16(x + at, m);
        run_(front_.process(x + at, m));
    }
}

void RttyRx::processIq(const fsk::cf32* z, int n, float scale) {
    if (n <= 0 || !z) return;
    for (int at = 0, c = chunk_(); at < n; at += c) {
        const int m = std::min(c, n - at);
        level_.addC(z + at, m, scale);
        run_(front_.processC(z + at, m, 0.5f * scale));
    }
}

void RttyRx::run_(const fsk::Block& b) {
    if (b.n > 0) {
        llr_.resize((size_t)b.n);
        const float sg = cfg_.inverted ? -1.0f : 1.0f;
        // ★ the soft decision in short runs (kSub samples), the trackers' constants taken afresh for each — frozen over a
        //   long block they lagged a second behind a signal that had just begun (a whole stored channel at once)
        for (int i0 = 0; i0 < b.n; i0 += kSub) {
            const int m = std::min(kSub, b.n - i0);
            float cu = 1, cl = 1, bias = 0;
            if (atc_.ready()) atc_.coeffs(cu, cl, bias);
            fsk::llr(b.pu + i0, b.pl + i0, m, cu, cl, bias, llr_.data() + i0);
            for (int i = i0; i < i0 + m; ++i) {
                const size_t r = (size_t)((have_ + i) & (kRing - 1));
                // ★ the trackers follow every sample — so a tone fading away is followed even while no frame passes —
                //   and are taught by the plain energy comparison, never by the soft decision they shape: taught by it,
                //   a tone whose amplitude was never learned (a start in silence) biased every decision away from itself
                atc_.update(b.pu[i], b.pl[i], b.pu[i] > b.pl[i]);
                soft_[r] = sg * llr_[(size_t)i];
                pu_[r] = b.pu[i]; pl_[r] = b.pl[i];
                zu_[r] = fsk::cf32(b.u[2 * i], b.u[2 * i + 1]); zl_[r] = fsk::cf32(b.l[2 * i], b.l[2 * i + 1]);
            }
        }
        have_ += b.n;
    }
    const bool quiet = level_.quietSec() >= 0.1;
    if (quiet) {
        if (state_ == 3) { ++resyncs_; lostBefore_ = true; lostAtSec_ = have_ / front_.rate(); }
        inFrame_ = false; consec_ = 0; errRun_ = 0; held_.clear(); markRun_ = 0;
        scan_i_ = have_; huntFrom_ = (double)have_;
        setState_(0);
        return;
    }
    if (state_ <= 0) setState_(1);
    scan_();
    if (have_ / front_.rate() - afcWinStart_ >= kAfcWin) afcWindow_();
}

float RttyRx::softAt_(double t) const {
    const long long i0 = (long long)std::floor(t);
    const float f = (float)(t - (double)i0);
    const float a = soft_[(size_t)(i0 & (kRing - 1))], b = soft_[(size_t)((i0 + 1) & (kRing - 1))];
    return a + f * (b - a);
}
void RttyRx::powersAt_(double t, float& pu, float& pl) const {
    const long long i0 = (long long)std::floor(t);
    const float f = (float)(t - (double)i0);
    const size_t a = (size_t)(i0 & (kRing - 1)), b = (size_t)((i0 + 1) & (kRing - 1));
    pu = pu_[a] + f * (pu_[b] - pu_[a]); pl = pl_[a] + f * (pl_[b] - pl_[a]);
}

void RttyRx::scan_() {
    const int np = cfg_.parity == 'N' ? 0 : 1;
    const int minMark = std::max(1, (int)std::lround(P_ * std::max(1.0 / 3, cfg_.stop - kStopLead)));
    for (;;) {
        if (inFrame_) {
            const double stopC = frameT_ + (1 + cfg_.bits + np + 0.5) * P_;
            if ((double)have_ < frameT_ + 0.5 * P_ + 2) return;
            if (softAt_(frameT_ + 0.5 * P_) >= 0) {   // the start element is not SPACE at its centre: a false start
                inFrame_ = false; huntFrom_ = frameT_ + 0.5 * P_;
                scan_i_ = (long long)std::ceil(huntFrom_); markRun_ = 0;
                continue;
            }
            if ((double)have_ < stopC + kSearchRange * P_ + 2) return;
            frameDone_(frameT_);
            continue;
        }
        if (scan_i_ < have_ - kRing + 8) scan_i_ = have_ - kRing + 8;   // never read past what the ring holds
        bool found = false;
        while (scan_i_ < have_) {
            const long long i = scan_i_++;
            const float s = soft_[(size_t)(i & (kRing - 1))];
            if (s >= 0) { ++markRun_; continue; }
            if (markRun_ >= minMark) {
                const float s0 = soft_[(size_t)((i - 1) & (kRing - 1))];
                const double tc = (double)(i - 1) + (s0 > s ? s0 / (s0 - s) : 0.0);
                if (tc >= huntFrom_) { inFrame_ = true; frameT_ = tc; found = true; }
            }
            markRun_ = 0;
            if (found) break;
        }
        if (!found) return;
    }
}

void RttyRx::frameDone_(double t0) {
    inFrame_ = false;
    const int nd = cfg_.bits, np = cfg_.parity == 'N' ? 0 : 1;
    const int nEl = 1 + nd + np + 1;             // start, data, parity, first stop
    // ★ the frame's timing refined: the crossing that found the start element is one noisy instant, so the whole
    //   frame is read at the small offset (±0.3 element) where its elements read most clearly — every element's
    //   centre, not one edge, places it
    float sv[12];
    {
        double bestD = 0; float bestA = -1;
        for (int q = refine_ ? -kSearch : 0; q <= (refine_ ? kSearch : 0); ++q) {
            const double d = q * (kSearchRange / kSearch) * P_;
            float a = 0;
            for (int k = 0; k < nEl; ++k) a += std::fabs(softAt_(t0 + d + (k + 0.5) * P_));
            if (a > bestA) { bestA = a; bestD = d; }
        }
        t0 += bestD;
    }
    for (int k = 0; k < nEl; ++k) sv[k] = softAt_(t0 + (k + 0.5) * P_);
    int v = 0, ones = 0;
    for (int k = 0; k < nd; ++k) if (sv[1 + k] > 0) { v |= 1 << k; ++ones; }
    bool parOk = true;
    if (np) {
        const bool pb = sv[1 + nd] > 0;
        switch (cfg_.parity) {
            case 'E': parOk = ((ones + (pb ? 1 : 0)) & 1) == 0; break;
            case 'O': parOk = ((ones + (pb ? 1 : 0)) & 1) == 1; break;
            case 'M': parOk = pb; break;
            case 'S': parOk = !pb; break;
            default: break;
        }
    }
    // ★ STRICT (refinement off — RTTY AUTO's competing candidates): every element must not only have the right sign
    //   but read CLEARLY (a tenth of the frame's median element) — a reader of the wrong speed samples some element
    //   on a transition, and a 1-stop reader of a 1.5-stop signal or a start found on a data transition reads near
    //   zero there. With the refinement on (one chosen decoder) it is
    //   not needed: the frame is read where it is clearest, and measured it only cost characters.
    // the threshold: a share of the frame's own MEDIAN element (the soft decision's scale swings with the signal and
    // the trackers; a frame read at the right speed has every element solid, a wrong reader has one near zero)
    float need = 0;
    if (!refine_) {
        float a[12];
        for (int k = 0; k < nEl; ++k) a[k] = std::fabs(sv[k]);
        std::nth_element(a, a + nEl / 2, a + nEl);
        need = kEdgeFrac * a[nEl / 2];
    }
    bool clear = true;   // STRICT: every element clear of the threshold, not only the start and stop
    if (need > 0) for (int k = 1; k + 1 < nEl; ++k) if (std::fabs(sv[k]) < need) clear = false;
    const bool good = sv[0] < -need && sv[nEl - 1] > need && parOk && clear;
    const double now = (t0 + nEl * P_) / front_.rate();
    if (!good) {
        // ★ a framing error counts once the receiver has framed anything at all: before that it is only searching (a
        //   channel cut in mid-character, a signal still starting) — and RTTY AUTO / the skimmer score on these counts
        if (good_ > 0) ++bad_;
        ++afcBad_; consec_ = 0; ++errRun_;
        if (state_ == 3 && errRun_ >= 3) { setState_(1); ++resyncs_; lostBefore_ = true; lostAtSec_ = now; held_.clear(); }
        else if (state_ == 2) { setState_(1); held_.clear(); }
        // ★ a framing error: look for a start element again just after the false one
        huntFrom_ = t0 + 0.5 * P_;
        scan_i_ = (long long)std::ceil(huntFrom_); markRun_ = 0;
        return;
    }
    ++good_; ++afcGood_; ++consec_; errRun_ = 0;
    // the trackers learn from every element of a good frame; the AFC reads the ON tone's rotation at each
    for (int k = 0; k < nEl; ++k) {
        const double t = t0 + (k + 0.5) * P_;
        float pu, pl; powersAt_(t, pu, pl);
        const bool mark = sv[k] > 0, upper = mark != cfg_.inverted;
        const long long i = (long long)std::lround(t);
        const fsk::cf32* z = upper ? zu_ : zl_;
        afcAcc_ += z[(size_t)(i & (kRing - 1))] * std::conj(z[(size_t)((i - 1) & (kRing - 1))]);
    }
    if (cfg_.ascii && onData) onData((uint8_t)v);
    if (state_ == 3) emitCode_(v);
    else if (consec_ >= 2) {
        if (lostBefore_ && !cfg_.ascii) {
            if (now - lastCharSec_ < 5.0) ita2_.resync(); else ita2_.reset();
        }
        setState_(3);
        for (int h : held_) emitCode_(h);
        held_.clear();
        emitCode_(v);
    } else { held_.assign(1, v); setState_(2); }
    // the next start element: from the first stop element's centre, accepted from 0.3 element before it is due
    const double stopC = t0 + (1 + nd + np + 0.5) * P_;
    huntFrom_ = t0 + (1 + nd + np + cfg_.stop - 0.3) * P_;
    scan_i_ = (long long)std::floor(stopC); markRun_ = 1 << 20;   // in the stop element: its mark counts in full
}

void RttyRx::emitCode_(int v) {
    char32_t ch;
    if (cfg_.ascii) ch = (char32_t)(cfg_.bits == 7 ? (v & 0x7f) : v);
    else ch = ita2_.code(v);
    if (!ch) return;
    lastCharSec_ = have_ / front_.rate();
    if (onChar) onChar(ch);
}

void RttyRx::afcWindow_() {
    afcWinStart_ = have_ / front_.rate();
    const unsigned long g = afcGood_, b = afcBad_;
    const fsk::cf32 acc = afcAcc_;
    afcAcc_ = fsk::cf32(); afcGood_ = afcBad_ = 0;
    if (!afc_ || g < (unsigned long)(3 * kAfcWin) || g < 4 * b || std::abs(acc) <= 0) { afcN_ = 0; return; }
    const double est = std::arg(acc) * front_.rate() / (2 * M_PI);
    for (int k = 0; k + 1 < kAfcN; ++k) afcHist_[k] = afcHist_[k + 1];
    afcHist_[kAfcN - 1] = est;
    if (++afcN_ < kAfcN) return;
    afcN_ = kAfcN;
    // ★ kAfcN windows in a row must agree in sign, each more than kAfcDead out; the move is half the last two's mean
    double lo = afcHist_[0], hi = lo;
    for (int k = 0; k < kAfcN; ++k) { lo = std::min(lo, afcHist_[k]); hi = std::max(hi, afcHist_[k]); }
    if (!(lo > kAfcDead || hi < -kAfcDead)) return;
    const double mean = 0.5 * (afcHist_[kAfcN - 2] + afcHist_[kAfcN - 1]);
    const double lim = front_.shift() / 2;
    double off = afcOff_ + 0.5 * mean;
    off = std::max(-lim, std::min(lim, off));
    const double moved = off - afcOff_;
    if (moved == 0) return;
    afcOff_ = off;
    front_.setCentre(nominal_ + afcOff_);
    for (int k = 0; k < kAfcN; ++k) afcHist_[k] -= moved;   // the earlier windows, as if measured on the new centre
}

} // namespace vibe
