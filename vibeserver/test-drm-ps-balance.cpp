// test-drm-ps-balance.cpp — a DRM parametric-stereo station whose PAN pins it to one side is played centred
// (vibe_drm_audiodec.h DrmPsBalanceGuard; Stuart 2026-12-03, "SNR Saftica" 5955 kHz: "the stereo is all in one ear").
//   1. THE GUARD ALONE (always runs, synthetic): a PS image held 8 dB left folds to (L+R)/2 within a few seconds and
//      stays there; a centred PS image with real width passes BIT FOR BIT; a short hard pan (2 s) is a mix, not a
//      fault — untouched; a biased stretch that ends releases back to bit-exact pass-through; silence never trips it;
//      the crossfade has no click.
//   2. THE REAL STATION (FAAD2 + patches 0010/0011 + the capture): ~/VibeSDR-test-audio/drm-5955-ps/drm_5955000_48000.cu8
//      (raw IQ off the RX888 server's IQ tap, 2026-12-03 19:16 UTC, README there) through the receiver and
//      DrmAudioDecoder. RAW (FAAD2 as the spec says) is +10.3 dB L over R; CORRECTED must be RE-CENTRED (PAN pinned at +7
//      → a second decoder with PAN offset −7, Stuart 12-03 — not the mono fallback) within 8 s: |L−R| under 1 dB,
//      stereo kept (correlation 0.95 … 0.999), no sample over full scale, no level makeup; bit for bit RAW before it.
//   3. MPEG-4 PS (SBR extension id 2) IN DRM — FAAD2 patch 0010-drm-mpeg-ps: the same station's access units with each
//      DRM-PS payload rewritten as an MPEG-PS one of IID 0, ICC 2 (drm_5955000_mpegps_iid0_icc2.drmau, made by
//      craft_mpegps.py beside it; SBR CRC-8 recomputed). Must come out as REAL stereo — centred, L/R correlation well
//      under 1 (unpatched FAAD2: L = R, correlation 0.996 — the ICC thrown away) — and the balance guard must leave it be.
// Parts 2 and 3 are NOT RUN without FAAD2 (VIBE_HAVE_FAAD2) or the test audio; part 1 always runs.
#include "decoders/drm/drm_audio.h"
#include "decoders/drm/drm_receiver.h"
#include "vibe_drm_audiodec.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++fails; std::printf("   FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static double db(double e) { return 10.0 * std::log10(e + 1e-20); }
struct Bal { double l = 0, r = 0, lr = 0; size_t n = 0;
    void add(float L, float R) { l += double(L) * L; r += double(R) * R; lr += double(L) * R; ++n; }
    double diffDb() const { return db(l) - db(r); }
    double corr() const { return lr / std::sqrt(l * r + 1e-30); } };

// Programme-like mono: noise through a slow envelope (talk/music-ish level movement), 48 kHz, frames of 1920.
static std::vector<float> mono(double secs, unsigned seed) {
    std::mt19937 g(seed); std::normal_distribution<float> n(0.f, 0.1f);
    std::vector<float> m(size_t(secs * 48000));
    for (size_t i = 0; i < m.size(); ++i) m[i] = n(g) * float(0.6 + 0.4 * std::sin(2 * M_PI * 0.7 * double(i) / 48000));
    return m;
}
// Run interleaved stereo through a guard in 1920-frame blocks (a DRM HE-AAC frame at 48 kHz out of FAAD2).
static std::vector<float> run(vibe::DrmPsBalanceGuard& g, std::vector<float> st) {
    for (size_t f = 0; f * 2 < st.size(); f += 1920) g.process(st.data() + f * 2, std::min<size_t>(1920, st.size() / 2 - f), 48000);
    return st;
}

