// radiofax_blank.h — a WEFAX chart's BLANK TAIL (V12 b101, 12-04): the decoder ends a chart on it, the gallery trims it.
//
// ★★★ WHY (Stuart 12-04, the RX888: "WEFAX · Pinneberg (DWD) 7880.0 kHz · 1809×3000", 08:17 UTC). DWD idles on an
//     unmodulated carrier at 2320 Hz — whiter than white — between charts (a 31-minute capture of 7880 on 12-02 held nothing
//     else: ~/VibeSDR-test-audio/nr-buzzer-wefax-2026-12-02). When a chart's stop tone is not acted on, what follows it is
//     page after page of plain white: the 08:17 chart ends at line ~1330 and ran ~1670 lines of white to the 3000-line cap.
//     The noise rule (radiofax.cpp kNoiseEnd) never fires on it: a white line is FLAT — "too little contrast to say chart or
//     noise" — so it says nothing, and the picture's last verdict ("chart") holds for ever. 5 of the 216 Pinneberg pages in
//     the RX888's gallery (12-01 … 12-04) carried such a tail (425 … 1685 rows); the stop tone was drawn — visibly, 7 to 11
//     lines of 450 Hz — on 4 of the 5, i.e. it was on the air and the decoder did not fire on it (why is not yet known: a
//     synthetic 450 Hz stop of any swing fires, through the FM tracker too (since removed); the drawn stop rows read dark with a weak ripple;
//     there is no raw recording of one).
//
// ★★ WHAT. A row is BLANK when every one of its bins (≈ 9 px, as the decoder's) sits within kBinDev of the row's median bin:
//    no stroke, grid line, coast or letter anywhere across it, at whatever level (white paper, a black hold, a steady carrier).
//    A chart that has drawn kContentRows rows with something in them, followed by kEndRows rows that are blank, is over.
//    ★ kEndRows is 400, not less: a COMPLETE DWD chart can carry up to 288 rows of white at its foot before its stop tone
//    (the 14:25 products, 12-02 / 12-03 — measured on all 216 Pinneberg pages); a chart ended
//    there would lose nothing, but would be saved PARTIAL instead of complete. Interior blank bands: 112 rows at most. A few
//    rows with a mark in them (≤ kGapRows in a row — a click, a dash of static: the RX888's tails have them every few hundred
//    rows) do not break the run; a longer group (a label, a coast, a text line) does, and so does a run that is more than a
//    tenth marks. The run must also hold NO column structure (each bin's mean over the run's blank rows within kColDev of
//    the run's level): a faint meridian or frame line too weak to show in any one row still shows down a run.
// ★★ SPARSE CHARTS ARE NOT CUT. A chart's ocean, however empty, is crossed by its frame, its meridians or its grid, and those
//    cross every row — one 1-px black line in 1809 is a bin 28 grey off. Checked on the WEFAX corpus (~/VibeSDR-test-audio,
//    1035 finished gallery charts, world-wide; test-wefax-end reads it when present) and the RX888's 216 Pinneberg pages: the
//    rule ends 6 distinct pages, every one a blank tail (looked at), and no chart where content follows (0 false trims).
// ★ Rows are the decoder's DRAWN rows (onLine: grey 0 … 255), so the decoder and the gallery read exactly the same bytes; a
//   chart without such a tail is untouched (the decoder ends nothing, the gallery trims nothing — bit-identical).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe {
namespace wefaxblank {

constexpr int kEndRows = 400;       ///< blank rows after the chart that end it (200 s at 120 lpm; see the note above)
constexpr int kContentRows = 100;   ///< rows with something in them the picture must have drawn first (not its top margin)
constexpr int kGapRows = 4;         ///< up to this many marked rows in a row do not break a blank run
constexpr int kMarginRows = 8;      ///< blank rows kept under the chart when the tail is trimmed
constexpr float kBinDev = 20.0f;    ///< a blank row's bins all within this of its median bin (grey 0 … 255)
constexpr float kColDev = 6.0f;     ///< …and down the run, every bin's mean within this of the run's level

inline int bins(int w) { return std::max(16, std::min(200, w / 4)); }

/** Row `px` (w greys) into `b` (bins(w) means). */
inline void binRow(const uint8_t* px, int w, std::vector<float>& b) {
    const int nb = bins(w);
    b.resize((size_t)nb);
    for (int i = 0; i < nb; ++i) {
        const int a = (int)((int64_t)i * w / nb), z = (int)((int64_t)(i + 1) * w / nb);
        uint32_t t = 0;
        for (int x = a; x < z; ++x) t += px[x];
        b[(size_t)i] = (float)t / (float)(z - a);
    }
}

/** Follows a picture's drawn rows; says when the chart has gone blank for good, and from which row. */
class Tail {
public:
    void reset() { row_ = 0; content_ = 0; inRun_ = false; runFrom_ = 0; runLen_ = 0; marks_ = 0; gap_ = 0; blankN_ = 0; col_.clear(); }

