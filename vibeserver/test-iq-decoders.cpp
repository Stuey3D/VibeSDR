// test-iq-decoders.cpp — V12 b101: the HF data decoders on the DECODER TAP's IQ vs on the demodulator's AUDIO, through
// the server's own chain, on the SAME IQ (Stuart 12-01: "any decoder like hfdl/dsc should be fed iq"; vibe_hf_iq.h).
//
// Per dial, ONE vibedsp::RxPipeline — the background VFO's demodulator (SSB, the VFO's passband, default AGC) with the
// flat decoder tap on (setDecoderTap(HfIqFront::kTapHalfHz, true)) — feeds TWO copies of the same decoder at once:
//   A  its 48 kS/s USB AUDIO → Run::feedAudio                       (what the server did up to b101)
//   B  its decoder tap → HfIqFront (12 kS/s analytic audio) → feedIq (what it does now)
// so A and B see exactly the same signal; only the input differs. Each path's decode is timed on the thread CPU clock.
//
//   test-iq-decoders                                         the synthetic checks (silent; pass/fail)
//   test-iq-decoders --dec hfdl|dsc|sitora|navtex|selcal --cu8 FILE RATE CENTREHZ DIALHZ... [--bw HZ] [--lsb] [--gain DB]
//                    [--outA FILE] [--outB FILE]            a real recording (iqgrab.py's u8 IQ): counts + CPU
//   (NAVTEX: TIQ_RAWA=file / TIQ_RAWB=file also write what each decoder was fed — A int16 48 kS/s audio, B complex float
//    12 kS/s analytic audio — to replay one path through tools/rtty-bench/rtty_wav without the pipeline.)
// SELCAL (b101): A = SelcalDecoder::feed on the 48 kS/s audio, B = feedAnalytic on the tap (as feedHfIqLocked_); one line
// per code, "t <seconds into the file> <code>", to --outA / --outB (or stdout).
// HFDL lines are test-hfdl's (cmp.py reads them against dumphfdl's JSON).
#include "vibe_hf_iq.h"
#include "vibe_hfdl.h"
#include "vibe_hfdl_run.h"
#include "vibe_dsc_run.h"
#include "vibe_sitora_run.h"
#include "decoders/fsk_rx.h"
#include "decoders/selcal_decoder.h"
#include "vibedsp/vibedsp.h"
#include "../tools/dsc-bench/dsc_synth.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>
#include <string>
#include <vector>

using cf32 = vibedsp::cf32;
static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static double g_fileSec = 0;   // ★ SELCAL lines: seconds into the recording (to the 16384-sample block)
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static void printHfdl(FILE* o, const vibehfdl::Message& m) {
    std::fprintf(o, "%8.2f %.0f kHz %4d bps %c snr %4.1f f %+5.1f | %s %s%d -> %s%d %s", m.t, m.hz / 1e3, vibehfdl::bitRate(m.mode), m.mode < 4 ? 'S' : 'D', m.snrDb, m.freqErrHz,
                 m.downlink ? "DN" : "UP", m.downlink ? "AC" : "GS", m.srcId, m.downlink ? "GS" : "AC", m.dstId, m.typeName.c_str());
    if (m.icao) std::fprintf(o, " icao %06X", m.icao);
    if (!m.flight.empty()) std::fprintf(o, " flt %s", m.flight.c_str());
    if (!std::isnan(m.lat)) std::fprintf(o, " pos %.4f %.4f", m.lat, m.lon);
    if (m.hfnpdu >= 0) std::fprintf(o, " hfnpdu %02X", m.hfnpdu);
    if (m.hasAcars) { std::string t = m.acars.text; for (auto& c : t) if (c == '\r' || c == '\n') c = ' '; std::fprintf(o, " | ACARS%s %s lbl %s | %s", m.acarsCrcOk ? "" : "(BCS bad)", m.acars.reg.c_str(), m.acars.label.c_str(), t.c_str()); }
    std::fprintf(o, "\n");
}

