// test-wspr.cpp — the WSPR-2 decoder (decoders/digimodes/wspr_decoder.h), measured.
//
// ★★★ WHAT IS PINNED.
//   • the protocol: type 1 / 2 / 3 messages packed and unpacked (calls with the digit second or third, prefixes,
//     one- and two-character suffixes, 6-character locators behind a hash), illegal fields refused, the encoder's
//     162 symbols always carrying the published sync vector, the Fano decoder exact on clean soft bits;
//   • the decoder on synthetic slots generated from the spec (tools/wspr-bench/wspr_synth.h — SNR in 2500 Hz): every
//     signal from −20 to −28 dB at several frequencies, starts (DT −2 … +4) and drifts (±3 Hz); SNR, frequency, DT
//     and drift reported within their tolerances; 12, 24 and 48 kHz audio;
//   • the HASHED CALL: a type 3 prints only after its call has been heard in full (type 1 or 2), never a guess;
//   • PURE NOISE gives no spot — the decoder runs unattended into the gallery, so a false spot is a lie written down;
//   • SUBTRACTION PAYS: a weak station two tones beside a strong one is found by pass 2, not by pass 1 alone;
//   • the LIVE decoder: int16 blocks with capture times → one spot per transmission, the right slot and RF frequency;
//   • REAL SIGNALS (when VIBE_TEST_AUDIO holds wspr/): slots of Stuart's UberSDR on 40 m and 20 m — every decode one a
//     reference receiver also heard, a type 3 resolved through a hash learnt two slots earlier, and the spots' SNR on
//     the WSPRNET scale: within ±1 dB on average, ±3 dB each, of what STUEY3D reported for the same stations.
//   • two SNRs: `snrTrue` (the definition) is exact on synthetic slots; `snr` (the reported, community-scale figure)
//     equals it there too — on clean white noise the two conventions agree; they part only on a real, busy band. The
//     reported figure reads the requested SNR within ±0.3 dB (mean per step) from −10 to −28 dB (reportedSweep) and
//     stays unbiased on a crowded synthetic band (reportedOnCrowd).
// ★ Silent: nothing is played. Deterministic: fixed seeds.
#include "decoders/digimodes/wspr_decoder.h"
#include "../tools/wspr-bench/wspr_synth.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static wspr::Message M(int type, const char* call, const char* grid, int dbm) {
    wspr::Message m; m.type = type; m.call = call; m.grid = grid; m.dbm = dbm; return m;
}

static bool roundTrip(const wspr::Message& m, const std::string& want) {
    uint8_t bits[7];
    if (!wspr::pack(m, bits)) return false;
    wspr::Message u;
    if (!wspr::unpack(bits, u, &wspr::callHashes())) return false;
    return u.text() == want;
}

static std::vector<WsprSpot> decodeSlot(std::vector<float>& a, int rate, int passes = 3) {
    WsprSlotDecoder d; WsprSlotOptions o; o.maxPasses = passes;
    std::vector<WsprSpot> out; WsprSlotStats st;
    d.decodeAudio(a.data(), (int)a.size(), rate, 14095600, 0, o, out, st);
    return out;
}

