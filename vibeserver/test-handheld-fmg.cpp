// test-handheld-fmg.cpp — ★★★ 12-12 THE R36S HANDHELD'S WFM PATH RUNS G, WITH THE WEB'S FIGURE (Stuart: "the r36s should get
// the new SDR based FM NR").
//
// The handheld's engine plays its own audio (the speaker socket), so G runs in the engine (vibe_handheld_fmg.h, called from
// local_sdr_shim.cpp's one-listener audio path) instead of in a browser. This pins that it is the SAME G the web's page runs:
//   1. G's figure: clamp(3.1 + 1.6·sig.snr, 0, 60), NaN passed through as JS's Math.min / Math.max do.
//   2. Which blocks: WFM, two ears, not the AM family, not folded to mono.
//   3. BIT-IDENTICAL to the web's own web/wasm/voicenr_wasm.cpp driven as the page's Worker drives it (clientNr.ts: vnr_set with
//      the raw sig.snr and broadcast = 1, then vnr_side with G's figure) — sliders 50 / 75 / 100 (the web's nrStrength),
//      Adaptive on and off, an SNR that moves (and goes unknown), frame sizes that change.
//   4. A WRONG figure (the raw sig.snr straight into G) is caught — so (3) proves the figure, not just the engine.
//   5. The shim: the handheld's WFM block calls processWfmStereo with the meter's sig.snr (rx.nrSnrDb(sharedChanSnr_)), only
//      on the handheld, and the old wsp is held off there; setVibeServerFmDefaults forces fmNr off on the handheld too.
#include "vibe_handheld_fmg.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

extern "C" {   // web/wasm/voicenr_wasm.cpp, compiled for the host
void* vnr_create(int sampleRate);
void  vnr_destroy(void* e);
float* vnr_buffer(void* e, int n);
void  vnr_set(void* e, float strength, int autoOn, float gainDb, float carrierDb, float snrDb, int broadcast);
float vnr_side(void* e, int n, float strength, int autoOn, float snrDb);
}

static int checks = 0, fails = 0;
static void ok(bool c, const std::string& what) { checks++; if (!c) { fails++; std::printf("FAIL %s\n", what.c_str()); } else std::printf("ok   %s\n", what.c_str()); }

/** vfoDsp.ts nrStrength — the web's slider → the wire's strength. */
static float webStrength(double pct) { const double p = std::max(0.0, std::min(100.0, pct)); return (float)(p <= 80 ? p / 80 : 1 + (p - 80) / 20 * 1.0); }
/** clientNr.ts's figure, written out independently: Math.min(60, Math.max(0, 3.1 + 1.6 * snr)) (NaN stays NaN in JS). */
static float jsGSnr(float snr) { if (std::isnan(snr)) return NAN; return std::min(60.0f, std::max(0.0f, 3.1f + 1.6f * snr)); }

static uint32_t rng = 777u;
static float noise() { rng = rng * 1664525u + 1013904223u; return ((float)(rng >> 8) / 16777216.0f - 0.5f); }
static void station(std::vector<float>& L, std::vector<float>& R, int samples) {
    L.resize(samples); R.resize(samples);
    for (int i = 0; i < samples; i++) {
        const double t = i / 48000.0, env = 0.5 + 0.5 * std::sin(2 * M_PI * 2.7 * t);
        const double mid = env * (0.1 * std::sin(2 * M_PI * 330 * t) + 0.04 * std::sin(2 * M_PI * 1250 * t)) + 0.01 * noise();
        const double side = 0.02 * env * std::sin(2 * M_PI * 520 * t) + 0.035 * noise();
        L[i] = (float)(mid + side); R[i] = (float)(mid - side);
    }
}

struct Run { std::vector<float> L, R; std::vector<float> lv; };
/** `figure`: 0 = the handheld (vibehh::processWfmStereo), 1 = the web's page, 2 = the web's page fed the WRONG figure. */
static Run run(int figure, double pct, bool autoOn, const std::vector<float>& inL, const std::vector<float>& inR) {
    Run out; out.L = inL; out.R = inR;
    const float st = webStrength(pct);
    vibedsp::FmGNr g(48000);
    void* e = vnr_create(48000);
    const int sizes[3] = {960, 480, 1920};
    int at = 0, k = 0;
    while (at < (int)inL.size()) {
        const int n = std::min(sizes[k++ % 3], (int)inL.size() - at);
        // the meter's sig.snr: weak → strong → unknown for a moment → weak
        const double t = at / 48000.0;
        const float snr = t < 2.0 ? 6.0f : t < 4.0 ? 14.0f : t < 4.4 ? NAN : t < 6.0 ? 22.0f : 10.0f;
        const float gainDb = -3.0f, carrierDb = NAN;
        float lv;
        if (figure == 0) {
            lv = vibehh::processWfmStereo(g, out.L.data() + at, out.R.data() + at, n, st, autoOn, gainDb, carrierDb, snr);
        } else {
            float* b = vnr_buffer(e, 2 * n);
            std::copy(out.L.begin() + at, out.L.begin() + at + n, b);
            std::copy(out.R.begin() + at, out.R.begin() + at + n, b + n);
            vnr_set(e, st, autoOn ? 1 : 0, gainDb, carrierDb, snr, 1);
            lv = vnr_side(e, n, st, autoOn ? 1 : 0, figure == 1 ? jsGSnr(snr) : snr);
            std::copy(b, b + n, out.L.begin() + at);
            std::copy(b + n, b + 2 * n, out.R.begin() + at);
        }
        out.lv.push_back(lv);
        at += n;
    }
    vnr_destroy(e);
    return out;
}

