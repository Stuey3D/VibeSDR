// hfdlbench.cpp — hfdl-gain (12-11): our HFDL decoder (hfdlx.h = vibe_hfdl.h + experiment switches) over raw CU8 IQ,
// every burst and every message as a JSON line, so runs with different switches can be compared on the same IQ.
//
//   hfdlbench <file.cu8> <rateHz> <centreHz> <dialHz>... > out.jsonl
//   env: HX_ITER=n (data-aided passes)  HX_ALWAYS=1 (even when the first pass was good)  HX_BIDIR=1 (forward+backward
//        equaliser)  HX_CLIP=x (LLR clip at x × mean |LLR|)  HX_MUIT=x (step size × x in the data-aided passes)
//        HX_MU / HX_TAPS / HX_PLLA / HX_PLLB / HX_SEG (the shipped Tuning)  HX_DUMP=path (per burst: equalised symbols, windows, noise, decoded bits — the NN's data)
//   Build: tools/hfdl-gain/build.sh
#include "hfdlx.h"
#include "vibe_avi_tx.h"   // the synthetic transmitter (--sens)
#include <random>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using vibehfdlx::cf32;

static std::string esc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20 || c >= 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}
static std::string m1json() {   // hfdl-gain2: the eight M1 scores, both metrics
    std::string o = ",\"seg\":[";
    char b[16];
    for (int m = 0; m < 8; ++m) { std::snprintf(b, sizeof b, "%s%.3f", m ? "," : "", vibehfdlx::m1log().seg[m]); o += b; }
    o += "],\"cm\":[";
    for (int m = 0; m < 8; ++m) { std::snprintf(b, sizeof b, "%s%.3f", m ? "," : "", vibehfdlx::m1log().coh[m]); o += b; }
    return o + "]";
}
static double envf(const char* k, double d) { const char* v = std::getenv(k); return v ? std::atof(v) : d; }

