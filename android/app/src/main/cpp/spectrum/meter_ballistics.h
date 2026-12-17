// VibeSDR — meter_ballistics.h: the per-DISPLAY-frame motion of the live readouts, ported from the JS so a native GPU
// renderer (Apple: modules/vibe-spectrum/VibeGpuMeters.mm; Android later) moves them exactly as the app did.
//
// ★★★ FEEL IS SACRED (Stuart 12-17: "preserve the feel of the app whilst optimising it"). Every constant, clamp and step
//   order below is the JS's own:
//     src/constants/meters.ts   — the LED eye filter, Φ edge, σ window, steady LEDs, needle spring parameters, peak needle
//     src/constants/sigBar.ts   — the bar's fixed-zone gradient, the peak tick
//     src/components/LedVu.tsx  — the LED frame callback (meterTick cadence, ONE eased array, sleep when settled)
//     src/components/EdgeMeter.tsx — take() (gap EMA → settle time → withSpring), the peak frame, the lamp dim
//     react-native-reanimated 4.5 withSpring (spring.ts / springUtils.ts) and withTiming (Easing.inOut(Easing.quad))
//     react-native Animated.timing's default Easing.inOut(Easing.ease) — the mode box's breathing SQL
//   scripts/test_meter_ballistics.ts dumps the TS's outputs over synthetic sequences; test_meter_ballistics.cpp replays
//   them through this header (to 1e-9). Change one side, change both.
//
// Pure: no platform headers, no allocation per frame. Shared by iOS and (later) Android.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace vibemeter {

// ── constants (meters.ts / sigBar.ts / uiCadence.ts) ────────────────────────────────────────────────────────────────
constexpr int    VU_SEGMENTS          = 10;
constexpr double DB_PER_SEG           = 10;
constexpr double SIGMA_FLOOR_DB       = 1.5;
constexpr double SIGMA_WINDOW_MS      = 500;
constexpr double EYE_TAU_MS           = 100;
constexpr double EYE_MAX_STEP         = 0.35;
constexpr double METER_MIN_FRAME_MS   = 12;
constexpr double STEADY_HYST_DB       = 1;
constexpr double EDGE_INSET           = 8;
constexpr double PEAK_NEEDLE_HOLD_MS  = 1000;
constexpr double PEAK_NEEDLE_DB_PER_S = 6;
constexpr double PEAK_NEEDLE_EASE_MS  = 300;
constexpr double CADENCE_RUN_SHARE    = 0.75;
constexpr double LED_PAD              = 14;    // LedVu PAD — the glow's reach round each LED sprite
constexpr double LED_RADIUS           = 1.5;   // LedVu RADIUS
constexpr double DIM_MS               = 180;   // EdgeMeter: the lamp's dim, withTiming 180 ms
constexpr double BREATHE_MS           = 650;   // ControlsBar useModeReading: 1 → 0.3 → 1, 650 ms each way
constexpr double READING_TEXT_MIN_MS  = 100;   // ControlsBar READING_TEXT_MIN_MS

inline double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }

// ── §4.4 the LED edge ────────────────────────────────────────────────────────────────────────────────────────────────
/** Φ, the standard normal CDF (Abramowitz & Stegun 7.1.26) — meters.ts phi, operation for operation. */
inline double phi(double x) {
    const double z = std::fabs(x) / std::sqrt(2.0);
    const double t = 1 / (1 + 0.3275911 * z);
    const double y = 1 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * std::exp(-z * z);
    return x >= 0 ? 0.5 * (1 + y) : 0.5 * (1 - y);
}
inline double edgeBrightness(double muDb, double thresholdDb, double sigmaDb) {
    const double s = std::max(SIGMA_FLOOR_DB, sigmaDb);
    return phi((muDb - thresholdDb) / s);
}
inline double eyeStep(double b, double target, double dtMs) {
    const double dt = std::max(0.0, std::min(250.0, dtMs));
    double d = (target - b) * (1 - std::exp(-dt / EYE_TAU_MS));
    if (d > EYE_MAX_STEP) d = EYE_MAX_STEP; else if (d < -EYE_MAX_STEP) d = -EYE_MAX_STEP;
    return b + d;
}
/** meterTick: add one display frame; the elapsed ms to step by, or 0 = skip (the time is carried). */
inline double meterTick(double& acc, double dtMs, double minMs) {
    acc += std::max(0.0, dtMs);
    if (acc < minMs) return 0;
    const double d = acc;
    acc = 0;
    return d;
}
inline bool steadyLit(bool wasLit, double muDb, double thresholdDb) {
    return wasLit ? muDb > thresholdDb - STEADY_HYST_DB / 2 : muDb > thresholdDb + STEADY_HYST_DB / 2;
}
inline double vuThreshold(int i) { return i + 0.5; }   // VU_THRESHOLDS
inline double segmentTarget(int i, double muPos, double sigmaPos, bool steady, bool muting, bool wasLit) {
    const double mu = muPos * DB_PER_SEG, T = vuThreshold(i) * DB_PER_SEG;
    if (steady) return steadyLit(wasLit, mu, T) ? 1 : 0;
    if (muting) return mu > T ? 1 : 0;
    return edgeBrightness(mu, T, sigmaPos * DB_PER_SEG);
}
inline double vuPos(double norm) { return 10 * std::max(0.0, std::min(1.0, norm)); }
/** ringSegment: −1 = no ring (squelch off). NaN / negative = off, as `!(sqlNorm >= 0)`. */
inline int ringSegment(double sqlNorm) {
    if (!(sqlNorm >= 0)) return -1;
    const double p = vuPos(sqlNorm);
    int best = 0; double bestD = std::numeric_limits<double>::infinity();
    for (int i = 0; i < VU_SEGMENTS; i++) { const double d = std::fabs(vuThreshold(i) - p); if (d < bestD) { bestD = d; best = i; } }
    return best;
}
/** sqlClosedOf(sql, gate, level): gate −1 = unknown (bar geometry decides), 0 open, 1 closed. */
inline bool sqlClosedOf(double sql, int gate, double level) {
    const bool on = sql >= 0;
    return on && (gate >= 0 ? gate == 1 : level < sql);
}
enum LedColour : int { kGreen = 0, kOrange = 1, kRed = 2 };
inline int ledColourOf(int i) { return i < 5 ? kGreen : i < 8 ? kOrange : kRed; }

/** The running σ window (meters.ts pushSample): population std-dev over SIGMA_WINDOW_MS, the JS's summation order. */
struct SampleWindow {
    static constexpr int CAP = 512;
    double t[CAP]; double v[CAP]; int head = 0, n = 0;
    void clear() { head = n = 0; }
    double push(double tMs, double val, double spanMs = SIGMA_WINDOW_MS) {
        if (n == CAP) { head = (head + 1) % CAP; n--; }   // (never at a spectrum frame rate: 500 ms is ≤ 60 samples)
        const int k = (head + n) % CAP; t[k] = tMs; v[k] = val; n++;
        while (n > 1 && tMs - t[head] > spanMs) { head = (head + 1) % CAP; n--; }
        double m = 0;
        for (int i = 0; i < n; i++) m += v[(head + i) % CAP];
        m /= n;
        double s = 0;
        for (int i = 0; i < n; i++) { const double d = v[(head + i) % CAP] - m; s += d * d; }
        return std::sqrt(s / n);
    }
};

// ── §4.5 the needles ─────────────────────────────────────────────────────────────────────────────────────────────────
inline double scalePointX(double i, double w) { return EDGE_INSET + (i + 0.5) * (w - 2 * EDGE_INSET) / VU_SEGMENTS; }
inline double needleX(double pos, double w) {
    const double p = std::max(0.0, std::min<double>(VU_SEGMENTS, pos));
    return EDGE_INSET + p * (w - 2 * EDGE_INSET) / VU_SEGMENTS;
}
inline double needleSettleS(double gapMs) {
    if (!std::isfinite(gapMs) || gapMs <= 0) return 0.3;
    return std::max(0.3, std::min(0.9, (gapMs / 1000) * 0.95));
}
struct SpringParams { double mass, stiffness, damping; };
inline SpringParams needleSpring(bool reduceMotion, double settleS = 0.3) {
    const double t = std::max(0.3, settleS);
    if (reduceMotion) { const double w = 6.64 / t; return { 1, w * w, 2 * w }; }
    const double z = 0.82;
    const double w = std::log(100 / std::sqrt(1 - z * z)) / (z * t);
    return { 1, w * w, 2 * z * w };
}