static std::string slurp(const char* p) { std::ifstream f(p); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }

int main() {
    // ── 1. the figure ──
    ok(std::fabs(vibehh::gSnrFromSdr(10.0f) - 19.1f) < 1e-5f, "figure: sig.snr 10 dB → 19.1 (3.1 + 1.6·snr)");
    ok(vibehh::gSnrFromSdr(-5.0f) == 0.0f && vibehh::gSnrFromSdr(40.0f) == 60.0f, "figure: clamped to 0..60");
    ok(std::isnan(vibehh::gSnrFromSdr(NAN)), "figure: an unknown SNR stays unknown (JS Math.min/max pass NaN)");
    for (float s : {0.0f, 4.5f, 9.0f, 14.5f, 19.0f, 33.0f}) ok(vibehh::gSnrFromSdr(s) == jsGSnr(s), "figure = clientNr.ts at " + std::to_string(s));
    // ── 2. which blocks ──
    ok(vibehh::runsG(2, true, false, false), "G: WFM stereo");
    ok(!vibehh::runsG(1, true, false, false), "not G: WFM mono (VoiceNR, as the web's vnr_process)");
    ok(!vibehh::runsG(2, false, false, false), "not G: two ears of another mode");
    ok(!vibehh::runsG(2, true, true, false), "not G: the AM family's stereo (linked NR)");
    ok(!vibehh::runsG(2, true, false, true), "not G: folded to mono for the listener");
    // ── 3 + 4. the web's page, to the bit ──
    std::vector<float> L, R;
    station(L, R, 48000 * 7);
    for (double pct : {50.0, 75.0, 100.0})
        for (bool au : {true, false}) {
            const Run hh = run(0, pct, au, L, R), web = run(1, pct, au, L, R);
            bool same = hh.lv == web.lv;
            for (size_t i = 0; same && i < L.size(); i++) same = hh.L[i] == web.L[i] && hh.R[i] == web.R[i];
            char what[128];
            std::snprintf(what, sizeof what, "NR%.0f %s: the handheld's G = the web's page, bit for bit (%zu frames)", pct, au ? "Adaptive" : "fixed", hh.lv.size());
            ok(same, what);
            if (au) {
                const Run wrong = run(2, pct, au, L, R);
                bool diff = wrong.lv != hh.lv;
                std::snprintf(what, sizeof what, "NR%.0f Adaptive: the raw sig.snr as G's figure would differ (the test sees the figure)", pct);
                ok(diff, what);
            }
        }
    {   // and it does clean: the side's hiss down on the weak stretch at NR75 Adaptive
        const Run hh = run(0, 75, true, L, R);
        double inS = 0, outS = 0;
        for (int i = 48000; i < 96000; i++) { const double a = 0.5 * (L[i] - R[i]), b = 0.5 * (hh.L[i] - hh.R[i]); inS += a * a; outS += b * b; }
        const double db = 10 * std::log10(outS / inS);
        char what[96]; std::snprintf(what, sizeof what, "G acts on a weak station: side power %.1f dB", db);
        ok(db < -3.0, what);
    }
    // ── 5. the shim ──
    const std::string shim = slurp(VIBE_SHIM_PATH);
    ok(!shim.empty(), "read local_sdr_shim.cpp");
    const size_t gAt = shim.find("vibehh::runsG(");
    ok(gAt != std::string::npos, "the one-listener audio path asks vibehh::runsG");
    if (gAt != std::string::npos) {
        const std::string before = shim.substr(gAt > 200 ? gAt - 200 : 0, 200), block = shim.substr(gAt, 2400);
        ok(before.find("g_vsHandheld.load(") != std::string::npos && before.find("nrOn.load()") != std::string::npos,
           "…only on the handheld, only with NR on");
        ok(block.find("rxModeDial() == vibedsp::RxPipeline::Mode::WFM") != std::string::npos, "…for broadcast FM");
        ok(block.find("vibehh::processWfmStereo(") != std::string::npos, "…and runs G through processWfmStereo");
        ok(block.find("rx.nrSnrDb(sharedChanSnr_.load(") != std::string::npos, "…fed the meter's sig.snr (the WFM two-gap MPX SNR)");
        ok(block.find("nrAutoShared_.load(") != std::string::npos && block.find("vsDesiredNrStrength()") != std::string::npos,
           "…at the NR slider's strength and Adaptive");
        const std::string body = block.substr(0, block.find("return;"));
        ok(body.find("sendAudioPcmSquelchAware(socks, pcm2.data(), count, 2);") != std::string::npos && body.find("&tag") == std::string::npos,
           "…sent untagged (no per-frame values: no client runs a second NR)");
    }
    {
        const size_t w = shim.find("if (type == \"wsp\") {");
        ok(w != std::string::npos && shim.substr(w, 600).find("jsonOn(msg) && !g_vsHandheld.load()") != std::string::npos,
           "the old FM 'NR' (wsp) is held OFF on the handheld");
        const size_t f = shim.find("void LocalSdrShim::setVibeServerFmDefaults(");
        const std::string fd = f == std::string::npos ? "" : shim.substr(f, 3000);
        ok(fd.find("if (!LocalSdrShim::handheld()) d.nr = false;") == std::string::npos && fd.find("vibefm::handheldNrFromOld(d)") != std::string::npos
               && fd.find("else { d.nr = false;") != std::string::npos,
           "setVibeServerFmDefaults: fmNr OFF everywhere, the handheld's old ON migrated to G");
    }
    std::printf("handheld G: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