static void part1() {
    std::printf("── 1. the guard alone (synthetic)\n");
    {   // biased: the PAN +7 low-band gains, 2·2^G/(1+2^G) and 2/(1+2^G) with 2^G = 2.51 (8 dB)
        const auto m = mono(20, 1); const float gl = 2 * 2.51f / 3.51f, gr = 2 / 3.51f;
        std::vector<float> st(m.size() * 2);
        for (size_t i = 0; i < m.size(); ++i) { st[2 * i] = m[i] * gl; st[2 * i + 1] = m[i] * gr; }
        vibe::DrmPsBalanceGuard g; const auto o = run(g, st);
        Bal in, out; for (size_t i = 0; i < m.size(); ++i) in.add(st[2 * i], st[2 * i + 1]);
        size_t first = 0; for (size_t i = 0; i < m.size(); ++i) if (o[2 * i] == o[2 * i + 1] && o[2 * i] != 0) { first = i; break; }
        for (size_t i = m.size() / 2; i < m.size(); ++i) out.add(o[2 * i], o[2 * i + 1]);
        double maxErr = 0; for (size_t i = m.size() / 2; i < m.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(o[2 * i] - m[i])));
        std::printf("   8 dB left: in %+.1f dB; folded fully after %.2f s; second half %+.2f dB, corr %.3f, max |out − core| %.2g\n",
                    in.diffDb(), double(first) / 48000, out.diffDb(), out.corr(), maxErr);
        CHECK(g.folding(), "never folded an 8 dB PS bias");
        CHECK(first > 0 && first < 48000 * 6, "full fold at %.2f s (want under 6 s)", double(first) / 48000);
        CHECK(std::fabs(out.diffDb()) < 0.01 && maxErr < 1e-5, "folded output is not the mono core (%+.3f dB, %.2g)", out.diffDb(), maxErr);
        // ★ no click: the largest sample step through the crossfade no bigger than the programme's own
        double stepIn = 0, stepOut = 0;
        for (size_t i = 1; i < m.size(); ++i) { stepIn = std::max(stepIn, double(std::fabs(st[2 * i] - st[2 * i - 2])));
                                                 stepOut = std::max(stepOut, double(std::fabs(o[2 * i] - o[2 * i - 2]))); }
        CHECK(stepOut <= stepIn * 1.01, "crossfade step %.3f > programme's %.3f", stepOut, stepIn);
    }
    {   // centred with width: L = m + s, R = m − s (uncorrelated side) — must be untouched
        const auto m = mono(20, 2), s = mono(20, 3);
        std::vector<float> st(m.size() * 2);
        for (size_t i = 0; i < m.size(); ++i) { st[2 * i] = m[i] + 0.4f * s[i]; st[2 * i + 1] = m[i] - 0.4f * s[i]; }
        vibe::DrmPsBalanceGuard g; const auto o = run(g, st);
        CHECK(o == st, "a centred PS image was altered");
        std::printf("   centred with width: %s\n", o == st ? "bit for bit" : "ALTERED");
    }
    {   // a 2 s hard pan in the middle of centred programme: a mix, not a fault
        const auto m = mono(20, 4);
        std::vector<float> st(m.size() * 2);
        for (size_t i = 0; i < m.size(); ++i) { const bool pan = i >= 8 * 48000 && i < 10 * 48000;
            st[2 * i] = m[i] * (pan ? 1.9f : 1.f); st[2 * i + 1] = m[i] * (pan ? 0.1f : 1.f); }
        vibe::DrmPsBalanceGuard g; const auto o = run(g, st);
        CHECK(o == st, "a 2 s hard pan was folded");
        std::printf("   2 s hard pan: %s\n", o == st ? "untouched" : "FOLDED");
    }
    {   // biased for 15 s, then centred for 25 s: releases, and ends bit-exact
        const auto m = mono(40, 5);
        std::vector<float> st(m.size() * 2);
        for (size_t i = 0; i < m.size(); ++i) { const bool b = i < 15 * 48000;
            st[2 * i] = m[i] * (b ? 1.6f : 1.f); st[2 * i + 1] = m[i] * (b ? 0.4f : 1.f); }
        vibe::DrmPsBalanceGuard g; const auto o = run(g, st);
        bool tailExact = true; for (size_t i = 35 * 48000 * 2; i < st.size(); ++i) tailExact &= o[i] == st[i];
        CHECK(!g.folding() && tailExact, "did not release after the bias ended (folding %d, tail exact %d)", g.folding(), tailExact);
        std::printf("   bias that ends: %s\n", tailExact ? "released, last 5 s bit for bit" : "STUCK");
    }
    {   // silence (and near-silence) on one side only now and then never trips it on its own
        std::vector<float> st(48000 * 20 * 2, 0.0f);
        vibe::DrmPsBalanceGuard g; const auto o = run(g, st);
        CHECK(!g.folding() && o == st, "silence tripped the guard");
    }
}

