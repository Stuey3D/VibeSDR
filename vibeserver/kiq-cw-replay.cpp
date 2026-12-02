// kiq-cw-replay.cpp — ★★ V12 2026-11-30 replay a KIQ wideband recording (kiwi-offload's krec, MadPsy) through THIS server's
// CW skimmer (decoders/cw_skimmer.cpp — the very engine background decoding runs), and print its spots as CSV.
//
// Why: MadPsy (M9PSY) scores his skimmer on 100 GB of real IQ against reference clusters; he sent a 20 m CQ WW CW recording
// (KO_20261129_165318Z_14175000Hz_20m_10b_IQ.kiq, 42 minutes, GPS-timed) so ours can be scored on the same ground, contest
// included — the case that matters. Rules: VIBE_CW_RULES=old (b100) or the default (11-30, by context). MASTER.SCP: --scp.
//
// The KIQ format, as documented in kiwi-offload (host/krec/ko-wav/src/kiq.rs, read for the layout, nothing copied):
//   "KIQ1", u32 LE = bytes before the groups, JSON metadata (sample_rate, center_hz, start_utc, bits_received …), padding;
//   then 64-byte groups: 16 u32 LE words; word 0's top byte = tag (high 4 bits) and exponent e (low 4, ≤ 8 used); then
//   S samples of M-bit signed mantissas, MSB first across the words from bit 8: field 2k = Q, field 2k+1 = I, each × 2^e.
//   S = 25 at M = 10, 31 at 8, 21 at 12, 18 at 14, 15 at 16. A group of zeros = samples that never arrived (a gap).
//
//   kiq-cw-replay <file.kiq> [--lo 14000000] [--hi 14090000] [--scp MASTER.SCP] [--secs N] > spots.csv
#include "decoders/cw_skimmer.h"
#include "decoders/cw_callbook.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using cf = std::complex<float>;