    /** The next drawn row (rows in order from the picture's first); returns whether it was blank. */
    bool push(const uint8_t* px, int w) {
        if (w <= 0) return false;
        binRow(px, w, b_);
        s_ = b_;
        const size_t mid = s_.size() / 2;
        std::nth_element(s_.begin(), s_.begin() + (std::ptrdiff_t)mid, s_.end());
        const float med = s_[mid];
        float dev = 0;
        for (float v : b_) dev = std::max(dev, std::fabs(v - med));
        const bool blank = dev <= kBinDev;
        if (blank) {
            if (!inRun_) { inRun_ = true; runFrom_ = row_; runLen_ = 0; marks_ = 0; blankN_ = 0; contentBefore_ = content_; col_.assign(b_.size(), 0.0); }
            gap_ = 0; ++runLen_; ++blankN_;
            if (col_.size() == b_.size()) for (size_t i = 0; i < b_.size(); ++i) col_[i] += b_[i];
        } else {
            ++content_;
            if (inRun_) {
                ++gap_; ++marks_; ++runLen_;
                if (gap_ > kGapRows || marks_ * 10 > runLen_ + 20) inRun_ = false;   // content resumed (its rows counted above)
            }
        }
        ++row_;
        return blank;
    }
    /** The chart is over: kEndRows blank rows (marks forgiven) after kContentRows of chart, with no column structure. */
    bool ended() const {
        if (!inRun_ || runLen_ < (uint32_t)kEndRows || contentBefore_ < (uint32_t)kContentRows || blankN_ == 0) return false;
        double lv = 0;
        for (double c : col_) lv += c;
        lv /= (double)col_.size() * blankN_;
        for (double c : col_) if (std::fabs(c / blankN_ - lv) > kColDev) return false;
        return true;
    }
    /** Rows in the blank run now going, if the chart had content before it (0 none) — how near it is to ending. */
    uint32_t runRows() const { return inRun_ && contentBefore_ >= (uint32_t)kContentRows ? runLen_ : 0; }
    /** The first row of the blank run (valid while ended()). */
    uint32_t from() const { return runFrom_; }
    uint32_t rows() const { return row_; }

private:
    std::vector<float> b_, s_;
    std::vector<double> col_;
    uint32_t row_ = 0, content_ = 0, contentBefore_ = 0, runFrom_ = 0, runLen_ = 0, marks_ = 0, gap_ = 0, blankN_ = 0;
    bool inRun_ = false;
};

constexpr int kTailMarks = 16;      ///< after the point the chart would have ended, at most this many marked rows (+ a tenth of
                                    ///< the rows after it: static, the next transmission's first lines) and it is still cut

/** A picture's blank tail: the row to cut at (the run's first row + kMarginRows), or h when there is none. Runs the same
 *  Tail over the rows as drawn: cut only where the chart would have ended, and only if what follows is (nearly) all blank —
 *  a picture the decoder ended there stops right at that row. */
inline uint32_t cutAt(const uint8_t* px, int w, uint32_t h) {
    if (w <= 0 || h == 0) return h;
    Tail t;
    bool over = false; uint32_t from = 0, at = 0, marks = 0;
    for (uint32_t y = 0; y < h; ++y) {
        const bool blank = t.push(px + (size_t)y * (size_t)w, w);
        if (over) marks += !blank;
        else if (t.ended()) { over = true; from = t.from(); at = y; }
    }
    if (!over || marks > (uint32_t)kTailMarks + (h - 1 - at) / 10) return h;
    return std::min(h, from + (uint32_t)kMarginRows);
}

} // namespace wefaxblank
} // namespace vibe
