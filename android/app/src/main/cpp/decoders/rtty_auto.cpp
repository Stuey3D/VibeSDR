// rtty_auto — see rtty_auto.h.
#include "rtty_auto.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>

namespace vibe {

namespace {
// In-place radix-2 FFT (n a power of two). Run twice a second on 8192 points — a few ms on a Pi 2.
void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * (float)M_PI / (float)len;
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1, 0);
            for (size_t k = 0; k < len / 2; k++) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl;
            }
        }
    }
}
}

namespace rttyscore {
SyncVerdict syncVerdict(const int* runs, const bool* upper, int n, int sr) {
    SyncVerdict v; v.runs = n;
    if (n < 200 || sr <= 0) return v;
    // the bit: the most common run between 4 and 400 ms, in 2 ms bins
    int hist[200] = {};
    long upS = 0, allS = 0;
    for (int i = 0; i < n; ++i) {
        const double ms = 1000.0 * runs[i] / sr;
        if (ms >= 4 && ms < 400) ++hist[(int)((ms - 4) / 2)];
        allS += runs[i]; if (upper[i]) upS += runs[i];
    }
    int best = 0; for (int i = 1; i < 198; ++i) if (hist[i] > hist[best]) best = i;
    const double bitMs = 4 + 2 * best + 1;
    static const double kStd[] = { 45.45, 50, 75, 100, 150, 200, 300 };
    double baud = kStd[0];
    for (double b : kStd) if (std::fabs(1000.0 / b - bitMs) < std::fabs(1000.0 / baud - bitMs)) baud = b;
    const double bit = (double)sr / baud;
    int whole = 0, half = 0, used = 0;
    for (int i = 0; i < n; ++i) {
        const double r = runs[i] / bit;
        if (r < 0.6 || r > 8) continue;
        ++used;
        if (std::fabs(r - std::round(r)) < 0.15) ++whole;
        if (r > 1.2 && std::fabs((r - 0.5) - std::round(r - 0.5)) < 0.12) ++half;
    }
    if (!used) return v;
    v.baud = baud; v.bitSec = bitMs / 1000.0;
    v.whole = (double)whole / used; v.half = (double)half / used; v.balance = allS ? (double)upS / allS : 0;
    v.sync = v.whole >= 0.85 && v.half <= 0.04 && v.balance >= 0.35 && v.balance <= 0.65
          && std::fabs(1000.0 / baud - bitMs) / (1000.0 / baud) < 0.15;
    return v;
}
const std::vector<double>& bauds() { static const std::vector<double> b{ 45.45, 50.0, 75.0 }; return b; }
const std::vector<double>& shifts() { static const std::vector<double> s{ 170.0, 200.0, 425.0, 450.0, 850.0 }; return s; }
const std::vector<Setting>& all() {
    // ★ 1.5 AND 1 stop bit (PBB Den Helder sends 1, 2026-10-04). A 1-stop decoder that waits for each start bit also
    //   reads 2-stop signals (the extra stop is idle to it), so these two framings cover every async ITA2 station.
    static const std::vector<Setting> a = [] {
        std::vector<Setting> v;
        for (double b : bauds()) for (int one = 0; one < 2; one++) for (int inv = 0; inv < 2; inv++) v.push_back({ b, inv != 0, one != 0 });
        return v;
    }();
    return a;
}
double snapShift(double shift, bool narrow) {
    double bestS = 0, bestD = 1e9;
    auto tryS = [&](double s) { const double d = std::fabs(shift - s); if (d <= s * 0.12 && d < bestD) { bestD = d; bestS = s; } };
    for (double s : shifts()) tryS(s);
    if (narrow && std::fabs(shift - kNarrowShift) <= kNarrowTolHz && std::fabs(shift - kNarrowShift) < bestD) { bestD = std::fabs(shift - kNarrowShift); bestS = kNarrowShift; }
    return bestS;
}
int pickWinner(const Setting* s, const double* score, int n, double minScore, double margin) {
    int best = -1;
    for (int i = 0; i < n; i++) if (best < 0 || score[i] > score[best]) best = i;
    if (best < 0) return -1;
    double second = -1e9;
    for (int i = 0; i < n; i++)
        if (i != best && (s[i].baud != s[best].baud || s[i].inv != s[best].inv)) second = std::max(second, score[i]);
    return score[best] >= minScore && score[best] >= second + margin ? best : -1;
}
const char* baudWord(double b) { return b < 47 ? "45" : b < 60 ? "50" : "75"; }
}