/**
 * Reanimated 4.5 withSpring on ONE shared value, as EdgeMeter drives it: a {mass, stiffness, damping} config (so
 * useDuration = false), energyThreshold 6e-9, config.velocity 0, no clamp, no overshootClamping. start() is valueSetter
 * + onStart (+ the immediate step); frame() is springOnFrame. Analytic integration from the current state over each
 * frame's dt (clamped 0…64 ms), the termination by energy — the needle lands exactly where Reanimated's lands.
 */
struct ReSpring {
    double value = 0;            // the shared value (animation.current while running)
    bool   running = false;      // an animation is attached and not finished
    double toValue = 0, velocity = 0, lastTs = 0, startValue = 0, zeta = 0, omega0 = 0, omega1 = 0, initialEnergy = 0;
    double stiffness = 0, mass = 1;
    static constexpr double ENERGY_THRESHOLD = 6e-9;

    static double energy(double x, double v, double k, double m) { return 0.5 * k * x * x + 0.5 * m * v * v; }

    /** needle.value = withSpring(to, cfg) at animation time `now` (ms). */
    void start(double to, const SpringParams& c, double now) {
        // valueSetter: previous animation cancelled; "prevent setting again to the same value"
        const bool hadPrev = attached;
        const double prevVel = velocity, prevLast = lastTs;
        if (value == to) { running = false; attached = false; velocity = 0; lastTs = 0; return; }
        // onStart
        const double cur = value;
        stiffness = c.stiffness; mass = c.mass;
        const double x0 = cur - to;
        startValue = x0;
        toValue = to;
        double v = hadPrev ? prevVel + 0 : 0;
        if (!std::isfinite(v)) v = 0;
        if ((to > cur && v < 0) || (to < cur && v > 0)) v = 0;
        velocity = v;
        zeta = c.damping / (2 * std::sqrt(c.stiffness * c.mass));
        omega0 = std::sqrt(c.stiffness / c.mass);
        omega1 = zeta < 1 ? omega0 * std::sqrt(1 - zeta * zeta) : 0;
        initialEnergy = energy(x0, 0, c.stiffness, c.mass);
        lastTs = (hadPrev && prevLast) ? prevLast : now;
        running = true; attached = true;
        frame(now);   // valueSetter's step(currentTimestamp)
    }
    /** One animation frame at `now`; true while still moving. */
    bool frame(double now) {
        if (!running) return false;
        const double dtMs = std::min(std::max(now - lastTs, 0.0), 64.0);
        lastTs = now;
        const double t = dtMs / 1000;
        const double v0 = velocity, x0 = value - toValue;
        double pos, vel;
        if (zeta < 1) {
            const double s1 = std::sin(omega1 * t), c1 = std::cos(omega1 * t);
            const double env = std::exp(-zeta * omega0 * t);
            const double frag = env * (s1 * ((v0 + zeta * omega0 * x0) / omega1) + x0 * c1);
            pos = toValue + frag;
            vel = -zeta * omega0 * frag + env * (c1 * (v0 + zeta * omega0 * x0) - omega1 * x0 * s1);
        } else {
            const double env = std::exp(-omega0 * t);
            pos = toValue + env * (x0 + (v0 + omega0 * x0) * t);
            vel = env * -omega0 * (x0 + (v0 + omega0 * x0) * t) + env * (v0 + omega0 * x0);
        }
        value = pos; velocity = vel;
        const double e = energy(toValue - value, velocity, stiffness, mass);
        if (initialEnergy == 0 || e / initialEnergy <= ENERGY_THRESHOLD) {
            velocity = 0; value = toValue; lastTs = 0; running = false;   // finished (stays attached: Reanimated keeps it)
            return false;
        }
        return true;
    }
    bool attached = false;   // mutable._animation is set (a finished one included)
};

/** Reanimated withTiming(to, {duration}) with its default Easing.inOut(Easing.quad); reduceMotion = jump. */
struct ReTiming {
    double value = 0, from = 0, to = 0, startTs = 0, dur = 0; bool running = false;
    static double inOutQuad(double t) { return t < 0.5 ? (t * 2) * (t * 2) / 2 : 1 - ((1 - t) * 2) * ((1 - t) * 2) / 2; }
    void start(double target, double durMs, double now, bool reduceMotion) {
        if (reduceMotion || durMs <= 0) { value = target; running = false; return; }
        if (running && to == target) return;   // the same timing continued (onStart's continuity rule)
        from = value; to = target; startTs = now; dur = durMs; running = value != target;
    }
    bool frame(double now) {
        if (!running) return false;
        const double rt = now - startTs;
        if (rt >= dur) { value = to; running = false; return false; }
        value = from + (to - from) * inOutQuad(rt / dur);
        return true;
    }
};

