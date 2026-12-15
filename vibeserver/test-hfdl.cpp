// test-hfdl.cpp — V12 HFDL (vibe_hfdl.h), docs/v12/AVIATION.md §HFDL.
//  `test-hfdl --wav <file.wav> <centreHz> [dialHz…]` decodes a REAL 16-bit stereo IQ WAV (UberSDR iq192); with
//  `--ref <file.ref.txt>` it matches what it decoded against the reference transcript (HFDL_DEBUG=1: every burst).
#include "vibe_hfdl.h"
#include "vibe_hfdl_run.h"
#include "vibe_avi_tx.h"   // ★ §5: the listener's decoder on USB audio (the server's "hfdl" decoder)

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using vibehfdl::cf32;

static uint64_t g_digest = 1469598103934665603ull;
static void dig(const void* p, size_t n) { const uint8_t* b = static_cast<const uint8_t*>(p); for (size_t i = 0; i < n; ++i) g_digest = (g_digest ^ b[i]) * 1099511628211ull; }

// ── the transmitter: vibe_avi_tx.h (shared with the benchmark's HFDL row) ──
static std::vector<uint8_t> perfMpdu(int ac, int gs, const char* flight, double lat, double lon) { return vibeavitx::hfdlPerfMpdu(ac, gs, flight, lat, lon); }
static std::vector<float> burstSymbols(int mode, const std::vector<uint8_t>& mpdu, std::vector<cf32>& sym) { return vibeavitx::hfdlSymbols(mode, mpdu, sym); }
static void modulate(const std::vector<cf32>& sym, std::vector<cf32>& out, double fOff, double snrDb, double echoDb, int echoDelay, std::mt19937& rng) {
    vibeavitx::hfdlModulate(sym, out, fOff, snrDb, echoDb, echoDelay, rng);
}
static uint64_t g_rescued = 0;   // ★ hfdl-gain2 preambles the frequency rescue saved (Stats::rescued), summed over synthOnce
static std::vector<float> g_snr;   // ★ beta96 the decoded messages' reported SNR (Message::snrDb), for the table
static int synthOnce(int mode, double snr, double fOff, double echoDb, int echoDelay, uint32_t seed) {
    std::mt19937 rng(seed);
    char flt[7]; std::snprintf(flt, sizeof flt, "TST%03u", seed % 1000);
    auto mp = perfMpdu(int(seed % 200) + 1, 6, flt, 51.5, -1.25);
    std::vector<cf32> sym, x;
    burstSymbols(mode, mp, sym);
    modulate(sym, x, fOff, snr, echoDb, echoDelay, rng);
    vibehfdl::Demod d(vibehfdl::kWorkRate);
    int good = 0;
    for (size_t o = 0; o < x.size(); o += 4096)
        d.feed(x.data() + o, int(std::min<size_t>(4096, x.size() - o)), [&](const vibehfdl::Message& m) {
            if (m.flight == flt && std::fabs(m.lat - 51.5) < 1e-3) { ++good; g_snr.push_back(m.snrDb); }
            dig(m.flight.data(), m.flight.size());
        });
    // the decoder holds a burst until its longest possible end: flush with silence
    std::vector<cf32> z(4096, cf32(0, 0));
    for (int i = 0; i < 10; ++i) d.feed(z.data(), 4096, [&](const vibehfdl::Message& m) { if (m.flight == flt) { ++good; g_snr.push_back(m.snrDb); } });
    g_rescued += d.stats().rescued;
    return good > 0;
}

/* ★ HFDL_TYPECODE=1 (12-02, the clean-room gate, docs/v12/CLEAN-FINAL.md): the LPDU type as its numeric code instead of
 *  its label (labels are each implementation's own words) and every other field of the record too — assigned ID, the
 *  flight's raw bytes, the whole ACARS block — so two builds can be compared byte for byte. */
static bool typeCodeOut() { static const bool v = std::getenv("HFDL_TYPECODE") != nullptr; return v; }
static void printMsg(const vibehfdl::Message& m) {
    std::string label = m.typeName;
    if (typeCodeOut()) { char tb[16]; std::snprintf(tb, sizeof tb, "type %02X", m.lpduType & 0xFF); label = tb; }
    std::printf("%8.2f %.0f kHz %4d bps %c snr %4.1f f %+5.1f | %s %s%d -> %s%d %s", m.t, m.hz / 1e3, vibehfdl::bitRate(m.mode), m.mode < 4 ? 'S' : 'D', m.snrDb, m.freqErrHz,
                m.downlink ? "DN" : "UP", m.downlink ? "AC" : "GS", m.srcId, m.downlink ? "GS" : "AC", m.dstId, label.c_str());
    if (typeCodeOut()) {
        std::printf(" aid %d flen %zu [", m.assignedId, m.flight.size());
        for (unsigned char c : m.flight) std::printf("%02x", c);
        std::printf("]");
        if (m.hasAcars) {
            const auto& a = m.acars;
            std::printf(" acars{ok %d mode %02x ack %02x blk %02x msgno '%s' flt '%s' dl %d more %d raw ", m.acarsCrcOk, a.mode & 0xFF, a.ack & 0xFF, a.blockId & 0xFF,
                        a.msgNo.c_str(), a.flight.c_str(), a.downlink, a.more);
            for (uint8_t c : a.raw) std::printf("%02x", c);
            std::printf(" rep %d lvl %.1f snr %.1f ch %d hz %.0f t %.3f}", a.repaired, a.levelDb, a.snrDb, a.channel, a.hz, a.t);
        }
    }
    if (m.icao) std::printf(" icao %06X", m.icao);
    if (!m.flight.empty()) std::printf(" flt %s", m.flight.c_str());
    if (!std::isnan(m.lat)) std::printf(" pos %.4f %.4f", m.lat, m.lon);
    if (m.hfnpdu >= 0) std::printf(" hfnpdu %02X", m.hfnpdu);
    if (m.hasAcars) { std::string t = m.acars.text; for (auto& c : t) if (c == '\r' || c == '\n') c = ' '; std::printf(" | ACARS%s %s lbl %s | %s", m.acarsCrcOk ? "" : "(BCS bad)", m.acars.reg.c_str(), m.acars.label.c_str(), t.c_str()); }
    std::printf("\n");
}

struct RefMsg { double time; int freqKhz; int rate; std::string flight, reg, label, type, text, icao; int src; bool matched = false; };
static std::string jstr(const std::string& l, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    size_t p = l.find(k); if (p == std::string::npos) return "";
    p += k.size();
    if (l[p] == '"') { size_t e = l.find('"', p + 1); return l.substr(p + 1, e - p - 1); }
    size_t e = l.find_first_of(",}", p); return l.substr(p, e - p);
}

