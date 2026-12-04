// test-nr-client-match.cpp — ★★★ b101 CLIENT NR (after Opus, driven by the values the server sends with each frame) against
// the server's NR (before Opus, driven by the exact per-block values), on off-air recordings through the REAL receive chain.
//
// Stuart listened to the A/B (~/Desktop/NR-listening/10_client_vs_server, 12-02): "client side nr agc aware is fine … it's
// potentially slightly louder on the agc aware one". This holds the SHIPPED protocol to that A/B: not the ideal "client told
// every block exactly", but what vibe_nr_side.h really carries — one set of values per 20 ms Opus packet (those of the
// last block that went into it), quantised to 0.01 dB, through the server's own encoder (vibe::OpusAudioEncoder: 64 kb/s,
// stereo-wrapped mono, complexity 6) and a libopus decode, as the apps and the page do.
//   S = the server path:  block → [AM trim] → VoiceNR(exact values) → int16 → Opus → decode
//   C = the client path:  block → [AM trim] → int16 → Opus → decode → per packet VoiceNR(the packet's values)
//   R = Opus alone (no NR) — the reference for "noise removed"
// Held to: noise removed never more than 0.3 dB short of S (it measures 0.1–1.1 dB DEEPER — the codec's order, see below),
// the musical-noise (warble) figure ≤ S's (+0.02 for rounding), C never above 0 dBFS. Pauses = the A/B's "signal-free"
// frames (the quietest 20 % with no louder frame within ±0.16 s); speech = the loudest 30 %. The LEVEL difference is MEASURED AND REPORTED, not trimmed (Stuart 12-02: "slightly
// louder is better") — it fails only beyond ±1 dB, which would be a fault, not a preference.
// Also: ★ blind NR (no values — setInputGainDb(0), no carrier) is shown to remove less noise on AGC'd SSB — the reason the
// clients refuse to run without the values.
//
// Input: ~/VibeSDR-test-audio/offair-2026-12-02/*.u8 (or VIBE_NR_IQ=dir) — NOT RUN (exit 3) without them. SILENT.
#ifndef VIBE_HAVE_OPUS
#include <cstdio>
int main(int, char**) { std::printf("   NOT RUN — no libopus (run-tests.sh looks in VIBE_DEPS, the Mac deps prefix, Homebrew, /usr)\n"); return 3; }
#else
#include "vibedsp.h"
#include "voice_clean.h"
#include "opus_audio_encoder.h"
#include "vibe_nr_side.h"
#include "decoders/auto_notch.h"
#include "third_party/pffft/pffft.h"
#include <opus/opus.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
static int fails = 0, checks = 0;
static void ok(bool c, const std::string& what) { checks++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what.c_str()); if (!c) fails++; }

struct Block { int n; float gain, carrier, snr; };
struct Sink { std::vector<float> mono; std::vector<Block> blocks; RxPipeline* p = nullptr; float snr = NAN; };
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* s = (Sink*)c;
    for (int i = 0; i < frames; ++i) s->mono.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
    s->blocks.push_back({ frames, s->p->audioGainDb(), s->p->carrierDb(), s->snr });
}