static void protocol() {
    std::printf("\n— protocol —\n");
    wspr::callHashes().clear();
    ok(roundTrip(M(1, "K1ABC", "FN42", 37), "K1ABC FN42 37"), "type 1: K1ABC FN42 37 (digit second: leading space)");
    ok(roundTrip(M(1, "G4ABC", "IO92", 30), "G4ABC IO92 30"), "type 1: G4ABC IO92 30");
    ok(roundTrip(M(1, "2E0XYZ", "IO91", 23), "2E0XYZ IO91 23"), "type 1: 2E0XYZ (digit first and third)");
    ok(roundTrip(M(1, "A61AB", "LL75", 0), "A61AB LL75 0"), "type 1: A61AB, power 0");
    ok(roundTrip(M(1, "VK3QN", "QF22", 60), "VK3QN QF22 60"), "type 1: power 60, far grid");
    ok(roundTrip(M(2, "PJ4/K1ABC", "", 37), "PJ4/K1ABC 37"), "type 2: three-character prefix");
    ok(roundTrip(M(2, "F/G4ABC", "", 10), "F/G4ABC 10"), "type 2: one-character prefix");
    ok(roundTrip(M(2, "K1ABC/P", "", 33), "K1ABC/P 33"), "type 2: one-letter suffix");
    ok(roundTrip(M(2, "VK3ARW/2", "", 33), "VK3ARW/2 33"), "type 2: one-digit suffix");
    ok(roundTrip(M(2, "K1ABC/12", "", 27), "K1ABC/12 27"), "type 2: two-digit suffix");
    uint8_t bits[7];
    ok(!wspr::pack(M(1, "K1ABC", "FN42", 36), bits), "illegal power (36) refused");
    ok(!wspr::pack(M(1, "K1ABC", "ZZ42", 37), bits), "illegal locator refused");
    ok(!wspr::pack(M(1, "KABCDE", "FN42", 37), bits), "a call without its digit refused");
    ok(!wspr::pack(M(2, "K1ABC/00", "", 37), bits), "suffix /00 refused (not sendable)");

    // ★ the hash: a type 3 is a guess until the call has been heard in full
    wspr::Message t3 = M(3, "K9XYZ", "EN52AB", 23);
    ok(wspr::pack(t3, bits), "type 3 packs");
    wspr::Message u;
    ok(wspr::unpack(bits, u, &wspr::callHashes()) && u.type == 3 && u.call.empty() && u.grid == "EN52AB" && u.dbm == 23,
       "type 3 before the call is known: grid + power, call EMPTY (no guess)");
    wspr::callHashes().save("K9XYZ");
    ok(wspr::unpack(bits, u, &wspr::callHashes()) && u.call == "K9XYZ" && u.text() == "<K9XYZ> EN52AB 23", "…and resolved once heard: <K9XYZ> EN52AB 23");
    ok(wspr::callHash("K9XYZ") < 32768 && wspr::callHash("K9XYZ") != wspr::callHash("K9XYY"), "hash is 15 bits and call-dependent");

    // the encoder always carries the sync vector, and the Fano decoder is exact on clean soft bits
    uint8_t tones[162];
    bool syncOk = true, fanoOk = true;
    const char* calls[] = {"K1ABC", "G4ABC", "DL1XYZ", "JA1GGG", "VK2FF"};
    for (int i = 0; i < 5; ++i) {
        wspr::Message m = M(1, calls[i], "JO22", 23);
        wspr::encode(m, tones);
        for (int k = 0; k < 162; ++k) if ((tones[k] & 1) != wspr::kSyncVector[k]) syncOk = false;
        float llr[162];
        for (int p = 0; p < 162; ++p) llr[p] = (tones[wspr::interleavePos(p)] >> 1) ? 4.f : -4.f;
        uint8_t got[7], want[7]; long cyc = 0;
        wspr::pack(m, want);
        if (!wspr::fanoDecode(llr, 100000, 2.f, got, &cyc) || std::memcmp(got, want, 7) != 0 || cyc > 200) fanoOk = false;
    }
    ok(syncOk, "every symbol's low bit is the published sync bit");
    ok(fanoOk, "Fano: clean soft bits decode in under 200 cycles, bit-exact");
}

static void synthetic() {
    std::printf("\n— synthetic slots (SNR in 2500 Hz) —\n");
    struct Case { double snr, centre, dt, drift; };
    const Case cases[] = {
        {-20, 1450, 0.0, 0}, {-20, 1395, -2.0, 3.0}, {-20, 1605, 4.0, -3.0},
        {-24, 1500, 0.5, 1.5}, {-26, 1420, -1.0, -2.0}, {-27, 1580, 2.0, 0.5}, {-28, 1510, 0.3, 0}, {-28, 1470, 1.0, -1.0},
    };
    int n = 0;
    for (const Case& c : cases) {
        std::vector<float> a((size_t)(12000 * 120), 0.f);
        wsprsynth::addNoise(a, 11 + (uint64_t)n);
        wsprsynth::Sig s; s.msg = wsprsynth::msg1("G4ABC", "IO92", 37); s.snr = c.snr; s.centreHz = c.centre; s.dt = c.dt; s.drift = c.drift;
        wsprsynth::addSignal(a, 12000, s, 1.0, 21 + (uint64_t)n);
        wspr::callHashes().clear();
        const auto out = decodeSlot(a, 12000);
        const WsprSpot* hit = nullptr;
        for (auto& x : out) if (x.message == "G4ABC IO92 37") hit = &x;
        char what[200];
        if (hit) std::snprintf(what, sizeof what, "%+.0f dB at %.0f Hz, DT %+.1f, drift %+.1f → snr %.1f (WSPRnet %d), %.2f Hz, DT %+.2f, drift %+.2f",
                               c.snr, c.centre, c.dt, c.drift, hit->snrTrue, hit->snr, hit->audioHz, hit->dt, hit->drift);
        else std::snprintf(what, sizeof what, "%+.0f dB at %.0f Hz, DT %+.1f, drift %+.1f → NOT DECODED", c.snr, c.centre, c.dt, c.drift);
        ok(hit && out.size() == 1 && std::fabs(hit->snrTrue - c.snr) <= 1.5 && std::fabs(hit->snr - c.snr) <= 1.5
               && std::fabs(hit->audioHz - c.centre) <= 0.3
               && std::fabs(hit->dt - c.dt) <= 0.1 && std::fabs(hit->drift - c.drift) <= 0.6, what);
        ++n;
    }
    // other audio rates: the decimator's first stage scales with the rate
    for (int rate : {24000, 48000}) {
        std::vector<float> a((size_t)(rate * 120), 0.f);
        wsprsynth::addNoise(a, 77);
        wsprsynth::Sig s; s.msg = wsprsynth::msg1("DL1XYZ", "JO62", 30); s.snr = -24; s.centreHz = 1530; s.dt = 0.4;
        wsprsynth::addSignal(a, rate, s, 1.0, 78);
        const auto out = decodeSlot(a, rate);
        ok(out.size() == 1 && out[0].message == "DL1XYZ JO62 30" && std::fabs(out[0].snrTrue + 24) <= 1.5,
           std::string("decodes at ") + std::to_string(rate) + " Hz audio");
    }
}