// ── one dial: the pipeline and its two decoders ──────────────────────────────────────────────────────────────────
struct Chan {
    std::string dec;
    double dial = 0;
    double cf = 1700;   // where the tones sit in the audio (DSC 1700, SITOR-A --cf, NAVTEX 500 — the background defaults)
    bool lsb = false;
    vibedsp::RxPipeline rx;
    vibeavi::Tracker trA{false}, trB{false};
    std::unique_ptr<vibe::HfdlRun> hA, hB;
    std::unique_ptr<vibe::DscRun> dA, dB;
    std::unique_ptr<vibe::SitorARun> sA, sB;
    std::unique_ptr<vibe::SelcalDecoder> cA_, cB_;   // SELCAL: A the audio, B the tap
    std::unique_ptr<vibe::FskDecoder> nA_, nB_;   // NAVTEX: audio at 48 kS/s (int16, as the host), the tap at 12 kS/s
    vibe::HfIqLevel level;
    std::vector<int16_t> mono;
    unsigned long msgsA = 0, msgsB = 0;
    vibe::HfIqFront front;
    std::vector<cf32> buf;
    double cpuA = 0, cpuB = 0, tapRate = 0;
    unsigned long nA = 0, nB = 0, callsA = 0, callsB = 0, charsA = 0, charsB = 0;
    std::string textA, textB;
    FILE* oA = nullptr; FILE* oB = nullptr;