/** nr_replay's chain (tools/nr-replay): the per-listener defaults, and sig.snr as the server computes it. */
static bool replay(const std::string& file, M mode, double bw, double dialOff, double secs, Sink& s, double startSec = 0) {
    FILE* f = std::fopen(file.c_str(), "rb"); if (!f) return false;
    std::fseek(f, (long)(startSec * 96000), SEEK_SET);
    std::vector<unsigned char> raw((size_t)(secs * 96000));
    raw.resize(std::fread(raw.data(), 1, raw.size(), f)); std::fclose(f);
    const int rate = 48000;
    std::vector<cf32> z(raw.size() / 2);
    for (size_t i = 0; i < z.size(); ++i) z[i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
    RxPipeline::Callbacks cb; cb.ctx = &s; cb.audio = audioCb;
    RxPipeline p; p.setMeasureThread(false); s.p = &p;
    p.start(rate, 1024, 10.0, 48000, cb);
    p.setAmAutoBandwidth(false);
    p.setTune(dialOff, mode, bw);
    const int NF = 4096; ComplexFFT fft(NF); std::vector<cf32> fin(NF), fout(NF); std::vector<float> avg(NF, 0.0f), win(NF);
    for (int k = 0; k < NF; ++k) win[k] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / NF));
    float floorDb = NAN; bool haveAvg = false;
    const double binHz = (double)rate / NF;
    for (size_t i = 0; i < z.size(); i += rate / 50) {
        if (i + rate / 50 >= (size_t)NF) {
            const size_t a = i + rate / 50 - NF;
            for (int k = 0; k < NF; ++k) fin[k] = (a + k < z.size() ? z[a + k] : cf32(0, 0)) * win[k];
            fft.forward(fin.data(), fout.data());
            for (int k = 0; k < NF; ++k) { const float pw = std::norm(fout[k]); avg[k] = haveAvg ? 0.75f * avg[k] + 0.25f * pw : pw; }
            haveAvg = true;
            auto binOf = [&](double hz) { int b = (int)std::lround(hz / binHz); return (b % NF + NF) % NF; };
            const int hw2 = std::max(1, (int)(bw / 2.0 / binHz));
            double lin = 0; for (int o = -hw2; o <= hw2; ++o) lin += avg[binOf(dialOff + o * binHz)];
            std::vector<float> ws;
            for (int k = -NF / 2 + NF / 16; k < NF / 2 - NF / 16; k += 2) {
                const double hz = k * binHz;
                if (std::fabs(hz - dialOff) <= (hw2 + 1) * binHz) continue;
                ws.push_back(10.0f * std::log10(avg[binOf(hz)] + 1e-30f));
            }
            std::nth_element(ws.begin(), ws.begin() + ws.size() / 10, ws.end());
            const float fNow = ws[ws.size() / 10];
            floorDb = std::isfinite(floorDb) ? std::min(fNow, floorDb + 0.02f) : fNow;
            const double nLin = (2 * hw2 + 1) * std::pow(10.0, (floorDb + 4.5) / 10.0);
            s.snr = (float)std::max(0.0, 10.0 * std::log10(lin / nLin));
        }
        p.feed(z.data() + i, (int)std::min<size_t>(rate / 50, z.size() - i));
    }
    p.stop();
    return !s.mono.empty();
}

static int16_t i16(float v) { const long s = std::lround(v * 32767.0f); return (int16_t)(s < -32768 ? -32768 : (s > 32767 ? 32767 : s)); }

/** The server's encode (stereo-wrapped mono, 64 kb/s) and a client's decode (L). Out: aligned to the input (lookahead
 *  trimmed). pktEnd: for each packet, the input sample index at which the encoder emitted it (= the end of its frame). */
static std::vector<float> opusRoundTrip(const std::vector<float>& x, const std::vector<Block>& blocks, std::vector<size_t>* pktEndBlock) {
    vibe::OpusAudioEncoder enc; enc.setBitrate(64000);
    int err = 0; OpusDecoder* dec = opus_decoder_create(48000, 2, &err);
    std::vector<float> out; out.reserve(x.size() + 960);
    size_t pos = 0;
    for (size_t b = 0; b < blocks.size(); ++b) {
        const int n = blocks[b].n;
        std::vector<int16_t> st((size_t)n * 2);
        for (int i = 0; i < n; ++i) { st[2 * i] = st[2 * i + 1] = i16(x[pos + i]); }
        pos += (size_t)n;
        std::vector<std::vector<uint8_t>> pk;
        enc.encode(st.data(), n, 2, pk);
        for (auto& p : pk) {
            int16_t pcm[960 * 2];
            const int nd = opus_decode(dec, p.data(), (int)p.size(), pcm, 960, 0);
            for (int i = 0; i < nd; ++i) out.push_back(pcm[2 * i] / 32768.0f);
            if (pktEndBlock) pktEndBlock->push_back(b);   // ★ the values sent WITH this packet: block b's (vibe_nr_side.h)
        }
    }
    opus_decoder_destroy(dec);
    return out;
}

