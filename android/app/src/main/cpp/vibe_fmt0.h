// vibe_fmt0.h — "%.0f" and integers appended to a std::string without printf (12-08, the Air's RX888 profile:
// DecoderHost::skimJsonLocked_ spent its time in Apple libc's float formatting, __vfprintf / __Balloc_D2A).
#pragma once
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>

namespace vibe {
/** ★★ Appends EXACTLY what snprintf("%.0f", v) writes: round half to even under the default rounding mode (nearbyint),
 *  "-0" for a negative that rounds to zero. Not finite, or beyond a long long: snprintf itself, the whole text.
 *  12 million values checked against snprintf; 72 ns → 2 ns a number on an M-class Mac. */
inline void appendFmt0(std::string& s, double v) {
    if (!std::isfinite(v) || std::fabs(v) >= 9.0e18) {
        char t[400];
        const int k = std::snprintf(t, sizeof t, "%.0f", v);
        if (k > 0) s.append(t, (size_t)std::min(k, (int)sizeof t - 1));
        return;
    }
    char t[24];
    char* p = t;
    const double r = std::nearbyint(v);
    if (r == 0.0 && std::signbit(v)) *p++ = '-';
    const auto res = std::to_chars(p, t + sizeof t, (long long)r);
    s.append(t, (size_t)(res.ptr - t));
}
/** An integer, as "%d" / "%lld" write it. */
inline void appendInt(std::string& s, long long v) {
    char t[24];
    const auto res = std::to_chars(t, t + sizeof t, v);
    s.append(t, (size_t)(res.ptr - t));
}
} // namespace vibe