RttyCentre::RttyCentre(int sampleRate, double shiftHz) : sr_(sampleRate), shift_(shiftHz), ring_(kN, 0.0f), psd_(kN / 2 + 1, 0.0) {}

double RttyCentre::process(const int16_t* s, int count) {
    double out = 0;
    for (int i = 0; i < count; i++) {
        ring_[ringPos_] = (float)s[i];
        ringPos_ = (ringPos_ + 1) % kN;
        if (++since_ >= sr_ / 2) {
            since_ = 0;
            const double c = look_();
            // ★ two looks in a row within 6 Hz of each other: a steady pair, not a moment's noise peak
            if (c > 0 && last_ > 0 && std::fabs(c - last_) < 6) { held_ = 0.5 * (c + last_); out = held_; }
            last_ = c;
        }
    }
    return out;
}

double RttyCentre::look_() {
    std::vector<std::complex<float>> a(kN);
    for (int i = 0; i < kN; i++) {
        const float w = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * i / (kN - 1));
        a[i] = { ring_[(ringPos_ + i) % kN] * w, 0.0f };
    }
    fft(a);
    const double k = frames_ < 4 ? 1.0 / (frames_ + 1) : 0.25;
    for (int b = 0; b <= kN / 2; b++) psd_[b] += (std::norm(a[b]) - psd_[b]) * k;
    if (++frames_ < 4) return 0;
    const double bin = (double)sr_ / kN;
    const int lo = (int)(120 / bin), hi = (int)(3200 / bin);
    std::vector<double> sorted(psd_.begin() + lo, psd_.begin() + hi);
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double noise = std::max(1e-12, sorted[sorted.size() / 2]);
    auto peakAt = [&](int b) { return b > lo && b < hi && psd_[b] >= psd_[b - 1] && psd_[b] >= psd_[b + 1]; };
    const double tol = std::max(18.0, 0.12 * shift_);
    int bl = -1, bh = -1; double best = 0;
    for (int b = lo + 1; b < hi; b++) {
        if (!peakAt(b) || psd_[b] < noise * 30) continue;
        const int b0 = (int)((b * bin + shift_ - tol) / bin), b1 = (int)std::ceil((b * bin + shift_ + tol) / bin);
        for (int c = std::max(b0, b + 1); c <= std::min(b1, hi - 1); c++) {
            if (!peakAt(c) || psd_[c] < noise * 30) continue;
            const double mn = std::min(psd_[b], psd_[c]), mx = std::max(psd_[b], psd_[c]);
            if (mn < mx * 0.03) continue;                                     // the two tones within 15 dB
            if (mn > best) { best = mn; bl = b; bh = c; }
        }
    }
    if (bl < 0) return 0;
    auto refine = [&](int b) {
        const double y0 = std::log(psd_[b - 1] + 1e-12), y1 = std::log(psd_[b] + 1e-12), y2 = std::log(psd_[b + 1] + 1e-12);
        const double den = y0 - 2 * y1 + y2;
        return (b + (den != 0 ? 0.5 * (y0 - y2) / den : 0.0)) * bin;
    };
    return 0.5 * (refine(bl) + refine(bh));
}

RttyAuto::RttyAuto(int sampleRate) : sr_(sampleRate), ring_(kN, 0.0f), psd_(kN / 2 + 1, 0.0) {}

void RttyAuto::say_(const std::string& s) {
    if (!onChar) return;
    for (char c : s) onChar((char32_t)(unsigned char)c);
}