struct Cond { const char* name; float strength; bool autoOn; };
struct Metrics { double levelDb, removedDb, ff, peak; };

/** Frame powers (20 ms) and the warble figure (A/B meas.py: 1024 Hann, hop 512, per-bin log power, consecutive
 *  signal-free frames, std of the change / √2, in band). `quiet` = the reference's quietest 20 %. */
static double framePow(const std::vector<float>& x, size_t a, size_t n) { double e = 0; for (size_t i = a; i < a + n && i < x.size(); ++i) e += (double)x[i] * x[i]; return e / n; }

static double warble(const std::vector<float>& x, const std::vector<char>& quietFft, int lo, int hi) {
    const int N = 1024, H = 512;
    PFFFT_Setup* setup = pffft_new_setup(N, PFFFT_REAL);
    float* in = (float*)pffft_aligned_malloc(N * 4); float* outp = (float*)pffft_aligned_malloc(N * 4);
    std::vector<float> win(N); for (int k = 0; k < N; ++k) win[k] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / N));
    const int b0 = lo * N / 48000, b1 = hi * N / 48000;
    std::vector<double> prev(b1 - b0 + 1); bool havePrev = false;
    double s = 0, s2 = 0; long cnt = 0;
    for (size_t f = 0; (f * H + N) <= x.size() && f < quietFft.size(); ++f) {
        if (!quietFft[f]) { havePrev = false; continue; }
        for (int k = 0; k < N; ++k) in[k] = x[f * H + k] * win[k];
        pffft_transform_ordered(setup, in, outp, nullptr, PFFFT_FORWARD);
        std::vector<double> cur(b1 - b0 + 1);
        for (int b = b0; b <= b1; ++b) { const double re = outp[2 * b], im = outp[2 * b + 1]; cur[b - b0] = 10 * std::log10(re * re + im * im + 1e-20); }
        if (havePrev) for (size_t i = 0; i < cur.size(); ++i) { const double d = cur[i] - prev[i]; s += d; s2 += d * d; cnt++; }
        prev = cur; havePrev = true;
    }
    pffft_aligned_free(in); pffft_aligned_free(outp); pffft_destroy_setup(setup);
    if (cnt < 2) return NAN;
    const double m = s / cnt;
    return std::sqrt(std::max(0.0, s2 / cnt - m * m)) / std::sqrt(2.0);
}

/** ★ `--replay DIR STRENGTH AUTO NR NOTCH`: the native engine on frames a browser tapped (scripts/test-web-client-nr-e2e.mjs) —
 *  DIR/in.f32 (the frames, back to back), DIR/side.f32 (per frame: samples, gain, carrier, snr, flags) → DIR/native.f32,
 *  driven exactly as web/wasm/voicenr_wasm.cpp drives it (notch → NR, the frame's values first). */
