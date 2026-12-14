// VibeSDR — THE SIGNAL-LABEL LAYOUT, NATIVE (a line-for-line port of src/utils/knownSignals.ts labelLayout + labelLayoutPass).
//
// ★★★ WHY (Stuart 12-14, the app on an M5 Pro at full span on the Air's RX888, AUTO on: waterfall freezing, a connection box,
//     audio crackling, the MacBook at 80 °C — the JS thread 100 % busy, ~75 % of it inside this layout's sorts). At 0–32 MHz
//     thousands of stations are in view and every one that does not fit is retried at every row and every shortened form;
//     Hermes has no JIT (a browser's hid it). "why are we still using javascript?" — the heavy, view-driven work goes native,
//     as the waterfall did: JS registers the list ONCE when it changes and asks for a layout in one call.
//
// ★★ SAME RESULT AS THE JS: the same order (std::stable_sort, as the spec's stable Array.prototype.sort), the same
//    candidate positions and tests, the same "…" shortening by code point with String.prototype.trimEnd's whitespace, the
//    same width estimate (estimateLabelWidth: UTF-16 length). scripts/test-label-layout-native.mjs compares the two on
//    thousands of random crowded scenes. If you change one, change both.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vibespec {

struct LabelSig {
    double hz = 0;
    double prio = 0;
    bool ism = false;
    bool altsField = false;            // `alts` present at all (JS: even an empty array ends a failed label without "…")
    std::string label;                 // UTF-8
    std::vector<std::string> alts;     // the label's shorter forms, in order (ISM channels)
};

struct LabelBlocked { int row; double x0, x1; };

struct LabelPlaced {
    int idx;            // into the registered list (the ORIGINAL signal)
    double x, lx, w;
    int row;
    bool hasLines;      // `lines` present (a shortened form, an alt, or a signal stepped down to its alt)
    std::string line;   // its one line
};

struct LabelMeasure { double fontSize = 9, padX = 3, k = 0.6; };

constexpr int kLabelMinChars = 3;   // knownSignals.ts LABEL_MIN_CHARS
constexpr int kIsmLabelMax = 32;    // ISM_LABEL_MAX

namespace labeldetail {

inline std::vector<uint32_t> codePoints(const std::string& s) {
    std::vector<uint32_t> out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else if ((c >> 3) == 30) { cp = c & 0x07; n = 4; }
        else { out.push_back(0xFFFD); ++i; continue; }
        if (i + n > s.size()) { out.push_back(0xFFFD); break; }
        for (int k = 1; k < n; ++k) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        out.push_back(cp);
        i += n;
    }
    return out;
}

inline void appendUtf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}

/** JS String.prototype.length: UTF-16 code units. */
inline size_t utf16Len(const std::string& s) {
    size_t n = 0;
    for (uint32_t cp : codePoints(s)) n += cp >= 0x10000 ? 2 : 1;
    return n;
}

/** ECMAScript WhiteSpace + LineTerminator (what trimEnd removes). */
inline bool jsSpace(uint32_t c) {
    return c == 0x09 || c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0D || c == 0x20 || c == 0xA0 || c == 0x1680
        || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000
        || c == 0xFEFF;
}

inline double measure(const std::string& t, const LabelMeasure& m) {
    return std::ceil((double)utf16Len(t) * m.fontSize * m.k + 2 * m.padX);   // estimateLabelWidth
}

struct Cur { const std::string* label; const std::vector<std::string>* altsBase; size_t altFrom; bool stepped; bool altsField; };

