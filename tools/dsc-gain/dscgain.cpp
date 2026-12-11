// dscgain — the DSC receiver on real IQ recordings (dsc-gain, 12-11; docs/v12/DSC-GAIN.md).
//
//   dscgain [options] file.cu8 …      48 kS/s rtl_tcp u8 IQ centred on the DSC frequency (tools/dsc-gain/dscrec.py)
//
// The recording is brought to the server's decoder tap (vibe_hf_iq.h): the assigned frequency +1700 Hz so the tones sit at
// +1615 / +1785 Hz, ±3.2 kHz flat, 12 kS/s analytic audio — then dsc::Receiver::processIq, exactly as the server feeds it.
// One line per call on stdout (tab separated): file, seconds into the file, unix time, check, corrected, quality, fixCost,
// fixGap, doubt, self, address, symbols (space separated), readable line, rival (LLR), rivalConf, implausible,
// endEvidence. Stats per file on stderr.
//
// Options:  --gain             dsc::gain() (the new levers); default = dsc::RxConfig{} (the receiver as it is now: strict)
//           --shipped          the strict gate off (dsc-false-fix): the receiver as shipped before 12-11
//           --set k=v          one lever by name (see dsc::RxGain), repeatable
//           --skip S --len S   a window of each file, in seconds
//           --off Hz           the DSC channel this far from the recording's centre (a wide recording; rate from its .json)
//           --shift Hz         move the recording by this much first (an offset station brought nearer, or further)
//           --noise            replace the signal by complex white noise of the recording's own level (false-decode check)
#include "decoders/dsc_decoder.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace vibe::dsc;
using cf = std::complex<float>;

static std::vector<float> lp(int n, double fc, double fs) {
    std::vector<float> h((size_t)n); double s = 0;
    for (int i = 0; i < n; ++i) {
        const double m = i - (n - 1) / 2.0, x = 2 * fc / fs * m;
        const double si = std::fabs(m) < 1e-9 ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (n - 1)) + 0.08 * std::cos(4 * M_PI * i / (n - 1));
        h[(size_t)i] = (float)(si * w); s += si * w;
    }
    for (auto& v : h) v = (float)(v / s);
    return h;
}

static double readStart(const std::string& cu8) {
    std::string j = cu8.substr(0, cu8.size() - 4) + ".json";
    std::ifstream f(j); std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t p = s.find("\"start\":");
    return p == std::string::npos ? 0 : std::atof(s.c_str() + p + 8);
}
static double readRate(const std::string& cu8) {
    std::string j = cu8.substr(0, cu8.size() - 4) + ".json";
    std::ifstream f(j); std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t p = s.find("\"rate\":");
    return p == std::string::npos ? 48000 : std::atof(s.c_str() + p + 7);
}
static double readCentre(const std::string& cu8) {
    std::string j = cu8.substr(0, cu8.size() - 4) + ".json";
    std::ifstream f(j); std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t p = s.find("\"centre\":");
    return p == std::string::npos ? 0 : std::atof(s.c_str() + p + 9);
}

