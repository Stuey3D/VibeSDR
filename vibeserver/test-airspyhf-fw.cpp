// ★★★ THE AIRSPY HF+ FIRMWARE RULES, TESTED WITHOUT A RADIO (b100, 2026-11-29 — vibe_airspyhf_fw.h, docs/v12/AIRSPY-HF-R6.md).
//
// Nobody here has an R6 unit yet, so every decision the source and the shim make from the firmware lives in that header,
// and this drives it: the version parse, the crop at every R6 rate and at every old rate (old: byte-for-byte the pre-b100
// table, copied below as it stood), the R6 offer, the benchmark verdict, and the rate choice — strong / weak / none,
// the BB die, the owner's pick, and old firmware ignoring all of it.
#include "vibe_airspyhf_fw.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace vibe::ahffw;

static int failures = 0, checks = 0;
static void ok(bool cond, const std::string& what) {
    checks++;
    if (cond) { std::printf("   ok   %s\n", what.c_str()); return; }
    failures++;
    std::printf("   FAIL %s\n", what.c_str());
}

/** The pre-b100 LocalSdrShim::edgeCutoffHz body, verbatim (after its `if (!ahf)` line). */
static double oldEdge(double sampleRate) {
    if (sampleRate <= 192001.0) return 30000.0;
    if (sampleRate <= 256001.0) return 40000.0;
    if (sampleRate <= 384001.0) return 50000.0;
    if (sampleRate <= 768001.0) return 60000.0;
    return (sampleRate - 768000.0) / 2.0;
}