/** One frame of the peak needle (meters.ts peakNeedleStep) — pushed by the signal needle's ON-SCREEN position. */
struct PeakNeedle { double pos = 0, heldMs = 0; };
inline double peakNeedleStep(PeakNeedle& p, double needlePos, double dtMs) {
    const double dt = std::max(0.0, std::min(250.0, dtMs));
    if (needlePos >= p.pos) { p.pos = needlePos; p.heldMs = 0; return p.pos; }
    p.heldMs += dt;
    if (p.heldMs <= PEAK_NEEDLE_HOLD_MS) return p.pos;
    const double since = p.heldMs - PEAK_NEEDLE_HOLD_MS;
    const double ease = std::min(1.0, since / PEAK_NEEDLE_EASE_MS);
    const double rate = (PEAK_NEEDLE_DB_PER_S / DB_PER_SEG) * ease * ease;
    p.pos = std::max(needlePos, p.pos - rate * dt / 1000);
    return p.pos;
}
/** uiCadence cadenceGap: −1 = skip this frame under the FRAME RATE cap; the first frame is 16. */
inline double cadenceGap(double& last, double ts, double capHz) {
    const double prev = last;
    if (capHz > 0 && prev > 0 && ts - prev < CADENCE_RUN_SHARE * (1000 / capHz)) return -1;
    last = ts;
    return prev > 0 ? ts - prev : 16;
}

// ── RN Animated's default easing (the breathing SQL): Easing.inOut(Easing.ease), ease = bezier(0.42, 0, 1, 1) ──────
/** A cubic-bezier easing (x1, y1, x2, y2), solved by Newton then bisection to 1e-7 — RN's bezier.js's own approach. */
inline double cubicBezier(double x1, double y1, double x2, double y2, double x) {
    if (x <= 0) return 0; if (x >= 1) return 1;
    auto A = [](double a1, double a2) { return 1.0 - 3.0 * a2 + 3.0 * a1; };
    auto B = [](double a1, double a2) { return 3.0 * a2 - 6.0 * a1; };
    auto C = [](double a1) { return 3.0 * a1; };
    auto calc = [&](double t, double a1, double a2) { return ((A(a1, a2) * t + B(a1, a2)) * t + C(a1)) * t; };
    auto slope = [&](double t, double a1, double a2) { return 3.0 * A(a1, a2) * t * t + 2.0 * B(a1, a2) * t + C(a1); };
    double t = x;
    for (int i = 0; i < 8; i++) {
        const double s = slope(t, x1, x2);
        if (std::fabs(s) < 1e-7) break;
        const double cx = calc(t, x1, x2) - x;
        if (std::fabs(cx) < 1e-9) return calc(t, y1, y2);
        t -= cx / s;
    }
    double lo = 0, hi = 1; t = clampd(t, 0, 1);
    for (int i = 0; i < 60 && std::fabs(calc(t, x1, x2) - x) > 1e-9; i++) {
        if (calc(t, x1, x2) < x) lo = t; else hi = t;
        t = (lo + hi) / 2;
    }
    return calc(t, y1, y2);
}
inline double rnEaseInOut(double t) {
    auto ease = [](double u) { return cubicBezier(0.42, 0, 1, 1, u); };
    return t < 0.5 ? ease(t * 2) / 2 : 1 - ease((1 - t) * 2) / 2;
}
/** The breathing SQL's opacity `ms` after the squelch closed: 1 → 0.3 (650 ms) → 1 (650 ms), looping. */
inline double breatheOpacity(double ms) {
    const double ph = std::fmod(std::max(0.0, ms), 2 * BREATHE_MS);
    return ph < BREATHE_MS ? 1 + (0.3 - 1) * rnEaseInOut(ph / BREATHE_MS)
                           : 0.3 + (1 - 0.3) * rnEaseInOut((ph - BREATHE_MS) / BREATHE_MS);
}