    static void audioCb(void* ctx, const float* pcm, int frames, int ch, int) {
        auto* c = (Chan*)ctx;
        if (ch != 1 || frames <= 0) return;
        // ★ experiments: TIQ_ONLY=A or B runs that path alone (HFDL_DEBUG, the qemu counts); anything else runs neither
        static const char* only = std::getenv("TIQ_ONLY");
        if (only && *only != 'A') return;
        const double t0 = cpuNow();
        if (c->hA) c->hA->feedAudio(pcm, frames);
        if (c->dA) c->dA->feedAudio(pcm, frames);
        if (c->sA) c->sA->feedAudio(pcm, frames);
        if (c->cA_) c->cA_->feed(pcm, frames);
        if (c->nA_) {
            c->mono.resize((size_t)frames);
            for (int i = 0; i < frames; i++) { const int s = (int)std::lround(pcm[i] * 32767.0f); c->mono[(size_t)i] = (int16_t)(s < -32768 ? -32768 : (s > 32767 ? 32767 : s)); }
            c->nA_->process(c->mono.data(), frames);
            { static FILE* dbg = std::getenv("TIQ_RAWA") ? std::fopen(std::getenv("TIQ_RAWA"), "wb") : nullptr; if (dbg) std::fwrite(c->mono.data(), 2, (size_t)frames, dbg); }
        }
        c->cpuA += cpuNow() - t0;
    }
    static void tapCb(void* ctx, const cf32* x, int n, double rate) {
        auto* c = (Chan*)ctx;
        c->tapRate = rate;
        static const char* only = std::getenv("TIQ_ONLY");
        if (only && *only != 'B') return;
        const double t0 = cpuNow();
        // ★ as DecoderHost::feedHfIqLocked_: HFDL at the tap's own rate; TIQ_RESAMPLE=1 (experiments) via 12 kS/s instead
        static const bool rs12 = std::getenv("TIQ_RESAMPLE") != nullptr;
        double r = vibe::HfIqFront::kRate;
        if (c->hB && !rs12) {
            c->front.processNative(x, n, rate, c->buf);
            c->hB->feedIq(c->buf.data(), (int)c->buf.size(), rate);
            c->cpuB += cpuNow() - t0;
            return;
        }
        c->front.process(x, n, rate, c->buf);
        const int m = (int)c->buf.size();
        if (m > 0) {
            if (c->hB) c->hB->feedIq(c->buf.data(), m, r);
            if (c->dB) c->dB->feedIq(reinterpret_cast<const std::complex<float>*>(c->buf.data()), m, r);
            if (c->sB) c->sB->feedIq(reinterpret_cast<const std::complex<float>*>(c->buf.data()), m, r);
            if (c->cB_) c->cB_->feedAnalytic(reinterpret_cast<const std::complex<float>*>(c->buf.data()), m, r);
            if (c->nB_) { c->level.process(c->buf.data(), m); { static FILE* dbg = std::getenv("TIQ_RAWB") ? std::fopen(std::getenv("TIQ_RAWB"), "wb") : nullptr; if (dbg) std::fwrite(c->buf.data(), 8, (size_t)m, dbg); } c->nB_->processIq(reinterpret_cast<const std::complex<float>*>(c->buf.data()), m, 32767.0f); }
        }
        c->cpuB += cpuNow() - t0;
    }
    void start(double rate, double centre, double bw) {
        if (dec == "hfdl") {
            vibe::HfdlRun::Out a, b;
            a.msg = [this](const vibehfdl::Message& m) { ++nA; if (oA) printHfdl(oA, m); };
            b.msg = [this](const vibehfdl::Message& m) { ++nB; if (oB) printHfdl(oB, m); };
            const double d = dial;
            hA.reset(new vibe::HfdlRun(trA, a, [d] { return d; }));
            hB.reset(new vibe::HfdlRun(trB, b, [d] { return d; }));
        } else if (dec == "dsc") {
            vibe::DscRun::Out a, b;
            const double rf = dial + (lsb ? -cf : cf);
            const double cf1 = cf;
            a.call = [this](const vibe::dsc::Call&, const std::string& l, const std::string&, bool rep) { ++callsA; if (!rep) ++nA; if (oA) std::fprintf(oA, "%s%s\n", rep ? "(repeat) " : "", l.c_str()); };
            b.call = [this](const vibe::dsc::Call&, const std::string& l, const std::string&, bool rep) { ++callsB; if (!rep) ++nB; if (oB) std::fprintf(oB, "%s%s\n", rep ? "(repeat) " : "", l.c_str()); };
            dA.reset(new vibe::DscRun(false, cf1, [rf] { return rf; }, a));
            dB.reset(new vibe::DscRun(false, cf1, [rf] { return rf; }, b));
        } else if (dec == "sitora") {
            vibe::SitorARun::Out a, b;
            a.text = [this](const std::string& t) { textA += t; if (oA) std::fputs(t.c_str(), oA); };
            b.text = [this](const std::string& t) { textB += t; if (oB) std::fputs(t.c_str(), oB); };
            sA.reset(new vibe::SitorARun(cf, a));
            sB.reset(new vibe::SitorARun(cf, b));
        } else if (dec == "selcal") {   // ★★ b101 as buildSelcalLocked_: 48 kHz audio (A) · the tap's analytic audio (B)
            cA_.reset(new vibe::SelcalDecoder(48000));
            cB_.reset(new vibe::SelcalDecoder(48000));
            auto line = [](FILE* o, char ab, const vibe::SelcalDecoder::Code& k) {
                std::fprintf(o ? o : stdout, "%s%8.1f %s  pulses %.2f + %.2f s gap %.2f s  %.0f dB\n", o ? "" : (ab == 'A' ? "A " : "B "),
                             g_fileSec, k.code.c_str(), k.pulse1, k.pulse2, k.gap, k.snrDb);
            };
            cA_->onCode = [this, line](const vibe::SelcalDecoder::Code& k) { ++nA; line(oA, 'A', k); };
            cB_->onCode = [this, line](const vibe::SelcalDecoder::Code& k) { ++nB; line(oB, 'B', k); };
        } else if (dec == "navtex") {   // ★ the background VFO's NAVTEX: tones around 500 Hz (dial 0.5 kHz below), 170 Hz, 100 Bd
            nA_.reset(new vibe::FskDecoder(48000, cf, 170, 100, "4/7", "CCIR476", false));
            nB_.reset(new vibe::FskDecoder(vibe::HfIqFront::kRate, cf, 170, 100, "4/7", "CCIR476", false));
            nA_->onChar = [this](char32_t ch) { if (ch < 0x80) { textA += (char)ch; if (oA) std::fputc((int)ch, oA); } };
            nB_->onChar = [this](char32_t ch) { if (ch < 0x80) { textB += (char)ch; if (oB) std::fputc((int)ch, oB); } };
            nA_->navtex()->onMessageEnd = [this](const vibe::NavtexRx::Counts&) { ++msgsA; };
            nB_->navtex()->onMessageEnd = [this](const vibe::NavtexRx::Counts&) { ++msgsB; };
            // ★ as the host: the level of NAVTEX's own band; TIQ_NAVLEVEL=wide (experiments) the whole tap's
            level.configure(vibe::HfIqFront::kRate, std::getenv("TIQ_NAVLEVEL") ? 0.0 : cf);
        }
        front.setMapping(lsb ? -1 : 1, 0.0);
        vibedsp::RxPipeline::Callbacks cb{};
        cb.ctx = this; cb.audio = &Chan::audioCb; cb.decIq = &Chan::tapCb;
        rx.start(rate, 1024, 10.0, 48000, cb);
        rx.setRdsEnabled(false);
        if (!std::getenv("TIQ_NOTAP")) rx.setDecoderTap(vibe::HfIqFront::kTapHalfHz, true);   // ★ TIQ_NOTAP: the chain's cost without it
        rx.setTune(dial - centre, lsb ? vibedsp::RxPipeline::Mode::SSB_LSB : vibedsp::RxPipeline::Mode::SSB_USB, bw);
        // ★★★ b101-iq-decoders2 TIQ_AUTO=1: the listener's AUTO bandwidth on in the chain (it acts on the audio, A) — B, the
        //     tap, must come out bit for bit the same (NR, notch and squelch come after the pipeline: they never reach B)
        if (std::getenv("TIQ_AUTO")) rx.setAmAutoBandwidth(true);
        // ★★★ b101 TIQ_OPEN=HZ: AUTO opened past the listener's top, as outside the amateur bands (setAutoPassbandOpen) —
        //     the chain is then built for the wider width, so B (the tap) must still decode the same
        if (const char* o = std::getenv("TIQ_OPEN")) rx.setAutoPassbandOpen(std::atof(o));
    }
    void finish() {
        if (sA || nA_) for (char ch : textA) if (ch > ' ' && ch != '[' && ch != ']' && ch != '_') ++charsA;
        if (sB || nB_) for (char ch : textB) if (ch > ' ' && ch != '[' && ch != ']' && ch != '_') ++charsB;
    }
};