/** One greedy pass (labelLayoutPass). `cur` = each signal's current label (and its remaining alts). */
inline std::vector<LabelPlaced> pass(const std::vector<LabelSig>& list, const std::vector<Cur>& cur, double lo, double span,
                                     double width, const LabelMeasure& ms, double dialHz,
                                     const std::vector<LabelBlocked>& blocked, int rows, double gap, int max,
                                     const std::vector<char>& skip) {
    std::vector<LabelPlaced> out;
    if (!(span > 0 && width > 0)) return out;
    const double hi = lo + span;
    std::vector<int> vis;
    if (hi > lo) {
        size_t a = 0, b = list.size();
        while (a < b) { const size_t m = (a + b) >> 1; if (list[m].hz < lo) a = m + 1; else b = m; }
        for (size_t i = a; i < list.size() && list[i].hz <= hi; ++i) if (skip.empty() || !skip[i]) vis.push_back((int)i);
    }
    if (vis.empty()) return out;
    const double d = std::isfinite(dialHz) ? dialHz : lo + span / 2;
    std::stable_sort(vis.begin(), vis.end(), [&](int ia, int ib) {
        const LabelSig& A = list[(size_t)ia]; const LabelSig& B = list[(size_t)ib];
        if (A.prio != B.prio) return B.prio < A.prio;              // (b.prio − a.prio) < 0 → a first
        const double da = std::fabs(A.hz - d), db = std::fabs(B.hz - d);
        if (da != db) return da < db;
        return A.hz < B.hz;
    });
    std::vector<std::vector<std::pair<double, double>>> taken((size_t)std::max(rows, 0));
    for (const auto& bx : blocked) if (bx.row >= 0 && bx.row < rows) taken[(size_t)bx.row].push_back({bx.x0, bx.x1});
    const double LINE = 1;

    auto slot = [&](int r, double x, double w) -> double {
        for (const auto& p : out) if (p.row > r && x >= p.lx - LINE && x <= p.lx + p.w + LINE) return NAN;
        const double c = std::max(0.0, std::min(std::max(0.0, width - w), x - w / 2));   // labelBoxX
        auto ok = [&](double lx) {
            if (!(lx >= 0 && lx + w <= width && lx - LINE <= x && x <= lx + w + LINE)) return false;
            for (const auto& ab : taken[(size_t)r]) if (!(lx + w + gap <= ab.first || lx >= ab.second + gap)) return false;
            for (const auto& p : out) if (!(p.row >= r || p.x < lx - LINE || p.x > lx + w + LINE)) return false;
            return true;
        };
        if (ok(c)) return c;
        // ★★ Only candidates that pass ok()'s own cheap tests (inside the view, still over the marker) are sorted: those that
        //    fail them would fail ok() anyway, and a stable sort of the rest keeps the same order — the same answer, a
        //    fraction of the work (a crowded full span tried ~200 candidates per row per shortened form).
        std::vector<double> cands;
        auto add = [&](double lx) { if (lx >= 0 && lx + w <= width && lx - LINE <= x && x <= lx + w + LINE) cands.push_back(lx); };
        for (const auto& ab : taken[(size_t)r]) { add(ab.first - gap - w); add(ab.second + gap); }
        for (const auto& p : out) if (p.row < r) { add(p.x - LINE - 0.5 - w); add(p.x + LINE + 0.5); }
        std::stable_sort(cands.begin(), cands.end(), [&](double u, double v) { return std::fabs(u - c) < std::fabs(v - c); });
        for (double lx : cands) if (ok(lx)) return lx;
        return NAN;
    };
    auto tryRows = [&](int idx, double x, const std::string& text, bool isLabel) -> bool {
        const double w = measure(text, ms);
        for (int r = 0; r < rows; ++r) {
            const double lx = slot(r, x, w);
            if (std::isnan(lx)) continue;
            taken[(size_t)r].push_back({lx, lx + w});
            LabelPlaced p{idx, x, lx, w, r, false, std::string()};
            if (!isLabel) { p.hasLines = true; p.line = text; }
            out.push_back(std::move(p));
            return true;
        }
        return false;
    };
    int nOther = 0, nIsm = 0;
    for (int idx : vis) {
        const LabelSig& sig = list[(size_t)idx];
        if (sig.ism ? nIsm >= kIsmLabelMax : nOther >= max) continue;
        const double x = (sig.hz - lo) / span * width;
        const size_t n0 = out.size();
        const Cur& cu = cur[(size_t)idx];
        const std::string& label = *cu.label;
        // placeOne
        if (!tryRows(idx, x, label, true)) {
            // ★ JS: `if (sig.alts)` — an alts array, even an emptied one, ends the attempt without "…"
            if (cu.altsField) {
                if (cu.altsBase) for (size_t k = cu.altFrom; k < cu.altsBase->size(); ++k) {
                    const std::string& t = (*cu.altsBase)[k];
                    if (!t.empty() && tryRows(idx, x, t, t == label)) break;
                }
            } else {
                std::vector<uint32_t> cps = codePoints(label);
                if (!cps.empty() && cps.back() == 0x2026) cps.pop_back();   // .replace(/…$/, '')
                for (int n = (int)cps.size() - 1; n >= kLabelMinChars; --n) {
                    int e = n;
                    while (e > 0 && jsSpace(cps[(size_t)e - 1])) --e;      // trimEnd
                    std::string t;
                    for (int k = 0; k < e; ++k) appendUtf8(t, cps[(size_t)k]);
                    t += "\xE2\x80\xA6";
                    if (tryRows(idx, x, t, t == label)) break;
                }
            }
        }
        if (out.size() > n0) { if (sig.ism) ++nIsm; else ++nOther; }
    }
    return out;
}

}  // namespace labeldetail