// ── The bar (sigBar.ts) ──────────────────────────────────────────────────────────────────────────────────────────────
enum Unit : int { kUnitSnr = 0, kUnitSmeter = 1, kUnitDbfs = 2, kUnitDbf = 3 };
inline const double* scaleValues(int unit) {
    static const double sm[10] = { -121, -109, -97, -85, -73, -63, -53, -43, -33, -13 };
    static const double db[10] = { -120, -110, -100, -90, -80, -70, -60, -50, -40, -20 };
    static const double sn[10] = { 3, 6, 10, 15, 20, 25, 30, 40, 50, 60 };
    static const double df[10] = { 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };
    return unit == kUnitSmeter ? sm : unit == kUnitDbfs ? db : unit == kUnitDbf ? df : sn;
}
inline double meterPos(int unit, double v) {
    const double* vals = scaleValues(unit);
    const int n = 10;
    if (!(v == v)) return 0;
    double p;
    if (v <= vals[0]) p = 0.5 + (v - vals[0]) / (vals[1] - vals[0]);
    else if (v >= vals[n - 1]) p = n - 0.5 + (v - vals[n - 1]) / (vals[n - 1] - vals[n - 2]);
    else { int i = 0; while (v > vals[i + 1]) i++; p = i + 0.5 + (v - vals[i]) / (vals[i + 1] - vals[i]); }
    return std::max(0.0, std::min<double>(n, p));
}
inline double sScaleNorm(double db) { return meterPos(kUnitSmeter, db) / VU_SEGMENTS; }
constexpr double SIG_FLOOR = 5, SIG_KNEE = 35, SIG_KNEE_FILL = 0.8, SIG_CEIL = 55;
inline double sigNorm(double v) {
    if (v <= SIG_FLOOR) return 0;
    if (v >= SIG_CEIL) return 1;
    if (v <= SIG_KNEE) return SIG_KNEE_FILL * (v - SIG_FLOOR) / (SIG_KNEE - SIG_FLOOR);
    return SIG_KNEE_FILL + (1 - SIG_KNEE_FILL) * (v - SIG_KNEE) / (SIG_CEIL - SIG_KNEE);
}
inline double sigNormOpen(double v) { return v >= SIG_CEIL ? 1 + (v - SIG_CEIL) / (SIG_CEIL - SIG_KNEE) : sigNorm(v); }

/** An sRGB colour, 0..255 per channel + alpha 0..1 (as the CSS strings the faceplate gives). */
struct Rgba { double r = 0, g = 0, b = 0, a = 1; bool operator==(const Rgba& o) const { return r == o.r && g == o.g && b == o.b && a == o.a; } };
struct SigZones { double redTo, amberAt, greenAt, overloadFrom; };
constexpr int MAX_STOPS = 8;
struct BarStops { int n = 0; Rgba c[MAX_STOPS]; double p[MAX_STOPS]; };

/** sigBar.ts mixHex: per channel Math.round(v + (B − v) · clamp(t)). */
inline Rgba mixHex(const Rgba& x, const Rgba& y, double t) {
    const double k = clampd(t, 0, 1);
    auto ch = [&](double a, double b) { return std::floor(a + (b - a) * k + 0.5); };   // Math.round
    return { ch(x.r, y.r), ch(x.g, y.g), ch(x.b, y.b), 1 };
}
template <class PosOf>
inline BarStops sigBarStops(PosOf posOf, const SigZones& z, const Rgba col[5]) {
    auto c = [&](double v) { return std::max(0.0, std::min(1.0, posOf(v))); };
    const double a = c(z.redTo), b = std::max(a, c(z.amberAt)), g = std::max(b, c(z.greenAt));
    const double rawO = posOf(z.overloadFrom);
    BarStops s; s.n = 4;
    s.c[0] = col[0]; s.c[1] = col[1]; s.c[2] = col[2]; s.c[3] = col[3];
    s.p[0] = 0; s.p[1] = a; s.p[2] = b; s.p[3] = g;
    if (rawO < 1) {
        const double o = std::max(0.0, rawO);
        if (o < g) {
            int k = 1;
            while (k < s.n && s.p[k] <= o) k++;
            const double p0 = s.p[k - 1], p1 = s.p[k], t = p1 > p0 ? (o - p0) / (p1 - p0) : 0;
            const Rgba at = mixHex(s.c[k - 1], s.c[k], t);
            s.n = k;
            s.c[s.n] = at; s.p[s.n++] = o;
            s.c[s.n] = col[4]; s.p[s.n++] = o;
            s.c[s.n] = col[4]; s.p[s.n++] = 1;
        } else {
            s.c[s.n] = col[3]; s.p[s.n++] = o;
            s.c[s.n] = col[4]; s.p[s.n++] = o;
            s.c[s.n] = col[4]; s.p[s.n++] = 1;
        }
    } else {
        s.c[s.n] = col[3]; s.p[s.n++] = 1;
    }
    return s;
}
enum BarMap : int { kMapLevel = 0, kMapSnr = 1, kMapSnrPk = 2, kMapDbf = 3 };   // = meter_state.h kBarMap*
/** sigBar.ts appBarStops(map, colours, edge) — edge NaN = the zone set's fixed edge. */
inline BarStops appBarStops(int map, const Rgba col[5], double edge) {
    auto withEdge = [&](SigZones z) { if (std::isfinite(edge)) z.overloadFrom = edge; return z; };
    switch (map) {
        case kMapLevel: return sigBarStops(sScaleNorm, withEdge({ -73 - 6 * 6.0, -73 - 6 * 3.0, -73, -73 + 40 }), col);
        case kMapDbf:   return sigBarStops([](double v) { return v / 70; }, SigZones{ 15, 25, 40, 65 }, col);
        case kMapSnrPk: return sigBarStops(sigNormOpen, SigZones{ 18, 26, 35, 80 }, col);
        default:        return sigBarStops(sigNormOpen, withEdge({ 10, 15, 20, 50 }), col);
    }
}
inline BarStops sigBarAdcOvlStops(const Rgba col[5]) { BarStops s; s.n = 2; s.c[0] = s.c[1] = col[4]; s.p[0] = 0; s.p[1] = 1; return s; }
inline double peakTickX(double peak, double width) { return width * std::min(1.0, std::max(0.0, peak)) - 1; }
inline bool peakTickOn(double peak, double width) { return peakTickX(peak, width) + 1 > 2; }