// ── a real recording ────────────────────────────────────────────────────────────────────────────────────────────
static int fileRun(int argc, char** argv) {
    std::string dec, path, outA, outB; double rate = 0, centre = 0, bw = 0, gainDb = 0, cfArg = 0, noiseDb = -999; bool lsb = false;
    std::vector<double> dials;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--dec" && i + 1 < argc) dec = argv[++i];
        else if (a == "--cu8" && i + 3 < argc) { path = argv[++i]; rate = std::atof(argv[++i]); centre = std::atof(argv[++i]); }
        else if (a == "--bw" && i + 1 < argc) bw = std::atof(argv[++i]);
        else if (a == "--gain" && i + 1 < argc) gainDb = std::atof(argv[++i]);
        else if (a == "--noise" && i + 1 < argc) noiseDb = std::atof(argv[++i]);
        else if (a == "--lsb") lsb = true;
        else if (a == "--cf" && i + 1 < argc) cfArg = std::atof(argv[++i]);
        else if (a == "--outA" && i + 1 < argc) outA = argv[++i];
        else if (a == "--outB" && i + 1 < argc) outB = argv[++i];
        else dials.push_back(std::atof(argv[i]));
    }
    if (dec.empty() || path.empty() || !(rate > 0) || dials.empty()) { std::fprintf(stderr, "usage: see the file's head\n"); return 2; }
    if (!(bw > 0)) bw = dec == "hfdl" ? 3000.0 : 2700.0;   // ★ the background VFO's passband (vibe_bgdecode_config.h passbandHz)
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 2; }
    FILE* fa = outA.empty() ? nullptr : std::fopen(outA.c_str(), "w");
    FILE* fb = outB.empty() ? nullptr : std::fopen(outB.c_str(), "w");
    std::vector<std::unique_ptr<Chan>> ch;
    for (double d : dials) {
        std::unique_ptr<Chan> c(new Chan);
        c->dec = dec; c->dial = d; c->lsb = lsb; c->oA = fa; c->oB = fb;
        if (cfArg > 0) c->cf = cfArg; else if (dec == "navtex") c->cf = 500;   // ★ the decoders' defaults (vibe_bgdecode_config.h)
        c->start(rate, centre, bw);
        ch.push_back(std::move(c));
    }
    const float g = (float)std::pow(10.0, gainDb / 20.0);
    // ★ --noise DBFS: white noise added (complex, that power per sample at the file's rate) — the same noise into both
    //   paths, to find which gives up first as a real recording is made weaker
    const float noiseSigma = noiseDb > -900 ? (float)std::sqrt(std::pow(10.0, noiseDb / 10.0) / 2.0) : 0.0f;
    std::mt19937 rng(12345);
    std::normal_distribution<float> nz(0.f, 1.f);
    std::vector<uint8_t> b8(2 * 16384);
    std::vector<cf32> z(16384);
    double secs = 0, cpuPipe = 0;
    for (;;) {
        const size_t r = std::fread(b8.data(), 2, 16384, f);
        if (r == 0) break;
        for (size_t i = 0; i < r; ++i) z[i] = cf32(g * (b8[2 * i] - 127.5f) / 127.5f, g * (b8[2 * i + 1] - 127.5f) / 127.5f);
        if (noiseSigma > 0) for (size_t i = 0; i < r; ++i) z[i] += cf32(noiseSigma * nz(rng), noiseSigma * nz(rng));
        for (auto& c : ch) {
            const double a0 = c->cpuA, b0 = c->cpuB, t0 = cpuNow();
            c->rx.feed(z.data(), (int)r);
            cpuPipe += (cpuNow() - t0) - (c->cpuA - a0) - (c->cpuB - b0);
        }
        secs += (double)r / rate;
        g_fileSec = secs;
    }
    std::fclose(f);
    double cA = 0, cB = 0; unsigned long tA = 0, tB = 0;
    for (auto& c : ch) {
        c->finish();
        const bool txt = c->dec == "sitora" || c->dec == "navtex";
        const unsigned long a = txt ? c->charsA : c->nA, b = txt ? c->charsB : c->nB;
        std::printf("%.1f kHz (%s, tap %.1f S/s): A audio %lu  B IQ %lu%s", c->dial / 1e3, c->dec.c_str(), c->tapRate, a, b,
                    txt ? " characters" : c->dec == "dsc" ? " calls" : c->dec == "selcal" ? " codes" : " messages");
        if (c->dec == "dsc") std::printf(" (with repeats: A %lu, B %lu)", c->callsA, c->callsB);
        if (c->dec == "navtex") {
            const auto& ta = c->nA_->navtex()->total; const auto& tb = c->nB_->navtex()->total;
            std::printf("  [NNNN A %lu B %lu; FEC clean/repaired/lost A %lu/%lu/%lu B %lu/%lu/%lu]", c->msgsA, c->msgsB,
                        ta.clean, ta.repaired, ta.failed, tb.clean, tb.repaired, tb.failed);
            double sa = 0, na = 0, sb = 0, nb = 0;   // the SNR readout (display only) — does the IQ path read the same?
            if (c->nA_->navtex()->snrOf(ta, sa, na) && c->nB_->navtex()->snrOf(tb, sb, nb))
                std::printf("  [SNR in 100 Hz: A %.1f dB, B %.1f dB]", sa - na, sb - nb);
        }
        if (c->dec == "hfdl") std::printf("  [bursts A %llu B %llu]", (unsigned long long)c->hA->stats().bursts, (unsigned long long)c->hB->stats().bursts);
        std::printf("   CPU: A %.3f s (%.3f %%)  B %.3f s (%.3f %%)\n", c->cpuA, 100 * c->cpuA / secs, c->cpuB, 100 * c->cpuB / secs);
        cA += c->cpuA; cB += c->cpuB; tA += a; tB += b;
    }
    std::printf("TOTAL %.0f s of IQ, %zu dial(s): A audio %lu  B IQ %lu   decode CPU per channel: A %.3f %%  B %.3f %% of a core; pipeline (with the tap) %.3f %% per channel\n",
                secs, ch.size(), tA, tB, 100 * cA / secs / ch.size(), 100 * cB / secs / ch.size(), 100 * cpuPipe / secs / ch.size());
    if (fa) std::fclose(fa);
    if (fb) std::fclose(fb);
    return 0;
}