// ★ Debounced: a hint must hold for two spectrum steps (~1 s) before it is shown or changed, so a fading tone does not
//   make the arrow flicker.
void RttyAuto::hint_(int audioHz) {
    if (audioHz == pendingHint_) hintVotes_++; else { pendingHint_ = audioHz; hintVotes_ = 1; }
    if (hintVotes_ < 2 || audioHz == lastHint_) return;
    lastHint_ = audioHz;
    if (onTuneHint) onTuneHint(audioHz);
}

void RttyAuto::syncFeed_(const int16_t* s, int count) {
    // ★ The two tones mixed to 0 Hz and smoothed over ~4 ms (one pole each, I and Q); a hard decision per sample, its runs
    const double lo = centre_ - shift_ / 2, hi = centre_ + shift_ / 2;
    if (!(lo > 0) || !(hi > lo)) return;
    const double dLo = 2 * M_PI * lo / sr_, dHi = 2 * M_PI * hi / sr_, a = 1.0 - std::exp(-1.0 / (0.002 * sr_));
    for (int i = 0; i < count; ++i) {
        const double x = s[i];
        syReLo_ += a * (x * std::cos(syPhLo_) - syReLo_); syImLo_ += a * (-x * std::sin(syPhLo_) - syImLo_);
        syReHi_ += a * (x * std::cos(syPhHi_) - syReHi_); syImHi_ += a * (-x * std::sin(syPhHi_) - syImHi_);
        syPhLo_ += dLo; if (syPhLo_ > 2 * M_PI) syPhLo_ -= 2 * M_PI;
        syPhHi_ += dHi; if (syPhHi_ > 2 * M_PI) syPhHi_ -= 2 * M_PI;
        const double eLo = syReLo_ * syReLo_ + syImLo_ * syImLo_, eHi = syReHi_ * syReHi_ + syImHi_ * syImHi_;
        const int sg = eHi > eLo ? 1 : -1;
        if (sg == sySign_) { ++syRun_; continue; }
        if (sySign_ != 0 && syRun_ > 0) { syRuns_[syPos_] = syRun_; syUp_[syPos_] = sySign_ > 0; syPos_ = (syPos_ + 1) % kSyncRuns; if (syN_ < kSyncRuns) ++syN_; }
        sySign_ = sg; syRun_ = 1;
    }
}
void RttyAuto::syncCheck_() {
    if (sySaid_ || ++sySec_ < kSyncAfterSec) return;
    const rttyscore::SyncVerdict v = rttyscore::syncVerdict(syRuns_, syUp_, syN_, sr_);
    if (!v.sync) return;
    sySaid_ = true;
    char buf[400];
    const char* bw = v.baud == 45.45 ? "45.45" : nullptr;
    char bb[16]; if (!bw) { std::snprintf(bb, sizeof bb, "%.0f", v.baud); bw = bb; }
    if (std::fabs(v.baud - 100) < 1 && std::fabs(shift_ - 170) < 40)
        std::snprintf(buf, sizeof buf, "\n[%.0f Hz / %s Bd FSK, SYNCHRONOUS - not RTTY. 100 baud at 170 Hz is SITOR (or NAVTEX): open the SITOR decoder.]\n", shift_, bw);
    else
        std::snprintf(buf, sizeof buf, "\n[%.0f Hz / %s Bd FSK, SYNCHRONOUS - this cannot be read. It has no start or stop bits, so it is "
                      "not RTTY: it is a continuous scrambled bit stream, the signature of ENCRYPTED teleprinter traffic. No decoder "
                      "can turn it into text: the decoder is not failing.]\n", shift_, bw);
    say_(buf);   // ★ ASCII only: say_ sends each BYTE as a character (an em dash came out as three)
}

