// decoders/cw_nn.h — ★★ V12 2026-12-02 THE CW NEURAL READER'S ENGINE: our own small network (tools/cw-nn, docs/v12/CW-NN.md),
// run in integers, ARM FIRST.
//
// Stuart 12-01: "a lightweight neural network that could have an arm neon fallback … most of our user base is on arm SBC's or
// android phones". So: no ONNX, no runtime, no allocation per hop. The only heavy work is six int8 matrix–vector products per
// frame; each has a NEON body (ARMv7-safe — no AArch64-only intrinsics, so the Pi 2 runs the same code as arm64), an SSE2 body
// (nothing newer, so a 32-bit Atom runs it) and the scalar reference (VIBE_FORCE_SCALAR). All three sum EXACTLY the same
// integers, so the output is bit-identical everywhere — and bit-identical to tools/cw-nn/export.py's reference (the golden
// vectors test, vibeserver/test-cw-nn.cpp).
//
// ★★ WEIGHTS ARE DATA, NOT CODE (Stuart 12-02: "as long as we can keep training the neural decoder to improve it"): a .vcwn
// file made by tools/cw-nn/export.py from any trained .pt, loaded at run time. It carries an ARCH HASH; a file built for
// another architecture is refused. Retraining = export, gate, drop the file in — no code change.
//
// The model (CwNet v2+, ~175 k parameters), per signal, per 5.33 ms hop of the skimmer's own spectrum:
//   input   17 bins around the signal: int8 round(40·log10(P/μ)) clamped below at −40 (the skimmer's patch — patchDump)
//   conv1   17→64, k5, causal                 every hop
//   conv2   64→96, k5, stride 2, causal       every 2nd hop — a FRAME (10.7 ms)
//   conv3   96→96, k5, dilation 2, causal     every frame
//   GRU     96→128 (int16 Q15 state), then 128→43 logits, greedy CTC (blank, space, 41 characters)
// STREAMING exactly as the offline scorer (eval_kiq.py) reads a signal: the net was trained on 6-s windows and runs away on
// whole minutes, so every 562 hops a fresh window starts from a zero state; a window's frames 140–420 are the ones used (the
// first window's 0–420). Two windows are alive at once, and a window stops computing after its last kept frame — ≈ 1.5
// windows of work per hop. Cost ≈ 90 k multiply-adds per window-hop → ≈ 25 M/s per signal (measured: docs/v12/CW-NN.md).
//
// ★ Header-only: cw_skimmer.cpp includes it, so every build list that has the skimmer has the engine (app, iOS lib,
//   VibeServer, the benches) with no new source file to add.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if !defined(VIBE_FORCE_SCALAR) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#include <arm_neon.h>
#define VIBE_CWNN_NEON 1
#elif !defined(VIBE_FORCE_SCALAR) && (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define VIBE_CWNN_SSE2 1
#endif

