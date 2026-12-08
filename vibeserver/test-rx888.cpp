// ★★★ THE RX888 MkII DRIVER'S LOGIC, TESTED WITHOUT A RADIO (V12, 2026-11-30 — docs/v12/RX888.md).
//
// Header-only: vibe_rx888_fx3.h (the boot image parser + 0xA0 framing, against a synthetic image and a fake device),
// vibe_rx888_dsp.h (de-randomiser, SIMD vs scalar bit for bit, the fs/4 + half-band stage: where tones land, the
// image rejection, the alias of a 35–40 MHz tone at 64.8 MS/s), vibe_rx888_caps.h (the Si5351 plan, the gain ladder,
// the headroom loop, the hwinfo object).
//   build:  c++ -O2 -std=c++17 -pthread -I android/app/src/main/cpp vibeserver/test-rx888.cpp -o test-rx888
//   run:    ./test-rx888            (silent, a few seconds; VIBE_RX888_REAL_IMG=<path> also parses a real image)
#include "vibe_rx888_caps.h"
#include "vibe_rx888_dsp.h"
#include "vibe_rx888_fx3.h"
#include "vibe_health.h"   // ★ b101 rate-step: the USB slot an under-delivery lights

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

static int failures = 0, checks = 0;
static void ok(bool cond, const char* what, const std::string& extra = "") {
    checks++;
    if (cond) { std::printf("   ok   %s %s\n", what, extra.c_str()); return; }
    failures++;
    std::printf("   FAIL %s %s\n", what, extra.c_str());
}
static std::string f2(double v, const char* fmt = "%.2f") { char b[64]; std::snprintf(b, sizeof b, fmt, v); return b; }

using namespace vibe;
using cf = std::complex<double>;