static void hashedAndNoise() {
    std::printf("\n— hashed calls across slots, and pure noise —\n");
    wspr::callHashes().clear();
    auto slotWith = [](const wspr::Message& m, uint64_t seed) {
        std::vector<float> a((size_t)(12000 * 120), 0.f);
        wsprsynth::addNoise(a, seed);
        wsprsynth::Sig s; s.msg = m; s.snr = -22; s.centreHz = 1488;
        wsprsynth::addSignal(a, 12000, s, 1.0, seed + 1);
        return decodeSlot(a, 12000);
    };
    const wspr::Message t3 = M(3, "PJ4/K1ABC", "FK52UD", 37);
    auto o1 = slotWith(t3, 501);
    ok(o1.empty(), "a type 3 whose call was never heard: no spot");
    auto o2 = slotWith(M(2, "PJ4/K1ABC", "", 37), 503);
    ok(o2.size() == 1 && o2[0].message == "PJ4/K1ABC 37" && o2[0].type == 2, "the type 2 (compound call) decodes: PJ4/K1ABC 37");
    auto o3 = slotWith(t3, 505);
    ok(o3.size() == 1 && o3[0].message == "<PJ4/K1ABC> FK52UD 37" && o3[0].call == "PJ4/K1ABC" && o3[0].grid == "FK52UD",
       "…then the type 3 resolves: <PJ4/K1ABC> FK52UD 37");

    int falses = 0;
    for (int t = 0; t < 30; ++t) {
        std::vector<float> a((size_t)(12000 * 120), 0.f);
        wsprsynth::addNoise(a, 9000 + (uint64_t)t);
        falses += (int)decodeSlot(a, 12000).size();
    }
    ok(falses == 0, "30 slots of pure noise: " + std::to_string(falses) + " false decodes");
}

static void subtraction() {
    std::printf("\n— subtraction —\n");
    // a strong station and a weak one TWO TONES (2.93 Hz) above it, overlapping in time
    std::vector<float> a((size_t)(12000 * 120), 0.f);
    wsprsynth::addNoise(a, 4242);
    wsprsynth::Sig s1; s1.msg = wsprsynth::msg1("F5AAA", "JN18", 37); s1.snr = -8; s1.centreHz = 1500; s1.dt = 0.2;
    wsprsynth::Sig s2; s2.msg = wsprsynth::msg1("OH2CC", "KP20", 23); s2.snr = -24; s2.centreHz = 1500 + 2 * wspr::kBaud; s2.dt = 0.6;
    wsprsynth::addSignal(a, 12000, s1, 1.0, 1);
    wsprsynth::addSignal(a, 12000, s2, 1.0, 2);
    std::vector<float> b = a;
    const auto one = decodeSlot(a, 12000, 1), three = decodeSlot(b, 12000, 3);
    std::set<std::string> m1, m3;
    for (auto& x : one) m1.insert(x.message);
    for (auto& x : three) m3.insert(x.message + (x.pass > 1 ? " (pass 2+)" : ""));
    ok(m1.count("F5AAA JN18 37") && !m1.count("OH2CC KP20 23"), "pass 1 alone: the strong one only");
    ok(m3.count("F5AAA JN18 37") && m3.count("OH2CC KP20 23 (pass 2+)") && three.size() == 2, "with subtraction: the weak one too, found by pass 2");
}