static int wav(int argc, char** argv) {
    // ★ 12-01 `--cu8 file rateHz centreHz [dialHz…]`: the rtl_tcp 8-bit IQ that a server's raw IQ out writes (iqgrab.py,
    //   tools/vsrec) — the same file dumphfdl reads with --sample-format CU8, so the two are compared on the same IQ.
    const bool cu8 = !std::strcmp(argv[1], "--cu8");
    const int a0 = cu8 ? 5 : 4;
    if (argc < a0) { std::fprintf(stderr, "usage: test-hfdl --wav file centreHz [dialHz...] [--ref file]\n       test-hfdl --cu8 file rateHz centreHz [dialHz...]\n"); return 2; }
    const double centre = std::atof(argv[a0 - 1]);
    std::vector<double> dial; std::string refPath;
    for (int i = a0; i < argc; ++i) { if (!std::strcmp(argv[i], "--ref") && i + 1 < argc) refPath = argv[++i]; else dial.push_back(std::atof(argv[i])); }
    std::vector<RefMsg> ref; double refStart = 0;
    if (!refPath.empty()) {
        FILE* rf = std::fopen(refPath.c_str(), "r");
        char line[8192];
        while (rf && std::fgets(line, sizeof line, rf)) {
            std::string l(line);
            if (l.find("\"start\"") != std::string::npos) {
                const std::string s = jstr(l, "start");   // 2026-10-31T21:57:57.451Z
                int Y, Mo, D, h, mi; double sec;
                if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%lfZ", &Y, &Mo, &D, &h, &mi, &sec) == 6) {
                    struct tm tmv{}; tmv.tm_year = Y - 1900; tmv.tm_mon = Mo - 1; tmv.tm_mday = D; tmv.tm_hour = h; tmv.tm_min = mi; tmv.tm_sec = 0;
                    refStart = double(timegm(&tmv)) + sec;
                }
            }
            if (l.find("\"type\":\"message\"") == std::string::npos) continue;
            RefMsg m;
            m.time = std::atof(jstr(l, "time").c_str()); m.freqKhz = std::atoi(jstr(l, "freq_khz").c_str()); m.rate = std::atoi(jstr(l, "bit_rate").c_str());
            m.flight = jstr(l, "flight"); m.reg = jstr(l, "reg"); m.label = jstr(l, "label"); m.type = jstr(l, "msg_type"); m.text = jstr(l, "msg_text");
            m.src = std::atoi(jstr(l, "src_id").c_str()); m.icao = jstr(l, "src_icao");
            ref.push_back(m);
        }
        if (rf) std::fclose(rf);
        if (dial.empty()) { std::set<int> f; for (auto& m : ref) f.insert(m.freqKhz); for (int k : f) dial.push_back(k * 1000.0); }
    }
    FILE* f = std::fopen(argv[2], "rb");
    if (!f) { std::perror(argv[2]); return 2; }
    if (!cu8) std::fseek(f, 44, SEEK_SET);   // the canonical 44-byte header (iqrec writes plain PCM)
    const double rate = cu8 ? std::atof(argv[3]) : 192000;
    std::vector<uint8_t> b8(2 * 65536);
    vibehfdl::Receiver rx(rate, centre, dial);
    // ★ HFDL_SPDU=1: every CRC-good squitter's bytes in hex (the system-table work, vibe_hfdl_systable.h)
    if (std::getenv("HFDL_SPDU")) rx.setSpduSink([](const uint8_t* b, size_t n, int, double hz, double t) {
        std::printf("SPDU %.0f %.2f ", hz / 1e3, t); for (size_t i = 0; i < n; ++i) std::printf("%02x", b[i]); std::printf("\n"); });
    std::vector<int16_t> buf(2 * 65536);
    std::vector<cf32> z(65536);
    size_t samples = 0; int n = 0;
    std::vector<vibehfdl::Message> got;
    vibeavi::Tracker tr(false);   // ★ 12-01 the server's own table: what /addon/hfdl/aircraft would show for this file
    // ★ 12-01 HFDL_USB=1: the background decoder's path instead (USB audio → HfdlRun), the same frequencies
    const bool usb = std::getenv("HFDL_USB") != nullptr;
    std::unique_ptr<vibeavi::MultiChannel> usbMc;
    std::vector<std::unique_ptr<vibe::HfdlRun>> usbRun;
    std::vector<cf32> usbPrev, usbF; std::vector<std::complex<float>> usbPh; std::vector<float> usbAud;
    std::vector<std::unique_ptr<vibedsp::FirDecimator>> usbSsb;
    int usbUp = 4; std::complex<float> usbRot(1, 0);
    vibeavi::Tracker usbTr(false);
    // ★ 12-01 HFDL_DUMP=path:dialHz:t0:t1 — one channel (carrier at 0 Hz, the channel rate) between t0 and t1 s, written as
    //   8-bit IQ (CU8) scaled to a noise-like RMS of ~20 steps: the regression fixture (test/fixtures/hfdl/)
    std::unique_ptr<vibeavi::MultiChannel> dumpMc; std::vector<cf32> dumpBuf; std::string dumpPath; double dumpT0 = 0, dumpT1 = 0;
    if (const char* dv = std::getenv("HFDL_DUMP")) {
        char path[512] = {0}; double dh = 0;
        if (std::sscanf(dv, "%511[^:]:%lf:%lf:%lf", path, &dh, &dumpT0, &dumpT1) == 4) {
            dumpPath = path;
            dumpMc.reset(new vibeavi::MultiChannel(rate, centre, { dh + vibehfdl::kCarrierOffsetHz }, 3000, 7200, 400));
            std::printf("DUMP: %s, %.0f Hz, %.1f–%.1f s at %.0f S/s\n", path, dh, dumpT0, dumpT1, dumpMc->chanRate());
        }
    }
    if (usb) {
        std::vector<double> car; for (double d : dial) car.push_back(d + vibehfdl::kCarrierOffsetHz);
        usbMc.reset(new vibeavi::MultiChannel(rate, centre, car, 3000, 12000, 400));
        usbUp = std::max(1, int(std::lround(48000.0 / usbMc->chanRate())));
        const double ar = usbMc->chanRate() * usbUp;
        usbRot = std::polar(1.0f, float(2 * M_PI * vibehfdl::kCarrierOffsetHz / ar));
        for (size_t c = 0; c < dial.size(); ++c) {
            vibe::HfdlRun::Out o;
            const double hz = dial[c];
            o.msg = [&, hz](const vibehfdl::Message& m0) { vibehfdl::Message m = m0; m.hz = hz; ++n; got.push_back(m); printMsg(m); tr.addHfdl(m, 1000.0 + double(samples) / rate); };
            usbRun.emplace_back(new vibe::HfdlRun(usbTr, o, [hz] { return hz; }, ar));
            usbSsb.emplace_back(new vibedsp::FirDecimator(vibedsp::designLowpass(1500.0 / usbMc->chanRate(), 200.0 / usbMc->chanRate(), true), 1));
        }
        usbPrev.assign(dial.size(), cf32(0, 0)); usbPh.assign(dial.size(), std::complex<float>(1, 0));
        usbAud.resize(size_t(65536 * usbUp));
        std::printf("USB path: channel rate %.0f, audio %.0f S/s\n", usbMc->chanRate(), ar);
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (true) {
        const size_t r = cu8 ? std::fread(b8.data(), 2, 65536, f) : std::fread(buf.data(), 4, 65536, f);
        if (!r) break;
        if (cu8) for (size_t i = 0; i < r; ++i) z[i] = cf32((b8[2 * i] - 127.5f) / 127.5f, (b8[2 * i + 1] - 127.5f) / 127.5f);
        else for (size_t i = 0; i < r; ++i) z[i] = cf32(buf[2 * i] / 32768.f, buf[2 * i + 1] / 32768.f);
        samples += r;
        if (dumpMc) {
            const double tNow = double(samples - r) / rate;
            dumpMc->feed(z.data(), r, [&](int, const cf32* x, int k) {
                for (int i = 0; i < k; ++i) { const double t = tNow + double(i) / dumpMc->chanRate(); if (t >= dumpT0 && t < dumpT1) dumpBuf.push_back(x[i]); }
            });
        }
        if (usb) {   // ★ the server's background path: a USB dial's audio (ideal: no AGC) into HfdlRun, one per frequency
            usbMc->feed(z.data(), r, [&](int c, const cf32* x, int k) {
                // the channel (carrier at 0 Hz) up 4× to 48 kS/s, back on its 1440 Hz carrier, real: what a USB demodulator gives
                auto& ph = usbPh[size_t(c)];
                // ★ the USB filter first (the dial to ~2.9 kHz above it = the carrier ±1.45 kHz): what is below the dial never folds in
                usbF.resize(size_t(k) + 4);
                const int kf = usbSsb[size_t(c)]->process(x, k, usbF.data());
                x = usbF.data(); k = kf;
                for (int i = 0; i < k; ++i) {
                    const cf32 a = usbPrev[size_t(c)], b = x[i];
                    for (int u = 0; u < usbUp; ++u) {
                        const cf32 s = a + (b - a) * (float(u) / float(usbUp));
                        usbAud[size_t(i * usbUp + u)] = 2.0f * (s * ph).real();
                        ph *= usbRot;
                    }
                    usbPrev[size_t(c)] = b;
                }
                ph /= std::abs(ph);
                usbRun[size_t(c)]->feedAudio(usbAud.data(), k * usbUp);
            });
        } else
        rx.feed(z.data(), r, [&](const vibehfdl::Message& m) { ++n; got.push_back(m); printMsg(m); tr.addHfdl(m, 1000.0 + m.t); });
    }
    std::fclose(f);
    if (dumpMc && !dumpBuf.empty()) {
        double p = 0; for (auto& c : dumpBuf) p += std::norm(c);
        const float g = float(20.0 / 127.5 / std::sqrt(p / dumpBuf.size() / 2));
        FILE* o = std::fopen(dumpPath.c_str(), "wb");
        for (auto& c : dumpBuf) {
            const uint8_t b2[2] = { uint8_t(std::lround(std::clamp(c.real() * g, -1.0f, 1.0f) * 127.5f + 127.5f)), uint8_t(std::lround(std::clamp(c.imag() * g, -1.0f, 1.0f) * 127.5f + 127.5f)) };
            std::fwrite(b2, 1, 2, o);
        }
        std::fclose(o);
        std::printf("DUMP: %zu samples written\n", dumpBuf.size());
    }
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (size_t c = 0; c < rx.channels(); ++c) {
        const auto& s = rx.demod(c).stats();
        std::printf("%.0f kHz: detections %llu, no M1 %llu, bursts %llu, CRC-bad bursts %llu, messages %llu\n", dial[c] / 1e3, (unsigned long long)s.detections,
                    (unsigned long long)s.noM1, (unsigned long long)s.bursts, (unsigned long long)s.crcBad, (unsigned long long)s.messages);
    }
    if (!ref.empty()) {
        // ★ a reference message is matched by frequency, aircraft id, type, and (when both have one) flight / registration /
        //   ICAO address, its time within 3 s of our burst's start (the add-on stamps the slot the burst began in)
        int matched = 0;
        std::vector<bool> used(got.size(), false);
        for (auto& r : ref) {
            for (size_t gi = 0; gi < got.size(); ++gi) {
                const auto& m = got[gi];
                if (used[gi]) continue;
                if (std::lround(m.hz / 1e3) != r.freqKhz || std::fabs(refStart + m.t - r.time) > 3) continue;
                if (!m.downlink || m.srcId != r.src || r.type != m.typeName) continue;
                char ic[8]; std::snprintf(ic, sizeof ic, "%06X", m.icao);
                const bool idOk = (!r.flight.empty() && !m.flight.empty() && r.flight == m.flight) || (!r.reg.empty() && m.hasAcars && r.reg == m.acars.reg) ||
                                  (!r.icao.empty() && m.icao && r.icao == ic) || (r.flight.empty() && m.flight.empty()) || (r.icao.empty() && !r.flight.empty() && m.icao);
                if (idOk) { r.matched = true; used[gi] = true; break; }
            }
            matched += r.matched;
            if (!r.matched) std::printf("   reference not decoded: %.0f %d kHz %d bps AC%d %s %s %s\n", r.time - refStart, r.freqKhz, r.rate, r.src, r.type.c_str(), r.flight.c_str(), r.reg.c_str());
        }
        std::printf("REFERENCE: %d of %zu messages decoded (ours: %d messages, %d downlink)\n", matched, ref.size(), n,
                    int(std::count_if(got.begin(), got.end(), [](const vibehfdl::Message& m) { return m.downlink; })));
    }
    {
        const std::string js = tr.hfdlAircraftJson(1000.0 + samples / rate, 1.7e9);
        int rows = 0, withPos = 0;
        for (size_t p = js.find("{\"key\""); p != std::string::npos; p = js.find("{\"key\"", p + 1)) {
            ++rows;
            if (js.substr(p, js.find('}', p) - p).find("\"lat\"") != std::string::npos) ++withPos;
        }
        std::printf("AIRCRAFT TABLE: %d aircraft, %d with a position\n%s\n", rows, withPos, js.c_str());
    }
    std::printf("messages %d in %.0f s; %.2f s here = %.2f %% of a core (%zu channels)\n", n, samples / rate, el, 100 * el / (samples / rate), dial.size());
    return 0;
}