#if defined(VIBE_HAVE_FAAD2)
static void part2() {
    const char* d = getenv("VIBE_TEST_AUDIO"); const char* home = getenv("HOME");
    const std::string path = (d ? std::string(d) : std::string(home ? home : ".") + "/VibeSDR-test-audio") + "/drm-5955-ps/drm_5955000_48000.cu8";
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::printf("── 2. NOT RUN — %s missing\n", path.c_str()); return; }
    using namespace vibedrm;
    Receiver rx; AudioFramer fr; vibe::DrmAudioDecoder dec; std::vector<float> pcm, raw; int mode = -1;
    double fixAt = -1; int fixKind = 0; bool sawMono = false; size_t pcmAtOpen = 0;
    rx.onLogicalFrame = [&](const LogicalFrame& lf) {
        const ServiceSdc& sv = rx.status().sdc.svc[0];
        if (!sv.audio.present || sv.audio.streamId != lf.stream) return;
        if (fr.configure(sv.audio)) { dec.open(fr); mode = sv.audio.audioMode; pcmAtOpen = pcm.size(); }
        std::vector<AccessUnit> aus;
        fr.push(lf.bytes.data(), lf.bytes.size() - (sv.audio.text ? 4 : 0), aus);
        for (auto& au : aus) {
            dec.decode(au, pcm, &raw);
            if (dec.psFix() == 2) sawMono = true;
            if (fixAt < 0 && dec.psFix() != 0) { fixAt = double(pcm.size() - pcmAtOpen) / 2 / 48000; fixKind = dec.psFix(); }
        }
    };
    std::vector<uint8_t> b(48000 * 2); std::vector<cf> x(48000); size_t n;
    while ((n = std::fread(b.data(), 2, 48000, f)) > 0) {
        for (size_t i = 0; i < n; ++i) x[i] = cf((float(b[2 * i]) - 127.5f) * 256.f, (float(b[2 * i + 1]) - 127.5f) * 256.f);
        rx.feed(x.data(), int(n), 48000);
    }
    std::fclose(f);
    const size_t frames = pcm.size() / 2;
    size_t same = 0; while (same < frames && pcm[2 * same] == raw[2 * same] && pcm[2 * same + 1] == raw[2 * same + 1]) ++same;
    // ★ over full scale counted from where the correction starts — before it, CORRECTED is RAW (which peaks at +9 dBFS)
    Bal tail, rt; size_t over = 0; float pk = 0;
    for (size_t i = 0; i < frames; ++i) {
        if (i >= 48000 * 10) { tail.add(pcm[2 * i], pcm[2 * i + 1]); rt.add(raw[2 * i], raw[2 * i + 1]); }
        if (i >= same) for (int c = 0; c < 2; ++c) { const float v = std::fabs(pcm[2 * i + c]); pk = std::max(pk, v); if (v > 1.0f) ++over; }
    }
    const double rmsC = db((tail.l + tail.r) / double(2 * tail.n)), rmsR = db((rt.l + rt.r) / double(2 * rt.n));
    std::printf("── 2. SNR Saftica 5955 kHz (%s): audio mode %d, %lld frames decoded, %lld concealed, %.1f s\n"
                "   %s from %.1f s (corrected = raw bit for bit for the first %.1f s); mono fallback %s\n"
                "   after 10 s — CORRECTED: %+.2f dB L−R, corr %.3f, RMS %.1f dBFS; once corrected peak %.3f, %zu samples over full scale\n"
                "                RAW:       %+.2f dB L−R, corr %.3f, RMS %.1f dBFS (no level makeup: %+.1f dB)\n",
                dec.backend().c_str(), mode, (long long)dec.unitsGood(), (long long)dec.unitsConcealed(), frames / 48000.0,
                fixKind == 1 ? "RE-CENTRED" : fixKind == 2 ? "FOLDED TO MONO" : "NOT CORRECTED", fixAt, same / 48000.0,
                sawMono ? "USED" : "never used", tail.diffDb(), tail.corr(), rmsC, pk, over, rt.diffDb(), rt.corr(), rmsR, rmsC - rmsR);
    CHECK(mode == 1, "audio mode %d, the capture is a PS service (1)", mode);
    CHECK(dec.unitsGood() > 1500, "only %lld frames decoded", (long long)dec.unitsGood());
#if defined(VIBE_FAAD_DRM_PS_PAN)
    CHECK(fixKind == 1 && fixAt >= 0 && fixAt < 8, "%s at %.1f s (want RE-CENTRED under 8 s)", fixKind == 2 ? "mono" : "fix", fixAt);
    CHECK(!sawMono, "the mono fallback ran on a PAN the re-centre handles");
    CHECK(tail.corr() > 0.95 && tail.corr() < 0.999, "after 10 s correlation %.3f (want stereo kept: 0.95 … 0.999)", tail.corr());