// ── a plain radix-2 FFT for the measurements (test-only) ────────────────────────────────────────────────────────
static void fft(std::vector<cf>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * M_PI / (double)len;
        const cf wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cf w(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                const cf u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}
/** int16 real samples of cos(2π f n / fs) at `amp` of full scale. */
static std::vector<int16_t> tone(double f, double fs, size_t n, double amp, double phase = 0.3) {
    std::vector<int16_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = (int16_t)std::lround(amp * 32767.0 * std::cos(2.0 * M_PI * f * (double)i / fs + phase));
    return v;
}
/** Run the stage, take NFFT complex outputs after the filter has settled, window (Blackman-Harris), FFT → power dB. */
struct Spec { std::vector<double> db; double binHz; int n; };
static Spec spectrum(const std::vector<int16_t>& x, double fs, int nfft) {
    rx888dsp::RealToComplex r2c;
    r2c.setRandomiser(false);
    std::vector<float> out(x.size() + 64);
    rx888dsp::Stats st;
    const int got = r2c.process(x.data(), (int)x.size(), out.data(), st);
    const int skip = 512;
    std::vector<cf> a((size_t)nfft);
    for (int i = 0; i < nfft; ++i) {
        const double w = 0.35875 - 0.48829 * std::cos(2 * M_PI * i / nfft) + 0.14128 * std::cos(4 * M_PI * i / nfft)
                       - 0.01168 * std::cos(6 * M_PI * i / nfft);
        const int k = skip + i < got ? skip + i : got - 1;
        a[(size_t)i] = cf(out[2 * k], out[2 * k + 1]) * w;
    }
    fft(a);
    Spec s; s.n = nfft; s.binHz = (fs / 2) / nfft; s.db.resize((size_t)nfft);
    for (int i = 0; i < nfft; ++i) s.db[(size_t)i] = 10.0 * std::log10(std::norm(a[(size_t)i]) + 1e-30);
    return s;
}
/** Output-frequency (Hz, −fs/4 … +fs/4) → bin. */
static int binOf(const Spec& s, double fOut) {
    long b = std::lround(fOut / s.binHz);
    b %= s.n; if (b < 0) b += s.n;
    return (int)b;
}
static double peakNear(const Spec& s, int bin, int w = 4) {
    double m = -1e9;
    for (int d = -w; d <= w; ++d) m = std::max(m, s.db[(size_t)((bin + d + s.n) % s.n)]);
    return m;
}
static int argmax(const Spec& s) { int b = 0; for (int i = 1; i < s.n; ++i) if (s.db[(size_t)i] > s.db[(size_t)b]) b = i; return b; }
static double binToOut(const Spec& s, int b) { return (b < s.n / 2 ? b : b - s.n) * s.binHz; }

int main() {
    // ════ FX3 boot image ════════════════════════════════════════════════════════════════════════════════════════
    std::printf("== FX3 boot image parser\n");
    {
        std::vector<uint32_t> s1(2500), s2(17);
        for (size_t i = 0; i < s1.size(); ++i) s1[i] = 0x01020304u * (uint32_t)(i + 1);
        for (size_t i = 0; i < s2.size(); ++i) s2[i] = 0xA5A50000u + (uint32_t)i;
        const auto img = fx3::build({ { 0x00000100, s1 }, { 0x40000000, s2 } }, 0x40000020);
        const auto im = fx3::parse(img.data(), img.size());
        ok(im.ok, "a synthetic two-section image parses", im.err);
        ok(im.sections.size() == 2 && im.sections[0].addr == 0x100 && im.sections[0].bytes == 10000
           && im.sections[1].addr == 0x40000000 && im.sections[1].bytes == 68, "sections, addresses and lengths");
        ok(im.entry == 0x40000020 && im.checksum == im.computed, "entry point and checksum");
        auto bad = fx3::build({ { 0x100, s1 } }, 0x40000020, 0x1C, true);
        ok(!fx3::parse(bad.data(), bad.size()).ok, "a wrong checksum is refused", fx3::parse(bad.data(), bad.size()).err);
        auto cut = img; cut.resize(cut.size() - 9);
        ok(!fx3::parse(cut.data(), cut.size()).ok, "a truncated image is refused", fx3::parse(cut.data(), cut.size()).err);
        auto sig = img; sig[0] = 'X';
        ok(!fx3::parse(sig.data(), sig.size()).ok, "no CY signature is refused");
        auto data = fx3::build({ { 0x100, s2 } }, 0x40000020, 0x01);
        ok(!fx3::parse(data.data(), data.size()).ok, "a data (non-executable) image is refused");
        auto far = fx3::build({ { 0x20000000, s2 } }, 0x40000020);
        ok(!fx3::parse(far.data(), far.size()).ok, "a section outside the FX3's RAM is refused");
        auto tail = img; tail.push_back(0);
        ok(!fx3::parse(tail.data(), tail.size()).ok, "bytes after the checksum are refused");
        auto type = img; type[3] = 0xB2;
        ok(!fx3::parse(type.data(), type.size()).ok, "an unknown image type is refused");

        std::printf("== FX3 loader framing (fake device)\n");
        struct Req { uint8_t r; uint16_t v, i, len; bool in; };
        std::vector<Req> log;
        std::map<uint32_t, uint8_t> ram;
        bool stallReads = false;
        fx3::ControlFn dev = [&](uint8_t r, uint16_t v, uint16_t i, uint8_t* d, uint16_t len, bool in) -> int {
            log.push_back({ r, v, i, len, in });
            const uint32_t a = ((uint32_t)i << 16) | v;
            if (in) {
                if (stallReads) return -9;
                for (uint16_t k = 0; k < len; ++k) d[k] = ram.count(a + k) ? ram[a + k] : 0;
                return len;
            }
            for (uint16_t k = 0; k < len; ++k) ram[a + k] = d[k];
            return len;
        };
        const auto lr = fx3::load(img.data(), im, dev, true);
        ok(lr.ok, "the load completes", lr.err);
        ok(lr.written == 10068 && lr.chunks == 4, "10000 + 68 bytes in 4 requests (4096, 4096, 1808, 68)",
           std::to_string(lr.written) + " / " + std::to_string(lr.chunks));
        bool sizes = true, addrs = true, onlyA0 = true;
        for (const auto& q : log) { onlyA0 &= q.r == 0xA0; if (!q.in && q.len) sizes &= q.len <= 4096; }
        addrs = log.size() > 2 && log[0].v == 0x0100 && log[0].i == 0 && log[2].v == 0x1100 && log[2].i == 0;
        ok(onlyA0 && sizes && addrs, "every request is 0xA0, ≤ 4 KB, address split wValue/wIndex");
        ok(lr.verified == 4 && !lr.verifySkipped, "every piece read back and compared");
        bool ramOk = true;
        for (size_t k = 0; k < 10000; ++k) ramOk &= ram[0x100 + (uint32_t)k] == img[12 + k];
        ok(ramOk, "the fake device's RAM holds the section byte for byte");
        const Req& j = log.back();
        ok(j.r == 0xA0 && j.len == 0 && !j.in && j.v == 0x0020 && j.i == 0x4000, "the last request jumps to the entry point");
        log.clear(); ram.clear(); stallReads = true;
        const auto lr2 = fx3::load(img.data(), im, dev, true);
        ok(lr2.ok && lr2.verifySkipped && lr2.verified == 0, "a bootloader that STALLs reads: loaded, verification skipped and said so");
        // a device that corrupts a byte
        stallReads = false; log.clear(); ram.clear();
        fx3::ControlFn liar = [&](uint8_t r, uint16_t v, uint16_t i, uint8_t* d, uint16_t len, bool in) -> int {
            const int g = dev(r, v, i, d, len, in);
            if (in && len > 10) d[10] ^= 0x40;
            return g;
        };
        ok(!fx3::load(img.data(), im, liar, true).ok, "a read-back mismatch stops the load");
        ok(!fx3::load(bad.data(), fx3::parse(bad.data(), bad.size()), dev, true).ok, "a bad image never reaches the device");
    }
    if (const char* real = std::getenv("VIBE_RX888_REAL_IMG")) {
        FILE* f = std::fopen(real, "rb");
        std::vector<uint8_t> b;
        if (f) { uint8_t t[65536]; size_t g; while ((g = std::fread(t, 1, sizeof t, f)) > 0) b.insert(b.end(), t, t + g); std::fclose(f); }
        const auto im = fx3::parse(b.data(), b.size());
        ok(im.ok, "the real image parses", im.err + " (" + std::to_string(b.size()) + " bytes, " + std::to_string(im.sections.size())
           + " sections, " + std::to_string(im.totalBytes) + " bytes of RAM, entry " + f2(im.entry, "0x%.0f") + ")");
    }

    // ════ de-randomiser ════════════════════════════════════════════════════════════════════════════════════════
    std::printf("== de-randomiser\n");
    {
        ok(rx888dsp::derand(0x0000) == 0 && rx888dsp::derand(0x0001) == (int16_t)0xFFFF && rx888dsp::derand(0x0002) == 2
           && rx888dsp::derand((int16_t)0xFFFF) == 1, "known words (LSB 1 ⇒ the other 15 bits inverted)");
        bool inv = true;
        for (int x = -32768; x <= 32767; ++x) inv &= rx888dsp::derand(rx888dsp::derand((int16_t)x)) == (int16_t)x;
        ok(inv, "its own inverse over all 65536 codes (the ADC's randomiser is the same XOR)");
        // a randomised stream through the stage equals the plain stream with the randomiser off
        const auto x = tone(7.074e6, 64.8e6, 40000, 0.4);
        std::vector<int16_t> rnd(x.size());
        for (size_t i = 0; i < x.size(); ++i) rnd[i] = rx888dsp::derand(x[i]);
        rx888dsp::RealToComplex a, b;
        a.setRandomiser(false); b.setRandomiser(true);
        std::vector<float> oa(x.size()), ob(x.size());
        rx888dsp::Stats sa, sb;
        a.process(x.data(), (int)x.size(), oa.data(), sa);
        b.process(rnd.data(), (int)rnd.size(), ob.data(), sb);
        ok(oa == ob && sa.peak == sb.peak, "a randomised capture comes out identical to the plain one");
    }

    // ════ SIMD vs scalar ═════════════════════════════════════════════════════════════════════════════════════════
    std::printf("== SIMD vs scalar (bit for bit)\n");
    {
        std::mt19937 rng(888);
        std::uniform_int_distribution<int> u(-32768, 32767);
        const rx888dsp::Simd all[] = { rx888dsp::Simd::Sse2, rx888dsp::Simd::Avx2, rx888dsp::Simd::Neon };
        std::printf("   best on this CPU: %s\n", rx888dsp::simdName(rx888dsp::bestSimd()));
        const int sizes[] = { 1, 3, 7, 8, 15, 16, 17, 33, 1000, 4097, 262144 };
        for (auto s : all) {
            if (!rx888dsp::simdAvailable(s)) { std::printf("   --   %s not available here\n", rx888dsp::simdName(s)); continue; }
            bool same = true, stats = true;
            for (int np : sizes) for (int par = 0; par < 2; ++par) for (int rnd = 0; rnd < 2; ++rnd) {
                std::vector<int16_t> in((size_t)np * 2);
                for (auto& v : in) v = (int16_t)u(rng);
                in[0] = 32767; if (np > 5) in[9] = -32768;   // the rails
                std::vector<float> e0((size_t)np), o0((size_t)np), e1((size_t)np), o1((size_t)np);
                rx888dsp::Stats s0, s1;
                rx888dsp::splitConvertScalar(in.data(), np, e0.data(), o0.data(), par, rnd, s0);
                rx888dsp::splitConvert(s, in.data(), np, e1.data(), o1.data(), par, rnd, s1);
                same &= e0 == e1 && o0 == o1;
                stats &= s0.clips == s1.clips && s0.peak == s1.peak && s0.samples == s1.samples
                      && s0.sum == s1.sum && s0.sumSq == s1.sumSq;
            }
            ok(same, (std::string("convert + split: ") + rx888dsp::simdName(s) + " = scalar").c_str());
            ok(stats, (std::string("clip count + peak + Σx + Σx²: ") + rx888dsp::simdName(s) + " = scalar").c_str());
            {   // ★ b101 the worst case for the lane accumulators: a whole 100 ms-sized run pinned to each rail
                bool rails = true;
                for (int16_t v : { (int16_t)-32768, (int16_t)32767 }) {
                    const int np = 300000;
                    std::vector<int16_t> in((size_t)np * 2, v);
                    std::vector<float> e0((size_t)np), o0((size_t)np), e1((size_t)np), o1((size_t)np);
                    rx888dsp::Stats s0, s1;
                    rx888dsp::splitConvertScalar(in.data(), np, e0.data(), o0.data(), 0, false, s0);
                    rx888dsp::splitConvert(s, in.data(), np, e1.data(), o1.data(), 0, false, s1);
                    rails &= s0.sum == s1.sum && s0.sumSq == s1.sumSq && s0.clips == s1.clips
                          && s0.sumSq == (uint64_t)np * 2 * (uint64_t)((int64_t)v * v) && s0.clips == (uint64_t)np * 2;
                }
                ok(rails, (std::string("Σx / Σx² / over-ranges on 600 000 samples at either rail: ") + rx888dsp::simdName(s)).c_str());
            }
            // the FIR
            const auto g = rx888dsp::designHalfband(rx888dsp::kTaps, rx888dsp::kBeta);
            std::uniform_real_distribution<float> uf(-1.f, 1.f);
            bool firSame = true;
            for (int n : { 1, 31, 32, 33, 100, 4096 }) {
                std::vector<float> eb((size_t)n + g.size()), ob((size_t)n), r0((size_t)n * 2), r1((size_t)n * 2);
                for (auto& v : eb) v = uf(rng);
                for (auto& v : ob) v = uf(rng);
                rx888dsp::firScalar(g.data(), (int)g.size(), eb.data(), ob.data(), n, r0.data());
                rx888dsp::fir(s, g.data(), (int)g.size(), eb.data(), ob.data(), n, r1.data());
                firSame &= r0 == r1;
            }
            ok(firSame, (std::string("half-band FIR: ") + rx888dsp::simdName(s) + " = scalar").c_str());
            // the whole stage, streamed in odd chunks
            std::vector<int16_t> in(300001);
            for (auto& v : in) v = (int16_t)u(rng);
            rx888dsp::RealToComplex ref(rx888dsp::kTaps, rx888dsp::kBeta, rx888dsp::Simd::Scalar), simd(rx888dsp::kTaps, rx888dsp::kBeta, s);
            std::vector<float> a(in.size() + 8), b(in.size() + 8);
            rx888dsp::Stats sa, sb;
            const int na = ref.process(in.data(), (int)in.size(), a.data(), sa);
            int nb = 0; size_t pos = 0; std::uniform_int_distribution<int> cu(1, 9000);
            while (pos < in.size()) {
                const int c = (int)std::min<size_t>((size_t)cu(rng), in.size() - pos);
                nb += simd.process(in.data() + pos, c, b.data() + 2 * nb, sb);
                pos += (size_t)c;
            }
            bool eq = na == nb;
            for (int i = 0; eq && i < 2 * na; ++i) eq &= a[(size_t)i] == b[(size_t)i];
            ok(eq, (std::string("whole stage, odd chunk sizes: ") + rx888dsp::simdName(s) + " = scalar one-shot").c_str(),
               std::to_string(na) + " / " + std::to_string(nb));
        }
    }

    // ════ rx888-multicore: the stage SPLIT over workers = the single-thread stage, bit for bit ═══════════════════
    std::printf("== split over workers (SlicePool) vs single-thread (bit for bit, Stats exact)\n");
    {
        std::mt19937 rng(4242);
        std::uniform_int_distribution<int> u(-32768, 32767);
        // a stream with the rails, long flat runs at each rail (lane-counter worst case) and plain noise
        std::vector<int16_t> in(1 << 21);
        for (size_t i = 0; i < in.size(); ++i) in[i] = (int16_t)u(rng);
        for (size_t i = 100000; i < 140000; ++i) in[i] = 32767;
        for (size_t i = 700000; i < 760000; ++i) in[i] = -32768;
        // chunk sizes: the driver's full 512 KB transfer, odd sizes (carry), sizes just either side of the parallel
        // threshold and of a slice, a tiny one, and a short (partial) transfer
        const int chunks[] = { 262144, 262143, 1, 262145, 16384, 16383, 16385, 40001, 3, 262144, 99999, 8191, 8193,
                               262144, 131071, 524288, 5, 262144 };
        std::vector<rx888dsp::Simd> paths = { rx888dsp::Simd::Scalar };
        for (auto s : { rx888dsp::Simd::Sse2, rx888dsp::Simd::Avx2, rx888dsp::Simd::Neon }) if (rx888dsp::simdAvailable(s)) paths.push_back(s);
        int combos = 0; bool allSame = true, allStats = true;
        std::string bad;
        for (auto s : paths) for (int workers : { 1, 3, 7 }) for (int slice : { 256, 1000, 8192 }) for (int rnd = 0; rnd < 2; ++rnd) {
            rx888dsp::RealToComplex ref(rx888dsp::kTaps, rx888dsp::kBeta, s), par(rx888dsp::kTaps, rx888dsp::kBeta, s);
            ref.setRandomiser(rnd); par.setRandomiser(rnd);
            par.setThreads(workers); par.setSlicePairs(slice);
            std::vector<float> a(in.size() + 16), b(in.size() + 16);
            rx888dsp::Stats sa, sb;
            size_t pos = 0; int na = 0, nb = 0; bool same = true, stats = true;
            for (int rep = 0; pos < in.size(); ++rep) {
                const int c = (int)std::min<size_t>((size_t)chunks[rep % (int)(sizeof chunks / sizeof chunks[0])], in.size() - pos);
                if (rep == 9) { ref.setRandomiser(!rnd); par.setRandomiser(!rnd); }   // the owner flips RAND mid-stream
                const int ga = ref.process(in.data() + pos, c, a.data() + 2 * na, sa);
                const int gb = par.process(in.data() + pos, c, b.data() + 2 * nb, sb);
                same &= ga == gb;
                na += ga; nb += gb; pos += (size_t)c;
                // ★ per call: the gain loop reads the window after any buffer
                stats &= sa.clips == sb.clips && sa.samples == sb.samples && sa.peak == sb.peak && sa.sum == sb.sum && sa.sumSq == sb.sumSq;
                if (rep % 5 == 4) { sa.reset(); sb.reset(); }
            }
            same &= na == nb && std::memcmp(a.data(), b.data(), sizeof(float) * 2 * (size_t)na) == 0;
            ++combos;
            if (!same || !stats) { bad += std::string(" ") + rx888dsp::simdName(s) + "/w" + std::to_string(workers) + "/s" + std::to_string(slice) + "/r" + std::to_string(rnd); }
            allSame &= same; allStats &= stats;
        }
        ok(allSame, "split output = single-thread output, every path × 1/3/7 workers × slices 256/1000/8192 × RAND, odd chunks + boundaries",
           std::to_string(combos) + " combinations" + bad);
        ok(allStats, "split Stats (over-ranges, samples, peak, Σx, Σx²) = single-thread, after every buffer");
        // a pool with one worker and a job of exactly one slice → the caller runs it inline; zero workers = the old path
        rx888dsp::RealToComplex z; z.setThreads(0);
        ok(z.threads() == 0, "setThreads(0) = no pool (the single-thread path)");
        // the pool itself: many jobs back to back, uneven task counts, every task run exactly once
        rx888dsp::SlicePool pool; pool.start(5);
        std::vector<std::atomic<int>> hits(97);
        bool once = true;
        for (int job = 0; job < 3000; ++job) {
            const int n = 1 + job % 97;
            for (int i = 0; i < n; ++i) hits[(size_t)i].store(0);
            pool.run(n, [](void* c, int t, int) { ((std::atomic<int>*)c)[t].fetch_add(1); }, hits.data());
            for (int i = 0; i < n; ++i) once &= hits[(size_t)i].load() == 1;
        }
        ok(once, "SlicePool: 3000 back-to-back jobs of 1–97 tasks, every task run exactly once, run() returns after all");
    }

    // ════ fs/4 + half-band: where tones land, image rejection, the alias ════════════════════════════════════════
    std::printf("== fs/4 + half-band at 64.8 MS/s → complex 32.4 MS/s (%d taps, %d non-zero)\n", rx888dsp::kTaps,
                rx888dsp::RealToComplex().nonZeroTaps());
    {
        const double fs = 64.8e6;
        const int nfft = 65536;
        const size_t nin = (size_t)(nfft + 1024) * 2;
        const double freqs[] = { 0.5e6, 0.75e6, 1.0e6, 1.9e6, 3.6e6, 7.074e6, 10.136e6, 14.074e6, 16.2e6, 21.074e6, 24.915e6,
                                 28.074e6, 29.6e6, 30.5e6, 31.4e6, 31.65e6, 32.0e6 };
        double worstHf = 999, worstMid = 999;
        for (double f : freqs) {
            const auto x = tone(f, fs, nin, 0.5);
            const Spec s = spectrum(x, fs, nfft);
            const int want = binOf(s, f - fs / 4), image = binOf(s, fs / 4 - f);
            const int got = argmax(s);
            const double sig = peakNear(s, want), img = peakNear(s, image);
            const double rej = sig - img;
            const bool placed = std::abs(got - want) <= 1;
            if (f >= 0.75e6 && f <= 31.65e6 && std::fabs(f - fs / 4) > 1e5) worstHf = std::min(worstHf, rej);
            if (f >= 1.0e6 && f <= 31.4e6 && std::fabs(f - fs / 4) > 1e5) worstMid = std::min(worstMid, rej);
            ok(placed || std::fabs(f - fs / 4) < 1e5 || f < 0.6e6 || f > 31.9e6,
               ("tone at " + f2(f / 1e6, "%.3f") + " MHz lands at " + f2(binToOut(s, got) / 1e6, "%+.3f") + " MHz (want "
                + f2((f - fs / 4) / 1e6, "%+.3f") + ")").c_str(),
               "image " + (std::fabs(f - fs / 4) < 1e5 ? std::string("n/a (centre)") : f2(rej, "%.1f") + " dB down"));
        }
        ok(worstHf >= 70.0, "image rejection ≥ 70 dB over 0.75–31.65 MHz", "worst " + f2(worstHf, "%.1f") + " dB");
        ok(worstMid >= 80.0, "image rejection ≥ 80 dB over 1–31.4 MHz", "worst " + f2(worstMid, "%.1f") + " dB");
        // level: a tone at 0.5 FS → |z| = 0.5 (gain 2 undoes the real→complex halving)
        {
            const auto x = tone(10e6, fs, 40000, 0.5);
            rx888dsp::RealToComplex r; r.setRandomiser(false);
            std::vector<float> o(x.size()); rx888dsp::Stats st;
            const int n = r.process(x.data(), (int)x.size(), o.data(), st);
            double p = 0; int c = 0;
            for (int i = 2000; i < n; ++i) { p += o[2 * i] * o[2 * i] + o[2 * i + 1] * o[2 * i + 1]; c++; }
            const double amp = std::sqrt(p / c);
            ok(std::fabs(amp - 0.5) < 0.005, "a 0.5 FS real tone comes out at |z| = 0.5", f2(amp, "%.4f"));
            ok(st.clips == 0 && std::fabs(st.peakDbfs() + 6.02) < 0.1, "peak −6 dBFS, no clips", f2(st.peakDbfs()));
            // ★ b101 the RMS meter: a 0.5 FS sine is −6.02 − 3.01 = −9.03 dBFS RMS
            ok(std::fabs(st.rmsDbfs() + 9.03) < 0.05, "RMS of a 0.5 FS sine = −9.03 dBFS", f2(st.rmsDbfs()));
        }
        {   // ★ b101 RMS: DC is taken out, noise reads its own σ, and the over-range test is one code from the rail
            std::mt19937 rng(18);
            std::normal_distribution<double> g(0.0, 32768.0 * std::pow(10.0, -18.0 / 20.0));
            const int n = 2000000;
            std::vector<int16_t> x((size_t)n);
            for (auto& v : x) v = (int16_t)std::max(-32768.0, std::min(32767.0, std::round(g(rng) + 1500.0)));   // + a DC offset
            std::vector<float> o((size_t)n); rx888dsp::Stats st;
            rx888dsp::RealToComplex r; r.setRandomiser(false);
            r.process(x.data(), n, o.data(), st);
            ok(std::fabs(st.rmsDbfs() + 18.0) < 0.05, "Gaussian noise at −18 dBFS RMS with a DC offset reads −18.0", f2(st.rmsDbfs()));
            std::vector<int16_t> y = { 32766, 32767, -32767, -32768, 0, 0, 0, 0 };
            std::vector<float> oy(y.size()); rx888dsp::Stats sy;
            rx888dsp::splitConvertScalar(y.data(), 4, oy.data(), oy.data() + 4, 0, false, sy);
            ok(sy.clips == 2, "over-range = 32767 and −32768 only (32766 / −32767 are not)", std::to_string(sy.clips));
        }
        {   // ★ b101 THE METER'S COST: Σx and Σx² ride the convert pass — measured against the same pass before them
            //   (the Stats are still accumulated; the extra work is two multiply-adds a vector). A whole 64.8 MS/s second.
            const rx888dsp::Simd b = rx888dsp::bestSimd();
            const int np = 1 << 20;   // 2 M samples a call, 31 calls ≈ 1 s of ADC
            std::vector<int16_t> in((size_t)np * 2);
            std::mt19937 rng(5); std::uniform_int_distribution<int> u(-6000, 6000);
            for (auto& v : in) v = (int16_t)u(rng);
            std::vector<float> e((size_t)np), o((size_t)np);
            rx888dsp::Stats st;
            const auto t0 = std::chrono::steady_clock::now();
            for (int k = 0; k < 31; ++k) rx888dsp::splitConvert(b, in.data(), np, e.data(), o.data(), k & 1, true, st);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::printf("   convert + split + over-range + peak + RMS, %s: %.1f ms per second of 64.8 MS/s ADC (%.1f %% of a core)\n",
                        rx888dsp::simdName(b), ms, ms / 10.0);
            // ★ a loose bound: an emulated CPU (an amd64 container on an ARM Mac) runs this ~30× slower than a real one
            ok(ms < 1000.0, "the convert pass with the RMS meter keeps up with real time", f2(ms, "%.1f") + " ms / s");
        }
        // the alias: 35–40 MHz at 64.8 MS/s folds, mirrored, to fs − f
        std::printf("   -- the alias (above Nyquist, through a 0–40 MHz aerial filter)\n");
        for (double f : { 35.1e6, 36.0e6, 36.8e6, 39.85e6 }) {
            const auto x = tone(f, fs, nin, 0.5);
            const Spec s = spectrum(x, fs, nfft);
            const double fold = fs - f;
            const int got = argmax(s), want = binOf(s, fold - fs / 4);
            ok(std::abs(got - want) <= 1, ("a " + f2(f / 1e6, "%.2f") + " MHz carrier shows at " + f2((binToOut(s, got) + fs / 4) / 1e6, "%.3f")
               + " MHz (fs − f = " + f2(fold / 1e6, "%.3f") + ")").c_str());
        }
        {   // mirrored: 36.000 → 28.800, 36.010 → 28.790 (moves the wrong way — inverted SSB on 10 m)
            const Spec a = spectrum(tone(36.000e6, fs, nin, 0.5), fs, nfft), b = spectrum(tone(36.010e6, fs, nin, 0.5), fs, nfft);
            const double fa = binToOut(a, argmax(a)) + fs / 4, fb = binToOut(b, argmax(b)) + fs / 4;
            ok(fb < fa && std::fabs((fa - fb) - 10e3) < 2 * a.binHz, "a carrier going UP 10 kHz above 32.4 MHz appears to go DOWN 10 kHz",
               f2(fa / 1e6, "%.4f") + " → " + f2(fb / 1e6, "%.4f") + " MHz");
        }
        {   // at 129.6 MS/s the same 36 MHz carrier is in band and lands where it is
            const double fw = 129.6e6;
            const auto x = tone(36.0e6, fw, nin, 0.5);
            const Spec s = spectrum(x, fw, nfft);
            ok(std::abs(argmax(s) - binOf(s, 36.0e6 - fw / 4)) <= 1, "at 129.6 MS/s 36 MHz is in band (no fold)",
               f2((binToOut(s, argmax(s)) + fw / 4) / 1e6, "%.3f") + " MHz");
        }
    }

    // ════ Si5351 ═══════════════════════════════════════════════════════════════════════════════════════════════
    std::printf("== Si5351 clock plan (AN619)\n");
    {
        const auto p = rx888::si5351Plan(64.8e6, 0.0);
        ok(p.ok && p.msDiv == 10 && p.pll.a == 24 && p.pll.b == 0 && p.pll.c == 1, "64.8 MS/s: VCO 27 × 24 = 648 MHz ÷ 10 (both integer)",
           std::to_string(p.pll.a) + " " + std::to_string(p.pll.b) + "/" + std::to_string(p.pll.c) + " ÷" + std::to_string(p.msDiv));
        ok(p.pll.p1 == 2560 && p.pll.p2 == 0 && p.pll.p3 == 1, "PLL P1/P2/P3 = 2560/0/1",
           std::to_string(p.pll.p1) + "/" + std::to_string(p.pll.p2) + "/" + std::to_string(p.pll.p3));
        ok(p.ms.p1 == 128 * 10 - 512 && p.ms.p2 == 0 && p.ms.p3 == 1, "MultiSynth0 integer ÷10 (P1 768)");
        ok(std::fabs(p.outHz - 64.8e6) < 1e-3, "exact 64.8 MHz from the nominal crystal", f2(p.outHz, "%.4f"));
        const auto w = rx888::si5351Plan(129.6e6, 0.0);
        ok(w.ok && w.msDiv == 6 && w.pll.a == 28 && w.pll.b == 4 && w.pll.c == 5 && std::fabs(w.outHz - 129.6e6) < 1e-3,
           "129.6 MS/s: 27 × 28.8 = 777.6 MHz ÷ 6 (P1/P2/P3 3174/2/5)", f2(w.outHz, "%.4f") + " " + std::to_string(w.pll.p1) + "/" + std::to_string(w.pll.p2) + "/" + std::to_string(w.pll.p3));
        ok(w.pll.p1 == 3174 && w.pll.p2 == 2 && w.pll.p3 == 5, "129.6's PLL registers");
        bool corr = true; double worst = 0;
        for (double ppm : { -100.0, -12.345, -1.0, 0.5, 3.21, 25.0, 100.0 }) for (double r : { 64.8e6, 129.6e6 }) {
            const auto q = rx888::si5351Plan(r, ppm);
            // what the registers produce from the crystal as it really is
            const double out = rx888::si5351Decode(rx888::kRefHz * (1 + ppm * 1e-6), q.pll, q.ms);
            worst = std::max(worst, std::fabs(out - r));
            corr &= q.ok && std::fabs(out - r) < 0.05 && std::fabs(q.outHz - out) < 1e-3;
        }
        ok(corr, "ppm −100 … +100 corrected to within 0.05 Hz of the rate (from the registers)", "worst " + f2(worst, "%.5f") + " Hz");
        // register image
        std::map<int, int> reg;
        for (auto& rv : p.regs) reg[rv.first] = rv.second;
        std::map<int, int> rw; for (auto& rv : w.regs) rw[rv.first] = rv.second;
        ok(rw[26] == 0 && rw[27] == 5 && rw[28] == ((3174 >> 16) & 3) && rw[29] == ((3174 >> 8) & 0xFF) && rw[30] == (3174 & 0xFF)
           && rw[31] == 0 && rw[32] == 0 && rw[33] == 2, "PLLA registers 26–33 (129.6)");
        ok(reg[42] == 0 && reg[43] == 1 && reg[44] == 0 && reg[45] == (768 >> 8) && reg[46] == (768 & 0xFF) && reg[16] == 0x4F && reg[177] == 0x20,
           "MultiSynth0 42–49, CLK0 control 0x4F, PLLA reset");
        ok(p.regs.front().first == 3 && p.regs.back().first == 3 && p.regs.back().second == 0xFE,
           "outputs off first, CLK0 enabled last");
        const auto q = rx888::si5351Plan(64.8e6, 7.0);
        std::map<int, int> rq; for (auto& rv : q.regs) rq[rv.first] = rv.second;
        ok(rq[22] == 0x00 && reg[22] == 0x40, "FBA_INT only while the PLL is an integer");
        ok(!rx888::si5351Plan(200e6, 0).ok, "a rate the VCO cannot reach with an even divider ≥ 6 is refused");
    }

    // ════ gain ladder + headroom loop ══════════════════════════════════════════════════════════════════════════
    std::printf("== gain ladder\n");
    {
        const auto l = rx888::gainLadder();
        bool asc = true, step = true, codes = true;
        for (size_t i = 1; i < l.size(); ++i) { asc &= l[i].tenthDb > l[i - 1].tenthDb; step &= l[i].tenthDb - l[i - 1].tenthDb <= 13 && l[i].tenthDb - l[i - 1].tenthDb >= 5; }
        for (auto& s : l) codes &= s.attCode >= 0 && s.attCode <= 63 && s.vgaCode >= 1 && s.vgaCode <= 127;
        ok(asc && step && codes, "ascending, steps 0.5 … 1.3 dB (the VGA code nearest each dB), codes in range", std::to_string(l.size()) + " steps");
        ok(l.front().tenthDb >= 0 && l.front().tenthDb <= 5 && l.back().tenthDb >= 335 && l.back().tenthDb <= 345,
           "0 … 34 dB", f2(l.front().tenthDb / 10.0) + " … " + f2(l.back().tenthDb / 10.0));
        bool noise = true;
        for (auto& s : l) if (s.tenthDb >= 170) noise &= s.attCode == 0;
        ok(noise, "from +17 dB up the attenuator stays out (noise figure)");
        ok(l[(size_t)rx888::autoStartStep(l)].tenthDb >= 100 && l[(size_t)rx888::autoStartStep(l)].tenthDb <= 120, "AUTO starts near +11 dB");
        ok(std::fabs(rx888::vgaDb(127) - 34.0) < 0.1 && std::fabs(rx888::vgaDb(1) + 8.08) < 0.1, "AD8370 high mode: −8 … +34 dB");
    }
    std::printf("== VibeAGC (RMS-steered, over-range budget)\n");
    {
        const auto lad = rx888::gainLadder();
        std::vector<int> t; for (auto& g : lad) t.push_back(g.tenthDb);
        const uint64_t W = 6480000;   // one 100 ms window at 64.8 MS/s
        auto gainOf = [&](int st) { return t[(size_t)st] / 10.0; };
        // a band whose RMS follows the gain: rms = base + gain (the test's "aerial")
        auto win = [&](double base, int st, uint64_t clips = 0) {
            rx888::AgcWindow w; w.samples = W; w.clips = clips; w.rmsDbfs = base + gainOf(st); w.peakDbfs = w.rmsDbfs + 14; return w;
        };
        rx888::Agc a; a.reset(rx888::autoStartStep(lad), t);
        ok(a.target() == -18, "the default target is −18 dBFS RMS", std::to_string(a.target()));
        double tm = 0; int s = a.step();
        // base −40: target −18 wants +22 dB of gain
        for (int i = 0; i < 25; ++i) s = a.update(tm += 0.1, win(-40, s));
        ok(std::fabs(gainOf(s) - 22.0) <= 0.6, "RMS low → climbs to the target in one jump (within the first seconds)", f2(gainOf(s)) + " dB");
        const unsigned mv = a.moves();
        for (int i = 0; i < 300; ++i) s = a.update(tm += 0.1, win(-40 + 4.0 * std::sin(i * 0.05), s));   // ±4 dB of band drift
        ok(a.moves() == mv, "the hold band: ±4 dB of drift moves nothing", std::to_string(a.moves() - mv) + " moves");
        for (int i = 0; i < 25; ++i) s = a.update(tm += 0.1, win(-34, s));   // the band comes up 6 dB
        ok(std::fabs(gainOf(s) - 16.0) <= 0.6, "RMS 6 dB over the target → back to it in one jump", f2(gainOf(s)) + " dB");
        // at most once a second
        { rx888::Agc b; b.reset(10, t); double tb = 0; int sb = 10, moves = 0, last = sb;
          for (int i = 0; i < 50; ++i) { const double base = (i % 2) ? -60 : -10; sb = b.update(tb += 0.1, win(base, sb)); if (sb != last) { ++moves; last = sb; } }
          ok(moves <= 5, "never more than one RMS move a second", std::to_string(moves) + " moves in 5 s"); }

        // the budget
        rx888::Agc c; c.reset(20, t); double tc = 0; int sc = 20;
        for (int i = 0; i < 12; ++i) sc = c.update(tc += 0.1, win(-38, sc));   // settle: −38 + 20 = −18
        const int st0 = sc;
        sc = c.update(tc += 0.1, win(-38, sc, 40));                            // one isolated clipping window
        for (int i = 0; i < 200; ++i) sc = c.update(tc += 0.1, win(-38, sc));
        ok(sc == st0 && c.budgetCuts() == 0, "an isolated clipping window (40 samples) → no cut", f2(gainOf(sc)) + " dB");
        for (int k = 0; k < 2; ++k) { sc = c.update(tc += 2.0, win(-38, sc, 30)); }   // two in 10 s: still within budget
        ok(sc == st0, "two clipping windows in 10 s → no cut (within budget)", f2(gainOf(sc)) + " dB");
        sc = c.update(tc += 2.0, win(-38, sc, 30));                               // the third
        ok(std::fabs((gainOf(st0) - gainOf(sc)) - 1.0) <= 0.6 && c.budgetCuts() == 0 && c.slowCuts() == 1,
           "b102: three in 10 s → down 1 dB (slow), not the old 2 dB + payback", f2(gainOf(st0)) + " → " + f2(gainOf(sc)) + " dB");
        const int stSlow = sc;
        ok(c.overBudgetWithin(tc, 0.5), "…and the overload gate still sees the budget broken");
        for (int i = 0; i < 100; ++i) sc = c.update(tc += 0.1, win(-38, sc));
        ok(!c.overBudgetWithin(tc, 0.5) && sc == stSlow, "the gate's evidence clears; the cut is kept (nothing paid back)");
        // a night of over-ranges: a breach every 3 s for 2 min walks it down 1 dB / 10 s, never faster
        { rx888::Agc n; n.reset(24, t); double tn = 0; int sn = 24;
          for (int i = 0; i < 12; ++i) sn = n.update(tn += 0.1, win(-40, sn));
          const int s0 = sn; int moves = 0, last = sn; double lastT = -1e9, minGap = 1e9;
          for (int i = 0; i < 1200; ++i) { sn = n.update(tn += 0.1, win(-40, sn, (i % 10 == 0) ? 30 : 0));
            if (sn != last) { ++moves; minGap = std::min(minGap, tn - lastT); lastT = tn; last = sn; } }
          ok(gainOf(s0) - gainOf(sn) >= 8.0 && gainOf(s0) - gainOf(sn) <= 13.0 && minGap >= 9.9,
             "sustained over-ranges walk it down ~1 dB / 10 s", f2(gainOf(s0)) + " → " + f2(gainOf(sn)) + " dB, " + std::to_string(moves) + " moves, gap " + f2(minGap) + " s");
          const int sLow = sn;
          for (int i = 0; i < 550; ++i) sn = n.update(tn += 0.1, win(-40, sn));
          ok(sn == sLow, "…and holds it down for 60 s after the last breach", f2(gainOf(sn)) + " dB"); }
        // b102 calm: after a protect cut, climbs are ≤ 3 dB, ≥ 10 s apart
        { rx888::Agc k; k.reset(20, t); double tk = 0; int sk = 20;
          for (int i = 0; i < 12; ++i) sk = k.update(tk += 0.1, win(-38, sk));
          const int s0 = sk;
          sk = k.update(tk += 0.1, win(-38, sk, 10000));   // protect: −6 dB
          const int sCut = sk;
          for (int i = 0; i < 280; ++i) sk = k.update(tk += 0.1, win(-38, sk));
          ok(sk == sCut, "no climbing for 30 s after a protect cut", f2(gainOf(sk)) + " dB");
          int moves = 0, last = sk; double maxStep = 0, lastMoveT = -1e9, minGap = 1e9;
          for (int i = 0; i < 600; ++i) { sk = k.update(tk += 0.1, win(-38, sk));
            if (sk != last) { ++moves; maxStep = std::max(maxStep, gainOf(sk) - gainOf(last)); minGap = std::min(minGap, tk - lastMoveT); lastMoveT = tk; last = sk; } }
          ok(maxStep <= 3.1 && (moves < 2 || minGap >= 9.9), "climbs back in steps of ≤ 3 dB, ≥ 10 s apart",
             std::to_string(moves) + " moves, max " + f2(maxStep) + " dB, gap " + f2(minGap) + " s");
          ok(std::fabs(gainOf(sk) - gainOf(s0)) <= 5.6, "…to inside the hold band of the target", f2(gainOf(sk)) + " dB"); }
        // the fraction: 2 windows with 4000 over-range samples each (8000 > 1e-5 of 10 s = 6480)
        { rx888::Agc d; d.reset(20, t); double td = 0; int sd = 20;
          for (int i = 0; i < 120; ++i) sd = d.update(td += 0.1, win(-38, sd));
          const int s1 = sd;
          sd = d.update(td += 0.1, win(-38, sd, 4000));
          ok(sd == s1, "one window of 4000 over-ranges (6e-4 of it, under the protect line) → no cut");
          sd = d.update(td += 1.0, win(-38, sd, 4000));
          ok(sd < s1 && gainOf(s1) - gainOf(sd) <= 1.6 && d.budgetBreaches() == 1, "a second in 10 s takes the 10 s fraction over 1e-5 → down 1 dB", f2(gainOf(s1)) + " → " + f2(gainOf(sd))); }
        // the ADC's protection
        { rx888::Agc e; e.reset(20, t); double te = 0; int se = 20;
          for (int i = 0; i < 12; ++i) se = e.update(te += 0.1, win(-38, se));
          const int s1 = se;
          se = e.update(te += 0.1, win(-38, se, 10000));   // 1.5e-3 of one window
          ok(std::fabs((gainOf(s1) - gainOf(se)) - 6.0) <= 0.6 && e.protectCuts() == 1, "heavy (> 1e-3 of one window) → down 6 dB at once",
             f2(gainOf(s1)) + " → " + f2(gainOf(se)) + " dB"); }
        { rx888::Agc f; f.reset(0, t); double tf = 0; int sf = 0;
          sf = f.update(tf += 0.1, win(10, sf, 100000));
          ok(sf == 0 && f.atLeastGain(), "never below the bottom of the ladder"); }
        // the owner's target
        { rx888::Agc g; g.reset(10, t); g.setTarget(-30); ok(g.target() == -25, "target clamped to −25 … −14", std::to_string(g.target()));
          g.setTarget(-16); double tg = 0; int sg = 10;
          for (int i = 0; i < 25; ++i) sg = g.update(tg += 0.1, win(-40, sg));
          ok(std::fabs(gainOf(sg) - 24.0) <= 0.6, "target −16 → 2 dB hotter than −18", f2(gainOf(sg)) + " dB"); }
        // the figures
        { rx888::Agc h; h.reset(20, t); double th = 0; int sh = 20;
          for (int i = 0; i < 50; ++i) sh = h.update(th += 0.1, win(-38, sh, i == 45 ? 25 : 0));
          ok(std::fabs(h.overRangePerSec(th) - 25) < 0.5 && h.clipWindowsPerMin(th) == 1 && std::fabs(h.stableFor(th) - 0.4) < 0.05,
             "over-ranges a second, clipping windows a minute, stable for", f2(h.overRangePerSec(th)) + " /s, " + std::to_string(h.clipWindowsPerMin(th))
             + " /min, " + f2(h.stableFor(th)) + " s");
          ok(std::fabs(h.rmsDbfs() + 18.0) < 0.6, "the last second's RMS", f2(h.rmsDbfs())); }
        // manual: measured, never moved
        { rx888::Agc m; m.reset(12, t); double tm2 = 0;
          for (int i = 0; i < 30; ++i) m.observe(tm2 += 0.1, win(-40, 12, i % 2 ? 500 : 0));
          ok(m.step() == 12 && m.clipWindowsPerMin(tm2) == 15, "manual gain: the figures are kept, the gain never moves"); }
    }
    std::printf("== front-end history (the over-range chart)\n");
    {
        rx888::FrontEndHistory h;
        rx888::AgcWindow w; w.samples = 6480000; w.rmsDbfs = -18; w.peakDbfs = -6;
        const double t0 = 1796245200.0;   // 2026-12-02 21:00 UTC, on a minute and an hour
        for (int i = 0; i < 26 * 36000; i += 1) {   // 26 h of 100 ms windows
            w.clips = (i % 600 == 0) ? 60 : 0;          // one clipping window a minute, 60 samples
            h.add(t0 + i * 0.1, 20.0, w);
        }
        int nm = 0, nh = 0; for (auto& r : h.mins) nm += r.used; for (auto& r : h.hours) nh += r.used;
        ok(nm == 60 && nh == 24, "fixed rings: 60 minutes, 24 hours kept", std::to_string(nm) + " / " + std::to_string(nh));
        const auto& last = h.mins[(h.minHead + 59) % 60];
        ok(std::fabs(last.ovrPerSec - 1.0) < 1e-6 && last.clipWins == 1 && std::fabs(last.rmsDbfs + 18) < 0.01 && std::fabs(last.gainDb - 20) < 0.01,
           "a minute: 1 over-range a second, 1 clipping window, RMS and gain", f2(last.ovrPerSec) + "/s");
        const auto& lh = h.hours[(h.hourHead + 23) % 24];
        ok(lh.clipWins == 60 && std::fabs(lh.ovrPerSec - 1.0) < 0.01, "an hour from its minutes", std::to_string(lh.clipWins));
        const std::string j = h.json();
        ok(j.size() < 6000 && j.rfind("{\"min\":[[", 0) == 0 && j.find("],\"hour\":[[") != std::string::npos, "the JSON (small, fixed)",
           std::to_string(j.size()) + " bytes");
    }

    std::printf("== rates + hwinfo\n");
    {
        const auto o = rx888::outputFor(64.8e6);
        ok(o.rate == 32.4e6 && o.centreHz == 16.2e6 && o.highHz == 32.4e6, "64.8 MS/s → complex 32.4 MS/s centred on 16.2 MHz");
        ok(rx888::adcRateFromConfig(129.6e6) == 129.6e6 && rx888::adcRateFromConfig(64.8e6 / 2) == 64.8e6
           && rx888::adcRateFromConfig(2.4e6) == 64.8e6, "only an explicit 129.6 chooses the wide rate");
        ok(rx888::xfersInFlight(64.8e6, true) * rx888::kXferBytes <= 16 * 1024 * 1024 && rx888::xfersInFlight(129.6e6, true) * rx888::kXferBytes < 16 * 1024 * 1024,
           "USB in flight within usbfs_memory_mb 16 (Linux / Android)",
           std::to_string(rx888::xfersInFlight(64.8e6, true) * rx888::kXferBytes >> 20) + " / " + std::to_string(rx888::xfersInFlight(129.6e6, true) * rx888::kXferBytes >> 20) + " MB");
        ok(rx888::xfersInFlight(64.8e6, true) == 16 && rx888::xfersInFlight(129.6e6, true) == 24,
           "the Linux transfer shape is unchanged by the Mac's (16 / 24)");
        {   // ★★ b101 the Mac: no usbfs cap → a deeper queue, ~100 ms or more of USB at either rate
            const int m64 = rx888::xfersInFlight(64.8e6, false), m129 = rx888::xfersInFlight(129.6e6, false);
            const double ms64 = m64 * (double)rx888::kXferBytes / 2.0 / 64.8e6 * 1e3, ms129 = m129 * (double)rx888::kXferBytes / 2.0 / 129.6e6 * 1e3;
            ok(m64 == 32 && m129 == 48 && ms64 >= 95 && ms129 >= 95 && m129 * rx888::kXferBytes <= 32 * 1024 * 1024,
               "the Mac keeps ≥ ~100 ms of USB requests queued (32 / 48 × 512 KB)", f2(ms64, "%.0f") + " / " + f2(ms129, "%.0f") + " ms");
#if defined(__APPLE__)
            ok(!rx888::kHostUsbfsCap && rx888::xfersInFlight(64.8e6) == 32, "this host (macOS) takes the Mac shape by default");
#else
            ok(rx888::kHostUsbfsCap && rx888::xfersInFlight(64.8e6) == 16, "this host (Linux) takes the usbfs shape by default");
#endif
        }
        ok((rx888::gpioWord(true, false, false) & rx888::kGpioRandom) && !(rx888::gpioWord(true, true, true) & rx888::kGpioVhfEn)
           && (rx888::gpioWord(false, true, true) & (rx888::kGpioDither | rx888::kGpioBiasHf)) == (rx888::kGpioDither | rx888::kGpioBiasHf),
           "GPIO word: randomiser, dither, HF bias-tee; VHF_EN never");
        rx888::CapsView c; c.fwMajor = 2; c.fwMinor = 3; c.fwSource = "pinned";
        const std::string j = rx888::capsJson(c);
        ok(j.find("\"adcRates\":[64800000,129600000]") != std::string::npos && j.find("\"fw\":\"2.3\"") != std::string::npos
           && j.find("\"randomiser\":true") != std::string::npos && j.find("\"wideRateNote\":") != std::string::npos, "the hwinfo object", j.substr(0, 120));
        ok(j.find("\"agcTarget\":-18") != std::string::npos && j.find("\"agcTargetMin\":-25") != std::string::npos
           && j.find("\"rmsDbfs\":") != std::string::npos && j.find("\"ovrPerSec\":") != std::string::npos
           && j.find("\"clipWinPerMin\":") != std::string::npos && j.find("\"stableS\":") != std::string::npos,
           "the hwinfo object carries the loop's target, RMS and over-range figures");
        ok(std::string(rx888::kFwSha256).size() == 64 && rx888::kFwBytes == 128744, "firmware pin: sha256 + size");
    }

    /* ★★ b101 THE CONVERTER'S SLACK, AGAINST A STALLED CONSUMER (2026-12-04: four "driver-counted" holes on the live
     *  RX888 in a morning — 4 and 8 ms each). The driver's own queue policy (XferQueue: free list first, else drop the
     *  OLDEST ready buffer) is driven by a USB clock that completes one transfer every kXferBytes/2 ADC samples, and a
     *  converter that takes 40 % of real time per buffer but stops dead for `stallS` once. Drops are counted exactly as
     *  the reaper counts them. The old 8 spare buffers are run too, to show the case the live server hit. */
    std::printf("== converter slack vs a stalled consumer\n");
    {
        auto run = [](double adcHz, int spare, double stallS) {
            const int inflight = rx888::xfersInFlight(adcHz, true), total = inflight + spare;
            rx888::XferQueue q; q.reset(total, inflight);
            const double xferS = (double)rx888::kXferBytes / 2.0 / adcHz, convS = 0.4 * xferS;
            const double stallAt = 0.5, stallEnd = stallAt + stallS;
            std::vector<int> inUsb; for (int i = 0; i < inflight; ++i) inUsb.push_back(i);   // FIFO, as the FX3 fills them
            size_t usbHead = 0;
            int drops = 0, converted = 0, maxReady = 0;
            double convFreeAt = 0;   // the converter is busy until then
            for (int k = 1; k * xferS < 2.0; ++k) {
                const double t = k * xferS;
                // the converter catches up to t: one buffer per convS, none inside the stall
                for (;;) {
                    double start = std::max(convFreeAt, 0.0);
                    if (start < stallEnd && start + convS > stallAt) start = std::max(start, stallEnd);
                    if (start > t || q.ready.empty()) break;
                    const int idx = q.take(); convFreeAt = start + convS; q.pushFree(idx); ++converted;
                }
                // one transfer completes and is replaced at once (never waiting for the DSP)
                const int done = inUsb[usbHead++];
                q.ready.push_back(done);
                int dropped = -1; const int next = q.nextForUsb(dropped);
                if (dropped >= 0) ++drops;
                inUsb.push_back(next);
                maxReady = std::max(maxReady, (int)q.ready.size());
                if (convFreeAt < t) convFreeAt = t;   // idle converter: it starts the next one when it arrives
            }
            struct R { int drops, converted, maxReady; }; return R{drops, converted, maxReady};
        };
        const int s64 = rx888::xfersSpare(64.8e6), s129 = rx888::xfersSpare(129.6e6);
        ok(s64 == 32 && s129 == 64, "slack ~130 ms at both ADC rates",
           std::to_string(s64) + " × 4.05 ms / " + std::to_string(s129) + " × 2.02 ms");
        const double mb64 = (rx888::xfersInFlight(64.8e6, true) + s64) * (double)rx888::kXferBytes / 1048576.0;
        const double mb129 = (rx888::xfersInFlight(129.6e6, true) + s129) * (double)rx888::kXferBytes / 1048576.0;
        ok(mb64 <= 24.0 && mb129 <= 44.0, "transfer buffers in all (reserved; spare pages resident only once used)",
           f2(mb64, "%.0f") + " MB / " + f2(mb129, "%.0f") + " MB");
        for (double adc : {64.8e6, 129.6e6}) {
            for (double st : {0.05, 0.10}) {
                const auto r = run(adc, rx888::xfersSpare(adc), st);
                ok(r.drops == 0, (std::string(adc > 100e6 ? "129.6" : "64.8") + " MS/s: a " + f2(st * 1e3, "%.0f")
                                  + " ms stall drops nothing").c_str(),
                   "drops " + std::to_string(r.drops) + ", deepest queue " + std::to_string(r.maxReady));
            }
        }
        const auto old = run(64.8e6, 8, 0.05);
        ok(old.drops > 0, "…where the old 8 spare buffers dropped (the live server's holes)", "drops " + std::to_string(old.drops));
        const auto calm = run(64.8e6, s64, 0.0);
        ok(calm.drops == 0 && calm.maxReady <= 1, "a converter that keeps up leaves the queue empty — no added latency",
           "deepest queue " + std::to_string(calm.maxReady));
        const auto deep = run(64.8e6, s64, 0.30);
        ok(deep.drops > 0, "a stall past the slack still drops (oldest first) rather than blocking USB",
           "drops " + std::to_string(deep.drops));
    }

    /* ★★★ b101 THE USB LINK CHECK (vibe_rx888_caps.h linkVerdict / ratePlan, vibe_usb_link.h): libusb's speed → the
     *  rates offered, the rate run, the owner's words — and the step-down judge (Stuart 12-05: "RX888 offer limited rates
     *  same for the B210 and other USB 3 WideBand SDR's"). */
    std::printf("== USB link → rates → words\n");
    {
        for (int sp : {4, 5, 6}) {
            const auto v = rx888::linkVerdict(sp);
            ok(v.ok && v.checked && !v.limited && v.message.empty() && v.maxAdcHz == rx888::kRateWide,
               ("SuperSpeed (" + std::string(rx888::linkSpeedName(sp)) + "): open, both full ADC rates").c_str());
        }
        const auto u2 = rx888::linkVerdict(3);
        ok(u2.ok && u2.limited && u2.maxAdcHz == rx888::kRateUsb2, "USB 2: opened at the reduced rates (16.2 MS/s top), not refused");
        ok(u2.message.find("USB 2") != std::string::npos && u2.message.find("16.2 MS/s") != std::string::npos
           && u2.message.find("0-8.1 MHz") != std::string::npos && u2.message.find("fold back") != std::string::npos
           && u2.message.find("8 MHz low-pass") != std::string::npos && u2.message.find("USB 3 port") != std::string::npos
           && u2.message.find('\n') == std::string::npos && u2.message.find('"') == std::string::npos,
           "USB 2: the words name the link, the reduced rate, the span, the alias, the filter and the fix", u2.message);
        bool ascii = true; for (unsigned char ch : u2.message) ascii &= ch < 0x80;
        ok(ascii, "the sentence is plain ASCII (status file + hwinfo JSON)");
        for (int sp : {1, 2}) {
            const auto v = rx888::linkVerdict(sp);
            ok(!v.ok && v.maxAdcHz == 0 && v.message.find("USB 3 port") != std::string::npos,
               ("USB 1.1 (" + std::string(rx888::linkSpeedName(sp)) + "): refused — nothing fits ~1 MB/s").c_str());
        }
        const auto unk = rx888::linkVerdict(0);
        ok(unk.ok && !unk.checked && !unk.limited && unk.message.empty(), "speed not reported: opened at the full rates, unverified");

        // the plan: what each link offers, what runs for each saved rate
        auto has = [](const std::vector<double>& v, double x) { for (double r : v) if (std::fabs(r - x) < 1) return true; return false; };
        const auto p3 = rx888::ratePlan(4, 32.4e6), p3w = rx888::ratePlan(4, 64.8e6), p3r = rx888::ratePlan(4, 8.1e6);
        /* ★★ b101 rate-step (Stuart 12-05: "yes offer all rates for the rx888"): USB 3 offers all four, the normal pair
         *  first (default 64.8 unchanged), then 16.2 / 8.1 as CPU savers — a reduced rate chosen there runs, with the
         *  link-neutral alias words */
        ok(p3.adcHz == 64.8e6 && p3w.adcHz == 129.6e6 && p3r.adcHz == 16.2e6 && !p3.limited && p3.note.empty()
           && p3.adcRates.size() == 4 && p3.adcRates[0] == 64.8e6 && p3.adcRates[1] == 129.6e6 && p3.adcRates[2] == 16.2e6 && p3.adcRates[3] == 8.1e6,
           "USB 3: all four offered (64.8 default, 129.6, then the CPU savers 16.2 / 8.1); the saved rate runs; no note at a full rate");
        for (int sp : {0, 4, 5, 6}) {
            const auto lp = rx888::linkPlan(sp);
            ok(lp.ok && !lp.limited && lp.rates.size() == 4 && lp.rates.front() == rx888::kRateDefault,
               ("linkPlan(" + std::string(rx888::linkSpeedName(sp)) + "): all four, default first, not limited").c_str());
        }
        ok(rx888::linkPlan(3).rates.size() == 2 && rx888::linkPlan(3).limited, "linkPlan(USB 2): only the two that fit, limited");
        ok(!p3r.limited && p3r.note.find("chosen to save CPU") != std::string::npos && p3r.note.find("0-8.1 MHz") != std::string::npos
           && p3r.note.find("8 MHz low-pass") != std::string::npos && p3r.note.find("fold back") != std::string::npos
           && p3r.note.find("USB 2") == std::string::npos && p3r.note.find("connected at") == std::string::npos,
           "USB 3 + 16.2 chosen: the link-neutral words (span, alias, 8 MHz filter, CPU) — no USB 2", p3r.note);
        {
            const auto p38 = rx888::ratePlan(4, 4.05e6), pu = rx888::ratePlan(0, 8.1e6);
            ok(p38.adcHz == 8.1e6 && p38.note.find("4 MHz low-pass") != std::string::npos && p38.note.find("0-4.05 MHz") != std::string::npos,
               "USB 3 + 8.1 chosen: a 4 MHz low-pass, 0-4.05 MHz");
            ok(pu.adcHz == 16.2e6 && !pu.checked && pu.note.find("chosen to save CPU") != std::string::npos, "unknown speed + 16.2: runs, said link-neutrally");
            bool a2 = true; for (unsigned char ch : p38.note) a2 &= ch < 0x80;
            ok(a2 && rx888::reducedRateNote(64.8e6).empty() && rx888::reducedRateNote(129.6e6).empty(), "the words are ASCII; none at a full rate");
        }
        const auto p2 = rx888::ratePlan(3, 32.4e6), p2w = rx888::ratePlan(3, 64.8e6), p2l = rx888::ratePlan(3, 4.05e6), p2n = rx888::ratePlan(3, 0);
        ok(p2.adcHz == 16.2e6 && p2w.adcHz == 16.2e6 && p2l.adcHz == 8.1e6 && p2n.adcHz == 16.2e6 && p2.limited
           && p2.adcRates.size() == 2 && has(p2.adcRates, 8.1e6) && !has(p2.adcRates, 64.8e6) && !p2.note.empty(),
           "USB 2: 64.8 / 129.6 saved → 16.2 MS/s; 8.1 saved → 8.1; nothing saved → 16.2; the note is set");
        ok(rx888::ratePlan(2, 32.4e6).ok == false && rx888::ratePlan(2, 32.4e6).adcHz == 0, "USB 1.1: no plan (refused)");
        for (double adc : {16.2e6, 8.1e6}) {
            ok(usblink::fits(adc, rx888::kBytesPerSample, 3) && !usblink::fits(64.8e6, rx888::kBytesPerSample, 3),
               (usblink::msps(adc) + " MS/s fits USB 2's 35 MB/s; 64.8 does not").c_str(),
               f2(adc * 2 / 1e6, "%.1f") + " MB/s");
            const auto o = rx888::outputFor(adc);
            ok(o.rate == adc / 2 && o.centreHz == adc / 4 && o.highHz == adc / 2 && rx888::adcForOutput(o.rate) == adc
               && rx888::adcRateFromConfig(o.rate) == adc && rx888::isAdcRate(adc),
               (usblink::msps(adc) + " MS/s → complex " + usblink::msps(adc / 2) + " on " + usblink::msps(adc / 4) + " MHz, and back").c_str());
            const auto pl = rx888::si5351Plan(adc, 0);
            ok(pl.ok && pl.pll.b == 0 && std::fabs(pl.vcoHz - 648e6) < 1 && std::fabs(pl.outHz - adc) < 0.01 && pl.msDiv % 2 == 0,
               (usblink::msps(adc) + " MS/s: Si5351 648 MHz ÷ " + std::to_string(pl.msDiv) + " (integer PLL, even integer MultiSynth)").c_str());
            const auto pp = rx888::si5351Plan(adc, 37.5);
            ok(pp.ok && std::fabs(rx888::si5351Decode(pp.refHz, pp.pll, pp.ms) - adc) < 0.05, (usblink::msps(adc) + " MS/s with +37.5 ppm: exact").c_str());
            const int inf = rx888::xfersInFlight(adc, true), sp = rx888::xfersSpare(adc);
            const double ms = inf * (double)rx888::kXferBytes / 2.0 / adc * 1e3;
            ok(inf * rx888::kXferBytes <= 16 * 1024 * 1024 && sp >= 8 && ms >= 250 && rx888::kXferBytes % 512 == 0,
               (usblink::msps(adc) + " MS/s: transfers within usbfs, whole USB 2 packets, ≥ 250 ms queued").c_str(), f2(ms, "%.0f") + " ms");
        }
        ok(rx888::usbRateNote(3, 8.1e6).find("4 MHz low-pass") != std::string::npos && rx888::usbRateNote(3, 8.1e6).find("0-4.05 MHz") != std::string::npos,
           "8.1 MS/s: a 4 MHz low-pass and 0-4.05 MHz");

        // the remembered step-down
        const std::string capF = "/tmp/vibe-test-rx888-cap-" + std::to_string((long long)std::chrono::steady_clock::now().time_since_epoch().count());
        usblink::Cap cap; cap.capHz = 8.1e6; cap.fromHz = 16.2e6; cap.speed = 3; cap.savedRate = 32.4e6;
        ok(usblink::writeCap(capF, cap), "the step-down is written beside the config");
        const auto rc = usblink::readCap(capF, 3, 32.4e6);
        const auto ps = rx888::ratePlan(3, 32.4e6, rc);
        ok(rc.capHz == 8.1e6 && ps.adcHz == 8.1e6 && ps.stepped && ps.adcRates.size() == 1
           && ps.note.find("stepped it down to 8.1 MS/s") != std::string::npos,
           "same link, same saved rate: it runs at the step-down, and says so", ps.note.substr(ps.note.size() > 90 ? ps.note.size() - 90 : 0));
        ok(usblink::readCap(capF, 3, 64.8e6).capHz == 0 && std::fopen(capF.c_str(), "r") == nullptr,
           "another saved rate: the step-down is forgotten (file removed)");
        usblink::writeCap(capF, cap);
        ok(usblink::readCap(capF, 4, 32.4e6).capHz == 0 && rx888::ratePlan(4, 32.4e6, usblink::readCap(capF, 4, 32.4e6)).adcHz == 64.8e6,
           "moved to USB 3: forgotten, full rate again");
        std::remove(capF.c_str());
        ok(usblink::stepDown(rx888::reducedAdcRates(), 16.2e6) == 8.1e6 && usblink::stepDown(rx888::reducedAdcRates(), 8.1e6) == 0,
           "the step-down ladder: 16.2 → 8.1 → nothing lower");
        ok(usblink::linkBound(16.2e6, 2, 3) && !usblink::linkBound(8.1e6, 2, 3) && !usblink::linkBound(64.8e6, 2, 4),
           "link-bound: 16.2 on USB 2 yes; 8.1 on USB 2 no (a drop there is the host's); USB 3 never");

        // the judge
        {
            usblink::DropJudge j; const double fs = 16.2e6;
            uint64_t smp = 0; bool fired = false;
            for (int t = 0; t < 120 && !fired; ++t) { smp += (uint64_t)fs; fired = j.feed(t, 0, smp, fs); }
            ok(!fired, "a clean stream: the judge never fires (2 min)");
            j.reset(); smp = 0; fired = false; uint64_t drops = 0; int at = -1;
            for (int t = 0; t < 120 && !fired; ++t) { smp += (uint64_t)fs; if (t == 5 || t == 6 || t == 7) drops++; fired = j.feed(t, drops, smp, fs); }
            ok(!fired, "drops while it settles (the first 20 s) are not judged");
            j.reset(); smp = 0; fired = false; drops = 0;
            for (int t = 0; t < 120 && !fired; ++t) { smp += (uint64_t)fs; if (t == 30 || t == 50 || t == 70) drops++; fired = j.feed(t, drops, smp, fs); if (fired) at = t; }
            ok(fired && at == 70 && j.why.find("3 buffers") != std::string::npos, "3 drops inside a minute: fires", j.why);
            j.reset(); smp = 0; fired = false; drops = 0;
            for (int t = 0; t < 200 && !fired; ++t) { smp += (uint64_t)fs; if (t % 40 == 30) drops++; fired = j.feed(t, drops, smp, fs); }
            ok(!fired, "a drop every 40 s (2 a minute): under the bar, not fired");
            j.reset(); smp = 0; fired = false;
            for (int t = 0; t < 120 && !fired; ++t) { smp += (uint64_t)(fs * (t > 25 ? 0.95 : 1.0)); fired = j.feed(t, 0, smp, fs); }
            ok(fired && j.why.find("% of the samples") != std::string::npos, "95 % of the samples arriving (FIFO overflow, no error): fires", j.why);
            j.reset(); smp = 0; fired = false;
            for (int t = 0; t < 120 && !fired; ++t) { smp += (uint64_t)(fs * 0.99); fired = j.feed(t, 0, smp, fs); }
            ok(!fired, "99 % (host clock jitter, transfer granularity): not fired");
            j.reset(); smp = 0; fired = false; drops = 0;
            for (int t = 0; t < 120 && !fired; ++t) {
                if (t == 40) { smp = 0; drops = 0; }   // a reopen: the counters start again
                smp += (uint64_t)fs; if (t == 35 || t == 45 || t == 50) drops++;
                fired = j.feed(t, drops, smp, fs);
            }
            ok(!fired, "a reopen (counters back to zero) starts the judge again");
        }
        /* ★★★ b101 rate-step: THE OWNER's CHOICE WHEN THE JUDGE FIRES (vibe_usb_link.h onDrops; Stuart 12-05 "Make it a
         *  setting …" / "an owner toggle" / "warn … or automatically drop sample rate"). Pure: every branch. */
        std::printf("== the judge fired: warn or step down (the owner's setting)\n");
        {
            const auto all3 = rx888::linkPlan(4).rates, all2 = rx888::linkPlan(3).rates;
            using A = usblink::DropAction;
            auto d = usblink::onDrops(false, all3, 64.8e6);
            ok(d.action == A::kAdvise && d.toHz == 16.2e6, "OFF (the default), USB 3 at 64.8: warn, never restart (a lower rate exists: 16.2)");
            d = usblink::onDrops(true, all3, 64.8e6);
            ok(d.action == A::kStep && d.toHz == 16.2e6, "ON, USB 3 at 64.8: step down to 16.2 — no link-bound requirement once opted in");
            d = usblink::onDrops(true, all3, 129.6e6);
            ok(d.action == A::kStep && d.toHz == 64.8e6, "ON, USB 3 at 129.6: step down to 64.8");
            d = usblink::onDrops(true, all2, 16.2e6);
            ok(d.action == A::kStep && d.toHz == 8.1e6, "ON, USB 2 at 16.2: step down to 8.1");
            d = usblink::onDrops(false, all2, 16.2e6);
            ok(d.action == A::kAdvise && d.toHz == 8.1e6, "OFF, USB 2 at 16.2: warn (8.1 would cure it)");
            for (bool on : {false, true}) {
                d = usblink::onDrops(on, all3, 8.1e6);
                ok(d.action == A::kNothingLower && d.toHz == 0, (std::string(on ? "ON" : "OFF") + ", at the lowest (8.1): nothing lower — said, no restart").c_str());
            }
            ok(usblink::onDrops(true, {}, 64.8e6).action == A::kNothingLower, "no rates known: nothing to step to");
            const std::string w = usblink::adviseNote(64.8e6, 16.2e6, "only 95.0 % of the samples arrived over 10 s");
            bool a3 = true; for (unsigned char ch : w) a3 &= ch < 0x80;
            ok(w.find("losing samples at 64.8 MS/s") != std::string::npos && w.find("16.2 MS/s") != std::string::npos
               && w.find("choose one above") != std::string::npos && w.find("drop to a lower rate automatically") != std::string::npos
               && w.find("95.0 %") != std::string::npos && a3 && w.find('"') == std::string::npos,
               "the warning's words: the rate, why, the cure, the box to tick (ASCII, no quotes)", w);
            const std::string s3 = rx888::stillDroppingNote(8.1e6, "x", 4), s2 = rx888::stillDroppingNote(8.1e6, "x", 3);
            ok(s3.find("USB 2") == std::string::npos && s3.find("no lower rate") != std::string::npos && s2.find("USB 3 port cures it") != std::string::npos,
               "nothing lower: USB 3's words never blame USB 2; USB 2's name the fix");
        }
        /* ★★ b101 THE HEALTH PILL's USB SLOT LIGHTS FOR AN UNDER-DELIVERY (Stuart 12-05: "a breathing USB icon in the health
         *  card"): every short second after settling is one reported hole (shortSamples), fired or not — sustained = one a
         *  second = UsbWatch CRIT (≥ 60 in a minute), the breathing level. Simulated here exactly as the shim feeds it. */
        std::printf("== under-delivery lights the USB slot\n");
        {
            usblink::DropJudge j; const double fs = 64.8e6;
            vibehealth::UsbWatch uw; uint64_t holes = 0; uint64_t smp = 0; bool fired = false; int firedAt = -1;
            vibehealth::Level lv = vibehealth::OK, maxLv = vibehealth::OK;
            for (int t = 0; t < 120; ++t) {
                smp += (uint64_t)(fs * (t >= 25 ? 0.93 : 1.0));   // the FIFO overflowing: no buffer counted, 7 % missing
                if (j.feed(t, 0, smp, fs) && !fired) { fired = true; firedAt = t; }
                if (j.shortSamples) ++holes;                       // = noteUsbDrop(shortSamples, 1) in the shim
                lv = uw.note(holes, (int64_t)t * 1000);
                if (lv > maxLv) maxLv = lv;
                if (t == 26) ok(lv == vibehealth::WARM, "the first short second: the slot lights (WARM)");
                if (t == 32) ok(lv == vibehealth::HIGH, "a few seconds of it: HIGH");
            }
            ok(fired && firedAt > 25 && firedAt <= 40 && j.why.find("% of the samples") != std::string::npos, "the judge fires on the under-delivery", j.why);
            ok(lv == vibehealth::CRIT && maxLv == vibehealth::CRIT, "a minute and more of it: CRIT — the breathing icon (keeps counting after the judge fired)");
            usblink::DropJudge k; uint64_t s2 = 0; int shortN = 0;
            for (int t = 0; t < 120; ++t) { s2 += (uint64_t)(fs * ((t % 2) ? 0.975 : 1.025)); k.feed(t, 0, s2, fs); shortN += k.shortSamples ? 1 : 0; }
            ok(shortN == 0, "transfer-granularity wobble (±2.5 % a second): never a short second");
            usblink::DropJudge q; uint64_t s3 = 0; int early = 0;
            for (int t = 0; t < 20; ++t) { s3 += (uint64_t)(fs * 0.5); q.feed(t, 0, s3, fs); early += q.shortSamples ? 1 : 0; }
            ok(early == 0, "while it settles (the first 20 s): no short seconds reported");
        }
        rx888::CapsView c; c.linkSpeed = 4;
        const std::string j = rx888::capsJson(c);
        ok(j.find("\"usbLink\":\"USB 3 (5 Gb/s)\"") != std::string::npos && j.find("\"fwDir\":\"") != std::string::npos
           && j.find("\"linkLimited\":false") != std::string::npos && j.find("rateNote") == std::string::npos,
           "hwinfo says the link and this host's firmware folder; no note on USB 3");
        rx888::CapsView c2; c2.linkSpeed = 3; c2.offeredAdc = rx888::reducedAdcRates(); c2.linkLimited = true;
        c2.rateNote = rx888::usbRateNote(3, 16.2e6); c2.stepNote = rx888::stepDownNote(16.2e6, 8.1e6, "3 buffers were lost in the last minute");
        const std::string j2 = rx888::capsJson(c2);
        ok(j2.find("\"adcRates\":[16200000,8100000]") != std::string::npos && j2.find("\"linkLimited\":true") != std::string::npos
           && j2.find("\"rateNote\":\"This RX888 is connected at USB 2") != std::string::npos && j2.find("\"stepNote\":\"It lost samples at 16.2") != std::string::npos,
           "hwinfo on USB 2: the reduced rates, limited, the note and the step-down");
        ok(j2.find("dropping") == std::string::npos, "a step is not a warning: no `dropping`");
        rx888::CapsView c3; c3.linkSpeed = 4; c3.offeredAdc = rx888::linkPlan(4).rates; c3.adcRate = 16.2e6;
        c3.rateNote = rx888::reducedRateNote(16.2e6); c3.stepNote = usblink::adviseNote(16.2e6, 8.1e6, "x"); c3.dropping = true;
        const std::string j3 = rx888::capsJson(c3);
        ok(j3.find("\"adcRates\":[64800000,129600000,16200000,8100000]") != std::string::npos && j3.find("\"linkLimited\":false") != std::string::npos
           && j3.find("\"rateNote\":\"This RX888 runs at a reduced 16.2") != std::string::npos && j3.find("\"dropping\":true") != std::string::npos,
           "hwinfo on USB 3: all four rates, not limited, the CPU-saver note, the warning flagged `dropping`");
    }

    std::printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