namespace vibe {
namespace cw {
namespace nn {

constexpr int kBins = 17, kC1 = 64, kC2 = 96, kC3 = 96, kHid = 128, kClasses = 43;
constexpr int kWin = 1122, kStep = 562, kKeep0 = 140, kKeep1 = 420, kShift = 24;
/** The architecture this engine computes — tools/cw-nn/export.py's ARCH string, hashed (FNV-1a 64). */
constexpr const char* kArch =
    "CwNet/v2 bins=17 c1=64 c2=96 hid=128 k=5 conv2stride=2 conv3dil=2 classes=43 "
    "alphabet= ,./0123456789=?ABCDEFGHIJKLMNOPQRSTUVWXYZ win=1122 step=562 keep=140..420 S=24 q=int8w-int8act-q15h-q12gates lut=4096/256";
constexpr const char* kAlphabet = " ,./0123456789=?ABCDEFGHIJKLMNOPQRSTUVWXYZ";   // class c ≥ 1 → kAlphabet[c − 1]

inline uint64_t fnv1a(const void* p, size_t n, uint64_t h = 0xcbf29ce484222325ULL) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ULL; }
    return h;
}
inline uint64_t archHash() { return fnv1a(kArch, std::strlen(kArch)); }

inline const char* simdName() {
#if defined(VIBE_CWNN_NEON) && defined(__ARM_FEATURE_DOTPROD)
    return "neon+dotprod";
#elif defined(VIBE_CWNN_NEON)
    return "neon";
#elif defined(VIBE_CWNN_SSE2)
    return "sse2";
#else
    return "scalar";
#endif
}

// ── the kernels: exact int32 dot products (n a multiple of 16, rows zero-padded at load) ────────────────────────────
/** Σ a[i]·b[i], int8 × int8. |a| ≤ 127 (weights), b ≥ −40: every product fits int16, pairs fit int32. */
inline int32_t dotS8(const int8_t* a, const int8_t* b, int n) {
#if defined(VIBE_CWNN_NEON)
    int32x4_t acc = vdupq_n_s32(0);
#if defined(__ARM_FEATURE_DOTPROD)
    // ★ ARMv8.2 dot product (Apple M, Cortex-A55/A76+, Pi 5's A76): four int8 products summed per lane, one instruction
    for (int i = 0; i < n; i += 16) acc = vdotq_s32(acc, vld1q_s8(a + i), vld1q_s8(b + i));
#else
    for (int i = 0; i < n; i += 16) {
        const int8x16_t x = vld1q_s8(a + i), y = vld1q_s8(b + i);
        acc = vpadalq_s16(acc, vmull_s8(vget_low_s8(x), vget_low_s8(y)));
        acc = vpadalq_s16(acc, vmull_s8(vget_high_s8(x), vget_high_s8(y)));
    }
#endif
    const int32x2_t s = vadd_s32(vget_low_s32(acc), vget_high_s32(acc));
    return vget_lane_s32(vpadd_s32(s, s), 0);
#elif defined(VIBE_CWNN_SSE2)
    __m128i acc = _mm_setzero_si128();
    for (int i = 0; i < n; i += 16) {
        const __m128i x = _mm_loadu_si128((const __m128i*)(a + i)), y = _mm_loadu_si128((const __m128i*)(b + i));
        const __m128i xl = _mm_srai_epi16(_mm_unpacklo_epi8(x, x), 8), xh = _mm_srai_epi16(_mm_unpackhi_epi8(x, x), 8);
        const __m128i yl = _mm_srai_epi16(_mm_unpacklo_epi8(y, y), 8), yh = _mm_srai_epi16(_mm_unpackhi_epi8(y, y), 8);
        acc = _mm_add_epi32(acc, _mm_add_epi32(_mm_madd_epi16(xl, yl), _mm_madd_epi16(xh, yh)));
    }
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, _MM_SHUFFLE(1, 0, 3, 2)));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, _MM_SHUFFLE(2, 3, 0, 1)));
    return _mm_cvtsi128_si32(acc);
#else
    int32_t s = 0;
    for (int i = 0; i < n; ++i) s += (int32_t)a[i] * (int32_t)b[i];
    return s;