#else
    // ★ a FAAD2 without patch 0011 cannot re-centre: the fallback (blended to mono) is what it must do instead
    std::printf("   (this FAAD2 has no patch 0011 — the mono fallback is the expected correction)\n");
    CHECK(fixKind == 2 && fixAt >= 0 && fixAt < 8, "fix %d at %.1f s (want the mono fallback under 8 s)", fixKind, fixAt);
#endif
    CHECK(std::fabs(tail.diffDb()) < 1.0, "after 10 s still %+.2f dB L−R", tail.diffDb());
    CHECK(over == 0 && pk <= 1.0f, "%zu corrected samples over full scale (peak %.3f)", over, pk);
    CHECK(raw.size() == pcm.size(), "raw %zu, corrected %zu frames", raw.size() / 2, pcm.size() / 2);
    CHECK(rt.diffDb() > 8.0, "RAW is %+.2f dB — not the decoder's own audio", rt.diffDb());
    CHECK(same >= size_t(48000), "corrected differs from raw after only %.2f s — before any fault was timed", same / 48000.0);
    CHECK(std::fabs(rmsC - rmsR) < 2.0, "corrected %.1f vs raw %.1f dBFS", rmsC, rmsR);
}

static void part3() {
#if !defined(VIBE_FAAD_DRM_PS_PAN)
    // ★ patches 0010 and 0011 go together in the series: a library without 0011's header is older than both
    std::printf("── 3. NOT RUN — this FAAD2 predates patches 0010/0011 (rebuild it: build-deps.sh / build-faad2.sh)\n");
    return;
#endif
    const char* d = getenv("VIBE_TEST_AUDIO"); const char* home = getenv("HOME");
    const std::string path = (d ? std::string(d) : std::string(home ? home : ".") + "/VibeSDR-test-audio") + "/drm-5955-ps/drm_5955000_mpegps_iid0_icc2.drmau";
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::printf("── 3. NOT RUN — %s missing\n", path.c_str()); return; }
    std::vector<uint8_t> b; { uint8_t t[65536]; size_t n; while ((n = std::fread(t, 1, sizeof t, f)) > 0) b.insert(b.end(), t, t + n); }
    std::fclose(f);
    vibedrm::AudioInfo a; a.present = true; a.coding = 0; a.sbr = 1; a.audioMode = 1; a.srCode = 3;   // HE-AAC v2, 24 kHz core
    vibe::DrmFaad dec; CHECK(dec.open(a), "FAAD2 refused HE-AAC v2 PS");
    std::vector<float> pcm, rawOut;
    for (size_t p = 16; p + 2 <= b.size();) {
        const size_t n = size_t(b[p]) | size_t(b[p + 1]) << 8; p += 2;
        if (p + n > b.size() || n < 2) break;
        vibedrm::AccessUnit au; au.crc = b[p]; au.data.assign(b.begin() + long(p) + 1, b.begin() + long(p + n)); p += n;
        dec.decode(au, pcm, &rawOut);
    }
    Bal t; for (size_t i = 48000 * 10; i < pcm.size() / 2; ++i) t.add(pcm[2 * i], pcm[2 * i + 1]);
    std::printf("── 3. MPEG PS (id 2) in DRM, IID 0 / ICC 2: %lld frames, %.1f s; after 10 s %+.2f dB L−R, corr %.3f, guard %s\n",
                (long long)dec.good(), pcm.size() / 2 / 48000.0, t.diffDb(), t.corr(), dec.psCentred() ? "ENGAGED" : "idle");
    CHECK(dec.good() > 4000, "only %lld frames decoded", (long long)dec.good());
    CHECK(t.corr() < 0.95, "correlation %.3f — the MPEG PS was not applied (FAAD2 without patch 0010 gives 0.996)", t.corr());
    CHECK(std::fabs(t.diffDb()) < 1.5, "%+.2f dB L−R for IID 0", t.diffDb());
    CHECK(dec.psFix() == vibe::DrmFaad::kNone, "a centred MPEG-PS image was corrected (%d)", int(dec.psFix()));
    CHECK(pcm == rawOut, "a centred MPEG-PS stream is not passed bit for bit");
}
#endif

int main() {
    part1();
#if defined(VIBE_HAVE_FAAD2)
    part2();
    part3();
#else
    std::printf("── 2, 3. NOT RUN — this build has no FAAD2 (VIBE_HAVE_FAAD2)\n");
#endif
    std::printf("%s — %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails ? 1 : 0;
}
