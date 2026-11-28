// test-unlocked-bank.cpp — b98 PROTOTYPE: the shared bank on a radio whose centre MOVES (vibe_unlocked_bank.h).
//
// A synthetic tuner: one carrier at a FIXED RF frequency, the capture generated around whatever centre the "radio" is
// on, so a retune moves the carrier inside the IQ exactly as a real one does. Checks, on the real Channelizer and the
// real RxPipeline/ZoomSpectrum:
//   1. a view's slice FOLLOWS the moving centre — the carrier stays on the same output bin across a 1 kHz-step sweep
//      and across 300 kHz jumps, and every frame says the centre it was built for;
//   2. retune continuity — the frame count over the run equals the steady run's EXACTLY and the gaps (in capture time)
//      never vary by more than one block: no frame skipped, none repeated, no hold;
//   3. INDEPENDENT views on one bank (a shared-VFO radio: one tuning, two listeners zoomed differently) — each one's
//      carrier lands where ITS own centre/span says, and moving one view never interrupts the other's cadence;
//   4. the wide row keeps the engine rate through a sweep and carries the centre of the block's capture;
//   5. a view moved by whole bins keeps its pipeline (no refill = no frame gap), a span change across a decimation
//      re-primes (the shim keeps the wide row until it does).
#include "vibe_unlocked_bank.h"

#include <cmath>
#include <cstdio>
#include <vector>