void RttyAuto::startCandidates_(double centre, double shift) {
    cands_.clear(); winner_ = -1; chosenText_.clear(); searchSamples_ = 0; badWinnerSec_ = 0;
    // ★★ 11-30 a new tone pair: the synchronous check starts again
    if (std::fabs(centre - centre_) > 30 || std::fabs(shift - shift_) > 30) { sySaid_ = false; syN_ = 0; syPos_ = 0; sySec_ = 0; sySign_ = 0; syRun_ = 0; }
    centre_ = centre; shift_ = shift;
    // ★ The settings and their order are rttyscore::all() — shared with the RTTY skimmer.
    for (const auto& st : rttyscore::all()) {
        Cand c; c.baud = st.baud; c.inv = st.inv; c.oneStop = st.oneStop;
        c.d.reset(new FskDecoder(sr_, centre, shift, c.baud, c.oneStop ? "5N1" : "5N1.5", "ITA2", c.inv));
        c.d->setAfc(false);   // ★ AFC on the WINNER only (evaluate_) — twelve of them would double the search's CPU
        c.d->setRefine(false);   // ★ and the per-frame timing refinement: it would let a wrong speed pass frames too
        cands_.push_back(std::move(c));
    }
    for (size_t i = 0; i < cands_.size(); i++) {
        cands_[i].d->onChar = [this, i](char32_t ch) {
            if ((int)i == winner_) { if (onChar) onChar(ch); return; }
            auto& p = cands_[i].pending;
            if (ch < 0x80) { p.push_back((char)ch); if (p.size() > 400) p.erase(0, p.size() - 400); }
        };
        cands_[i].d->onState = [this, i](int st) {
            if ((int)i == winner_ && st != lastState_) { lastState_ = st; if (onState) onState(st); }
        };
    }
    if (onState && lastState_ != 1) { lastState_ = 1; onState(1); }   // Sync1: hunting
}

// Two peaks in the smoothed spectrum, 100–1000 Hz apart (or 85 ± 18 Hz: DDH47), both well clear of the noise → centre and shift.
void RttyAuto::spectrumStep_() {
    if (pairMiss_ < 1000) ++pairMiss_;   // ★ b101 the tone status: reset below when a pair is seen
    std::vector<std::complex<float>> a(kN);
    for (int i = 0; i < kN; i++) {
        const float w = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * i / (kN - 1));
        a[i] = { ring_[(ringPos_ + i) % kN] * w, 0.0f };
    }
    fft(a);
    const double k = psdFrames_ < 4 ? 1.0 / (psdFrames_ + 1) : 0.25;   // ~2 s memory at 2 FFTs a second
    for (int b = 0; b <= kN / 2; b++) psd_[b] += (std::norm(a[b]) - psd_[b]) * k;
    psdFrames_++;
    if (psdFrames_ < 4) return;
    const double bin = (double)sr_ / kN;
    const int lo = (int)(120 / bin), hi = (int)(3200 / bin);   // ★ from 120 Hz: a low tone must be SEEN to advise on it
    std::vector<double> sorted(psd_.begin() + lo, psd_.begin() + hi);
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double noise = std::max(1e-12, sorted[sorted.size() / 2]);
    auto peakAt = [&](int b) { return b > lo && b < hi && psd_[b] >= psd_[b - 1] && psd_[b] >= psd_[b + 1]; };
    int p1 = -1;
    for (int b = lo + 1; b < hi; b++) if (peakAt(b) && (p1 < 0 || psd_[b] > psd_[p1])) p1 = b;
    if (p1 < 0 || psd_[p1] < noise * 30) { hint_(0); return; }         // nothing tone-like (≥ ~15 dB): no advice
    // ★ Where the tones should sit: the middle of a typical SSB passband (≈ 300–2700 Hz), with room either side.
    constexpr double kLoEdge = 400, kHiEdge = 2500, kAim = 1500;
    auto round100 = [](double v) { return (int)std::lround(v / 100.0) * 100; };
    int p2 = -1;
    for (int b = lo + 1; b < hi; b++) {
        const double d = std::fabs(b - p1) * bin;
        // ★★ b101 below 100 Hz only DDH47's 85 Hz shift (within its 12 %): a 45/50-baud signal's keying sidebands sit a
        //    baud or two from each tone, and an unsnapped 60–100 Hz "pair" is one of them (85 ± 18 Hz: kNarrowTolHz)
        if ((d < 100 && std::fabs(d - rttyscore::kNarrowShift) > rttyscore::kNarrowTolHz) || d > 1000 || !peakAt(b)) continue;
        if (p2 < 0 || psd_[b] > psd_[p2]) p2 = b;
    }
    if (p2 < 0 || psd_[p2] < noise * 30 || psd_[p2] < psd_[p1] * 0.03) {   // second tone within 15 dB of the first
        // ★ ONE tone: near an edge its partner is probably beyond the filter — bring it in towards the middle, far enough
        //   for a partner up to 850 Hz away on the cut side to fit. Mid-band alone it may be an idle carrier: no advice.
        const double f1 = p1 * bin;
        if (f1 < 700)       hint_(round100(1900 - f1));
        else if (f1 > 2300) hint_(round100(1100 - f1));
        else                hint_(0);
        return;
    }
    // Sub-bin centres (parabolic), then the standard shift if it is close.
    auto refine = [&](int b) {
        const double y0 = std::log(psd_[b - 1] + 1e-12), y1 = std::log(psd_[b] + 1e-12), y2 = std::log(psd_[b + 1] + 1e-12);
        const double den = y0 - 2 * y1 + y2;
        return (b + (den != 0 ? 0.5 * (y0 - y2) / den : 0.0)) * bin;
    };
    const double f1 = refine(p1), f2 = refine(p2);
    const double centre = (f1 + f2) / 2;
    // ★ BOTH tones heard: advise only when one is hard against an edge — AUTO decodes them anywhere in the passband.
    if (std::min(f1, f2) < kLoEdge || std::max(f1, f2) > kHiEdge) hint_(round100(kAim - centre));
    else hint_(0);
    double shift = std::fabs(f1 - f2);
    { const double s = rttyscore::snapShift(shift, true); if (s > 0) shift = s; }   // ★ the nearest standard shift within 12 % (85 Hz too)
    lastCentre_ = centre; lastShift_ = shift;
    pairMiss_ = 0;
    // New tones, or the old ones moved (a retune): start again.
    // ★ AFC (2026-10-05): against where the WINNER is tuned now — its AFC follows a drifting station, so a slow drift no
    //   longer reads as a retune (it restarted the search every 25 Hz: 2 Hz/s DWD printed 403 garbage characters of
    //   592). A move past the AFC's ±shift/2 still restarts here, on the new centre.
    const double tunedTo = winner_ >= 0 ? cands_[winner_].d->centreHz() : centre_;
    if (centre_ == 0 || std::fabs(centre - tunedTo) > 25 || std::fabs(shift - shift_) > 30) {
        if (centre_ != 0 && winner_ >= 0) say_("\n");
        startCandidates_(centre, shift);
    }
}