// ── the synthetic checks ────────────────────────────────────────────────────────────────────────────────────────
/** A DSC transmission as COMPLEX baseband: CPFSK at `offHz` ± 85 Hz (1 = the lower tone, as on USB), 100 Bd. */
static std::vector<cf32> dscIq(const std::vector<uint8_t>& bits, double rate, double offHz) {
    std::vector<cf32> v;
    const double spb = rate / 100.0;
    double ph = 0; size_t n = 0;
    for (size_t k = 0; k < bits.size(); ++k) {
        const double f = offHz + (bits[k] ? -85.0 : 85.0);
        const size_t end = (size_t)std::llround((double)(k + 1) * spb);
        for (; n < end; ++n) { v.push_back(cf32((float)std::cos(ph), (float)std::sin(ph))); ph += 2 * M_PI * f / rate; }
        ph = std::fmod(ph, 2 * M_PI);
    }
    return v;
}

static void synthetic() {
    std::printf("1. HfIqFront: a tone heard at audio 1700 Hz lands at +1700 Hz of the 12 kS/s analytic audio — USB, LSB, CW's BFO, "
                "at a tap rate that is not 12 kS/s\n");
    for (int mode = 0; mode < 3; ++mode) {
        const double rate = 13371.4;
        const int sign = mode == 1 ? -1 : 1; const double bfo = mode == 2 ? -600.0 : 0.0;
        const double f = sign * 1700.0 + bfo;   // where the tap holds audio 1700 Hz
        vibe::HfIqFront fr; fr.setMapping(sign, bfo);
        std::vector<cf32> x(40000), out, all;
        for (size_t i = 0; i < x.size(); ++i) { const double p = 2 * M_PI * f * (double)i / rate; x[i] = cf32((float)std::cos(p), (float)std::sin(p)); }
        for (size_t o = 0; o < x.size(); o += 1000) { fr.process(x.data() + o, 1000, rate, out); all.insert(all.end(), out.begin(), out.end()); }
        // the frequency from the mean phase step over the settled part
        std::complex<double> acc = 0; double pw = 0;
        for (size_t i = 2000; i + 1 < all.size(); ++i) { acc += std::complex<double>(all[i + 1]) * std::conj(std::complex<double>(all[i])); pw += std::norm(std::complex<double>(all[i])); }
        const double got = std::arg(acc) * vibe::HfIqFront::kRate / (2 * M_PI);
        const double amp = std::sqrt(pw / (double)(all.size() - 2001));
        CHECK(std::fabs(got - 1700.0) < 1.0, "mode %d: the tone at %.1f Hz, not 1700", mode, got);
        CHECK(std::fabs(amp - 1.0) < 0.02, "mode %d: amplitude %.3f, not 1", mode, amp);
        const double outRate = (double)all.size() / ((double)x.size() / rate);
        CHECK(std::fabs(outRate - 12000.0) < 5.0, "mode %d: %.1f S/s out", mode, outRate);
    }

    std::printf("2. DSC through the server's chain (RxPipeline USB 2.7 kHz + the flat tap): audio and IQ both decode a call, "
                "USB and LSB, at -40, 0 and +30 dB input level\n");
    const auto tc = dscsynth::calls()[0];
    const auto bits = vibe::dsc::build::transmission(tc.syms, tc.exp, 200);
    const double rate = 96000;
    for (int lsb = 0; lsb < 2; ++lsb)
        for (double gdb : { -40.0, 0.0, 30.0 }) {
            const double sb = lsb ? -1.0 : 1.0;
            auto sig = dscIq(bits, rate, 5000.0 + sb * 1700.0);   // the dial 5 kHz above centre; the call 1.7 kHz in the sideband
            std::mt19937 rng(7);
            std::normal_distribution<float> nz(0.f, 1.f);
            const float g = (float)std::pow(10.0, gdb / 20.0);
            // SNR in 3 kHz ≈ 10 dB: noise σ per rail at 96 kS/s
            const float sigma = (float)std::sqrt(1.0 / (std::pow(10.0, 10.0 / 10.0) * 3000.0 / rate) / 2.0);
            std::vector<cf32> x(sig.size() + 96000);
            for (size_t i = 0; i < x.size(); ++i) {
                cf32 v(sigma * nz(rng), sigma * nz(rng));
                if (i >= 48000 && i - 48000 < sig.size()) v += sig[i - 48000];
                x[i] = g * v;
            }
            Chan c; c.dec = "dsc"; c.dial = 5000.0; c.lsb = lsb != 0;
            c.start(rate, 0.0, 2700.0);
            for (size_t o = 0; o < x.size(); o += 4096) c.rx.feed(x.data() + o, (int)std::min<size_t>(4096, x.size() - o));
            CHECK(c.nB == 1, "%s at %+.0f dB: IQ decoded %lu calls, not 1", lsb ? "LSB" : "USB", gdb, c.nB);
            if (gdb == 0.0) CHECK(c.nA == 1, "%s at 0 dB: audio decoded %lu calls, not 1", lsb ? "LSB" : "USB", c.nA);
            CHECK(c.tapRate > 0 && c.tapRate < 24000, "the tap at %.1f S/s", c.tapRate);
        }

    /* ★★ b101 SELCAL on the tap, on 45 min of real IQ (Shannon Aeradio 4651 kHz, RX888, 2026-12-02 18:26:35 UTC, raw u8 at
     *  48 kS/s centred on the dial — ~/VibeSDR-test-audio/selcal-shannon, README there; never in git: 259 MB of a real
     *  capture; SELCAL_CU8 overrides). Fourteen calls, found by an independent tone-pair analysis and checked by eye: every
     *  one, at its time, and nothing else. GS-CR and FK-EL are weak (tones 10-15 dB over the floor): the tap missed both
     *  until purity was read above the noise (selcal_decoder.cpp purity_). JR-AQ twice 2.6 s apart is reported once. */
    std::printf("3. SELCAL on the tap: Shannon 4651 kHz, 45 min of real IQ\n");
    {
        const char* env = std::getenv("SELCAL_CU8");
        const std::string path = env ? std::string(env) : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") +
            "/VibeSDR-test-audio/selcal-shannon/shannon_4651_20261202T182634Z.cu8";
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) std::printf("   (not run: %s is not on this machine)\n", path.c_str());
        else {
            struct Want { double t; const char* code; };
            static const Want want[] = { {5.5, "DQ-CP"}, {79.5, "ES-CQ"}, {139.9, "GJ-CR"}, {288.1, "EH-QR"}, {342.7, "GJ-CR"},
                {466.3, "JR-AQ"}, {671.1, "JR-AQ"}, {1022.6, "AG-MQ"}, {1180.0, "FK-EL"}, {1413.8, "EL-DF"}, {1825.1, "GS-CR"},
                {1978.4, "DQ-CG"}, {2041.5, "LP-QR"}, {2316.6, "DK-QR"} };
            const int nWant = (int)(sizeof want / sizeof want[0]);
            Chan c; c.dec = "selcal"; c.dial = 4651000.0;
            std::vector<std::pair<double, std::string>> got;
            c.start(48000.0, 4651000.0, 2700.0);
            c.cB_->onCode = [&](const vibe::SelcalDecoder::Code& k) { got.emplace_back(g_fileSec, k.code); };
            c.cA_->onCode = nullptr;
            std::vector<uint8_t> b8(2 * 16384);
            std::vector<cf32> z(16384);
            g_fileSec = 0;
            for (;;) {
                const size_t r = std::fread(b8.data(), 2, 16384, f);
                if (r == 0) break;
                for (size_t i = 0; i < r; ++i) z[i] = cf32((b8[2 * i] - 127.5f) / 127.5f, (b8[2 * i + 1] - 127.5f) / 127.5f);
                c.rx.feed(z.data(), (int)r);
                g_fileSec += (double)r / 48000.0;
            }
            std::fclose(f);
            int found = 0, extra = 0;
            for (const auto& g : got) {
                bool ok = false;
                for (int i = 0; i < nWant; ++i) if (g.second == want[i].code && std::fabs(g.first - want[i].t) < 3.0) ok = true;
                if (ok) ++found; else { ++extra; std::printf("   unexpected %s at %.1f s\n", g.second.c_str(), g.first); }
            }
            for (int i = 0; i < nWant; ++i) {
                bool ok = false;
                for (const auto& g : got) if (g.second == want[i].code && std::fabs(g.first - want[i].t) < 3.0) ok = true;
                if (!ok) std::printf("   missed %s at %.1f s\n", want[i].code, want[i].t);
            }
            std::printf("   %d of %d calls, %d other codes\n", found, nWant, extra);
            CHECK(found == nWant && extra == 0, "SELCAL on the tap: %d of %d calls, %d other codes", found, nWant, extra);
        }
    }
}

int main(int argc, char** argv) {
    if (argc > 1) return fileRun(argc, argv);
    synthetic();
    std::printf("test-iq-decoders: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