using vibedsp::cf32;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("  FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } else { std::printf("  ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static constexpr double kFs = 2400000.0;
static constexpr int kFft = 32768, kBlock = 16384;
static constexpr double kCarrier = 100.0125e6;   // fixed in RF

struct Tuner {
    double ph = 0;
    void make(std::vector<cf32>& v, double rfCentre, unsigned& seed) {
        const double w = 2 * M_PI * (kCarrier - rfCentre) / kFs;
        for (auto& x : v) {
            seed = seed * 1664525u + 1013904223u; const float n1 = ((seed >> 9) & 0x3fff) / 16384.0f - 0.5f;
            seed = seed * 1664525u + 1013904223u; const float n2 = ((seed >> 9) & 0x3fff) / 16384.0f - 0.5f;
            x = cf32(0.05f * (float)std::cos(ph) + 0.01f * n1, 0.05f * (float)std::sin(ph) + 0.01f * n2);
            ph += w; if (ph > M_PI) ph -= 2 * M_PI; else if (ph < -M_PI) ph += 2 * M_PI;
        }
    }
};
static int peakBin(const float* db, int n) { int b = 0; for (int i = 1; i < n; ++i) if (db[i] > db[b]) b = i; return b; }

struct Run { long long frames = 0; double minGap = 1e9, maxGap = 0; int peakMin = 1 << 30, peakMax = -1, centreErr = 0; };

// pattern 0 steady, 1 sweep (the view rides the dial: shared VFO, 1 kHz / 50 ms), 2 the centre jumps under a fixed view
static Run runView(int pattern, double secs, double viewOffHz = 0.0) {
    vibe::UnlockedBank bank; bank.configure(kFs, kFft, 80.0);
    Run r; long long samples = 0; double last = -1;
    double rf = 100.0e6, view = kCarrier + viewOffHz;
    const double span = 20000.0;
    bank.onView([&](int, const float* db, int nb, double built, double bspan) {
        const double t = samples / kFs;
        if (last >= 0) { r.minGap = std::min(r.minGap, t - last); r.maxGap = std::max(r.maxGap, t - last); }
        last = t; ++r.frames;
        if (std::fabs(built - view) > kFs / kFft || std::fabs(bspan - span) > 1.0) ++r.centreErr;
        if (r.frames > 3) { const int p = peakBin(db, nb); r.peakMin = std::min(r.peakMin, p); r.peakMax = std::max(r.peakMax, p); }
    });
    bank.setView(0, view, span, 1024, 20.0);
    Tuner tu; unsigned seed = 1; std::vector<cf32> buf(kBlock);
    const long long total = (long long)(kFs * secs);
    for (long long done = 0; done < total; done += kBlock) {
        const double ts = done / kFs;
        if (pattern == 1) rf = 100.0e6 + 1000.0 * std::floor(ts / 0.05);
        if (pattern == 2) rf = 100.0e6 + (((int)(ts / 0.5)) % 2 ? 300e3 : 0.0);
        tu.make(buf, rf, seed);
        bank.feed(buf.data(), kBlock, rf);
        samples += kBlock;
    }
    return r;
}

int main() {
    std::printf("test-unlocked-bank\n");
    const double secs = 4.0;
    const Run st = runView(0, secs), sw = runView(1, secs), jp = runView(2, secs);
    const double block = kBlock / kFs;
    const double quant = block + (kFft - kFft / vibedsp::Channelizer::OVERLAP_DIV) / kFs;   // feed block + bank hop
    std::printf(" steady %lld frames, sweep %lld, jump %lld; peak bins %d-%d / %d-%d / %d-%d\n", st.frames, sw.frames, jp.frames,
                st.peakMin, st.peakMax, sw.peakMin, sw.peakMax, jp.peakMin, jp.peakMax);
    // 1. follows the centre
    CHECK(st.peakMax - st.peakMin <= 1, "steady: the carrier sits on one output bin (%d-%d)", st.peakMin, st.peakMax);
    CHECK(sw.peakMin >= st.peakMin - 1 && sw.peakMax <= st.peakMax + 1, "sweep 1 kHz/50 ms: the carrier stays on its bin (%d-%d vs %d-%d)", sw.peakMin, sw.peakMax, st.peakMin, st.peakMax);
    CHECK(jp.peakMin >= st.peakMin - 1 && jp.peakMax <= st.peakMax + 1, "300 kHz jumps: the carrier stays on its bin (%d-%d)", jp.peakMin, jp.peakMax);
    CHECK(st.centreErr == 0 && sw.centreErr == 0 && jp.centreErr == 0, "every frame states the centre and span it was built for (errs %d/%d/%d)",
          st.centreErr, sw.centreErr, jp.centreErr);
    // 2. continuity
    CHECK(sw.frames == st.frames && jp.frames == st.frames, "frame count through retunes = steady (%lld/%lld vs %lld)", sw.frames, jp.frames, st.frames);
    // ★ the gaps are quantised by the bank's hop (a slice is cut once a block) and by our feed block — the same in a
    //   steady run; a retune must add NOTHING to that
    CHECK(st.maxGap - st.minGap <= quant + 1e-9 && sw.minGap >= st.minGap - 1e-9 && sw.maxGap <= st.maxGap + 1e-9
          && jp.minGap >= st.minGap - 1e-9 && jp.maxGap <= st.maxGap + 1e-9,
          "retunes add no jitter: gaps within the steady run's (steady %.4f-%.4f, sweep %.4f-%.4f, jump %.4f-%.4f s)",
          st.minGap, st.maxGap, sw.minGap, sw.maxGap, jp.minGap, jp.maxGap);
    CHECK(std::fabs(st.frames / secs - 20.0) < 1.5, "the view keeps its fixed clock (%.2f fps asked 20)", st.frames / secs);
    // 3. independent views on a shared-VFO radio: one tuning, two zooms
    {
        vibe::UnlockedBank bank; bank.configure(kFs, kFft, 80.0);
        long long fa = 0, fb = 0; int pa = -1, pb = -1; double gapB = 0, lastB = -1, minB = 1e9; long long samples = 0;
        bank.onView([&](int id, const float* db, int nb, double, double) {
            if (id == 1) { ++fa; pa = peakBin(db, nb); }
            else { ++fb; pb = peakBin(db, nb); const double t = samples / kFs;
                   if (lastB >= 0) { gapB = std::max(gapB, t - lastB); minB = std::min(minB, t - lastB); } lastB = t; }
        });
        bank.setView(1, kCarrier, 20000.0, 1024, 20.0);           // listener A: centred on the carrier, deep
        bank.setView(2, kCarrier + 40000.0, 160000.0, 1024, 10.0); // listener B: panned 40 kHz up, wider, slower phone
        Tuner tu; unsigned seed = 3; std::vector<cf32> buf(kBlock);
        double rf = 100.0e6;
        for (long long done = 0; done < (long long)(kFs * secs); done += kBlock) {
            const double ts = done / kFs;
            rf = 100.0e6 + 1000.0 * std::floor(ts / 0.05);   // the shared VFO sweeps…
            if (ts > 1.0 && ts < 3.0) bank.setView(1, kCarrier + 5000.0 * std::floor((ts - 1.0) / 0.1), 20000.0, 1024, 20.0);   // …and A pans
            tu.make(buf, rf, seed);
            bank.feed(buf.data(), kBlock, rf);
            samples += kBlock;
        }
        // A ends centred 5 kHz × 19 = 95 kHz above the carrier: out of its 20 kHz view, so its peak is NOT the carrier's bin;
        // B (160 kHz span, centre +40 kHz) holds the carrier 40 kHz below centre: shifted bin 512 − 40/160·1024 = 256.
        CHECK(std::abs(pb - 256) <= 2, "listener B's own view: the carrier 40 kHz below ITS centre (bin %d, want 256)", pb);
        CHECK(std::fabs(fb / secs - 10.0) < 1.0 && std::fabs(fa / secs - 20.0) < 1.5, "each listener at its OWN rate (A %.1f fps, B %.1f fps)", fa / secs, fb / secs);
        CHECK(gapB - minB <= quant + 1e-9, "A panning never interrupts B (B's gaps %.4f-%.4f s)", minB, gapB);
        CHECK(bank.viewCount() == 2, "two views, one bank, one forward FFT");
    }
    // 4. the wide row
    {
        vibe::UnlockedBank bank; bank.configure(kFs, kFft, 80.0);
        long long rows = 0; int badPeak = 0; double rfNow = 100.0e6;
        long long straddled = 0;
        bank.onWide([&](const float* db, int n, double rf, bool clean) {
            ++rows;
            if (!clean) { ++straddled; return; }   // ★ captured partly at the old centre — flagged, the shim settles it
            const int want = n / 2 + (int)std::lround((kCarrier - rf) / (kFs / n));
            if (std::abs(peakBin(db, n) - want) > 2) ++badPeak;
        });
        Tuner tu; unsigned seed = 5; std::vector<cf32> buf(kBlock);
        for (long long done = 0; done < (long long)(kFs * secs); done += kBlock) {
            rfNow = 100.0e6 + 1000.0 * std::floor((done / kFs) / 0.05);
            tu.make(buf, rfNow, seed);
            bank.feed(buf.data(), kBlock, rfNow);
        }
        // blocks/s = 2.4e6/24576 = 97.66; decim = round(97.66/80) = 1 → every block a row
        const double want = kFs / (kFft - kFft / 4);
        CHECK(std::fabs(rows / secs - want) < 2.0, "wide row at the engine rate through a sweep (%.1f rows/s, want %.1f)", rows / secs, want);
        CHECK(badPeak == 0, "every CLEAN wide row has the carrier where its block's centre puts it (%d off)", badPeak);
        CHECK(straddled > 0 && straddled <= 2 * 80 + 2, "the rows straddling a retune are flagged, 2 per move (%lld for 80 moves)", straddled);
    }
    // 5. a span change across a decimation re-primes; a pan by whole bins does not
    {
        vibe::UnlockedBank bank; bank.configure(kFs, kFft, 80.0);
        bank.onView([](int, const float*, int, double, double) {});
        Tuner tu; unsigned seed = 9; std::vector<cf32> buf(kBlock);
        bank.setView(0, kCarrier, 20000.0, 1024, 20.0);
        for (int i = 0; i < 40; ++i) { tu.make(buf, 100e6, seed); bank.feed(buf.data(), kBlock, 100e6); }
        CHECK(bank.viewPrimed(0), "a new view primes");
        bank.setView(0, kCarrier + 2 * kFs / kFft, 20000.0, 1024, 20.0);
        tu.make(buf, 100e6, seed); bank.feed(buf.data(), kBlock, 100e6);
        CHECK(bank.viewPrimed(0), "a pan by whole bins keeps it primed (no refill, no gap)");
        bank.setView(0, kCarrier, 5000.0, 1024, 20.0);
        tu.make(buf, 100e6, seed); bank.feed(buf.data(), kBlock, 100e6);
        CHECK(!bank.viewPrimed(0), "a zoom across a decimation re-primes (the shim keeps the wide row meanwhile)");
    }
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}