void RttyAuto::evaluate_() {
    if (cands_.empty()) return;
    rttyscore::Setting st[16]; double sc[16];   // ★ twelve candidates: no allocation each second
    const size_t nc = std::min<size_t>(cands_.size(), 16);
    for (size_t i = 0; i < nc; i++) {
        auto& c = cands_[i];
        const unsigned long g = c.d->goodFrames(), b = c.d->framingErrors();
        const double dg = (double)(g - c.lastGood), db = (double)(b - c.lastBad);
        c.lastGood = g; c.lastBad = b;
        c.score = c.score * 0.7 + rttyscore::frameScore(dg, db);
        st[i] = { c.baud, c.inv, c.oneStop }; sc[i] = c.score;
    }
    char buf[96];
    if (winner_ < 0) syncCheck_();
    if (winner_ < 0) {
        // ★ Choose once the best is clearly a decode: a few seconds of mostly clean frames, and ahead of the rest —
        //   rttyscore::pickWinner (the rule, and why stop lengths do not compete, is written there).
        const int best = rttyscore::pickWinner(st, sc, (int)nc);
        if (best >= 0) {
            winner_ = best;
            const auto& c = cands_[best];
            c.d->setAfc(true); c.d->setRefine(true);
            // ★ On its OWN line (Stuart's screenshot, 2026-10-04: "ITY[RTTY auto: …" — glued to text from an earlier search).
            std::snprintf(buf, sizeof buf, "\n[RTTY auto: %s baud, %.0f Hz shift%s%s]\n",
                          c.baud == 45.45 ? "45.45" : (c.baud == 50 ? "50" : "75"), shift_, c.inv ? ", reverse" : "",
                          c.oneStop ? ", 1 stop bit" : "");
            chosenText_ = buf;
            say_(buf);
            for (char ch : c.pending) if (onChar) onChar((char32_t)(unsigned char)ch);
            for (auto& x : cands_) x.pending.clear();
            lastState_ = -1;
            if (onState) { lastState_ = c.d->stateNow(); onState(lastState_); }
        }
        return;
    }
    // ★ A winner whose frames have gone bad for a while (the station changed its settings) — look again.
    const auto& w = cands_[winner_];
    // ★ The rest follow the winner's AFC, so they stay a fair comparison for the look-again below.
    const double wc = w.d->centreHz();
    for (auto& x : cands_) if (x.d.get() != w.d.get() && x.d->centreHz() != wc) x.d->retune(wc);
    if (w.score < -6) {
        if (++badWinnerSec_ >= 8) { say_("\n"); startCandidates_(lastCentre_ > 0 ? lastCentre_ : centre_, lastShift_ > 0 ? lastShift_ : shift_); }
    }
    else badWinnerSec_ = 0;
}