/* ★★ THE REPORTED SNR ON SYNTHETIC SLOTS (second clean-room rewrite, fresh implementer, 2026-12-02 —
 *  docs/v12/CLEAN-FINAL.md). On white noise the community scale IS the definition (spec §3.2), so the reported figure
 *  must read the requested SNR: from −10 to −28 dB in 2 dB steps, six slots a step (frequency, DT, drift varied; every
 *  other step with fading), the MEAN error within ±0.3 dB at every step and no unfaded spot past ±1.5 dB. */
static void reportedSweep() {
    std::printf("\n— the reported SNR, −10 … −28 dB —\n");
    double worstMean = 0, worstOne = 0; int missing = 0;
    for (int step = 0; step <= 9; ++step) {
        const double req = -10 - 2.0 * step;
        double sum = 0, sumM = 0; int n = 0;
        wsprsynth::Rng r(700 + (uint64_t)step);
        for (int t = 0; t < 6; ++t) {
            std::vector<float> a((size_t)(12000 * 120), 0.f);
            wsprsynth::addNoise(a, 3000 + (uint64_t)(step * 10 + t));
            wsprsynth::Sig s; s.msg = wsprsynth::msg1("G4ABC", "IO92", 37); s.snr = req;
            s.centreHz = 1420 + r.uni() * 160; s.dt = r.uni() * 3 - 1; s.drift = r.uni() * 4 - 2;
            if (step % 2 && t % 2) s.fadeHz = 0.05;
            wsprsynth::addSignal(a, 12000, s, 1.0, 4000 + (uint64_t)(step * 10 + t));
            wspr::callHashes().clear();
            const WsprSpot* hit = nullptr;
            const auto out = decodeSlot(a, 12000);
            for (auto& x : out) if (x.message == "G4ABC IO92 37") hit = &x;
            if (!hit) { ++missing; continue; }
            sum += hit->snr - req; sumM += hit->snrMeasured - req; ++n;
            // a faded slot's own mean power is not the requested one (three slow phasors over 110 s): the mean only
            if (s.fadeHz == 0) worstOne = std::max(worstOne, std::fabs(hit->snr - req));
        }
        const double m = n ? sum / n : 99;
        std::printf("  %+5.0f dB: %d/6, reported − requested mean %+.2f dB (before rounding %+.2f)\n", req, n, m, n ? sumM / n : 99);
        if (std::fabs(m) > std::fabs(worstMean)) worstMean = m;
    }
    char what[200];
    std::snprintf(what, sizeof what, "every step's mean within ±0.3 dB (worst %+.2f), every unfaded spot within ±1.5 dB (worst %.1f), %d missed",
                  worstMean, worstOne, missing);
    ok(std::fabs(worstMean) <= 0.3 && worstOne <= 1.5 && missing <= 2, what);
}

/* ★ The REPORTED SNR on a crowded band: 25 stations from −6 to −29 dB overlapping in a 200 Hz band, four slots. The
 *  floor masks every decoded signal, so a busy band must not drag the figure down (an unmasked whole-band quantile reads
 *  several dB low here). The bar is the first clean-room estimator's (CLEAN-FINAL.md): mean −0.25, sd 0.66, worst 2.7 dB
 *  — at least as good. One station alone on an empty band: the occupancy term small, the figure exact. */