#endif
}
/** Σ w[i]·h[i], int8 × int16 (the GRU state, Q15). |w·h| ≤ 127·32768: pairs fit int32, the sum over 128 too. */
inline int32_t dotS8S16(const int8_t* w, const int16_t* h, int n) {
#if defined(VIBE_CWNN_NEON)
    int32x4_t acc = vdupq_n_s32(0);
    for (int i = 0; i < n; i += 16) {
        const int8x16_t x = vld1q_s8(w + i);
        const int16x8_t lo = vmovl_s8(vget_low_s8(x)), hi = vmovl_s8(vget_high_s8(x));
        const int16x8_t h0 = vld1q_s16(h + i), h1 = vld1q_s16(h + i + 8);
        acc = vmlal_s16(acc, vget_low_s16(lo), vget_low_s16(h0));
        acc = vmlal_s16(acc, vget_high_s16(lo), vget_high_s16(h0));
        acc = vmlal_s16(acc, vget_low_s16(hi), vget_low_s16(h1));
        acc = vmlal_s16(acc, vget_high_s16(hi), vget_high_s16(h1));
    }
    const int32x2_t s = vadd_s32(vget_low_s32(acc), vget_high_s32(acc));
    return vget_lane_s32(vpadd_s32(s, s), 0);
#elif defined(VIBE_CWNN_SSE2)
    __m128i acc = _mm_setzero_si128();
    for (int i = 0; i < n; i += 16) {
        const __m128i x = _mm_loadu_si128((const __m128i*)(w + i));
        const __m128i xl = _mm_srai_epi16(_mm_unpacklo_epi8(x, x), 8), xh = _mm_srai_epi16(_mm_unpackhi_epi8(x, x), 8);
        acc = _mm_add_epi32(acc, _mm_madd_epi16(xl, _mm_loadu_si128((const __m128i*)(h + i))));
        acc = _mm_add_epi32(acc, _mm_madd_epi16(xh, _mm_loadu_si128((const __m128i*)(h + i + 8))));
    }
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, _MM_SHUFFLE(1, 0, 3, 2)));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, _MM_SHUFFLE(2, 3, 0, 1)));
    return _mm_cvtsi128_si32(acc);
#else
    int32_t s = 0;
    for (int i = 0; i < n; ++i) s += (int32_t)w[i] * (int32_t)h[i];
    return s;
#endif
}

/** ★ Four rows at once (int8 × int8): the input is loaded once for four rows and the four sums reduced together — on an
 *  in-order core (the Pi 2's Cortex-A7) the loads and the horizontal adds were most of the time of one-row dots. */
inline void dot4S8(const int8_t* w, int ld, const int8_t* x, int n, int32_t* out) {
#if defined(VIBE_CWNN_NEON)
    int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0;
    for (int i = 0; i < n; i += 16) {
        const int8x16_t v = vld1q_s8(x + i);
#if defined(__ARM_FEATURE_DOTPROD)
        a0 = vdotq_s32(a0, vld1q_s8(w + i), v); a1 = vdotq_s32(a1, vld1q_s8(w + ld + i), v);
        a2 = vdotq_s32(a2, vld1q_s8(w + 2 * ld + i), v); a3 = vdotq_s32(a3, vld1q_s8(w + 3 * ld + i), v);
#else
        const int8x8_t vl = vget_low_s8(v), vh = vget_high_s8(v);
        int8x16_t r = vld1q_s8(w + i);          a0 = vpadalq_s16(a0, vmull_s8(vget_low_s8(r), vl)); a0 = vpadalq_s16(a0, vmull_s8(vget_high_s8(r), vh));
        r = vld1q_s8(w + ld + i);               a1 = vpadalq_s16(a1, vmull_s8(vget_low_s8(r), vl)); a1 = vpadalq_s16(a1, vmull_s8(vget_high_s8(r), vh));
        r = vld1q_s8(w + 2 * ld + i);           a2 = vpadalq_s16(a2, vmull_s8(vget_low_s8(r), vl)); a2 = vpadalq_s16(a2, vmull_s8(vget_high_s8(r), vh));
        r = vld1q_s8(w + 3 * ld + i);           a3 = vpadalq_s16(a3, vmull_s8(vget_low_s8(r), vl)); a3 = vpadalq_s16(a3, vmull_s8(vget_high_s8(r), vh));
#endif
    }
    // ★ ARMv7-safe 4-way reduce: pairwise adds of the halves
    const int32x2_t s0 = vpadd_s32(vget_low_s32(a0), vget_high_s32(a0)), s1 = vpadd_s32(vget_low_s32(a1), vget_high_s32(a1));
    const int32x2_t s2 = vpadd_s32(vget_low_s32(a2), vget_high_s32(a2)), s3 = vpadd_s32(vget_low_s32(a3), vget_high_s32(a3));
    vst1q_s32(out, vcombine_s32(vpadd_s32(s0, s1), vpadd_s32(s2, s3)));
#else
    for (int r = 0; r < 4; ++r) out[r] = dotS8(w + (size_t)r * ld, x, n);
#endif
}
/** out[r] = Σ W[r]·x over all rows (blocks of four, the rest one by one). */
inline void matvecS8(const int8_t* w, int rows, int ld, const int8_t* x, int32_t* out) {
    const int blocks = rows / 4;
    for (int b = 0; b < blocks; ++b) dot4S8(w + (size_t)(4 * b) * ld, ld, x, ld, out + 4 * b);
    for (int r = 4 * blocks; r < rows; ++r) out[r] = dotS8(w + (size_t)r * ld, x, ld);
}