// ── The models: what each meter keeps between frames ────────────────────────────────────────────────────────────────

/** LedVu: the bus subscription (take) and the frame callback (frame), with its sleep. */
struct VuModel {
    SampleWindow win;
    double muPos = 0, sigma = 0; int ring = -1; bool muting = false;
    double lastMu = NAN, lastSg = NAN, lastRing = NAN, lastMute = NAN;
    double bright[VU_SEGMENTS] = {0}; uint8_t lit[VU_SEGMENTS] = {0};
    double cadAcc = 0;
    bool asleep = false;     // the frame callback stopped (useFrameSleep); the next sample wakes it
    bool fresh = true;       // the callback's first frame after (re)activation: timeSincePreviousFrame null → 16
    bool steady = false;

    void reset() { *this = VuModel(); }
    void wake() { if (asleep) { asleep = false; fresh = true; } }
    void setSteady(bool s) { if (s != steady) { steady = s; wake(); } }
    /** One bus sample (scaled bus: level, raw, sql on the printed scale / 10). True = something changed. */
    bool take(double level, double raw, double sql, int gate, double tMs) {
        const double mu = vuPos(level);
        const double sg = win.push(tMs, vuPos(raw));
        const int rg = ringSegment(sql);
        const double mt = sqlClosedOf(sql, gate, level) ? 1 : 0;
        if (mu == lastMu && sg == lastSg && rg == lastRing && mt == lastMute) return false;
        lastMu = mu; lastSg = sg; lastRing = rg; lastMute = mt;
        muPos = mu; sigma = sg; ring = rg; muting = mt == 1;
        wake();
        return true;
    }
    /** One display frame of `frameMs` (the link's gap). True = the brightnesses changed (draw). */
    bool frame(double frameMs, double capHz) {
        if (asleep) return false;
        const double gap = fresh ? 16 : frameMs;
        fresh = false;
        const double dt = meterTick(cadAcc, gap, capHz > 0 ? CADENCE_RUN_SHARE * (1000 / capHz) : METER_MIN_FRAME_MS);
        if (dt <= 0) return false;
        double buf[VU_SEGMENTS];
        bool litChanged = false;
        for (int i = 0; i < VU_SEGMENTS; i++) {
            const double t = segmentTarget(i, muPos, sigma, steady, muting, lit[i] == 1);
            buf[i] = t;
            if ((t >= 0.5 ? 1 : 0) != lit[i]) litChanged = true;
        }
        if (litChanged) for (int i = 0; i < VU_SEGMENTS; i++) lit[i] = buf[i] >= 0.5 ? 1 : 0;
        bool changed = false;
        for (int i = 0; i < VU_SEGMENTS; i++) {
            const double t = buf[i];
            double b = steady ? t : eyeStep(bright[i], t, dt);
            if (std::fabs(b - t) < 0.002) b = t;
            buf[i] = b;
            if (std::fabs(b - bright[i]) > 0.0005) changed = true;
        }
        if (changed) std::memcpy(bright, buf, sizeof bright);
        else if (!litChanged) asleep = true;
        return changed;
    }
};