static void reportedOnCrowd() {
    std::printf("\n— the reported SNR on a crowded band —\n");
    static const char* calls[] = {"G4ABC","DL1XYZ","F5AAA","EA3BBB","OH2CC","SM5DDD","K1ABC","W9EEE","VK2FF","JA1GGG","PA3HHH","ON4III",
        "OK1JJJ","SP9KKK","HA5LLL","YO3MMM","LZ2NNN","9A1OO","S51PP","OE3QQ","HB9RRR","LA9SS","OZ1TTT","EI2UU","GM4VVV"};
    static const char* grids[] = {"IO92","JO62","JN18","JN11","KP20","JO89","FN42","EN52","QF56","PM95","JO22","JO10","JO70","KN09","JN97",
        "KN34","KN22","JN75","JN76","JN78","JN47","JP99","JO55","IO63","IO85"};
    std::vector<double> d, dCo;   // ★ dCo: a second station within 1 Hz of another, found once that one was subtracted
    float busyMax = 0, busyMin = 1;
    for (int t = 0; t < 4; ++t) {
        wspr::callHashes().clear();
        std::vector<float> a((size_t)(12000 * 120), 0.f);
        wsprsynth::addNoise(a, 8100 + (uint64_t)t);
        std::map<std::string, double> req, hzOf;
        wsprsynth::Rng r(500 + (uint64_t)t);
        for (int i = 0; i < 25; ++i) {
            wsprsynth::Sig s; s.msg = wsprsynth::msg1(calls[i], grids[i], 23 + (i % 3) * 7 - (i % 3 == 2 ? 1 : 0));
            if (s.msg.dbm == 36) s.msg.dbm = 37;
            s.snr = -6 - r.uni() * 23; s.centreHz = 1405 + r.uni() * 190; s.dt = r.uni() * 2 - 0.5; s.drift = r.uni() * 2 - 1;
            wsprsynth::addSignal(a, 12000, s, 1.0, 1900 + (uint64_t)(t * 100 + i));
            req[s.msg.text()] = s.snr; hzOf[s.msg.text()] = s.centreHz;
        }
        for (const auto& x : decodeSlot(a, 12000)) {
            if (!req.count(x.message)) continue;
            double nd = 1e9;
            for (const auto& q : hzOf) if (q.first != x.message) nd = std::min(nd, std::fabs(q.second - hzOf[x.message]));
            (x.pass > 1 && nd < 1.0 ? dCo : d).push_back(x.snr - req[x.message]);
            busyMax = std::max(busyMax, x.busy); busyMin = std::min(busyMin, x.busy);
        }
    }
    double m = 0, v = 0, worst = 0;
    for (double x : d) { m += x; worst = std::max(worst, std::fabs(x)); }
    m /= std::max<size_t>(1, d.size());
    for (double x : d) v += (x - m) * (x - m);
    const double sd = d.size() > 1 ? std::sqrt(v / (double)(d.size() - 1)) : 0;
    char what[200];
    std::snprintf(what, sizeof what, "%zu spots: reported − truth mean %+.2f dB (|·| ≤ 0.25), sd %.2f (≤ 0.66), worst %.1f (≤ 2.7)",
                  d.size(), m, sd, worst);
    ok(d.size() >= 60 && std::fabs(m) <= 0.25 && sd <= 0.66 && worst <= 2.7, what);
    /* ★ 12-21 CO-CHANNEL: from pass 2 a second station within 1 Hz of a decoded one is searched again (kXNear2). Taking
     *  the first away also takes some of the second where their tones coincide, so it reads low — 1-4 dB here. Before,
     *  such a station was not decoded at all. Its own, looser bound; the figure above is every other spot's. */
    double coWorst = 0; for (double x : dCo) coWorst = std::max(coWorst, std::fabs(x));
    std::snprintf(what, sizeof what, "%zu co-channel spots (< 1 Hz from another, pass 2+): worst %.1f dB (≤ 5)", dCo.size(), coWorst);
    ok(coWorst <= 5.0, what);
    std::snprintf(what, sizeof what, "occupancy term in range on the busy band (%.2f … %.2f)", busyMin, busyMax);
    ok(busyMin >= 0 && busyMax <= 1 && busyMin > 0.05, what);
    std::vector<float> a((size_t)(12000 * 120), 0.f);
    wsprsynth::addNoise(a, 99);
    wsprsynth::Sig s; s.msg = wsprsynth::msg1("G4ABC", "IO92", 37); s.snr = -22; s.centreHz = 1500;
    wsprsynth::addSignal(a, 12000, s, 1.0, 5);
    const auto out = decodeSlot(a, 12000);
    std::snprintf(what, sizeof what, "one station on an empty band: busy %.3f (< 0.05), spread %.2f dB, reported %d (−22 ± 1)",
                  out.empty() ? -1.f : out[0].busy, out.empty() ? 0.f : out[0].spread, out.empty() ? 99 : out[0].snr);
    ok(out.size() == 1 && out[0].busy < 0.05f && std::abs(out[0].snr + 22) <= 1, what);
}