/** --sens mode echoDb trials: decoded fraction against SNR, synthetic bursts (vibe_avi_tx.h), the switches as set. */
static int sens(int mode, double echo, int trials) {
    for (double snr = envf("HX_SNR0", -13); snr <= envf("HX_SNR1", -4); snr += 1) {
        int ok = 0;
        for (int i = 0; i < trials; ++i) {
            const uint32_t seed = uint32_t(i * 7919 + int(snr * 100) + 50000);
            std::mt19937 rng(seed);
            char flt[7]; std::snprintf(flt, sizeof flt, "TST%03u", seed % 1000);
            auto mp = vibeavitx::hfdlPerfMpdu(int(seed % 200) + 1, 6, flt, 51.5, -1.25);
            std::vector<cf32> sym, x;
            vibeavitx::hfdlSymbols(mode, mp, sym);
            vibeavitx::hfdlModulate(sym, x, 3.0 + (i % 7) * 4.0, snr, echo, echo > -90 ? 5 : 0, rng);
            vibehfdlx::Demod d(vibehfdlx::kWorkRate);
            int good = 0;
            auto out = [&](const vibehfdlx::Message& m) { if (m.flight == flt) ++good; };
            for (size_t o = 0; o < x.size(); o += 4096) d.feed(x.data() + o, int(std::min<size_t>(4096, x.size() - o)), out);
            std::vector<cf32> z(4096, cf32(0, 0));
            for (int k = 0; k < 10; ++k) d.feed(z.data(), 4096, out);
            ok += good > 0;
        }
        std::printf("SNR %+3.0f dB: %3d of %d\n", snr, ok, trials);
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--sens")) {
        auto& X = vibehfdlx::exp();
        X.iter = int(envf("HX_ITER", 0)); X.bidir = envf("HX_BIDIR", 0) != 0; X.multi = int(envf("HX_MULTI", 0));
        X.cohDet = envf("HX_COHDET", 0) != 0; X.cohQ = float(envf("HX_COHQ", 0.55)); X.cohGate = float(envf("HX_COHGATE", 0));
        X.fres = envf("HX_FRES", 0) != 0; X.fresHz = float(envf("HX_FRESHZ", 250)); X.fresCoh = float(envf("HX_FRESCOH", 0)); X.fresM1 = float(envf("HX_FRESM1", 0));
        return sens(argc > 2 ? std::atoi(argv[2]) : 0, argc > 3 ? std::atof(argv[3]) : -99, argc > 4 ? std::atoi(argv[4]) : 40);
    }
    if (argc < 5) { std::fprintf(stderr, "usage: hfdlbench file.cu8 rate centre dial...\n"); return 2; }
    auto& X = vibehfdlx::exp();
    X.iter = int(envf("HX_ITER", 0)); X.always = envf("HX_ALWAYS", 0) != 0; X.bidir = envf("HX_BIDIR", 0) != 0;
    X.clip = float(envf("HX_CLIP", 0)); X.ddOff = envf("HX_DDOFF", 0) != 0; X.multi = int(envf("HX_MULTI", 0)); X.pairSlack = int(envf("HX_SLACK", 0)); X.cohDet = envf("HX_COHDET", 0) != 0; X.cohQ = float(envf("HX_COHQ", 0.55)); X.cohGate = float(envf("HX_COHGATE", 0)); X.m1Min = float(envf("HX_M1MIN", 0.3)); X.m1Ratio = float(envf("HX_M1RATIO", 1.4)); X.muIter = float(envf("HX_MUIT", 1)); X.fres = envf("HX_FRES", 0) != 0; X.fresHz = float(envf("HX_FRESHZ", 250)); X.fresCoh = float(envf("HX_FRESCOH", 0)); X.fresM1 = float(envf("HX_FRESM1", 0)); X.fresFirst = envf("HX_FRESFIRST", 0) != 0;
    auto& T = vibehfdlx::tuning();
    T.mu = float(envf("HX_MU", T.mu)); T.eqTaps = int(envf("HX_TAPS", T.eqTaps)); T.pllA = float(envf("HX_PLLA", T.pllA)); T.pllB = float(envf("HX_PLLB", T.pllB));
    T.segSigma = envf("HX_SEG", 1) != 0;
    T.minCoh = float(envf("HX_COH", T.minCoh)); T.detQ = float(envf("HX_DETQ", T.detQ)); T.detPair = float(envf("HX_PAIR", T.detPair));
    // HX_TAP=chan,t0,t1,path: that channel's 7200 S/s stream (the decoder's own input) between t0 and t1 s, as cf32
    FILE* tap = nullptr; int tapCh = -1; double tapT0 = 0, tapT1 = 0;
    if (const char* tp = std::getenv("HX_TAP")) {
        char path[512] = {}; std::sscanf(tp, "%d,%lf,%lf,%511s", &tapCh, &tapT0, &tapT1, path); tap = std::fopen(path, "wb");
        vibehfdlx::tapHook() = [&](int c, int64_t n, cf32 v) { const double t = double(n) / vibehfdlx::kWorkRate; if (c == tapCh && t >= tapT0 && t < tapT1) std::fwrite(&v, sizeof v, 1, tap); };
    }
    const char* dumpPath = std::getenv("HX_DUMP");
    FILE* dump = dumpPath ? std::fopen(dumpPath, "wb") : nullptr;
    X.dump = dump ? 1 : 0;
    const char* file = argv[1];
    const double rate = std::atof(argv[2]), centre = std::atof(argv[3]);
    std::vector<double> dial;
    for (int i = 4; i < argc; ++i) dial.push_back(std::atof(argv[i]));
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::perror(file); return 2; }
    vibehfdlx::Receiver rx(rate, centre, dial);
    int kinds[5] = {0}, firstGood = 0, finalGood = 0, lpduFirst = 0, lpduFinal = 0;
    vibehfdlx::burstHook() = [&](const vibehfdlx::BurstRec& r) {
        kinds[r.kind]++;
        lpduFirst += r.firstOk; lpduFinal += r.lpduOk;
        std::printf("{\"b\":1,\"t\":%.2f,\"khz\":%.0f,\"mode\":%d,\"coh\":%.3f,\"m1\":%.3f,\"m1b\":%.3f,\"snr\":%.2f,\"f\":%.1f,\"kind\":%d,\"lall\":%d,\"lok\":%d,\"pass\":%d,\"fok\":%d,\"fkind\":%d,\"resc\":%d,\"hdr\":\"",
                    r.t, r.hz / 1e3, r.mode, r.coh, r.m1, r.m1b, r.snr, r.fHz, r.kind, r.lpduAll, r.lpduOk, r.pass, r.firstOk, r.firstKind, r.rescued);
        for (size_t i = 0; i < 8 && i < r.bytes.size(); ++i) std::printf("%02x", r.bytes[i]);
        std::printf("\"%s}\n", m1json().c_str());
        if (dump) {
            // record: magic, mode, kind, lpduAll, lpduOk, taps, nData, khz, t; then nData cf32 dsyms, nData f32 sigma,
            // nData*taps cf32 windows, nbits u8 bits (nbits = int32 before them), nData cf32 ref, (9+segments) f32 probe errors
            const int32_t hdr[8] = { 0x48464431, r.mode, r.kind, r.lpduAll, r.lpduOk, r.taps, int32_t(r.dsyms.size()), int32_t(r.hz / 1e3) };
            std::fwrite(hdr, 4, 8, dump);
            const double t = r.t; std::fwrite(&t, 8, 1, dump);
            const float snr = r.snr; std::fwrite(&snr, 4, 1, dump);
            std::fwrite(r.dsyms.data(), sizeof(cf32), r.dsyms.size(), dump);
            std::vector<float> sg(r.dsyms.size());
            for (size_t i = 0; i < sg.size(); ++i) sg[i] = r.segSig[i / vibehfdlx::kDataLen];
            std::fwrite(sg.data(), 4, sg.size(), dump);
            std::fwrite(r.win.data(), sizeof(cf32), r.win.size(), dump);
            const int32_t nb = int32_t(r.bits.size()); std::fwrite(&nb, 4, 1, dump);
            std::fwrite(r.bits.data(), 1, r.bits.size(), dump);
            std::fwrite(r.ref.data(), sizeof(cf32), r.ref.size(), dump);   // nData: the re-encoded (sent, if good) data symbols
            std::fwrite(r.segErr.data(), 4, r.segErr.size(), dump);         // the probe errors (9 preamble T + one per segment)
        }
    };
    if (envf("HX_SYNCLOG", 0) != 0)
        vibehfdlx::syncHook() = [](int, double hz, double t, int why, float coh, float m1, float m1b) {
            std::printf("{\"a\":1,\"t\":%.2f,\"khz\":%.0f,\"why\":%d,\"coh\":%.3f,\"m1\":%.3f,\"m1b\":%.3f%s}\n", t, hz / 1e3, why, coh, m1, m1b, why == 3 ? m1json().c_str() : "");
        };
    std::vector<uint8_t> b8(2 * 65536);
    std::vector<cf32> z(65536);
    size_t samples = 0; int nmsg = 0;
    auto onMsg = [&](const vibehfdlx::Message& m) {
        ++nmsg;
        std::printf("{\"m\":1,\"t\":%.2f,\"khz\":%.0f,\"bps\":%d,\"snr\":%.1f,\"down\":%d,\"src\":%d,\"dst\":%d,\"type\":%d,\"icao\":\"%06X\",\"flight\":\"%s\",\"hfnpdu\":%d",
                    m.t, m.hz / 1e3, vibehfdlx::bitRate(m.mode), m.snrDb, m.downlink ? 1 : 0, m.srcId, m.dstId, m.lpduType, m.icao, esc(m.flight).c_str(), m.hfnpdu);
        if (std::isfinite(m.lat)) std::printf(",\"lat\":%.4f,\"lon\":%.4f", m.lat, m.lon);
        if (m.hasAcars) std::printf(",\"acrc\":%d,\"reg\":\"%s\",\"label\":\"%s\",\"msgno\":\"%s\",\"text\":\"%s\"", m.acarsCrcOk ? 1 : 0, esc(m.acars.reg).c_str(),
                                    esc(m.acars.label).c_str(), esc(m.acars.msgNo).c_str(), esc(m.acars.text.substr(0, 60)).c_str());
        std::printf("}\n");
    };
    while (true) {
        const size_t r = std::fread(b8.data(), 2, 65536, f);
        if (!r) break;
        for (size_t i = 0; i < r; ++i) z[i] = cf32((b8[2 * i] - 127.5f) / 127.5f, (b8[2 * i + 1] - 127.5f) / 127.5f);
        samples += r;
        rx.feed(z.data(), r, onMsg);
    }
    // flush: silence past the longest burst
    std::fill(z.begin(), z.end(), cf32(0, 0));
    for (int i = 0; i < int(6 * rate / 65536) + 2; ++i) rx.feed(z.data(), z.size(), onMsg);
    std::fclose(f);
    if (dump) std::fclose(dump);
    if (tap) std::fclose(tap);
    unsigned long long det = 0, noM1 = 0, bursts = 0, rescued = 0;
    for (size_t c = 0; c < rx.channels(); ++c) { const auto& s = rx.demod(c).stats(); det += s.detections; noM1 += s.noM1; bursts += s.bursts; rescued += s.rescued; }
    std::printf("{\"sum\":1,\"sec\":%.0f,\"det\":%llu,\"noM1\":%llu,\"bursts\":%llu,\"rescued\":%llu,\"spduOk\":%d,\"spduBad\":%d,\"hdrOk\":%d,\"hdrBad\":%d,\"lpduFirst\":%d,\"lpduFinal\":%d,\"msgs\":%d}\n",
                samples / rate, det, noM1, bursts, rescued, kinds[1], kinds[2], kinds[3], kinds[4], lpduFirst, lpduFinal, nmsg);
    (void)firstGood; (void)finalGood;
    return 0;
}