int main() {
    std::printf("── version parse ──\n");
    {
        Fw f = parseFw("R6.0.0-CD");
        ok(f.known && f.major == 6 && f.minor == 0 && f.patch == 0 && f.variant == "CD" && f.raw == "R6.0.0-CD", "R6.0.0-CD");
        f = parseFw("R6.0.0-BB");
        ok(f.known && f.major == 6 && f.variant == "BB" && bbDie(f) && r6Plus(f), "R6.0.0-BB is R6 and a BB die");
        f = parseFw("R5.0.1-CD");
        ok(f.known && f.major == 5 && f.minor == 0 && f.patch == 1 && !r6Plus(f), "R5.0.1-CD is pre-R6");
        f = parseFw("R4.0.4-CD");
        ok(f.known && f.major == 4 && f.patch == 4 && !r6Plus(f), "R4.0.4-CD");
        f = parseFw("R3.0.7");
        ok(f.known && f.major == 3 && f.minor == 0 && f.patch == 7 && f.variant.empty(), "R3.0.7, no suffix");
        f = parseFw("R6.1");
        ok(f.known && f.major == 6 && f.minor == 1 && f.patch == 0 && r6Plus(f), "R6.1 (two parts)");
        f = parseFw("R7.2.10-CD");
        ok(f.known && f.major == 7 && f.patch == 10 && r6Plus(f), "R7.2.10 counts as R6+");
        f = parseFw("AIRSPY HF+ R6.0.0-CD");
        ok(f.known && f.major == 6 && f.variant == "CD", "prefixed text before the version");
        f = parseFw("  r6.0.0-cd  ");
        ok(f.known && f.major == 6 && f.variant == "CD" && f.raw == "r6.0.0-cd", "lower case, padded");
        f = parseFw("6.0.0");
        ok(f.known && f.major == 6, "bare 6.0.0");
        f = parseFw(std::string("R6.0.0-CD\0\x01\xff junk", 18));
        ok(f.known && f.major == 6 && f.raw == "R6.0.0-CD", "stops at the NUL; junk after it ignored");
        f = parseFw(std::string("R5.0.1-CD\x01\x02\xfe", 12));
        ok(f.known && f.major == 5 && f.raw == "R5.0.1-CD", "non-printable tail dropped from raw");
        f = parseFw("");
        ok(!f.known && !r6Plus(f), "empty = unknown = old rules");
        f = parseFw("garbage");
        ok(!f.known && !r6Plus(f), "no number = unknown");
        f = parseFw("R6");
        ok(!f.known && !r6Plus(f), "R6 with no minor = unknown (fail safe)");
        f = parseFw("SN:12345.6789");
        ok(!f.known, "a 5-digit run is not a version");
        f = parseFw("HFR6.0.0");
        ok(!f.known, "R glued to letters is not a version (unknown: fail safe)");
        f = parseFw("v 6.0.0");
        ok(f.known && f.major == 6, "bare scan finds 6.0.0 after other text");
    }

    std::printf("── crop: old firmware, byte for byte ──\n");
    {
        const double oldRates[] = { 192000, 228000, 256000, 384000, 456000, 650000, 768000, 912000,
                                    1024000, 1475000, 512000, 0, 192001, 768001, 768002 };
        bool same = true;
        for (double r : oldRates) if (edgeCutoffHz(r, false) != oldEdge(r)) { same = false; std::printf("     differs at %.0f\n", r); }
        ok(same, "every rate: the same figure as the pre-b100 table");
        ok(edgeCutoffHz(912000, false) == 72000 && shownSpanHz(912000, false) == 768000, "912 -> 72 kHz per side, 768 shown");
        ok(edgeCutoffHz(768000, false) == 60000 && shownSpanHz(768000, false) == 648000, "768 -> 60 per side, 648 shown");
        ok(edgeCutoffHz(228000, false) == 40000, "228 -> 40 per side");
        ok(shownSpanHz(1475000, false) == 768000, "(why this exists) 1475 on the old rule shows only 768");
    }

    std::printf("── crop: R6, Airspy's 80 %% at every rate ──\n");
    {
        struct { double rate, edge, shown; } t[] = {
            { 1475000, 147500, 1180000 }, { 1024000, 102400, 819200 }, { 768000, 76800, 614400 },
            { 650000, 65000, 520000 }, { 512000, 51200, 409600 }, { 256000, 25600, 204800 }, { 192000, 19200, 153600 } };
        for (auto& x : t) {
            char b[96]; std::snprintf(b, sizeof b, "%.0f -> %.0f per side, %.0f shown", x.rate, x.edge, x.shown);
            ok(std::fabs(edgeCutoffHz(x.rate, true) - x.edge) < 1e-6 && std::fabs(shownSpanHz(x.rate, true) - x.shown) < 1e-6, b);
        }
    }

    // ★ THE REAL LISTS, read from the owner's HF+ Discovery before and after flashing (2026-11-29), in the radio's order.
    const std::vector<uint32_t> oldList = { 912000, 768000, 650000, 456000, 384000, 228000, 192000 };              // R5.0.1-CD
    const std::vector<uint32_t> r6List  = { 1475000, 1024000, 768000, 650000, 512000, 256000, 192000 };           // R6.0.0-CD
    std::printf("── the R6 offer ──\n");
    {
        auto o = r6Offer(r6List);
        ok(o.size() == 3 && o[0] == 1475000 && o[1] == 1024000 && o[2] == 768000, "1475, 1024, 768 — widest first");
        o = r6Offer({ 192000, 768000, 1024000 });
        ok(o.size() == 2 && o[0] == 1024000 && o[1] == 768000, "only what the radio lists");
        o = r6Offer({ 1474560, 1024000 });
        ok(o.size() == 2 && o[0] == 1474560, "a non-round 1474560 matches 1475 (the radio's figure is kept)");
        o = r6Offer({ 192000, 256000 });
        ok(o.empty(), "a list with none of them: empty offer");
    }

    std::printf("── benchmark verdict ──\n");
    {
        ok(!benchFromJson("").have, "no file = no verdict");
        // ★ An HF+ row as vibe_benchmark.h writes it (vibe_benchmark_ahf.h), at a given % of a core.
        auto ahfRow = [](double pct) {
            char b[256];
            std::snprintf(b, sizeof b, "{\"id\":\"ahf_iq_1475\",\"label\":\"Airspy HF+ sample path @ 1475 kS/s\",\"rate\":1475000,"
                                       "\"pct\":%.1f,\"grade\":\"green\",\"thread\":\"vibe-ahf-iq\",\"threads\":{\"vibe-ahf-iq (Zero-IF: IQ balancer + rotator)\":%.1f}}",
                          pct, pct);
            return std::string(b);
        };
        const std::string weakRows =
            "{\"id\":\"nfm_2048\",\"label\":\"NFM @ 912 kS/s\",\"rate\":912000,\"pct\":45.0,\"grade\":\"green\","
            "\"thread\":\"vibe-dsp\",\"threads\":{\"vibe-dsp\":45.0}},{\"id\":\"am_2048\",\"label\":\"AM @ 912 kS/s\",\"rate\":912000,"
            "\"pct\":48.0,\"grade\":\"green\",\"thread\":\"vibe-dsp\",\"threads\":{}}";
        const std::string weak = "{\"v\":1,\"rows\":[" + weakRows + "],\"cores\":4}";
        Bench b = benchFromJson(weak);
        ok(b.have && std::fabs(b.demod1475 - 48.0 * 1475000 / 912000) < 0.01 && b.from == "am_2048" && b.cores == 4,
           "demod: worst row projected to 1475 (AM 48 % at 912 -> 77.6 %)");
        ok(b.estimated && b.iq1475 < 0 && std::fabs(b.pct1475 - b.demod1475 * kNoIqRowFactor) < 0.01,
           "no ahf_iq_1475 row: verdict = demod x 3.5, marked estimated");
        ok(!strongHost(b), "weak host, old file: not headroom");
        b = benchFromJson("{\"v\":1,\"rows\":[" + weakRows + "," + ahfRow(20.0) + "],\"cores\":4}");
        ok(b.have && !b.estimated && std::fabs(b.iq1475 - 20.0) < 0.01 && std::fabs(b.pct1475 - b.demod1475) < 0.01 && !strongHost(b),
           "weak host with a light HF+ row: the demod (77.6 %) is the worse — still not headroom");

        // ★★ THE XCOVER, as measured 2026-11-29: the demod rows project 15 % (wfm_1024) and the HF+ thread ran at 53 %.
        const std::string xcRows = "{\"id\":\"wfm_1024\",\"label\":\"WFM\",\"rate\":1024000,\"pct\":10.4,\"threads\":{}}";
        b = benchFromJson("{\"rows\":[" + xcRows + "],\"cores\":8}");
        ok(b.have && b.estimated && std::fabs(b.demod1475 - 10.4 * 1475000 / 1024000) < 0.01 && b.from == "wfm_1024",
           "XCover, old file: demod 15 % projected (wfm_1024)");
        ok(std::fabs(b.pct1475 - 15.0 * 3.5) < 0.5 && strongHost(b), "…x3.5 = 52 % estimated: still headroom on 8 cores");
        b = benchFromJson("{\"rows\":[" + xcRows + "," + ahfRow(53.0) + "],\"cores\":8}");
        ok(!b.estimated && std::fabs(b.pct1475 - 53.0) < 0.01 && strongHost(b), "XCover with the row at 53 %: verdict 53 %, headroom");
        b = benchFromJson("{\"rows\":[" + xcRows + "," + ahfRow(75.0) + "],\"cores\":8}");
        ok(!b.estimated && std::fabs(b.pct1475 - 75.0) < 0.01 && !strongHost(b),
           "★ the case this exists for: demod 15 % but the HF+ thread 75 % -> NOT headroom (the old rule said 15 %)");

        const std::string strongRows =
            "{\"id\":\"ssb_2048\",\"label\":\"SSB\",\"rate\":912000,\"pct\":12.0,\"threads\":{}},"
            "{\"id\":\"wfm_2400\",\"label\":\"WFM\",\"rate\":2400000,\"pct\":30.0,\"threads\":{}},"
            "{\"id\":\"zoom_2048\",\"label\":\"zoom\",\"rate\":2048000,\"pct\":99.0,\"threads\":{}}";
        b = benchFromJson("{\"rows\":[" + strongRows + "],\"cores\":4}");
        ok(b.have && b.demod1475 < 20 && b.estimated && std::fabs(b.pct1475 - b.demod1475 * 3.5) < 0.01 && strongHost(b),
           "fast host, old file: ~19 % demod x3.5 = 68 % — still (just) headroom (rows it does not read ignored)");
        b = benchFromJson("{\"rows\":[" + strongRows + "," + ahfRow(4.0) + "],\"cores\":4}");
        ok(!b.estimated && std::fabs(b.pct1475 - b.demod1475) < 0.01 && strongHost(b), "fast host with the row (4 %): the demod is the worse, headroom");
        b = benchFromJson("{\"rows\":[" + ahfRow(30.0) + "],\"cores\":4}");
        ok(b.have && !b.estimated && b.demod1475 < 0 && std::fabs(b.pct1475 - 30.0) < 0.01 && strongHost(b),
           "the HF+ row alone (no demod rows ran): it is the verdict");
        b = benchFromJson("{\"rows\":[{\"id\":\"ahf_iq_1475\",\"rate\":1475000,\"pct\":-1}]}");
        ok(!b.have, "an HF+ row that could not be measured (pct -1) is not read");

        const std::string single = "{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":912000,\"pct\":36.0}],\"cores\":1}";
        b = benchFromJson(single);
        ok(b.have && b.cores == 1 && !strongHost(b), "one core: 58 % projected (x3.5 estimated) is not headroom (50 % line)");
        b = benchFromJson("{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":912000,\"pct\":5.0}," + ahfRow(45.0) + "],\"cores\":1}");
        ok(b.have && b.cores == 1 && std::fabs(b.pct1475 - 45.0) < 0.01 && strongHost(b), "one core, the HF+ row 45 %: under the 50 % line");
        b = benchFromJson("{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":912000,\"pct\":5.0}," + ahfRow(55.0) + "],\"cores\":1}");
        ok(!strongHost(b), "one core, the HF+ row 55 %: over the 50 % line");
        b = benchFromJson("{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":912000,\"pct\":12.0}],\"cores\":1}");
        ok(b.estimated && std::fabs(b.pct1475 - 12.0 * 1475 / 912 * 3.5) < 0.01 && !strongHost(b), "one core, old file: 19 % x3.5 = 68 % > 50");
        b = benchFromJson("{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":0,\"pct\":10}]}");
        ok(!b.have, "a row with no rate is not read");

        // ★ the words the log line carries
        b = benchFromJson("{\"rows\":[" + xcRows + "," + ahfRow(22.0) + "],\"cores\":8}");
        std::string w = benchWords(b);
        ok(w.find("HF+ sample path 22% of a core at 1475 (measured)") != std::string::npos && w.find("demod 15% (wfm_1024)") != std::string::npos,
           "words, measured: \"" + w + "\"");
        b = benchFromJson("{\"rows\":[" + xcRows + "],\"cores\":8}");
        w = benchWords(b);
        ok(w.find("not measured") != std::string::npos && w.find("x3.5 = 52%") != std::string::npos && w.find("estimated") != std::string::npos
           && w.find("re-run the benchmark") != std::string::npos, "words, estimated: \"" + w + "\"");
    }

    std::printf("── the IQ balancer override (one place: the source and the benchmark row) ──\n");
    {
        const BalancerCfg bc = balancerOverride();
#if defined(__aarch64__) && defined(__linux__) && !defined(__ANDROID__)
        ok(bc.apply && bc.buffersToSkip == 4 && bc.fftIntegration == 2 && bc.fftOverlap == 1 && bc.corrIntegration == 4, "arm64 Linux: the light settings");
#else
        ok(!bc.apply, "this platform: the library's own settings (no override)");
#endif
    }

    std::printf("── rate choice ──\n");
    {
        Bench none, strong, weak;
        strong.have = true; strong.pct1475 = 30; strong.cores = 4; strong.from = "nfm_2048";
        weak.have = true;   weak.pct1475 = 85;   weak.cores = 4;   weak.from = "nfm_2048";
        const Fw r6cd = parseFw("R6.0.0-CD"), r6bb = parseFw("R6.0.0-BB"), r5 = parseFw("R5.0.1-CD"), unk = parseFw("");

        Choice c = chooseRate(r6List, r6cd, strong, kAutoRate);
        ok(c.rate == 1475000 && !c.pinned && c.autoRate == 1475000, "R6 CD, strong host, Automatic -> 1475");
        c = chooseRate(r6List, r6cd, weak, kAutoRate);
        ok(c.rate == 1024000 && !c.pinned, "R6 CD, weak host -> 1024");
        c = chooseRate(r6List, r6cd, none, kAutoRate);
        ok(c.rate == 1024000 && c.why.find("no benchmark") != std::string::npos, "R6, no benchmark -> 1024, and says so");
        c = chooseRate(r6List, r6bb, strong, kAutoRate);
        ok(c.rate == 1024000 && c.why.find("BB") != std::string::npos, "R6 BB die, strong host -> 1024 (Airspy's warning)");
        c = chooseRate(r6List, r6bb, strong, 1475000);
        ok(c.rate == 1475000 && c.pinned && c.autoRate == 1024000, "R6 BB die: the owner may still pick 1475");
        c = chooseRate(r6List, r6cd, strong, 768000);
        ok(c.rate == 768000 && c.pinned, "owner pick 768 on a strong host is honoured");
        c = chooseRate(r6List, r6cd, weak, 1475000);
        ok(c.rate == 1475000 && c.pinned, "owner pick 1475 on a weak host is honoured (the benchmark never hides)");
        c = chooseRate(r6List, r6cd, strong, 0);
        ok(c.rate == 1475000 && !c.pinned, "rate 0 = Automatic");
        c = chooseRate(r6List, r6cd, weak, 2400000);
        ok(c.rate == 1024000 && !c.pinned, "a dongle's 2.4 M carried in the config = Automatic");
        c = chooseRate(r6List, r6cd, weak, 650000);
        ok(c.rate == 1024000 && !c.pinned, "650 (listed, not offered) = Automatic");
        c = chooseRate({ 192000, 768000, 1475000 }, r6cd, weak, kAutoRate);
        ok(c.rate == 768000, "weak host, radio lacks 1024 -> the widest offered below it");
        c = chooseRate({ 1475000 }, r6cd, weak, kAutoRate);
        ok(c.rate == 1475000, "nothing at or below the target -> the widest offered");
        c = chooseRate({ 192000, 256000, 300000 }, r6cd, strong, kAutoRate);
        ok(c.rate == 300000 && c.autoRate == 0, "R6 with an unexpected list: its own top rate, no choice");

        // ★ the why text through chooseRate, measured and estimated
        Bench meas = benchFromJson("{\"rows\":[{\"id\":\"wfm_1024\",\"rate\":1024000,\"pct\":10.4},"
                                   "{\"id\":\"ahf_iq_1475\",\"rate\":1475000,\"pct\":22.0}],\"cores\":8}");
        c = chooseRate(r6List, r6cd, meas, kAutoRate);
        ok(c.rate == 1475000 && c.why.find("(measured)") != std::string::npos && c.why.find("headroom for 1475") != std::string::npos,
           "R6, measured row 22 %: 1475 — \"" + c.why + "\"");
        Bench est = benchFromJson("{\"rows\":[{\"id\":\"wfm_1024\",\"rate\":1024000,\"pct\":10.4}],\"cores\":8}");
        c = chooseRate(r6List, r6cd, est, kAutoRate);
        ok(c.rate == 1475000 && c.why.find("estimated") != std::string::npos, "R6, old file (52 % estimated): 1475, said as estimated");
        Bench heavy = benchFromJson("{\"rows\":[{\"id\":\"wfm_1024\",\"rate\":1024000,\"pct\":10.4},"
                                    "{\"id\":\"ahf_iq_1475\",\"rate\":1475000,\"pct\":75.0}],\"cores\":8}");
        c = chooseRate(r6List, r6cd, heavy, kAutoRate);
        ok(c.rate == 1024000 && c.why.find("not enough headroom") != std::string::npos, "R6, the HF+ row 75 %: 1024 — \"" + c.why + "\"");
        Bench pi2 = benchFromJson("{\"rows\":[{\"id\":\"nfm_2048\",\"rate\":912000,\"pct\":30.0}],\"cores\":4}");
        c = chooseRate(r6List, r6cd, pi2, kAutoRate);
        ok(c.rate == 1024000, "R6, a Pi 2-class old file (demod 49 %, x3.5 = 170 %): 1024 — the old rule said 1475");

        bool oldIgnores = true;
        for (const Fw* fw : { &r5, &unk })
            for (const Bench* b : { &none, &strong, &weak })
                for (double ask : { 0.0, 768000.0, 912000.0, 1475000.0, 2400000.0 }) {
                    const Choice o = chooseRate(oldList, *fw, *b, ask);
                    if (o.rate != 912000 || o.pinned || o.autoRate != 0) oldIgnores = false;
                }
        ok(oldIgnores, "old / unreadable firmware: 912 always, whatever the benchmark or the request; no choice");
        c = chooseRate({ 768000, 912000, 1475000 }, r5, strong, 1475000);
        ok(c.rate == 1475000 && !c.pinned, "old firmware listing 1475 (hypothetical): its top rate, as before b100");
        c = chooseRate({}, r6cd, strong, 0);
        ok(c.rate == 0, "no rates: 0 (the source falls back to 912 before asking)");
    }

    std::printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