int main(int argc, char** argv) {
    RxConfig cfg; cfg.vhf = false; cfg.rate = 12000; cfg.centreHz = 1700;
    double skip = 0, len = 1e12, shift = 0, off = 0; bool noise = false;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--gain") cfg.gain = gain();
        else if (a == "--shipped") cfg.strict = false;   // ★ dsc-false-fix off: the 12-11 receiver
        else if (a == "--set" && i + 1 < argc) { if (!setGain(cfg.gain, argv[++i])) { std::fprintf(stderr, "unknown lever %s\n", argv[i]); return 2; } }
        else if (a == "--skip" && i + 1 < argc) skip = std::atof(argv[++i]);
        else if (a == "--len" && i + 1 < argc) len = std::atof(argv[++i]);
        else if (a == "--noise") noise = true;
        else if (a == "--shift" && i + 1 < argc) shift = std::atof(argv[++i]);
        else if (a == "--off" && i + 1 < argc) off = std::atof(argv[++i]);
        else files.push_back(a);
    }
    double cpuS = 0, audioS = 0;
    for (const auto& fn : files) {
        std::ifstream f(fn, std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", fn.c_str()); continue; }
        const double t0 = readStart(fn), khz = (readCentre(fn) + off) / 1000.0, R = readRate(fn);
        const int dec = (int)std::lround(R / 12000.0);
        f.seekg(12);                                    // the rtl_tcp header
        const int64_t skipS = (int64_t)(skip * R);
        f.seekg(12 + skipS * 2);
        Receiver rx(cfg);
        int64_t outN = 0;                               // 12 kS/s samples fed
        const double offS = skip;
        std::string base = fn.substr(fn.find_last_of('/') + 1);
        rx.onCall = [&](const Call& c) {
            const double at = offS + outN / 12000.0;
            std::string s; for (size_t k = 0; k < c.symbols.size(); ++k) s += (k ? " " : "") + std::to_string(c.symbols[k]);
            std::printf("%s\t%.1f\t%.1f\t%.1f\t%d\t%d\t%.3f\t%.3f\t%.3f\t%d\t%s\t%s\t%s\t%s\t%.3f\t%.2f\t%d\t%d\t%d\n", base.c_str(), at, t0 + at, khz,
                        (int)c.check, c.corrected, c.quality, c.fixCost, c.fixGap, c.doubt, c.self.c_str(), c.address.c_str(), s.c_str(), describe(c).c_str(), c.rival, c.rivalConf, (int)c.implausible, c.endEvidence, (int)c.repeatConfirmed);
            std::fflush(stdout);
        };
        // ── the tap: ×e^{+j2π·1700·t/48000}, 48-tap ±3.2 kHz lowpass, ÷4
        const auto h = lp(16 * dec, 3600, R);
        const int L = (int)h.size();
        std::vector<cf> dl((size_t)L * 2, cf(0, 0)); int p = 0, ph = 0;
        double wr = 1, wi = 0; const double sr = std::cos(2 * M_PI * (1700 + shift - off) / R), si = std::sin(2 * M_PI * (1700 + shift - off) / R); int wn = 0;
        std::vector<uint8_t> buf(1 << 18);
        std::vector<cf> out; out.reserve(1 << 16);
        std::mt19937 rng(12345); std::normal_distribution<float> nd(0, 1);
        float lvl = 0; int64_t lvN = 0;
        int64_t done = 0; const int64_t want = (int64_t)(len * R);
        while (done < want && f) {
            f.read((char*)buf.data(), (std::streamsize)buf.size());
            const int64_t got = f.gcount() / 2;
            if (got <= 0) break;
            const int64_t n = std::min(got, want - done);
            out.clear();
            for (int64_t i = 0; i < n; ++i) {
                cf x((buf[(size_t)(2 * i)] - 127.5f) / 128.0f, (buf[(size_t)(2 * i + 1)] - 127.5f) / 128.0f);
                if (noise) {
                    lvl += std::norm(x); ++lvN;
                    const float s = std::sqrt(lvl / (float)lvN / 2);
                    x = cf(s * nd(rng), s * nd(rng));
                }
                const cf m = x * cf((float)wr, (float)wi);
                const double nr = wr * sr - wi * si; wi = wr * si + wi * sr; wr = nr;
                if (++wn >= 4096) { wn = 0; const double g = 1 / std::sqrt(wr * wr + wi * wi); wr *= g; wi *= g; }
                p = p + 1 == L ? 0 : p + 1;
                dl[(size_t)p] = dl[(size_t)(p + L)] = m;
                if (++ph < dec) continue;
                ph = 0;
                cf y(0, 0); const cf* d = &dl[(size_t)p + 1];
                for (int k = 0; k < L; ++k) y += h[(size_t)k] * d[k];
                out.push_back(y);
            }
            done += n;
            const auto c0 = std::chrono::steady_clock::now();
            for (size_t i = 0; i < out.size(); i += 1200) {
                const int k = (int)std::min<size_t>(1200, out.size() - i);
                rx.processIq(out.data() + i, k);
                outN += k;
            }
            cpuS += std::chrono::duration<double>(std::chrono::steady_clock::now() - c0).count();
        }
        std::vector<cf> z(12000, cf(0, 0)); rx.processIq(z.data(), (int)z.size());
        audioS += done / R;
        const auto& st = rx.stats();
        std::fprintf(stderr, "%s\t%.0f s\tsyncs %lu false %lu calls %lu corrected %lu failed %lu inverted %lu rescued %lu withheld %lu\n", base.c_str(), done / R,
                     st.syncs, st.falseSyncs, st.calls, st.corrected, st.failed, st.inverted, st.rescued, st.withheld);
    }
    std::fprintf(stderr, "CPU (receiver only): %.4f %% of a core over %.0f s\n", audioS > 0 ? 100 * cpuS / audioS : 0, audioS);
    return 0;
}