static void live() {
    std::printf("\n— the live decoder (int16 blocks, capture times) —\n");
    wspr::callHashes().clear();
    const int rate = 12000;
    const double slot = 1793000040.0;                  // an even minute
    const double t0 = slot - 10.0;                     // audio starts 10 s before it
    const int total = (int)(rate * 140.0);
    std::vector<float> a((size_t)total, 0.f);
    wsprsynth::addNoise(a, 31337, 600.0);              // int16 scale
    // the synth's buffer starts kLeadSec before the minute: place the signal into a copy at that origin
    std::vector<float> sig((size_t)(rate * 120), 0.f);
    wsprsynth::Sig s; s.msg = wsprsynth::msg1("GW3WW", "IO81", 23); s.snr = -21; s.centreHz = 1444; s.dt = 0.1;
    wsprsynth::addSignal(sig, rate, s, 600.0, 5);
    const size_t off = (size_t)((10.0 - wspr::kLeadSec) * rate);
    for (size_t i = 0; i < sig.size() && off + i < a.size(); ++i) a[off + i] += sig[i];
    std::vector<int16_t> pcm(a.size());
    for (size_t i = 0; i < a.size(); ++i) pcm[i] = (int16_t)std::max(-32767.f, std::min(32767.f, a[i]));

    std::vector<WsprSpot> got;
    std::mutex gm;
    {
        WsprDecoder d(rate);
        d.dialHz.store(7038600);
        d.onSpot = [&](const WsprSpot& sp) { std::lock_guard<std::mutex> lk(gm); got.push_back(sp); };
        const int blk = 1200;
        for (int i = 0; i + blk <= total; i += blk) d.process(pcm.data() + i, blk, t0 + (double)(i + blk) / rate + 0.05);
        for (int w = 0; w < 200 && d.slotsDecoded.load() < 1; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ok(d.slotsDecoded.load() == 1 && d.slotsSkipped.load() == 0, "one slot cut and decoded, none skipped");
        char ms[64]; std::snprintf(ms, sizeof ms, "decode took %.0f ms, %d passes", d.lastDecodeMs.load(), d.lastPasses.load());
        std::printf("  %s\n", ms);
    }
    std::lock_guard<std::mutex> lk(gm);
    ok(got.size() == 1 && got[0].message == "GW3WW IO81 23" && got[0].slotUtc == slot && std::fabs(got[0].freqHz - (7038600 + 1444)) < 0.3
           && std::fabs(got[0].dt - 0.1) < 0.15,
       got.empty() ? std::string("no spot") : "spot " + got[0].message + " at " + std::to_string(got[0].freqHz) + " Hz, DT " + std::to_string(got[0].dt));
}

static bool readWav(const std::string& path, std::vector<float>& out, int& rate) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char hdr[44];
    if (std::fread(hdr, 1, 44, f) != 44 || std::memcmp(hdr, "RIFF", 4)) { std::fclose(f); return false; }
    std::memcpy(&rate, hdr + 24, 4);
    std::vector<int16_t> s;
    int16_t buf[4096]; size_t n;
    while ((n = std::fread(buf, 2, 4096, f)) > 0) s.insert(s.end(), buf, buf + n);
    std::fclose(f);
    out.resize(s.size());
    for (size_t i = 0; i < s.size(); ++i) out[i] = s[i] / 32768.f;
    return true;
}

