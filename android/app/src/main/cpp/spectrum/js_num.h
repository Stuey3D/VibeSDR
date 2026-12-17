// VibeSDR — JavaScript NUMBER SEMANTICS in C++, for the native ports of per-frame JS (auto_squelch, binaural_tracker).
//
// ★★★ WHY: the ports must give the SAME doubles as the JS they replace (Stuart 12-17: squelch and binaural tuning are "the
//   main things to keep an eye on"), proven bit for bit by scripts/parity_trackers_dump.ts. The places C++ differs from JS:
//   · Math.round rounds half toward +∞ (std::round rounds half away from zero: -2.5 → -3, JS -2).
//   · Math.max / Math.min PROPAGATE NaN (std::max / std::fmax do not), and order ±0.
//   · A template-string key `${x}` treats -0 as 0 and NaN as equal to NaN (sameKeyNum).
//   · A typed array's sort() puts NaN last (std::sort with NaN is undefined) — sortNanLast.
//   · FMA contraction would change products-plus-sums in the last bit: every .cpp using these sets
//     `#pragma clang fp contract(off)` (JS never fuses).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace vibespec {
namespace jsnum {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

/** Math.round (ECMA-262: the nearest integer, a tie toward +∞; NaN, ±∞, ±0 unchanged; (-0.5, 0) → -0). */
inline double round(double x) {
    if (!std::isfinite(x) || x == 0) return x;
    double r = std::ceil(x);
    if (r - 0.5 > x) r -= 1.0;
    if (r == 0 && x < 0) return -0.0;
    return r;
}
/** Math.max(a, b) — NaN if either is NaN; +0 over -0. */
inline double max(double a, double b) {
    if (a != a || b != b) return kNaN;
    if (a == b) return std::signbit(a) ? b : a;
    return a > b ? a : b;
}
/** Math.min(a, b) — NaN if either is NaN; -0 under +0. */
inline double min(double a, double b) {
    if (a != a || b != b) return kNaN;
    if (a == b) return std::signbit(a) ? a : b;
    return a < b ? a : b;
}
/** Two numbers that print the same in a template-string key: equal, or both NaN (String(-0) === String(0)). */
inline bool sameKeyNum(double a, double b) { return a == b || (a != a && b != b); }
/** Float64Array.prototype.sort on [p, p+n): numeric ascending, NaN last (-0 before +0 — same value, either order). */
inline void sortNanLast(double* p, size_t n) {
    double* e = std::partition(p, p + n, [](double v) { return v == v; });
    std::sort(p, e, [](double a, double b) { return a < b || (a == b && std::signbit(a) && !std::signbit(b)); });
}

}  // namespace jsnum
}  // namespace vibespec