/** knownSignals.ts labelLayout. `list` sorted by hz. Returns the placed boxes in the order placed; `idx` = the original.
 *  `skip` (empty, or one flag per signal): laid out as if those were filtered out of the list (tunedStation.ts step 3). */
inline std::vector<LabelPlaced> labelLayout(const std::vector<LabelSig>& list, double lo, double span, double width,
                                            const LabelMeasure& ms, double dialHz, const std::vector<LabelBlocked>& blocked,
                                            int rows, double gap, int max, const std::vector<char>& skip = {}) {
    using namespace labeldetail;
    std::vector<Cur> cur(list.size());
    for (size_t i = 0; i < list.size(); ++i) cur[i] = Cur{&list[i].label, &list[i].alts, 0, false, list[i].altsField};
    auto skipped = [&](size_t i) { return !skip.empty() && skip[i]; };
    std::vector<LabelPlaced> best = pass(list, cur, lo, span, width, ms, dialHz, blocked, rows, gap, max, skip);
    bool anyAlts = false;
    for (size_t i = 0; i < list.size(); ++i) if (!skipped(i) && !list[i].alts.empty()) { anyAlts = true; break; }
    if (!anyAlts) return best;
    // `stepped` per placed box at the time of its pass (orig.get(p.sig) in the JS: a box placed from a stepped-down copy)
    std::vector<bool> bestStepped;
    for (const auto& p : best) bestStepped.push_back(cur[(size_t)p.idx].stepped);
    std::vector<std::string> bestLabel;
    for (const auto& p : best) bestLabel.push_back(*cur[(size_t)p.idx].label);
    for (int level = 0; level < 3; ++level) {
        std::vector<char> shown(list.size(), 0);
        for (const auto& p : best) shown[(size_t)p.idx] = 1;
        std::vector<size_t> left;
        for (size_t i = 0; i < list.size(); ++i)
            if (!skipped(i) && list[i].hz >= lo && list[i].hz <= lo + span && !shown[i]) left.push_back(i);
        if (left.empty()) break;
        double mw = -INFINITY;
        for (size_t i : left) mw = std::max(mw, measure(*cur[i].label, ms));
        const double reach = (mw * 1.5) / width * span;
        bool moved = false;
        std::vector<Cur> next = cur;
        for (size_t i = 0; i < list.size(); ++i) {
            const Cur& c = cur[i];
            if (skipped(i)) continue;
            if (!c.altsBase || c.altFrom >= c.altsBase->size()) continue;
            bool near = false;
            for (size_t j : left) if (std::fabs(list[j].hz - list[i].hz) <= reach) { near = true; break; }
            if (!near) continue;
            next[i] = Cur{&(*c.altsBase)[c.altFrom], c.altsBase, c.altFrom + 1, true, true};
            moved = true;
        }
        if (!moved) break;
        cur = std::move(next);
        std::vector<LabelPlaced> nb = pass(list, cur, lo, span, width, ms, dialHz, blocked, rows, gap, max, skip);
        if (nb.size() > best.size()) {
            best = std::move(nb);
            bestStepped.clear(); bestLabel.clear();
            for (const auto& p : best) { bestStepped.push_back(cur[(size_t)p.idx].stepped); bestLabel.push_back(*cur[(size_t)p.idx].label); }
        }
    }
    for (size_t k = 0; k < best.size(); ++k)
        if (bestStepped[k] && !best[k].hasLines) { best[k].hasLines = true; best[k].line = bestLabel[k]; }
    return best;
}

}  // namespace vibespec