// the reference's spots for one dial: "message" (a type 3 printed "CALL GRID6 dBm", double spaces collapsed) → SNR
static std::map<std::pair<long, std::string>, int> readRef(const std::string& path, double dial) {
    std::map<std::pair<long, std::string>, int> m;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return m;
    char line[4096];
    auto field = [](const std::string& l, const char* key) {
        const std::string k = std::string("\"") + key + "\":";
        size_t p = l.find(k); if (p == std::string::npos) return std::string();
        p += k.size();
        if (l[p] == '"') return l.substr(p + 1, l.find('"', p + 1) - p - 1);
        size_t e = p; while (e < l.size() && l[e] != ',' && l[e] != '}') ++e;
        return l.substr(p, e - p);
    };
    while (std::fgets(line, sizeof line, f)) {
        const std::string l = line;
        if (std::fabs(std::atof(field(l, "frequency").c_str()) - dial) > 1) continue;
        std::string msg, raw = field(l, "message");
        for (char c : raw) if (!(c == ' ' && !msg.empty() && msg.back() == ' ')) msg += c;
        struct tm t = {};
        const std::string ts = field(l, "timestamp");
        if (std::sscanf(ts.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) continue;
        t.tm_year -= 1900; t.tm_mon -= 1;
        m[{(long)timegm(&t), msg}] = std::atoi(field(l, "snr").c_str());
    }
    std::fclose(f);
    return m;
}

struct Band {
    const char* label; const char* wav; const char* ref; double t0, dial; int slots, minDecodes;
    std::set<std::string> confirmed; const char* typeThree;   // a type 3 that must resolve from an earlier slot, or null
};

/* ★★ REAL SIGNALS, AND THE WSPRNET SNR SCALE (Stuart, 2026-10-27). Every decode must be a station another receiver
 *  heard; and the spots' SNR must read what Stuart's UberSDR (a WSPRnet reporter, STUEY3D) read for the same station
 *  in the same slot: mean within ±1 dB, and each one within ±3 dB (its own SNRs are whole decibels). */
static void realBand(const Band& b) {
    std::printf("\n— real signals: %s —\n", b.label);
    const char* dir = std::getenv("VIBE_TEST_AUDIO");
    std::vector<float> a; int rate = 0;
    if (!dir || !readWav(std::string(dir) + "/wspr/" + b.wav, a, rate)) {
        std::printf("  not run — needs VIBE_TEST_AUDIO holding wspr/%s\n", b.wav);
        return;
    }
    const auto ref = readRef(std::string(dir) + "/wspr/" + b.ref, b.dial);
    wspr::callHashes().clear();
    WsprSlotDecoder d;
    int total = 0, unconfirmed = 0, matched = 0, outside = 0;
    double sum = 0, sumTrue = 0, worst = 0;
    bool resolved = !b.typeThree;
    double ms = 0;
    const double first = std::ceil((b.t0 + wspr::kLeadSec) / 120.0) * 120.0;
    size_t refN = 0;
    for (const auto& r : ref) if (r.first.first >= (long)first && r.first.first < (long)(first + 120.0 * b.slots)) ++refN;
    for (int k = 0; k < b.slots; ++k) {
        const double slot = first + 120.0 * k;
        const long i0 = std::lround((slot - wspr::kLeadSec - b.t0) * rate);
        std::vector<WsprSpot> out; WsprSlotStats st;
        const auto c0 = std::chrono::steady_clock::now();
        d.decodeAudio(a.data() + i0, (int)std::min<long>((long)(120 * rate), (long)a.size() - i0), rate, b.dial, slot, WsprSlotOptions(), out, st);
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        total += (int)out.size();
        for (auto& x : out) {
            if (!b.confirmed.count(x.call)) { ++unconfirmed; std::printf("  unconfirmed: %s\n", x.message.c_str()); }
            if (b.typeThree && x.message == b.typeThree) resolved = true;
            std::string m = x.message; m.erase(std::remove(m.begin(), m.end(), '<'), m.end()); m.erase(std::remove(m.begin(), m.end(), '>'), m.end());
            const auto it = ref.find({(long)slot, m});
            if (it == ref.end()) continue;
            const double dd = x.snr - it->second;
            ++matched; sum += dd; sumTrue += x.snrTrue - it->second;
            worst = std::max(worst, std::fabs(dd));
            if (std::fabs(dd) > 3) { ++outside; std::printf("  SNR %s: ours %d, reference %d\n", x.message.c_str(), x.snr, it->second); }
        }
    }
    std::printf("  %d decodes in %d slots (reference: %zu), %.0f ms per slot; %d matched: SNR ours−reference %+.2f dB "
                "(definition %+.2f dB), worst %.0f dB\n", total, b.slots, refN, ms / b.slots, matched,
                matched ? sum / matched : 0, matched ? sumTrue / matched : 0, worst);
    ok(total >= b.minDecodes, std::string("at least ") + std::to_string(b.minDecodes) + " decodes");
    ok(unconfirmed == 0, "every decode confirmed by another receiver");
    if (b.typeThree) ok(resolved, std::string("a type 3 resolved through a hash learnt in an earlier slot: ") + b.typeThree);
    ok(matched >= 15 && std::fabs(sum / matched) <= 1.0, "WSPRnet-scale SNR: mean within ±1 dB of the reference's");
    ok(matched && outside == 0, "WSPRnet-scale SNR: every matched station within ±3 dB");
}

static void real() {
    // every call decoded in these slots by the reference decoder or confirmed on wspr.live by other receivers
    realBand({"Stuart's UberSDR, 40 m, 2026-10-26 07:30–07:36 UTC", "wspr_40m_7038600_20261026T0729.wav",
              "ubersdr_wspr_spots_20261026T0729.jsonl", 1792999757.582, 7038600, 3, 45,
              {"F4HHR","DB1IAT","PA2PGU","LA4PGA","EB1A","PE1AHJ","PE0FKO","F1ORV","PA4JAM","EA6LA","PH1RAM",
               "OK2BVG","PA3CNO","PA3EDR/G","OK1BF","EA6FG","PA2RVP","ON4WS","PH1A","HB9BAX","GM8HHC","PD1RE","SK7BQ","PA0ANH","MM6VTS","PA7PP",
               "WB1ABO","EA4TK","DK3BI","KC1ATT","PH9K","G4HSB","GM1MSS","DL3EL","PA1JCK","ON4LAO","M8KFH","VK3ARW/2","F6IDT","G0IDE","KK1D",
               "HB9AR","W1NEJ","PA5CA","SO2O","VE3CWM","EA6URP","OK2JO"}, "<EA4TK> IN80EJ 23"});
    // the same receiver ten hours later, five slots on each band (the busy evening 40 m: the definition reads 11 dB
    // under the reference there, 3.4 dB on 20 m — the case no constant offset could cover)
    realBand({"Stuart's UberSDR, 40 m, 2026-10-26 16:10–16:20 UTC", "wspr_40m_7038600_20261026T1607.wav",
              "ubersdr_wspr_spots_20261026T1607.jsonl", 1793030851.951, 7038600, 5, 80, {"2E0IJC","DB0SFA","DB1IAT","DB2OM","DB6OC","DG6RCH","DJ0MDO","DK3BI","DK3TG","DK9ES","DL0PBS","DL6OBU","EA1M","EA4TK","EA6LA","EB1A","F1ORV","F4HHR","G0VCA","G4EFE","G4HSB","G4LRP","G6CKK","G7CXR","G7MNP","G7SYO","G7UJY","G8LDJ","G8WDZ","GI4LGP","GM1MSS","GM4DTH","GM4HAM","GM4ISM","GM7FIE","GM8HHC","HB9AK","I0HCJ","I0LYO","LA4PGA","M0CUV","M0LHP","M0XMP","M1JRH","M5TXJ","OK2BVG","ON4LZ","ON4WS","OZ4JJ","PA0ANH","PA1JCK","PA2PGU","PA2RVP","PA2W","PA5CA","PA7PP","PD1RE","PE1AHJ","PH1RAM","PH9K","SK7BQ"}, nullptr});
    realBand({"Stuart's UberSDR, 20 m, 2026-10-26 16:10–16:20 UTC", "wspr_20m_14095600_20261026T1607.wav",
              "ubersdr_wspr_spots_20261026T1607.jsonl", 1793030851.951, 14095600, 5, 24, {"CT1DJG","EA3AGU","EA6ALL","EB1A","F1JSC","F4WCV","G0GCD","G4LEN","HA3MGA","HA4GHR","IU0JJD","IU1FIG","IU3UXD","N3TFX","OE1ELW","OE3KFB","OE6LHG","OH6CR","OH8RO","SV2BXH","VE3XIX","VK6XT"}, nullptr});
}

/* ★★★ 12-21 THE OVERLAP STUDY'S PARTS: OSD (the second chance after Fano) and the known-calls list that guards it. */
static void osdAndKnown() {
    std::printf("\n── ★★★ 12-21 OSD after Fano, and the calls the server has heard (its guard) ──\n");
    using namespace vibe::wspr;
    std::mt19937 rng(21); std::normal_distribution<float> nd(0, 1);
    int osdOk = 0, fanoOk = 0, exact = 0; const int N = 200;
    for (int t = 0; t < N; ++t) {
        uint8_t bits[7] = {0}; for (int k = 0; k < kMsgBits; ++k) if (rng() & 1) bits[k / 8] |= (uint8_t)(0x80 >> (k % 8));
        uint8_t tones[kSymbols]; encodeBits(bits, tones);
        float llr[kSymbols], clean[kSymbols];
        for (int p = 0; p < kSymbols; ++p) { const int c = (tones[interleavePos(p)] >> 1) & 1;
            llr[p] = (c ? 1.f : -1.f) * 1.6f + nd(rng) * 2.0f; clean[p] = c ? 5.f : -5.f; }
        uint8_t o[7]; float d; int n;
        if (osdDecode(llr, 2, 35, o, &d, &n) && !std::memcmp(o, bits, 7)) ++osdOk;
        long cyc; uint8_t f[7]; if (fanoDecode(llr, 5000L * kCodedBits, 2.0f, f, &cyc, nullptr) && !std::memcmp(f, bits, 7)) ++fanoOk;
        if (osdDecode(clean, 0, 0, o, &d, &n) && !std::memcmp(o, bits, 7) && n == 0) ++exact;
    }
    ok(exact == N, "a clean codeword: OSD gives back its message exactly (" + std::to_string(exact) + "/" + std::to_string(N) + ")");
    ok(osdOk > fanoOk + N / 20, "heavily corrupted codewords: OSD order 2 recovers clearly more than Fano (" + std::to_string(osdOk) + " v " + std::to_string(fanoOk) + ")");
    KnownCalls& k = knownCalls(); k.clear();
    const int64_t t0 = 1797800000;
    k.note("g4abc", t0);
    ok(k.knows("G4ABC", t0 + 3600) && k.knows(" g4abc ", t0 + 6 * 86400), "a call heard is known (case and spaces aside) for the week");
    ok(!k.knows("G4ABC", t0 + 8 * 86400), "a call not heard for more than KnownCalls::kDays is forgotten");
    ok(!k.knows("G4ABD", t0), "a different call is not known");
    k.note("G4ABC", t0 + 8 * 86400);
    ok(k.knows("G4ABC", t0 + 8 * 86400 + 60), "heard again: known again");
    k.clear();
}

int main() {
    std::printf("test-wspr — the WSPR-2 decoder\n");
    protocol();
    synthetic();
    hashedAndNoise();
    subtraction();
    reportedSweep();
    reportedOnCrowd();
    osdAndKnown();
    live();
    real();
    std::printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "ALL PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