static int replayTap(int argc, char** argv) {
    if (argc < 7) return 2;
    const std::string d = argv[2];
    const float st = (float)std::atof(argv[3]); const bool au = std::atoi(argv[4]) != 0, doNr = std::atoi(argv[5]) != 0, doNotch = std::atoi(argv[6]) != 0;
    auto rd = [](const std::string& p) { std::vector<float> v; FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return v;
        std::fseek(f, 0, SEEK_END); v.resize((size_t)std::ftell(f) / 4); std::fseek(f, 0, SEEK_SET); v.resize(std::fread(v.data(), 4, v.size(), f)); std::fclose(f); return v; };
    std::vector<float> x = rd(d + "/in.f32"), sd = rd(d + "/side.f32");
    VoiceNR nr(48000); vibe::AutoNotch an; float lastSt = -1;
    size_t pos = 0;
    for (size_t q = 0; q + 4 < sd.size() && pos < x.size(); q += 5) {
        const int n = (int)sd[q];
        const int fl = (int)sd[q + 4];
        if (st != lastSt) { nr.setStrength(st); lastSt = st; }
        nr.setAuto(au); nr.setInputGainDb(sd[q + 1]); nr.setCarrierDb(sd[q + 2]); nr.setChannelSnrDb(sd[q + 3]); nr.setBroadcastHint(fl & 1);
        if (doNotch && !(fl & 8)) an.process(x.data() + pos, n);
        if (doNr && !(fl & 4)) nr.process(x.data() + pos, n);
        pos += (size_t)n;
    }
    FILE* o = std::fopen((d + "/native.f32").c_str(), "wb"); if (!o) return 1;
    std::fwrite(x.data(), 4, pos, o); std::fclose(o);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--replay") return replayTap(argc, argv);
    const char* home = std::getenv("HOME");
    const std::string dir = std::getenv("VIBE_NR_IQ") ? std::getenv("VIBE_NR_IQ") : std::string(home ? home : "") + "/VibeSDR-test-audio/offair-2026-12-02";
    struct Case { const char* name; const char* file; M mode; double bw, off; bool am; int lo, hi; };
    const Case cases[] = {
        { "Shannon VOLMET 5505 USB", "volmet-5505.u8", M::SSB_USB, 2700, 0, false, 300, 2700 },
        { "60 m QSO 5398.5 USB",     "ssb-5399.u8",    M::SSB_USB, 2700, -500, false, 300, 2700 },
        { "AM 6150 SAM (fades)",     "am-6150.u8",     M::SAM, 10000, 0, true, 100, 4500 },
    };
    const Cond conds[] = { { "75 % (1.4)", 1.4f, false }, { "Adaptive 75 %", 1.4f, true }, { "100 % (2.0)", 2.0f, false } };
    { FILE* f = std::fopen((dir + "/" + cases[0].file).c_str(), "rb"); if (!f) { std::printf("   NOT RUN — no off-air IQ in %s\n", dir.c_str()); return 3; } std::fclose(f); }

    double worstLevel = 0, sumLevel = 0; int nLevel = 0;
    for (const Case& cs : cases) {
        Sink s;
        if (!replay(dir + "/" + cs.file, cs.mode, cs.bw, cs.off, 240.0, s)) { ok(false, std::string("replay ") + cs.file); continue; }
        // ★ the shared path's AM trim (audioGain 0.5), applied before NR on every stream (onAudioFxPerListener)
        const float trim = cs.am ? 0.5f : 1.0f;
        std::vector<float> x(s.mono.size()); for (size_t i = 0; i < x.size(); ++i) x[i] = s.mono[i] * trim;
        std::vector<size_t> pktBlock;
        const std::vector<float> R = opusRoundTrip(x, s.blocks, &pktBlock);
        std::printf("── %s — %.0f s, %zu blocks, %zu packets ──\n", cs.name, x.size() / 48000.0, s.blocks.size(), pktBlock.size());
        for (const Cond& cd : conds) {
            // S: the server's NR on the exact per-block values, then Opus
            std::vector<float> xs = x;
            { VoiceNR nr(48000); nr.setStrength(cd.strength); size_t pos = 0;
              for (const Block& b : s.blocks) {
                  nr.setBroadcastHint(cs.am); nr.setInputGainDb(b.gain); nr.setCarrierDb(b.carrier); nr.setAuto(cd.autoOn); nr.setChannelSnrDb(b.snr);
                  nr.process(xs.data() + pos, b.n); pos += (size_t)b.n; } }
            const std::vector<float> S = opusRoundTrip(xs, s.blocks, nullptr);
            // C: Opus, then the client's NR per packet on the values that packet carried (quantised as on the wire)
            auto client = [&](bool told) {
                std::vector<float> c = R;
                VoiceNR nr(48000); nr.setStrength(cd.strength);
                for (size_t k = 0; k < pktBlock.size() && (k + 1) * 960 <= c.size(); ++k) {
                    const Block& b = s.blocks[pktBlock[k]];
                    vibe::nrside::Side sd; sd.gainDb = b.gain; sd.carrierDb = b.carrier; sd.snrDb = b.snr;
                    uint8_t w[vibe::nrside::kSideLen]; vibe::nrside::pack(sd, w); vibe::nrside::Side rx; vibe::nrside::unpack(w, vibe::nrside::kSideLen, rx);
                    nr.setBroadcastHint(cs.am); nr.setAuto(cd.autoOn); nr.setChannelSnrDb(rx.snrDb);
                    if (told) { nr.setInputGainDb(rx.gainDb); nr.setCarrierDb(rx.carrierDb); } else { nr.setInputGainDb(0); nr.setCarrierDb(NAN); }
                    nr.process(c.data() + k * 960, 960);
                }
                return c;
            };
            const std::vector<float> C = client(true), Cb = client(false);
            // align R with the NR'd outputs (one NR frame of latency)
            const int lat = VoiceNR(48000).latency();
            std::vector<float> Ra(R.size(), 0.0f); for (size_t i = (size_t)lat; i < R.size(); ++i) Ra[i] = R[i - lat];
            const size_t n = std::min({ S.size(), C.size(), Ra.size() });
            const size_t F = 960; std::vector<double> pr; for (size_t a = 48000 * 2; a + F <= n; a += F) pr.push_back(framePow(Ra, a, F));
            std::vector<double> sorted = pr; std::sort(sorted.begin(), sorted.end());
            const double q20 = sorted[sorted.size() / 5], q70 = sorted[sorted.size() * 7 / 10];
            // ★ signal-free as the A/B defined it: in the quietest 20 % AND no louder frame within ±0.16 s (8 frames)
            std::vector<char> sf(pr.size(), 0);
            for (size_t i = 8; i + 8 < pr.size(); ++i) { bool q = true; for (size_t j = i - 8; j <= i + 8 && q; ++j) q = pr[j] <= q20; sf[i] = q; }
            auto meas = [&](const std::vector<float>& y) {
                double ps = 0, pq = 0, rq = 0; int ns = 0, nq = 0; double pk = 0;
                for (size_t i = 0; i < pr.size(); ++i) {
                    const size_t a = 48000 * 2 + i * F;
                    if (pr[i] >= q70) { ps += framePow(y, a, F); ns++; }
                    if (sf[i]) { pq += framePow(y, a, F); rq += pr[i]; nq++; }
                }
                for (size_t i = 48000 * 2; i < n; ++i) pk = std::max(pk, (double)std::fabs(y[i]));
                // the warble figure over the FFT frames whose 20 ms frame is in the quietest 20 %
                std::vector<char> quiet; for (size_t f = 0; f * 512 + 1024 <= n; ++f) {
                    const size_t a = f * 512; const long fi = ((long)a - 48000 * 2) / (long)F;
                    quiet.push_back(fi >= 0 && fi + 1 < (long)pr.size() && sf[(size_t)fi] && sf[(size_t)fi + 1]);
                }
                Metrics m; m.levelDb = 10 * std::log10(ps / std::max(1, ns)); m.removedDb = 10 * std::log10(pq / std::max(rq, 1e-30));
                m.ff = warble(y, quiet, cs.lo, cs.hi); m.peak = pk; return m;
            };
            const Metrics ms = meas(S), mc = meas(C), mb = meas(Cb), mr = meas(Ra);
            if (std::getenv("NRM_DEBUG")) {   // the server's NR with NO codec (A/B "R"), aligned like the rest
                std::vector<float> U(xs.size() + 312, 0.0f); for (size_t i = 0; i < xs.size(); ++i) U[i + 312] = xs[i];
                const Metrics mu = meas(U);
                std::printf("      [debug] server NR, no codec: level %+.2f vs S, removed %.2f, warble %.3f\n", mu.levelDb - ms.levelDb, mu.removedDb, mu.ff);
            }
            const double dl = mc.levelDb - ms.levelDb;
            worstLevel = std::max(worstLevel, std::fabs(dl)); sumLevel += dl; nLevel++;
            std::printf("   %-14s level C−S %+5.2f dB | removed S %6.2f C %6.2f blind %6.2f dB | warble S %.3f C %.3f (Opus alone %.3f) | peak C %.3f\n",
                        cd.name, dl, ms.removedDb, mc.removedDb, mb.removedDb, ms.ff, mc.ff, mr.ff, mc.peak);
            char w[200];
            // ★ MEASURED 2026-12-03: the client removes 0.1–1.1 dB MORE in the pauses than the server path, never less. That is
            //   the codec's order, not the values: the server's own NR with no codec (NRM_DEBUG=1) sits on the other side of
            //   S, and Opus re-codes S's NR'd residual (CELT keeps band energies) where C's NR acts last. So: never more than
            //   0.3 dB LESS noise removed than the server (the A/B's tolerance, the direction a listener would hear as
            //   "weaker"), and at most 1.5 dB more.
            std::snprintf(w, sizeof w, "%s %s: noise removed no less than the server's −0.3 dB, ≤ 1.5 dB more (%.2f vs %.2f)", cs.name, cd.name, mc.removedDb, ms.removedDb);
            ok(mc.removedDb <= ms.removedDb + 0.3 && mc.removedDb >= ms.removedDb - 1.5, w);
            std::snprintf(w, sizeof w, "%s %s: warble ≤ the server's (%.3f vs %.3f)", cs.name, cd.name, mc.ff, ms.ff);
            ok(mc.ff <= ms.ff + 0.02, w);
            std::snprintf(w, sizeof w, "%s %s: never over 0 dBFS (peak %.3f)", cs.name, cd.name, mc.peak);
            ok(mc.peak <= 1.0, w);
            std::snprintf(w, sizeof w, "%s %s: level within ±1 dB (measured %+.2f — reported, not trimmed)", cs.name, cd.name, dl);
            ok(std::fabs(dl) <= 1.0, w);
            if (!cs.am && !cd.autoOn && cd.strength >= 2.0f) {
                std::snprintf(w, sizeof w, "%s: ★ blind NR (no values) removes less noise than told (%.2f vs %.2f) — why the clients refuse it", cs.name, mb.removedDb, mc.removedDb);
                ok(mb.removedDb > mc.removedDb, w);
            }
        }
    }
    /* ★★★ THE AUTO NOTCH, CLIENT-SIDE (Stuart 12-03: "move it client-side alongside NR … notch → NR, the server's order").
     *  UVB-76 at 4625 kHz, 600–720 s: the buzzer's comb plus, at 647–657 s, a steady carrier on 4625.000 (a 1 kHz tone at
     *  the 4624.0 USB dial). S = notch [→ NR] → Opus, C = Opus → notch [→ NR] per packet. Held to: the tone removed as
     *  deeply (the 1 kHz bin's power during the carrier, within 1 dB of S's), the overall level within ±0.2 dB. */
    {
        const std::string bz = std::string(home ? home : "") + "/VibeSDR-test-audio/nr-buzzer-wefax-2026-12-02/buzzer_4625000_48000.cu8";
        Sink s;
        if (!replay(bz, M::SSB_USB, 2700, -1000, 120.0, s, 600.0)) std::printf("   (notch rows NOT RUN — no %s)\n", bz.c_str());
        else {
            const std::vector<float>& x = s.mono;
            std::vector<size_t> pktBlock;
            const std::vector<float> R = opusRoundTrip(x, s.blocks, &pktBlock);
            std::printf("── auto notch: UVB-76 4625 kHz + a steady carrier (1 kHz) — %.0f s ──\n", x.size() / 48000.0);
            for (int withNr = 0; withNr < 2; ++withNr) {
                std::vector<float> xs = x;
                { vibe::AutoNotch an; VoiceNR nr(48000); nr.setStrength(1.4f); size_t pos = 0;
                  for (const Block& b : s.blocks) {
                      an.process(xs.data() + pos, b.n);                       // ★ notch FIRST, then NR — the server's order
                      if (withNr) { nr.setInputGainDb(b.gain); nr.setCarrierDb(b.carrier); nr.setChannelSnrDb(b.snr); nr.process(xs.data() + pos, b.n); }
                      pos += (size_t)b.n; } }
                const std::vector<float> S = opusRoundTrip(xs, s.blocks, nullptr);
                std::vector<float> C = R;
                { vibe::AutoNotch an; VoiceNR nr(48000); nr.setStrength(1.4f);
                  for (size_t k = 0; k < pktBlock.size() && (k + 1) * 960 <= C.size(); ++k) {
                      const Block& b = s.blocks[pktBlock[k]];
                      an.process(C.data() + k * 960, 960);
                      if (withNr) { nr.setInputGainDb(b.gain); nr.setCarrierDb(b.carrier); nr.setChannelSnrDb(b.snr); nr.process(C.data() + k * 960, 960); }
                  } }
                // the 1 kHz tone during the carrier (649–656 s = 49–56 s into the window), Goertzel over 0.5 s pieces
                auto tone = [&](const std::vector<float>& y) {
                    double e = 0; const double w = 2 * M_PI * 1000.0 / 48000.0, c = 2 * std::cos(w);
                    for (size_t a = 49 * 48000; a + 24000 <= 56 * 48000 && a + 24000 <= y.size(); a += 24000) {
                        double s0 = 0, s1 = 0, s2 = 0;
                        for (size_t i = a; i < a + 24000; ++i) { s0 = y[i] + c * s1 - s2; s2 = s1; s1 = s0; }
                        e += s1 * s1 + s2 * s2 - c * s1 * s2;
                    }
                    return 10 * std::log10(e + 1e-30);
                };
                auto level = [&](const std::vector<float>& y) { double e = 0; size_t n = 0; for (size_t i = 3 * 48000; i < y.size(); ++i) { e += (double)y[i] * y[i]; n++; } return 10 * std::log10(e / std::max<size_t>(1, n)); };
                const double tR = tone(R), tS = tone(S), tC = tone(C), dl = level(C) - level(S);
                double pk = 0; for (float v : C) pk = std::max(pk, (double)std::fabs(v));
                std::printf("   %-12s tone 1 kHz: Opus alone %.1f, S %+.1f dB, C %+.1f dB (vs Opus alone) | level C−S %+.2f dB | peak C %.3f\n",
                            withNr ? "notch + NR" : "notch", tR, tS - tR, tC - tR, dl, pk);
                char w[200];
                std::snprintf(w, sizeof w, "notch%s: the steady tone removed as deeply client-side (C %+.1f vs S %+.1f dB)", withNr ? " + NR" : "", tC - tR, tS - tR);
                ok(tS - tR < -10 && tC - tS <= 1.0, w);
                std::snprintf(w, sizeof w, "notch%s: level within ±0.2 dB (%+.2f), peak ≤ 0 dBFS (%.3f)", withNr ? " + NR" : "", dl, pk);
                ok(std::fabs(dl) <= 0.2 && pk <= 1.0, w);
            }
        }
    }
    std::printf("LEVEL client − server: mean %+.2f dB, worst |%.2f| dB over %d conditions\n", sumLevel / std::max(1, nLevel), worstLevel, nLevel);
    std::printf("nr client match: %d/%d\n", checks - fails, checks);
    return fails ? 1 : 0;
}
#endif