inline int pad16(int n) { return (n + 15) & ~15; }
/** (acc·M + B + 2^23) >> 24 — the requantisation (arithmetic shift, as numpy's). */
inline int64_t rq(int32_t acc, int32_t M, int64_t B) { return ((int64_t)acc * M + B + (1LL << (kShift - 1))) >> kShift; }

/** A loaded .vcwn file. Immutable once loaded — one Model is shared by every signal of every skimmer in the process. */
struct Model {
    struct Mat { int rows = 0, cols = 0, ld = 0; std::vector<int8_t> w; std::vector<int32_t> M; std::vector<int64_t> B; };
    Mat c1, c2, c3, wih, whh, out;
    int16_t sig[4096] = {}, tanh_[4096] = {};
    std::string version, meta;     // ★ meta: the file's JSON (version, training run, scales, source checkpoint)

    /** Load and verify (magic, format, arch hash, every tensor's shape). false + *err on any mismatch. */
    bool load(const std::string& path, std::string* err = nullptr) {
        auto fail = [&](const std::string& e) { if (err) *err = path + ": " + e; return false; };
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return fail("cannot open");
        std::vector<unsigned char> b; unsigned char tmp[65536]; size_t n;
        while ((n = std::fread(tmp, 1, sizeof tmp, f)) > 0) b.insert(b.end(), tmp, tmp + n);
        std::fclose(f);
        if (b.size() < 20 || std::memcmp(b.data(), "VCWN", 4) != 0) return fail("not a VCWN weights file");
        uint32_t fmt, jl; uint64_t ah;
        std::memcpy(&fmt, &b[4], 4); std::memcpy(&ah, &b[8], 8); std::memcpy(&jl, &b[16], 4);
        if (fmt != 1) return fail("format " + std::to_string(fmt) + " (this engine reads 1)");
        if (ah != archHash()) return fail("built for another architecture (arch hash differs) — re-export for this engine");
        if (20 + (size_t)jl > b.size()) return fail("short header");
        meta.assign((const char*)&b[20], jl);
        { const size_t p = meta.find("\"version\": \""); if (p != std::string::npos) version = meta.substr(p + 12, meta.find('"', p + 12) - p - 12); }
        size_t o = 20 + jl; o += (8 - o % 8) % 8;
        bool seen[20] = {};
        static const char* names[20] = { "c1.w", "c1.M", "c1.B", "c2.w", "c2.M", "c2.B", "c3.w", "c3.M", "c3.B", "gru.wih", "gru.Mih",
                                         "gru.Bih", "gru.whh", "gru.Mhh", "gru.Bhh", "out.w", "out.M", "out.B", "lut.sig", "lut.tanh" };
        while (true) {
            if (o + 44 > b.size()) return fail("truncated");
            char name[25] = {}; std::memcpy(name, &b[o], 24);
            const uint8_t dt = b[o + 24], nd = b[o + 25]; uint32_t d[3], nb;
            std::memcpy(d, &b[o + 28], 12); std::memcpy(&nb, &b[o + 40], 4); o += 44;
            if (!std::strcmp(name, "END")) break;
            if (o + nb > b.size()) return fail(std::string("truncated tensor ") + name);
            const unsigned char* p = &b[o];
            int k = -1; for (int i = 0; i < 20; ++i) if (!std::strcmp(name, names[i])) k = i;
            if (k < 0) return fail(std::string("unknown tensor ") + name);
            seen[k] = true;
            const size_t es = dt == 1 ? 1 : dt == 2 ? 2 : dt == 3 ? 4 : 8;
            const size_t cnt = (size_t)d[0] * (nd > 1 ? d[1] : 1) * (nd > 2 ? d[2] : 1);
            if (cnt * es != nb) return fail(std::string("bad size ") + name);
            Mat* m = k < 3 ? &c1 : k < 6 ? &c2 : k < 9 ? &c3 : k < 12 ? &wih : k < 15 ? &whh : k < 18 ? &out : nullptr;
            const int part = k < 18 ? k % 3 : -1;
            if (part == 0) {
                if (dt != 1 || nd != 2) return fail(std::string("bad weights ") + name);
                m->rows = (int)d[0]; m->cols = (int)d[1]; m->ld = pad16(m->cols);
                m->w.assign((size_t)m->rows * m->ld, 0);
                for (int r = 0; r < m->rows; ++r) std::memcpy(&m->w[(size_t)r * m->ld], p + (size_t)r * m->cols, (size_t)m->cols);
            } else if (part == 1) {
                if (dt != 3) return fail(std::string("bad M ") + name);
                m->M.resize(cnt); std::memcpy(m->M.data(), p, nb);
            } else if (part == 2) {
                if (dt != 4) return fail(std::string("bad B ") + name);
                m->B.resize(cnt); std::memcpy(m->B.data(), p, nb);
            } else {
                if (dt != 2 || cnt != 4096) return fail(std::string("bad table ") + name);
                std::memcpy(k == 18 ? sig : tanh_, p, nb);
            }
            o += nb + (8 - nb % 8) % 8;
        }
        for (int i = 0; i < 20; ++i) if (!seen[i]) return fail(std::string("missing ") + names[i]);
        auto shape = [&](const Mat& m, int r, int c, const char* nm) {
            if (m.rows != r || m.cols != c || (int)m.M.size() != r || (int)m.B.size() != r) { if (err) *err = path + ": bad shape " + nm; return false; }
            return true;
        };
        return shape(c1, kC1, 5 * kBins, "c1") && shape(c2, kC2, 5 * kC1, "c2") && shape(c3, kC3, 5 * kC2, "c3")
            && shape(wih, 3 * kHid, kC3, "gru.ih") && shape(whh, 3 * kHid, kHid, "gru.hh") && shape(out, kClasses, kHid, "out");
    }
    int lut(const int16_t* t, int64_t q12) const {
        int64_t i = (q12 + 8) >> 4;
        i = i < -2048 ? -2048 : i > 2047 ? 2047 : i;
        return t[i + 2048];
    }
};