void RttyAuto::process(const int16_t* s, int count) {
    for (int i = 0; i < count; i++) {
        ring_[ringPos_] = (float)s[i];
        ringPos_ = (ringPos_ + 1) % kN;
    }
    sinceFft_ += count;
    if (sinceFft_ >= sr_ / 2) { sinceFft_ = 0; spectrumStep_(); }
    for (auto& c : cands_) c.d->process(s, count);
    if (!cands_.empty() && winner_ < 0 && !sySaid_) syncFeed_(s, count);
    samplesSinceEval_ += count;
    if (samplesSinceEval_ >= sr_) { samplesSinceEval_ = 0; evaluate_(); reportTones_(); }
}

// ★★ b101 the listener's tone status (onTones) — READ from the search, never steering it. Once a second at most, and only
//    on a change a person would see: a new phase, a tone moved 3 Hz or more (the winner's AFC follows drift), or new
//    settings. Never per symbol.
void RttyAuto::reportTones_() {
    if (!onTones) return;
    ToneReport r;
    const bool pairNow = pairMiss_ <= 6;   // a pair seen in the last ~3 s of spectrum looks (two a second)
    if (winner_ >= 0 && cands_[winner_].score >= -6) {
        const auto& w = cands_[winner_];
        const double c = w.d->centreHz() > 0 ? w.d->centreHz() : centre_;
        r.phase = 2; r.shiftHz = shift_; r.loHz = c - shift_ / 2; r.hiHz = c + shift_ / 2;
        r.baud = w.baud; r.inv = w.inv; r.oneStop = w.oneStop;
    } else if (!cands_.empty() && pairNow && lastShift_ > 0) {
        r.phase = 1; r.shiftHz = lastShift_; r.loHz = lastCentre_ - lastShift_ / 2; r.hiHz = lastCentre_ + lastShift_ / 2;
    }
    const ToneReport& o = lastTones_;
    const bool same = tonesSaid_ && r.phase == o.phase && std::fabs(r.loHz - o.loHz) < 3 && std::fabs(r.hiHz - o.hiHz) < 3
                      && r.shiftHz == o.shiftHz && r.baud == o.baud && r.inv == o.inv && r.oneStop == o.oneStop;
    if (same) return;
    lastTones_ = r; tonesSaid_ = true;
    onTones(r);
}

unsigned long RttyAuto::resyncs() const { return cands_.empty() ? 0 : cands_[winner_ >= 0 ? winner_ : 0].d->resyncs(); }
double RttyAuto::audioLevel() const { return cands_.empty() ? 0 : cands_[winner_ >= 0 ? winner_ : 0].d->audioLevel(); }
double RttyAuto::audioThreshold() const { return cands_.empty() ? 256 : cands_[winner_ >= 0 ? winner_ : 0].d->audioThreshold(); }
int RttyAuto::stateNow() const { return winner_ >= 0 ? cands_[winner_].d->stateNow() : (cands_.empty() ? 0 : 1); }

} // namespace vibe