static double jnum(const std::string& j, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    const size_t p = j.find(k);
    return p == std::string::npos ? NAN : std::atof(j.c_str() + p + k.size());
}
static int perGroup(int bits) { switch (bits) { case 16: return 15; case 14: return 18; case 10: return 25; case 8: return 31; default: return 21; } }

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: kiq-cw-replay file.kiq [--lo Hz] [--hi Hz] [--scp file] [--secs N]\n"); return 2; }
    double lo = 14000000, hi = 14090000, maxSecs = 0, binHz = 0;
    std::string scp, dumpPath, cf32Path;
    double cfRate = 0, cfStart = 0;
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--lo") lo = std::atof(argv[i + 1]);
        else if (a == "--hi") hi = std::atof(argv[i + 1]);
        else if (a == "--scp") scp = argv[i + 1];
        else if (a == "--secs") maxSecs = std::atof(argv[i + 1]);
        else if (a == "--binhz") binHz = std::atof(argv[i + 1]);
        // ★ 12-01 the Pi 2 benchmark (Stuart): --dump writes the decimated CW segment (cf32, the skimmer's own input) so a small
        //   box replays ONLY the skimmer; --cf32 <file> --rate <S/s> --start <unix s> reads it back instead of a KIQ
        else if (a == "--dump") dumpPath = argv[i + 1];
        else if (a == "--cf32") cf32Path = argv[i + 1];
        else if (a == "--rate") cfRate = std::atof(argv[i + 1]);
        else if (a == "--start") cfStart = std::atof(argv[i + 1]);   // ★ the skimmer's bin width (its window = 1 / binHz) — for the A/B
    }
    if (!cf32Path.empty()) {
        FILE* g = std::fopen(cf32Path.c_str(), "rb");
        if (!g || !(cfRate > 0) || !(cfStart > 0)) { std::fprintf(stderr, "--cf32 needs a file, --rate and --start\n"); return 1; }
        if (!scp.empty()) std::fprintf(stderr, "MASTER.SCP: %zu calls\n", vibe::cw::CallBook::shared().loadScp(scp));
        const double mid = (lo + hi) / 2, half = (hi - lo) / 2;
        vibe::cw::Skimmer::Config c; c.rate = cfRate; c.complexIn = true; c.loHz = -half; c.hiHz = half;
        if (binHz > 0) c.binHz = binHz;
        c.maxSignals = std::max(32, std::min(240, (int)((hi - lo) / 300.0)));
        vibe::cw::Skimmer sk(c);
        sk.rfOf = [mid](int, double off) { return mid + off; };
        sk.setStartUtcMs((int64_t)std::llround(cfStart * 1000.0));
        std::printf("utc,call,khz,snr,how,wpm,reader\n");
        sk.onSpot = [mid](const vibe::cw::Spot& p) {
            char t[32]; const time_t s2 = (time_t)(p.utcMs / 1000); struct tm gm; gmtime_r(&s2, &gm); std::strftime(t, sizeof t, "%Y-%m-%dT%H:%M:%SZ", &gm);
            std::printf("%s,%s,%.1f,%.0f,%s,%.0f,%s\n", t, p.call.c_str(), (mid + p.offsetHz) / 1e3, p.snrDb, p.how.c_str(), p.wpm, p.reader ? "nn" : "cl"); std::fflush(stdout);
        };
        std::vector<cf> buf(8192); size_t got, total = 0;
        while ((got = std::fread(buf.data(), sizeof(cf), buf.size(), g)) > 0) { sk.feedIq(buf.data(), (int)got); total += got; }
        std::fprintf(stderr, "done: %.1f s of segment at %.1f S/s\n", total / cfRate, cfRate);
        return 0;
    }
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) { std::perror("open"); return 1; }
    char magic[8];
    if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, "KIQ1", 4) != 0) { std::fprintf(stderr, "not a KIQ1 file\n"); return 1; }
    uint32_t hdrLen; std::memcpy(&hdrLen, magic + 4, 4);
    std::string meta(hdrLen - 8, '\0');
    if (std::fread(&meta[0], 1, meta.size(), f) != meta.size()) { std::fprintf(stderr, "short header\n"); return 1; }
    const double rate = jnum(meta, "sample_rate"), centre = jnum(meta, "center_hz"), start = jnum(meta, "start_utc");
    const int bits = (int)jnum(meta, "bits_received"), S = perGroup(bits);
    if (!(rate > 0) || !(centre > 0) || !(start > 0) || bits < 8) { std::fprintf(stderr, "header lacks rate/centre/start/bits\n"); return 1; }

    // ── the CW window → baseband, decimated by D (a windowed-sinc low-pass, then every Dth sample) ──
    const double mid = (lo + hi) / 2, half = (hi - lo) / 2;
    const int D = std::max(1, (int)std::floor(rate / (2.4 * half)));
    const double outRate = rate / D;
    const int taps = 16 * D + 1;
    std::vector<float> h(taps);
    { const double fc = (half * 1.1) / rate; double sum = 0;
      for (int n = 0; n < taps; ++n) { const double m = n - (taps - 1) / 2.0;
          const double s = m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m);
          const double w = 0.42 - 0.5 * std::cos(2 * M_PI * n / (taps - 1)) + 0.08 * std::cos(4 * M_PI * n / (taps - 1));
          h[n] = (float)(s * w); sum += h[n]; }
      for (auto& v : h) v = (float)(v / sum); }
    const double shift = mid - centre;   // multiply by e^{-j2π shift t}
    std::complex<double> ph(1, 0); const std::complex<double> step = std::polar(1.0, -2 * M_PI * shift / rate);

    if (!scp.empty()) std::fprintf(stderr, "MASTER.SCP: %zu calls\n", vibe::cw::CallBook::shared().loadScp(scp));
    vibe::cw::Skimmer::Config c;
    c.rate = outRate; c.complexIn = true; c.loHz = -half; c.hiHz = half;
    if (binHz > 0) c.binHz = binHz;
    c.maxSignals = std::max(32, std::min(240, (int)((hi - lo) / 300.0)));   // ★ as the band engine (digimodes/cw.h)
    vibe::cw::Skimmer sk(c);
    sk.rfOf = [mid](int, double off) { return mid + off; };
    sk.setStartUtcMs((int64_t)std::llround(start * 1000.0));
    std::printf("utc,call,khz,snr,how,wpm,reader\n");
    sk.onSpot = [mid](const vibe::cw::Spot& p) {
        char t[32]; const time_t s = (time_t)(p.utcMs / 1000); struct tm g; gmtime_r(&s, &g); std::strftime(t, sizeof t, "%Y-%m-%dT%H:%M:%SZ", &g);
        std::printf("%s,%s,%.1f,%.0f,%s,%.0f,%s\n", t, p.call.c_str(), (mid + p.offsetHz) / 1e3, p.snrDb, p.how.c_str(), p.wpm, p.reader ? "nn" : "cl");
        std::fflush(stdout);
    };

    std::fprintf(stderr, "KIQ: %.1f S/s at %.3f MHz, %d-bit, %d a group; window %.3f–%.3f MHz → %.1f S/s (÷%d); rules %s\n",
                 rate, centre / 1e6, bits, S, lo / 1e6, hi / 1e6, outRate, D, vibe::cw::CallBookRules::name());
    FILE* dump = dumpPath.empty() ? nullptr : std::fopen(dumpPath.c_str(), "wb");
    std::vector<cf> hist(taps, cf(0, 0)); int hp = 0, dec = 0;
    std::vector<cf> out; out.reserve(1 << 15);
    uint32_t g[16]; unsigned char raw[64];
    uint64_t n = 0; const uint64_t nMax = maxSecs > 0 ? (uint64_t)(maxSecs * rate) : UINT64_MAX;
    while (n < nMax && std::fread(raw, 1, 64, f) == 64) {
        for (int k = 0; k < 16; ++k) g[k] = (uint32_t)raw[4 * k] | ((uint32_t)raw[4 * k + 1] << 8) | ((uint32_t)raw[4 * k + 2] << 16) | ((uint32_t)raw[4 * k + 3] << 24);
        const int e = std::min<int>((g[0] >> 24) & 15, 8);
        for (int k = 0; k < S; ++k) {
            float iq[2];
            for (int q = 0; q < 2; ++q) {
                const uint32_t b = 8 + (uint32_t)(2 * k + q) * (uint32_t)bits, w = b >> 5, off = b & 31;
                uint32_t v = g[w] << off;
                if (off + bits > 32 && w + 1 < 16) v |= g[w + 1] >> (32 - off);
                const int32_t x = (int32_t)v >> (32 - bits);
                iq[q] = (float)(x * (1 << e));
            }
            // field 2k = Q, 2k+1 = I
            const std::complex<double> s = std::complex<double>(iq[1], iq[0]) * ph;
            ph *= step; if ((n & 1023) == 0) ph /= std::abs(ph);
            hist[hp] = cf((float)s.real(), (float)s.imag()); hp = (hp + 1) % taps;
            if (++dec == D) {
                dec = 0; cf acc(0, 0); int idx = hp;
                for (int t = 0; t < taps; ++t) { acc += hist[idx] * h[taps - 1 - t]; idx = (idx + 1) % taps; }
                out.push_back(acc * (1.0f / 32768.0f));
                if (out.size() >= 8192) { if (dump) std::fwrite(out.data(), sizeof(cf), out.size(), dump); else sk.feedIq(out.data(), (int)out.size()); out.clear(); }
            }
            ++n;
        }
    }
    if (!out.empty()) { if (dump) std::fwrite(out.data(), sizeof(cf), out.size(), dump); else sk.feedIq(out.data(), (int)out.size()); }
    if (dump) { std::fclose(dump); std::fprintf(stderr, "dumped the segment: %.1f S/s, start %.3f\n", outRate, start); }
    std::fprintf(stderr, "done: %.1f s of recording\n", n / rate);
    return 0;
}