int main(int argc, char** argv) {
    if (const char* t = std::getenv("HFDL_TUNE")) {
        auto& T = vibehfdl::tuning(); std::string s(t);
        auto vf = [&](const char* k, float& v) { const size_t p = s.find(k); if (p != std::string::npos) v = float(std::atof(s.c_str() + p + std::strlen(k))); };
        vf("coh=", T.minCoh); vf("ts=", T.tSpan); vf("det=", T.detQ); vf("pair=", T.detPair); { const size_t q = s.find("seg="); if (q != std::string::npos) T.segSigma = std::atoi(s.c_str() + q + 4) != 0; } vf("mu=", T.mu); vf("pa=", T.pllA); vf("pb=", T.pllB);
        { const size_t q = s.find("taps="); if (q != std::string::npos) T.eqTaps = std::atoi(s.c_str() + q + 5); }
    }
    if (argc > 1 && (!std::strcmp(argv[1], "--wav") || !std::strcmp(argv[1], "--cu8"))) return wav(argc, argv);
    if (argc > 1 && !std::strcmp(argv[1], "--sens")) {
        const int mode = argc > 2 ? std::atoi(argv[2]) : 0;
        const double echo = argc > 3 ? std::atof(argv[3]) : -99;
        if (argc > 4) { std::printf("%d\n", synthOnce(mode, std::atof(argv[4]), 3.0, echo, echo > -90 ? 5 : 0, argc > 5 ? uint32_t(std::atoi(argv[5])) : 177u)); return 0; }
        for (double snr = -10; snr <= 12; snr += 2) {
            g_snr.clear();
            int ok = 0; for (int i = 0; i < 10; ++i) ok += synthOnce(mode, snr, 3.0, echo, echo > -90 ? 5 : 0, uint32_t(i * 77 + snr * 10 + 100));
            std::sort(g_snr.begin(), g_snr.end());
            std::printf("mode %d SNR %+3.0f dB: %d of 10, reported SNR %.1f dB\n", mode, snr, ok, g_snr.empty() ? -99.f : g_snr[g_snr.size() / 2]);
        }
        return 0;
    }
    const bool quick = argc > 1 && !std::strcmp(argv[1], "--quick");
    std::mt19937 rng(9);

    std::printf("1. the coding layers\n");
    {
        vibehfdl::Scrambler s; std::vector<int> a, b;
        for (int i = 0; i < 120; ++i) a.push_back(s.next());
        for (int i = 0; i < 120; ++i) b.push_back(s.next());
        CHECK(a == b, "the scrambler restarts every 120 data symbols");
        int ones = 0; for (int v : a) ones += v;
        CHECK(ones > 40 && ones < 80, "scrambler balance %d/120", ones);
        for (int m = 0; m < 8; ++m) {
            const vibehfdl::Mode md = vibehfdl::modeOf(m);
            const int total = md.segments * vibehfdl::kDataLen * md.bitsPerSym;
            auto o = vibehfdl::deinterleaveOrder(total, md.colShift);
            std::vector<int> c(o.begin(), o.end()); std::sort(c.begin(), c.end());
            bool perm = true; for (int i = 0; i < total; ++i) perm &= c[size_t(i)] == i;
            CHECK(perm, "mode %d: the deinterleaver reads every value once (%d)", m, total);
        }
        // Viterbi: a random block through the encoder and back, clean and with 4 % of the coded bits flipped
        for (int noisy = 0; noisy < 2; ++noisy) {
            std::vector<uint8_t> in(500); for (auto& v : in) v = uint8_t(rng() & 1);
            for (int i = 0; i < 6; ++i) in.push_back(0);
            std::vector<float> soft; int r = 0, flips = 0;
            for (uint8_t bt : in) {
                r = ((r << 1) | bt) & 127;
                for (int poly : { 0x6D, 0x4F }) {
                    int c = __builtin_popcount(r & poly) & 1;
                    float v = c ? -1.f : 1.f;
                    if (noisy && rng() % 25 == 0) { v = -v * 0.3f; ++flips; }
                    soft.push_back(v);
                }
            }
            auto out = vibehfdl::viterbi27(soft);
            CHECK(out == in, "Viterbi %s (%d flips)", noisy ? "with errors" : "clean", flips);
        }
        // the PDU check and the coordinates
        auto mp = perfMpdu(42, 6, "TST001", 51.5, -1.25);
        auto msgs = vibehfdl::parseMpdu(mp.data(), mp.size());
        CHECK(msgs.size() == 1 && msgs[0].flight == "TST001" && std::fabs(msgs[0].lat - 51.5) < 1e-3 && std::fabs(msgs[0].lon + 1.25) < 1e-3 && msgs[0].srcId == 42,
              "MPDU round trip");
        mp[10] ^= 0x10;
        CHECK(vibehfdl::parseMpdu(mp.data(), mp.size()).empty(), "a damaged LPDU is refused");
        // a real header off the air (8977 kHz, 21:58:14): 07 03 d1 00 01 00 2b + its CRC 6b 76
        const uint8_t real[8] = { 0x07, 0x03, 0xD1, 0x00, 0x01, 0x00, 0x2B, 0x6B };
        uint8_t rh[9]; std::memcpy(rh, real, 8); rh[8] = 0x76;
        CHECK(vibehfdl::crcOk(rh, 7), "the real MPDU header's CRC");
        /* ★★ 12-02 the clean-room rewrite's unit vectors (docs/v12/CLEAN-FINAL.md): the scrambler's first 72 bits and its
         *  restart, the deinterleaver's read order at every size (all eight modes), the CRC's catalogue check value, and
         *  real bursts off the RX888 box (8.9 MHz, 2026-12-02) giving exactly their stated fields. */
        {
            vibehfdl::Scrambler sc; std::string sb;
            for (int i = 0; i < 128; ++i) sb += sc.next() ? '1' : '0';
            CHECK(sb.substr(0, 72) == "000100110001101111000100001001010000111110001100000101011110111111001101" && sb.substr(120, 8) == "00010011",
                  "scrambler test vector and restart");
            struct V { int n, s; int f[12]; int l2[2]; } vs[] = {
                {2160, 17, {0, 369, 738, 1107, 1476, 2125, 334, 703, 1072, 1721, 2090, 299}, {1422, 1791}},
                {4320, 17, {0, 369, 738, 1107, 1476, 2125, 2494, 2863, 3232, 3881, 4250, 299}, {3582, 3951}},
                {6480, 17, {0, 2529, 5058, 1107, 3636, 4285, 334, 2863, 5392, 6041, 2090, 4619}, {1422, 3951}},
                {10080, 23, {0, 9729, 9378, 9027, 8676, 7645, 7294, 6943, 6592, 5561, 5210, 4859}, {702, 351}},
                {5040, 23, {0, 4689, 4338, 3987, 3636, 2605, 2254, 1903, 1552, 521, 170, 4859}, {702, 351}},
                {15120, 23, {0, 4689, 9378, 14067, 3636, 12685, 2254, 6943, 11632, 5561, 10250, 14939}, {5742, 10431}} };
            for (auto& v : vs) {
                const auto o = vibehfdl::deinterleaveOrder(v.n, v.s);
                bool ok = int(o.size()) == v.n;
                for (int i = 0; i < 12 && ok; ++i) ok = o[size_t(i)] == v.f[i];
                ok = ok && o[size_t(v.n - 2)] == v.l2[0] && o[size_t(v.n - 1)] == v.l2[1];
                CHECK(ok, "deinterleaver read order, N %d step %d", v.n, v.s);
            }
            CHECK(vibehfdl::fcs16(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0x906E, "CRC-16/IBM-SDLC check value 0x906E");
            auto hexb = [](const char* t) { std::vector<uint8_t> v; unsigned x; int k; while (std::sscanf(t, " %2x%n", &x, &k) == 1) { v.push_back(uint8_t(x)); t += k; } return v; };
            // (a) a direct-link logon request with a frequency report (Frankfurt)
            auto a = hexb("07 03 FF 00 02 00 32 66 15 BF 1E F8 94 FF D5 43 45 53 32 32 30 47 39 52 12 06 30 5B 83 04 00 40 00 00 90 04 00 D0 01 00 86 04 00 50 04 00 8F 06 00 60 00 00 87 04 00 60 00 00 D0 AF 00 00");
            auto ma = vibehfdl::parseMpdu(a.data(), a.size());
            CHECK(ma.size() == 1 && ma[0].downlink && ma[0].dstId == 3 && ma[0].srcId == 255 && ma[0].lpduType == 0xBF && ma[0].icao == 0x781F29 && ma[0].hfnpdu == 0xD5
                  && ma[0].flight == "CES220" && std::fabs(ma[0].lat - 50.03424) < 5e-6 && std::fabs(ma[0].lon - 8.53811) < 5e-6, "burst (a): logon request 781F29 CES220 50.03424 8.53811");
            // (b) the header of a performance report (only its header CRC is given in full)
            const uint8_t bh[9] = { 0x07, 0x07, 0xB6, 0x00, 0x04, 0x00, 0x31, 0xCE, 0x71 };
            CHECK(vibehfdl::crcOk(bh, 7), "burst (b): header CRC 0x71CE");
            // (c) an uplink with eight aircraft blocks
            auto c = hexb("F1 83 FF 13 09 FF 13 09 FF 13 09 FF 13 06 FF 15 09 FF 16 09 FA 16 15 0B 13 15 14 75 "
                          "9F 1E F8 94 01 00 00 00 F6 7F 9F 02 D6 12 02 00 00 00 67 53 9F D2 A8 1B 03 00 00 00 C9 16 "
                          "3F 91 E6 C2 06 7A C0 9F 1E 68 19 04 00 00 00 92 A0 9F A8 04 BC C8 00 00 00 30 7E "
                          "0D FF FF 01 32 AE AE C2 AD 4C 58 CE 38 DF 7F 45 83 8B 8C 7F C9 8F "
                          "0D FF FF 01 32 AE C1 B6 AD 45 D5 4C B6 DF 7F CB 83 DC D4 7F C9 8F");
            auto mc = vibehfdl::parseMpdu(c.data(), c.size());
            CHECK(mc.size() == 8 && !mc[0].downlink && mc[0].srcId == 3 && mc[0].icao == 0x781F29 && mc[0].assignedId == 1 && mc[1].icao == 0x406B48 && mc[1].assignedId == 2
                  && mc[2].icao == 0x4B15D8 && mc[2].assignedId == 3 && mc[3].lpduType == 0x3F && mc[3].icao == 0x896743 && mc[4].icao == 0x781698 && mc[4].assignedId == 4
                  && mc[5].icao == 0x15203D && mc[5].assignedId == 200 && mc[6].dstId == 250 && mc[6].hasAcars && mc[6].acars.reg == "B-LXN"
                  && mc[7].dstId == 11 && mc[7].acars.reg == "A6-EUL", "burst (c): eight uplink records (four logon accepts, a logoff, two more accepts, two ACARS)");
            // (d) acknowledged data with an ACARS block (the flight taken from ACARS)
            auto d = hexb("07 03 ED 00 02 00 2D D8 5F 1D FF FF 01 32 AE 4A D9 AD 52 C2 43 15 D3 C1 B5 02 D3 37 B5 C1 52 4A B0 31 31 31 B0 45 C8 31 32 B5 37 B3 37 32 D3 C8 2F 83 25 71 7F 02 AB");
            auto md = vibehfdl::parseMpdu(d.data(), d.size());
            CHECK(md.size() == 1 && md[0].srcId == 237 && md[0].dstId == 3 && md[0].lpduType == 0x1D && md[0].hfnpdu == 0xFF && md[0].hasAcars && md[0].acarsCrcOk
                  && md[0].acars.reg == "JY-RBC" && md[0].acars.label == "SA" && md[0].flight == "RJ0111", "burst (d): ACARS JY-RBC SA, flight RJ0111");
            // (e) no position fix: both coordinates 0x7FFFF, the six-NUL flight kept
            auto e = hexb("07 87 FF 00 01 00 14 38 AB BF A8 B8 4B FF D5 00 00 00 00 00 00 FF FF F7 FF 7F 47 5B 13 0B");
            auto me = vibehfdl::parseMpdu(e.data(), e.size());
            CHECK(me.size() == 1 && me[0].icao == 0x151DD2 && me[0].dstId == 7 && me[0].flight.size() == 6 && std::isnan(me[0].lat), "burst (e): 151DD2, no position, flight bytes kept");
            // an SPDU (byte 0 bit 0 clear) gives nothing
            std::vector<uint8_t> sp(66, 0); sp[1] = 3;
            CHECK(vibehfdl::parseMpdu(sp.data(), sp.size()).empty(), "an SPDU gives no record");
        }
        // ★★ 12-01 the "no fix" pattern (both fields 0x7FFFF = 180.0 / 180.0, SU1008 on the RX888 box): no position, flight
        //    kept — and the aircraft JSON carries no lat/lon for it
        {
            auto nf = perfMpdu(43, 6, "SU1008", 180.0, 180.0);
            auto nm = vibehfdl::parseMpdu(nf.data(), nf.size());
            CHECK(nm.size() == 1 && nm[0].flight == "SU1008" && std::isnan(nm[0].lat) && std::isnan(nm[0].lon), "the no-fix pattern is no position");
            vibeavi::Tracker t2(false);
            if (!nm.empty()) { nm[0].hz = 8977e3; nm[0].mode = 0; t2.addHfdl(nm[0], 1000.0); }
            const std::string js = t2.hfdlAircraftJson(1000.0, 1.7e9);
            CHECK(js.find("SU1008") != std::string::npos && js.find("\"lat\"") == std::string::npos,
                  "no lat/lon in /addon/hfdl/aircraft for a no-fix aircraft: %s", js.c_str());
            CHECK(!vibehfdl::validPos(0x12345, 0x7FFFF, 0, 0) && !vibehfdl::validPos(0, 0, 95.0, 0) && vibehfdl::validPos(0, 0, 51.5, -179.9), "validPos");
        }
        /* ★★★ 12-01 POSITIONS: a logon's FREQUENCY DATA, and the aircraft ID → ICAO a logon confirm gives. On the RX888 box
         *  (6535 kHz, 10 min) dumphfdl placed 9 aircraft, all from the HFNPDU behind a logon request / resume; we placed 0,
         *  and /addon/hfdl/aircraft held the same aircraft as an ICAO row, a flight row and a registration row. */
        {
            auto logon = [](uint8_t type, int ac, int gs, uint32_t icao, const char* flight, double lat, double lon) {
                std::vector<uint8_t> l = { type, vibehfdl::rev8(uint8_t(icao >> 16)), vibehfdl::rev8(uint8_t(icao >> 8)), vibehfdl::rev8(uint8_t(icao)) };
                auto pm = perfMpdu(1, 1, flight, lat, lon);   // its flight + position (the LPDU from byte 9: 0D FF D1, then them)
                l.push_back(0xFF); l.push_back(0xD5);
                for (int i = 0; i < 11; ++i) l.push_back(pm[size_t(9 + 3 + i)]);
                l.push_back(0x10); l.push_back(0x27);          // the time
                vibeavitx::hfdlPutCrc(l, 0);
                std::vector<uint8_t> m = { 0x07, uint8_t(gs), uint8_t(ac), 0x00, 0x01, 0x00, uint8_t(l.size() - 1) };
                vibeavitx::hfdlPutCrc(m, 0);
                m.insert(m.end(), l.begin(), l.end());
                return m;
            };
            auto confirm = [](int gs, uint32_t icao, int id) {   // an uplink to aircraft 255 (not yet logged on)
                std::vector<uint8_t> l = { 0x9F, vibehfdl::rev8(uint8_t(icao >> 16)), vibehfdl::rev8(uint8_t(icao >> 8)), vibehfdl::rev8(uint8_t(icao)), uint8_t(id), 0, 0, 0 };
                vibeavitx::hfdlPutCrc(l, 0);
                std::vector<uint8_t> m = { 0x01, uint8_t(gs), 0xFF, 0x10, uint8_t(l.size() - 1) };
                vibeavitx::hfdlPutCrc(m, 0);
                m.insert(m.end(), l.begin(), l.end());
                return m;
            };
            vibeavi::Tracker t3(false);
            double now = 2000;
            auto feed = [&](const std::vector<uint8_t>& b) {
                auto ms = vibehfdl::parseMpdu(b.data(), b.size());
                for (auto& m : ms) { m.hz = 6535e3; m.mode = 0; t3.addHfdl(m, now); now += 10; }
                return ms;
            };
            auto lr = feed(logon(0x4F, 255, 6, 0x4CA123, "EIN123", 53.0, -10.0));
            CHECK(lr.size() == 1 && lr[0].icao == 0x4CA123 && lr[0].flight == "EIN123" && std::fabs(lr[0].lat - 53.0) < 1e-3,
                  "a logon resume's frequency data: flight and position (%zu, %06X)", lr.size(), lr.empty() ? 0 : lr[0].icao);
            auto lc = feed(confirm(6, 0x4CA123, 42));
            CHECK(lc.size() == 1 && !lc[0].downlink && lc[0].icao == 0x4CA123 && lc[0].assignedId == 42, "a logon confirm: the ICAO and the aircraft ID it gives");
            feed(perfMpdu(42, 6, "EIN123", 53.5, -11.0));   // aircraft 42: no ICAO in the burst
            // an aircraft heard first by its flight alone, then logging on: one row
            feed(perfMpdu(43, 6, "BAW9  ", 50.0, -20.0));
            feed(logon(0x8F, 255, 6, 0x400ABC, "BAW9  ", 50.1, -20.1));
            const std::string js = t3.hfdlAircraftJson(now, 1.7e9);
            int rows = 0; for (size_t p = js.find("{\"key\""); p != std::string::npos; p = js.find("{\"key\"", p + 1)) ++rows;
            CHECK(rows == 2, "two aircraft, two rows: %s", js.c_str());
            const size_t e = js.find("\"icao\":\"4CA123\"");
            CHECK(e != std::string::npos && js.find("\"lat\":53.50", e) != std::string::npos && js.find("\"lat\":53.50", e) < js.find('}', e),
                  "aircraft 42's performance data on the ICAO's row (the ID from its logon confirm): %s", js.c_str());
            const size_t f = js.find("\"icao\":\"400ABC\"");
            CHECK(f != std::string::npos && js.find("\"flight\":\"BAW9\"", f) < js.find('}', f) && js.find("\"lat\":50.10", f) < js.find('}', f),
                  "the flight's row folded into the ICAO's at its logon: %s", js.c_str());
        }
    }

    std::printf("2. synthetic bursts (RRC 0.31, 3 Hz offset; SNR in the symbol bandwidth): decoded of %d\n", quick ? 4 : 10);
    {
        const int N = quick ? 4 : 10;
        for (int mode : { 0, 1, 2, 3, 4 }) {
            std::printf("   mode %d (%4d bit/s %c):", mode, vibehfdl::bitRate(mode), mode < 4 ? 'S' : 'D');
            /* ★ 25 dB: a strong burst (the detection's hold past A2, 2026-11-16 — 0 of 10 before it). ✗ 40 dB over digital
             *  silence still commits early at the silence-to-pre-key step (0–1 of 10): not a condition HF produces (its
             *  noise floor is never digital zero), left as a known limit in AVIATION.md. */
            for (double snr : { -4.0, 0.0, 4.0, 10.0, 25.0 }) {
                g_snr.clear();
                int ok = 0; for (int i = 0; i < N; ++i) ok += synthOnce(mode, snr, 3.0, -99, 0, uint32_t(1000 + i * 31 + mode * 7 + int(snr)));
                std::sort(g_snr.begin(), g_snr.end());
                const float med = g_snr.empty() ? -99.f : g_snr[g_snr.size() / 2];
                std::printf("  %+3.0f dB %2d (snr %.1f)", snr, ok, med);
                /* ★ beta96 the reported SNR is the equaliser's own figure (MESSAGE-SNR.md's HFDL row): it reads ~4.5–6 dB OVER the
                 *  symbol-bandwidth SNR here (−6 → 2, 0 → 6, +10 → 15) — the colour thresholds are on THIS scale. Held to it. */
                if (snr >= 0 && snr <= 10 && g_snr.size() >= 3) CHECK(med - float(snr) >= 3.0f && med - float(snr) <= 8.0f, "HFDL mode %d reported SNR %.1f dB at %.0f dB", mode, med, snr);
                if (snr >= 4 && mode != 3) CHECK(ok >= N - (snr > 20 ? 2 : 1), "mode %d at %.0f dB: %d of %d", mode, snr, ok, N);
                if (snr >= 10) CHECK(ok >= N - (snr > 20 ? 2 : 1), "mode %d at %.0f dB: %d of %d", mode, snr, ok, N);
            }
            std::printf("\n");
        }
        int ok = 0; for (int i = 0; i < N; ++i) ok += synthOnce(0, 2.0, -12.0, -3.0, 5, uint32_t(500 + i));
        std::printf("   300 bit/s, a second path 3 dB down 1.25 symbols late, -12 Hz, 2 dB: %d of %d\n", ok, N);
        CHECK(ok >= N - 2, "multipath %d of %d", ok, N);
        /* ★★ hfdl-gain2 THE FREQUENCY RESCUE (12-11, docs/v12/HFDL-GAIN.md §2): weak 300 bit/s bursts, where the
         *  differential correlator's carrier step is noise and the shipped analysis rejects the preamble. With the rescue
         *  off = the decoder as merged; on, the FFT carrier search over A1+A2 saves them. */
        {
            const int NR = quick ? 12 : 30;
            for (double snr : { -7.0, -5.0 }) {
            int on = 0, off = 0;
            vibehfdl::gain().freqRescue = false;
            for (int i = 0; i < NR; ++i) off += synthOnce(0, snr, 3.0, -99, 0, uint32_t(7000 + i * 13));
            g_rescued = 0;
            vibehfdl::gain().freqRescue = true;
            for (int i = 0; i < NR; ++i) on += synthOnce(0, snr, 3.0, -99, 0, uint32_t(7000 + i * 13));
            std::printf("   frequency rescue, 300 bit/s at %.0f dB: off %d, on %d of %d (%llu preambles rescued)\n", snr, off, on, NR, (unsigned long long)g_rescued);
            CHECK(on >= NR - 1 && g_rescued > 0, "the frequency rescue at %.0f dB: %d of %d, %llu rescued", snr, on, NR, (unsigned long long)g_rescued);
            if (snr < -6) CHECK(on >= off + NR / 10, "the frequency rescue at %.0f dB gains: off %d, on %d of %d", snr, off, on, NR);
            }
        }
        /* ★★★ 12-01 BURSTS IN CONSECUTIVE SLOTS (2.133 s apart): the second was lost while the first was held to the longest
         *  frame's end (RX888 6535 kHz: KAC351 decoded, ANA216 two seconds later not). Three single-slot bursts, a slot apart. */
        {
            std::mt19937 rng(4242);
            const int slot = int(std::lround(32.0 / 15.0 * vibehfdl::kWorkRate));
            std::vector<cf32> all;
            const char* fl[3] = { "SLOTA1", "SLOTB2", "SLOTC3" };
            for (int b = 0; b < 3; ++b) {
                auto mp = perfMpdu(20 + b, 6, fl[b], 40.0 + b, 30.0);
                std::vector<cf32> sym, x;
                burstSymbols(0, mp, sym);
                modulate(sym, x, 2.0, 12.0, -99, 0, rng);
                const size_t at = size_t(b * slot);
                if (all.size() < at + x.size()) all.resize(at + x.size(), cf32(0, 0));
                for (size_t i = 0; i < x.size(); ++i) all[at + i] += x[i];
            }
            all.resize(all.size() + 7200 * 6, cf32(0, 0));
            vibehfdl::Demod d(vibehfdl::kWorkRate);
            std::set<std::string> got;
            for (size_t o = 0; o < all.size(); o += 4096) d.feed(all.data() + o, int(std::min<size_t>(4096, all.size() - o)), [&](const vibehfdl::Message& m) { got.insert(m.flight); });
            std::printf("   three bursts a slot apart (2.133 s): %zu of 3 decoded\n", got.size());
            CHECK(got.size() == 3, "bursts in consecutive slots: %zu of 3", got.size());
        }
    }

    std::printf("3. noise only: %s at 7200 S/s, zero messages\n", quick ? "2 min" : "20 min");
    {
        vibehfdl::Demod d(vibehfdl::kWorkRate);
        std::normal_distribution<float> g(0, 0.1f);
        std::vector<cf32> blk(7200);
        int got = 0;
        for (int s = 0; s < (quick ? 120 : 1200); ++s) {
            for (auto& v : blk) v = cf32(g(rng), g(rng));
            d.feed(blk.data(), int(blk.size()), [&](const vibehfdl::Message&) { ++got; });
        }
        std::printf("   %d messages (detections %llu, bursts worked %llu, rescued %llu)\n", got, (unsigned long long)d.stats().detections, (unsigned long long)d.stats().bursts, (unsigned long long)d.stats().rescued);
        CHECK(got == 0, "noise gave %d messages", got);
    }

    std::printf("4. CPU: one channel (a listener's dial) at 12 kS/s in, 10 min of noise\n");
    {
        vibehfdl::Demod d(12000);
        std::normal_distribution<float> g(0, 0.1f);
        std::vector<cf32> blk(12000);
        for (auto& v : blk) v = cf32(g(rng), g(rng));
        const auto t0 = std::chrono::steady_clock::now();
        for (int s = 0; s < 600; ++s) d.feed(blk.data(), int(blk.size()), [&](const vibehfdl::Message&) {});
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("   %.3f s for 600 s = %.3f %% of a core here\n", el, 100 * el / 600);
    }
    /* ★★★ 12-01 OFF THE AIR: 11.5 s of 6535 kHz from the RX888 box at night (Hat Yai), the channel at 12 kS/s, 8-bit
     *  (test/fixtures/hfdl/, 272 kB; cut with HFDL_DUMP from a 10-min capture that dumphfdl 1.7.0 also decoded). Two logons
     *  7.4 s apart: KNE572 (weak, probe SNR ~2 dB) and CAL082. b101-deck-status decoded KNE572 with NO position and missed
     *  CAL082 (the channel held 4.6 s after every detection, a failed one too). Both, with their frequency data's positions. */
    std::printf("6. off the air: 6535 kHz, two logons with their positions (test/fixtures/hfdl/)\n");
    {
        FILE* fx = std::fopen("test/fixtures/hfdl/rx888-6535khz-20261201T2136Z-12k.cu8", "rb");
        CHECK(fx != nullptr, "the fixture test/fixtures/hfdl/rx888-6535khz-20261201T2136Z-12k.cu8 (run from the repository root)");
        if (fx) {
            std::vector<uint8_t> raw;
            uint8_t blk[8192]; size_t r;
            while ((r = std::fread(blk, 1, sizeof blk, fx)) > 0) raw.insert(raw.end(), blk, blk + r);
            std::fclose(fx);
            std::vector<cf32> x(raw.size() / 2);
            for (size_t i = 0; i < x.size(); ++i) x[i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
            x.resize(x.size() + 12000 * 5, cf32(0, 0));   // the decoder holds a burst to its end
            vibehfdl::Demod d(12000);
            d.setChannel(0, 6535e3);
            vibeavi::Tracker tf(false);
            std::map<std::string, vibehfdl::Message> got;
            for (size_t o = 0; o < x.size(); o += 4096)
                d.feed(x.data() + o, int(std::min<size_t>(4096, x.size() - o)), [&](const vibehfdl::Message& m) { got[m.flight] = m; tf.addHfdl(m, 3000 + m.t); });
            for (auto& kv : got) printMsg(kv.second);
            auto has = [&](const char* fl, uint32_t icao, double lat, double lon) {
                auto it = got.find(fl);
                return it != got.end() && it->second.icao == icao && std::fabs(it->second.lat - lat) < 1e-3 && std::fabs(it->second.lon - lon) < 1e-3;
            };
            CHECK(has("KNE572", 0x717CCD, 21.8079, 38.5607), "KNE572's logon resume with its position (as dumphfdl: 21.807903 38.560712)");
            CHECK(has("CAL082", 0x8990F4, 51.1363, 1.9346), "CAL082's logon request with its position (as dumphfdl: 51.136305 1.934627)");
            const std::string js = tf.hfdlAircraftJson(3020, 1.7e9);
            int rows = 0, pos = 0;
            for (size_t p = js.find("{\"key\""); p != std::string::npos; p = js.find("{\"key\"", p + 1)) { ++rows; pos += js.substr(p, js.find('}', p) - p).find("\"lat\"") != std::string::npos; }
            CHECK(rows == 2 && pos == 2, "/addon/hfdl/aircraft: 2 aircraft, 2 placed (%d, %d)", rows, pos);
        }
    }
    std::printf("5. a listener's dial: the burst in USB audio (48 kS/s real, carrier at 1440 Hz) through HfdlRun into the table\n");
    {
        // ★ The baseband burst (7200 S/s) is interpolated to 48 kS/s and put on a 1440 Hz carrier, real — what a USB
        //   demodulator on the dial gives — with an unrelated tone at 2900 Hz in the same audio (the image's side).
        int okFlights = 0; const int N = std::getenv("HN") ? std::atoi(std::getenv("HN")) : quick ? 3 : 6;
        vibeavi::Tracker tr(false);
        std::vector<std::string> lines;
        vibe::HfdlRun::Out o; o.text = [&](const std::string& t) { lines.push_back(t); };
        vibe::HfdlRun run(tr, o, [] { return 8977e3; });
        for (int i = 0; i < N; ++i) {
            std::mt19937 r2((std::getenv("HS") ? std::atoi(std::getenv("HS")) : 77) + i);
            char flt[7]; std::snprintf(flt, sizeof flt, "AUD%03d", i);
            auto mp = perfMpdu(10 + i, 7, flt, 52.0 + i * 0.1, -8.5);
            std::vector<cf32> sym, x;
            burstSymbols(std::getenv("HM") ? std::atoi(std::getenv("HM")) : (i % 2 ? 1 : 0), mp, sym);
            modulate(sym, x, 2.0, std::getenv("HSNR") ? std::atof(std::getenv("HSNR")) : 15.0, -99, 0, r2);
            if (std::getenv("HFDL_DIRECT")) {   // ★ diagnosis: the same baseband straight into a Demod
                vibehfdl::Demod d(vibehfdl::kWorkRate); int got = 0;
                for (size_t o2 = 0; o2 < x.size(); o2 += 4096) d.feed(x.data() + o2, int(std::min<size_t>(4096, x.size() - o2)), [&](const vibehfdl::Message& m) { got += m.flight == flt; });
                std::vector<cf32> zz(4096, cf32(0, 0)); for (int q = 0; q < 10; ++q) d.feed(zz.data(), 4096, [&](const vibehfdl::Message& m) { got += m.flight == flt; });
                std::printf("   direct %s: %d (det %llu noM1 %llu bursts %llu pdus %llu crcBad %llu)\n", flt, got, (unsigned long long)d.stats().detections, (unsigned long long)d.stats().noM1, (unsigned long long)d.stats().bursts, (unsigned long long)d.stats().pdus, (unsigned long long)d.stats().crcBad);
            }
            std::vector<float> a = vibeavitx::hfdlUsbAudio(x, 48000);
            for (size_t k = 0; k < a.size(); ++k) a[k] += 0.05f * float(std::sin(2 * M_PI * 2900.0 * double(k) / 48000.0));
            for (size_t k = 0; k < a.size(); k += 4800) run.feedAudio(a.data() + k, int(std::min<size_t>(4800, a.size() - k)));
            std::vector<float> z(48000, 0.f);
            for (int s = 0; s < 6; ++s) run.feedAudio(z.data(), int(z.size()));   // ★ the decoder holds a burst to its longest end
        }
        if (std::getenv("HFDL_LINES")) for (const auto& l : lines) std::printf("   %s", l.c_str());
        for (const auto& l : lines) for (int i = 0; i < N; ++i) { char flt[7]; std::snprintf(flt, sizeof flt, "AUD%03d", i); if (l.find(flt) != std::string::npos) { ++okFlights; break; } }
        std::printf("   %d of %d bursts decoded from audio; first line: %s", okFlights, N, lines.empty() ? "(none)\n" : lines[0].c_str());
        CHECK(okFlights >= N - 1, "audio path: %d of %d", okFlights, N);
        CHECK(!lines.empty() && lines[0].find("8977 kHz") != std::string::npos && lines[0].find("Shannon") != std::string::npos, "the line names the dial and the station");
        const double nowU = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        const std::string ac = tr.hfdlAircraftJson(nowU, nowU), gs = tr.hfdlGroundStationsJson(nowU, nowU);
        CHECK(ac.find("\"flight\":\"AUD000\"") != std::string::npos && ac.find("\"gs_id\":7") != std::string::npos && ac.find("\"lat\":52.000") != std::string::npos,
              "/addon/hfdl/aircraft shape: %.200s", ac.c_str());
        CHECK(gs.find("\"gs_id\":7,\"location\":\"Shannon\",\"lat\":52.7") != std::string::npos && gs.find("{\"freq_khz\":8977,\"enabled\":true}") != std::string::npos,
              "/addon/hfdl/groundstations: Shannon heard on 8977: %.300s", gs.c_str());
        // ★ noise and a speech-like tone mix in the same audio for 2 minutes: nothing
        vibe::HfdlRun quiet(tr, o, nullptr);
        const size_t before = lines.size();
        std::normal_distribution<float> g(0, 0.2f);
        std::vector<float> nz(48000);
        for (int s = 0; s < 120; ++s) {
            for (size_t k = 0; k < nz.size(); ++k) nz[k] = g(rng) + 0.3f * float(std::sin(2 * M_PI * (400.0 + 30 * (s % 7)) * double(k) / 48000.0));
            quiet.feedAudio(nz.data(), int(nz.size()));
        }
        CHECK(lines.size() == before, "2 min of audio noise: %zu lines", lines.size() - before);
    }
    std::printf("digest %016llx\n", (unsigned long long)g_digest);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