/** EdgeMeter: take (gap EMA → spring), the spring per frame, the peak needle's frame callback (with its sleep), the
 *  lamp's dim. Times: `tMs` = when the sample arrived (Date.now() in the JS), `ts` = the display frame's timestamp. */
struct EdgeModel {
    ReSpring needle;
    PeakNeedle peak;
    ReTiming dim;
    double sqlPos = -1;
    double lastTarget = NAN; int lastClosed = -1;
    double lastAt = 0, gapMs = NAN;
    double peakLast = 0, lastNeedle = -1;
    bool asleep = false;

    void reset() { *this = EdgeModel(); }
    bool take(double level, double raw, double sql, int gate, double tMs, double ts, bool reduceMotion) {
        bool any = false;
        const bool closed = sqlClosedOf(sql, gate, level);
        const double target = vuPos(raw);
        if (target != lastTarget) {
            lastTarget = target;
            if (lastAt > 0) { const double g = std::min(2000.0, tMs - lastAt); gapMs = std::isfinite(gapMs) ? gapMs + (g - gapMs) * 0.3 : g; }
            lastAt = tMs;
            needle.start(target, needleSpring(reduceMotion, needleSettleS(gapMs)), ts);
            asleep = false; any = true;
        }
        const double sp = sql >= 0 ? vuPos(sql) : -1;
        if (sp != sqlPos) { sqlPos = sp; any = true; }
        if ((closed ? 1 : 0) != lastClosed) {
            lastClosed = closed ? 1 : 0;
            dim.start(closed ? 0.5 : 0, DIM_MS, ts, reduceMotion);
            any = true;
        }
        return any;
    }
    /** One display frame at `ts`. True = something moved (draw). */
    bool frame(double ts, double capHz) {
        const double before = needle.value, pk0 = peak.pos, dim0 = dim.value;
        needle.frame(ts);
        dim.frame(ts);
        if (!asleep) {
            const double gap = cadenceGap(peakLast, ts, capHz);
            if (gap >= 0) {
                const double n = needle.value;
                const double p = peakNeedleStep(peak, n, gap);
                const bool still = n == lastNeedle;
                lastNeedle = n;
                if (still && p == n) asleep = true;
            }
        }
        return needle.value != before || peak.pos != pk0 || dim.value != dim0;
    }
    bool settled() const { return !needle.running && !dim.running && asleep; }
};

/** The mode box's reading: its text at ≤ 10 a second (READING_TEXT_MIN_MS — useMeterSelect's throttle: a change is
 *  taken at once if the last was ≥ 100 ms ago, else when the 100 ms are up), and the breathing SQL's clock. */
struct ReadingModel {
    char shown[32] = {0}; char pending[32] = {0};
    double shownAt = -1e18; bool hasPending = false;
    double sqlSince = -1;    // display time the squelch closed (−1 = open)
    /** True = the shown text changed. */
    bool offer(const char* text, double nowMs) {
        if (std::strncmp(text, shown, sizeof shown) == 0) { hasPending = false; return false; }
        if (nowMs - shownAt >= READING_TEXT_MIN_MS) {
            std::strncpy(shown, text, sizeof shown - 1); shownAt = nowMs; hasPending = false; return true;
        }
        std::strncpy(pending, text, sizeof pending - 1); hasPending = true; return false;
    }
    bool tick(double nowMs) {
        if (hasPending && nowMs - shownAt >= READING_TEXT_MIN_MS) {
            std::strncpy(shown, pending, sizeof shown - 1); shownAt = nowMs; hasPending = false; return true;
        }
        return false;
    }
    void setSql(bool closed, double nowMs) { if (closed && sqlSince < 0) sqlSince = nowMs; else if (!closed) sqlSince = -1; }
    double breathe(double nowMs) const { return sqlSince < 0 ? 1 : breatheOpacity(nowMs - sqlSince); }
};

}  // namespace vibemeter