/** One signal's reader: push one patch row a hop, characters come out (with the hop they were read at). */
class Stream {
public:
    explicit Stream(const Model* m) : m_(m) {}
    struct Char { char c; uint64_t hop; };

    /** ★ One hop. `row` = the skimmer's 17 patch bytes. Characters read at this hop are appended to `out`. */
    void push(const int8_t* row, std::vector<Char>& out) {
        const uint64_t g = hops_++;
        const uint64_t k = g / kStep;
        // a new window every kStep hops; the older one keeps going until its last kept frame
        if (g % kStep == 0) { Win& w = win_[k & 1]; w.reset(k); }
        int8_t x[kBins];
        for (int i = 0; i < kBins; ++i) x[i] = row[i] < -40 ? (int8_t)-40 : row[i];
        for (int s = 0; s < 2; ++s) {
            Win& w = win_[s];
            if (!w.live) continue;
            const int t = (int)(g - w.start);
            if (t > 2 * kKeep1) { w.live = false; continue; }   // ★ past its last kept frame: never computed again
            int32_t cls = -1;
            const bool frame = step(w, t, x, cls);
            if (!frame) continue;
            const int j = t / 2;
            const bool keeper = (w.index == 0 ? j <= kKeep1 : (j >= kKeep0 && j <= kKeep1));
            if (!keeper) continue;
            lastLogitsHop_ = g;
            conf(cls);
            if (cls != prev_ && cls != 0) out.push_back(Char{ kAlphabet[cls - 1], g });
            prev_ = cls;
            if (frameHook) frameHook(g, cls, logits_);
        }
    }
    uint64_t hops() const { return hops_; }
    /** ★★ V12 12-03 HOW SURE THE NET WAS OF THE WORD JUST READ: each character's confidence is the highest posterior its
     *  class reached over the frames it was read in (softmax of the kept frame's logits — a logit is float × 2^36); the
     *  word's is its LEAST sure character (1 = no character). Read — and reset — when the word ends. A misreading is
     *  mostly ONE character the net was torn on (K2SS / K2SSS, OK1UKC / OK1UKY), which the posterior shows; the greedy
     *  text alone does not. 43 exp() a kept frame (≈ 94 frames a second a signal) — nothing beside the matrix work. */
    float takeWordConf() { const float c = wordMin_; wordMin_ = 1.0f; return c; }
    /** ★ The test's view of each KEPT frame (the golden vectors): hop, class, the 43 int64 logits. */
    void (*frameHook)(uint64_t hop, int32_t cls, const int64_t* logits) = nullptr;

private:
    struct Win {
        bool live = false; uint64_t index = 0, start = 0;
        int8_t xin[5][kBins] = {};            // the last 5 input rows (conv1's taps)
        alignas(16) int8_t c1[5][kC1] = {};   // the last 5 conv1 outputs (conv2's taps, at even t)
        alignas(16) int8_t c2[9][kC2] = {};   // the last 9 conv2 outputs (conv3's dilated taps)
        alignas(16) int16_t h[kHid] = {};
        void reset(uint64_t k) {
            live = true; index = k; start = k * kStep;
            std::memset(xin, 0, sizeof xin); std::memset(c1, 0, sizeof c1); std::memset(c2, 0, sizeof c2); std::memset(h, 0, sizeof h);
        }
    };

    /** One hop of one window: conv1 always; on even t a frame (conv2, conv3, GRU, logits). true = a frame, `cls` its argmax. */
    bool step(Win& w, int t, const int8_t* x, int32_t& cls) {
        const Model& m = *m_;
        std::memmove(w.xin[0], w.xin[1], 4 * kBins); std::memcpy(w.xin[4], x, kBins);
        alignas(16) int8_t col[512];
        // conv1 over taps t−4..t (tap-major: column = tap·17 + bin), zero-padded to 96
        std::memset(col, 0, (size_t)m.c1.ld); std::memcpy(col, w.xin, 5 * kBins);
        std::memmove(w.c1[0], w.c1[1], 4 * kC1);
        int32_t acc[3 * kHid];
        matvecS8(m.c1.w.data(), kC1, m.c1.ld, col, acc);
        for (int r = 0; r < kC1; ++r) w.c1[4][r] = clamp8(rq(acc[r], m.c1.M[r], m.c1.B[r]));
        if (t & 1) return false;
        // conv2: c1 at t−4..t (= the ring)
        std::memcpy(col, w.c1, 5 * kC1);
        std::memmove(w.c2[0], w.c2[1], 8 * kC2);
        matvecS8(m.c2.w.data(), kC2, m.c2.ld, col, acc);
        for (int r = 0; r < kC2; ++r) w.c2[8][r] = clamp8(rq(acc[r], m.c2.M[r], m.c2.B[r]));
        // conv3: c2 at j−8, j−6, … j
        for (int k = 0; k < 5; ++k) std::memcpy(col + k * kC2, w.c2[2 * k], kC2);
        alignas(16) int8_t c3[kC3];
        matvecS8(m.c3.w.data(), kC3, m.c3.ld, col, acc);
        for (int r = 0; r < kC3; ++r) c3[r] = clamp8(rq(acc[r], m.c3.M[r], m.c3.B[r]));
        // GRU (gates r, z, n — PyTorch's order), Q12 sums, Q15 state
        int64_t gi[3 * kHid], gh[3 * kHid];
        matvecS8(m.wih.w.data(), 3 * kHid, m.wih.ld, c3, acc);
        for (int r = 0; r < 3 * kHid; ++r) gi[r] = rq(acc[r], m.wih.M[r], m.wih.B[r]);
        for (int r = 0; r < 3 * kHid; ++r) gh[r] = rq(dotS8S16(&m.whh.w[(size_t)r * m.whh.ld], w.h, m.whh.ld), m.whh.M[r], m.whh.B[r]);
        for (int i = 0; i < kHid; ++i) {
            const int64_t rg = m.lut(m.sig, gi[i] + gh[i]);
            const int64_t zg = m.lut(m.sig, gi[kHid + i] + gh[kHid + i]);
            const int64_t n = m.lut(m.tanh_, gi[2 * kHid + i] + ((rg * gh[2 * kHid + i] + (1 << 14)) >> 15));
            int64_t h = n + ((zg * ((int64_t)w.h[i] - n) + (1 << 14)) >> 15);
            w.h[i] = (int16_t)(h < -32768 ? -32768 : h > 32767 ? 32767 : h);
        }
        int64_t best = 0; cls = 0;
        for (int c = 0; c < kClasses; ++c) {
            const int64_t v = (int64_t)dotS8S16(&m.out.w[(size_t)c * m.out.ld], w.h, m.out.ld) * m.out.M[c] + m.out.B[c];
            logits_[c] = v;
            if (c == 0 || v > best) { best = v; cls = c; }
        }
        return true;
    }
    static int8_t clamp8(int64_t v) { return (int8_t)(v < 0 ? 0 : v > 127 ? 127 : v); }
    /** The kept frame's posterior of its own class into the running character / word confidence (takeWordConf). */
    void conf(int32_t cls) {
        const double k = 1.0 / 68719476736.0;   // 2^-36: the logit's scale (export.py: out.M, out.B carry 2^(12+24))
        const int64_t top = logits_[cls];
        double sum = 0;
        for (int c = 0; c < kClasses; ++c) sum += std::exp((double)(logits_[c] - top) * k);
        const float p = (float)(1.0 / sum);
        if (cls != prev_) {
            if (prev_ >= 2) wordMin_ = std::min(wordMin_, runMax_);   // ★ a letter's run ended (class 1 = the space)
            runMax_ = p;
        } else if (p > runMax_) runMax_ = p;
    }

    const Model* m_;
    Win win_[2];
    uint64_t hops_ = 0, lastLogitsHop_ = 0;
    int32_t prev_ = 0;
    float runMax_ = 0.0f, wordMin_ = 1.0f;
    int64_t logits_[kClasses] = {};
};

/** The process's model, loaded once from a path (VIBE_CW_NN or the server's setting). nullptr = the reader is off. */
inline std::shared_ptr<const Model> loadShared(const std::string& path, std::string* err = nullptr) {
    auto m = std::make_shared<Model>();
    if (!m->load(path, err)) return nullptr;
    return m;
}

} // namespace nn
} // namespace cw
} // namespace vibe
