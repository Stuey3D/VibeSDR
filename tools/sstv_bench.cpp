// sstv_bench — the SSTV decoder's PICTURE QUALITY on synthetic transmissions with known content,
// noise, sender clock error, mistuning and fading (2026-10-05; b101 SSTV v2: every mode, mistuning, PSNR, the bar-edge
// slant/offset, CPU).
//
//   build: c++ -std=c++17 -O2 tools/sstv_bench.cpp android/app/src/main/cpp/decoders/sstv_rx.cpp \
//              -Iandroid/app/src/main/cpp -Itools -o /tmp/sstv_bench
//   sstv_bench [--img truth.ppm] [--modes M1,M2,S1,…|all] [--snr 20,10,5,3,0] [--ppm 0] [--shift 0] [--fade 0|1]
//              [--seeds 1] [--out dir] [--fs 12000]                   score a matrix of pictures
//   sstv_bench --vis N [--modes …] [--snr …] [--shift …] [--fade …]   how often a picture is STARTED (VIS + 1/6 frame)
//   sstv_bench --novis …                                              the same matrix with the header cut off
//   sstv_bench --join LINES …                                         … and the first LINES lines too
//   sstv_bench --noise SECONDS [--seeds N]                           false starts on band noise
//   sstv_bench --abandon GAP …                                        mode A abandoned a third in, GAP s, then mode B
//   sstv_bench --probe                                               every mode, clean: what it decodes as
//
// ★★★ WHY A SECOND TOOL. vibeserver/test-sstv-quality asserts GEOMETRY (slant, offset, bar colour)
//     at 20 dB, where every demodulator looks the same. What a listener on 20 m actually sees is a
//     picture at 0–10 dB, and there the decoder's choices — how long a window, how often an
//     estimate — decide between a picture you can read and a box of streaks (Stuart's PD50 at
//     15:41 UTC 2026-10-05). That is a number too, given a known picture: this scores
//       • RMSE / PSNR (levels, RGB) and SSIM (luma, 8×8) against the truth after the best integer
//         alignment (±16 px, ±2 lines) — so it measures the picture, not the offset; the alignment found is dx / dy;
//       • STREAK: the error image's horizontal correlation at 3 px. Speckle (independent errors) is
//         ~0; a window held across many pixels is near 1. The eye reads through speckle, not streaks;
//       • on the default card, SLANT (px over the frame) and OFFSET (px) of the bar edge — line alignment, measured.
// ★ The transmitter and the channel are tools/sstv_synth.h (the published mode specifications; see its header).
// ★ CPU: the process's user+system time over the decode (getrusage — a decoder with threads of its own is counted
//   whole), as % of one core of the audio's duration.
#include "decoders/sstv_rx.h"
#include "sstv_synth.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <vector>

using namespace vibe;
using namespace sstvsynth;

static double cpuSeconds() {
    rusage u{}; getrusage(RUSAGE_SELF, &u);
    return u.ru_utime.tv_sec + u.ru_utime.tv_usec * 1e-6 + u.ru_stime.tv_sec + u.ru_stime.tv_usec * 1e-6;
}

// ── Decode, paced like the harness (pendingSamples) ──────────────────────────────────────────
struct Pic { int W = 0, H = 0; std::vector<uint8_t> img; bool redrew = false; int completes = 0; std::string status, mode; };
static int gIgnored = 0, gDecodes = 0; static size_t gFed = 0; static double gCpu = 0, gAudio = 0;
static double FS = 12000.0;
static std::vector<Pic> decodeAll(const std::vector<int16_t>& pcm) {
    std::vector<Pic> pics; std::mutex mu; std::string curMode;
    const double c0 = cpuSeconds();
    {
        SstvDecoder dec(FS, true, true);
        dec.onMode = [&](uint8_t, const std::string& n) { std::lock_guard<std::mutex> l(mu); curMode = n; };
        dec.onImageStart = [&](int w, int h) { std::lock_guard<std::mutex> l(mu); Pic p; p.W = w; p.H = h; p.mode = curMode; p.img.assign((size_t)w*h*3, 0); pics.push_back(p); };
        dec.onLine = [&](int y, int w, const uint8_t* rgb) { std::lock_guard<std::mutex> l(mu); if (pics.empty()) return; auto& p = pics.back(); if (y >= 0 && y < p.H && w == p.W) std::memcpy(&p.img[(size_t)y*w*3], rgb, (size_t)w*3); };
        dec.onRedrawStart = [&]() { std::lock_guard<std::mutex> l(mu); if (!pics.empty()) pics.back().redrew = true; };
        dec.onComplete = [&]() { std::lock_guard<std::mutex> l(mu); if (!pics.empty()) pics.back().completes++; };
        dec.onStatus = [&](const std::string& s) { std::lock_guard<std::mutex> l(mu); if (getenv("SSTV_DBG")) fprintf(stderr, "STATUS @%.2fs %s\n", gFed / FS, s.c_str()); if (s.rfind("ignored", 0) == 0) gIgnored++; if (s.rfind("Decoding", 0) == 0) gDecodes++; if (!pics.empty() && s.rfind("Decoding", 0) != 0) { auto& st = pics.back().status; if (!st.empty()) st += " | "; st += s; } };
        const int B = (int)(FS / 100);
        for (size_t i = 0; i < pcm.size(); i += B) {
            while (dec.pendingSamples() > std::max(1500, dec.aheadWantedSamples())) std::this_thread::yield();
            dec.process(&pcm[i], (int)std::min<size_t>(B, pcm.size() - i)); gFed = i + B;
        }
        std::vector<int16_t> z(B, 0);
        for (int k = 0; k < 300; k++) { while (dec.pendingSamples() > std::max(1500, dec.aheadWantedSamples())) std::this_thread::yield(); dec.process(z.data(), B); }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    gCpu += cpuSeconds() - c0; gAudio += pcm.size() / FS + 3.0;
    std::lock_guard<std::mutex> l(mu);
    return pics;
}

static std::vector<std::string> split(const std::string& s) { std::vector<std::string> o; size_t a = 0; for (;;) { size_t b = s.find(',', a); o.push_back(s.substr(a, b - a)); if (b == std::string::npos) break; a = b + 1; } return o; }

int main(int argc, char** argv) {
    std::string imgPath, outDir; std::vector<std::string> modeTags = {"M1","M2","S1","S2","R36","PD50","PD120"};
    std::vector<double> snrs = {20, 10, 6, 3, 0}, ppms = {0}, shifts = {0};
    int fade = 0, seeds = 1, abandon = 0, visTrials = 0, noVis = 0, joinLines = 0, probe = 0; double noiseSec = 0, gapSec = 2.0;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i]; auto nx = [&]() { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (a == "--img") imgPath = nx();
        else if (a == "--modes") { const std::string m = nx(); modeTags.clear(); if (m == "all") { for (auto& d : modes()) if (strcmp(d.tag, "R24v6")) modeTags.push_back(d.tag); } else modeTags = split(m); }
        else if (a == "--snr") { snrs.clear(); for (auto& v : split(nx())) snrs.push_back(atof(v.c_str())); }
        else if (a == "--ppm") { ppms.clear(); for (auto& v : split(nx())) ppms.push_back(atof(v.c_str())); }
        else if (a == "--shift") { shifts.clear(); for (auto& v : split(nx())) shifts.push_back(atof(v.c_str())); }
        else if (a == "--fade") fade = atoi(nx().c_str());
        else if (a == "--seeds") seeds = atoi(nx().c_str());
        else if (a == "--out") outDir = nx();
        else if (a == "--fs") FS = atof(nx().c_str());
        else if (a == "--vis") visTrials = atoi(nx().c_str());
        else if (a == "--novis") noVis = 1;
        else if (a == "--join") joinLines = atoi(nx().c_str());
        else if (a == "--noise") noiseSec = atof(nx().c_str());
        else if (a == "--abandon") { abandon = 1; gapSec = atof(nx().c_str()); }
        else if (a == "--probe") probe = 1;
    }
    if (noiseSec > 0) {
        // ★ False starts: band noise alone, at a level where a real picture would be at ~3 dB.
        int starts = 0; double total = 0;
        for (int sd = 0; sd < seeds; sd++) {
            std::mt19937 rng(777 + sd);
            const auto nz = bandNoise((size_t)(noiseSec * FS), 0.5 / 2.0, rng, FS);
            std::vector<int16_t> pcm(nz.size()); for (size_t i = 0; i < nz.size(); i++) pcm[i] = (int16_t)std::max(-32767.0, std::min(32767.0, nz[i] * 6000.0));
            const auto pics = decodeAll(pcm); starts += (int)pics.size(); total += noiseSec;
            for (auto& p : pics) printf("  noise start: %dx%d [%s] %s\n", p.W, p.H, p.mode.c_str(), p.status.c_str());
        }
        printf("noise: %d picture starts in %.0f s (%.2f / hour); %d decodes begun, %d dropped as no picture; CPU %.3f %% of a core\n",
               starts, total, starts * 3600.0 / total, gDecodes, gIgnored, 100.0 * gCpu / gAudio);
        return 0;
    }
    Img src; const bool haveImg = !imgPath.empty() && readPpm(imgPath.c_str(), src);
    if (probe) {
        printf("mode\tVIS\tdecoded_as\tsize\twant\tcompletes\tstatus\n");
        for (auto& d : modes()) {
            const Img truth = card(d.W, d.H);
            Channel ch; ch.fs = FS; ch.snrDb = 30; ch.seed = 5;
            const auto pics = decodeAll(transmit(transmission(d, truth), ch));
            if (pics.empty()) { printf("%s\t%d\t(nothing)\t-\t%dx%d\t0\t\n", d.tag, d.vis, d.W, d.H); continue; }
            const Pic& p = pics[0];
            Score s; if (p.W == d.W && p.H == d.H) s = score(truth, p.img, true);
            printf("%s\t%d\t%s\t%dx%d\t%dx%d\t%d\tpsnr %.1f slant %.2f off %.2f\t%s\n", d.tag, d.vis, p.mode.c_str(), p.W, p.H, d.W, d.H, p.completes, s.psnr, s.slant, s.offset, p.status.c_str());
            fflush(stdout);
        }
        return 0;
    }
    if (visTrials > 0) {
        // ★ How often is a picture STARTED at all? VIS + the first sixth of each mode, `visTrials`
        //   different noise/fading draws per SNR. (The VIS-by-energy measurement, 2026-10-05.)
        printf("mode\tsnr\tshift\tfade\tstarted\tright_mode\n");
        for (auto& m : modeTags) for (double sh : shifts) for (double snr : snrs) {
            const ModeDef* d = defOf(m);
            const Img truth = haveImg ? resized(src, d->W, d->H) : card(d->W, d->H);
            auto sc = transmission(*d, truth);
            int ok = 0, right = 0;
            for (int t = 0; t < visTrials; t++) {
                auto part = sc; part.resize(15 + (sc.size() - 15) / 6);
                Channel ch; ch.fs = FS; ch.snrDb = snr; ch.shiftHz = sh; ch.fade = fade != 0; ch.seed = 99991 + t * 131 + (unsigned)(snr * 7);
                const auto pics = decodeAll(transmit(part, ch));
                ok += pics.empty() ? 0 : 1;
                right += (!pics.empty() && pics[0].mode == d->name) ? 1 : 0;
            }
            printf("%s\t%.0f\t%.0f\t%d\t%d/%d\t%d/%d\n", m.c_str(), snr, sh, fade, ok, visTrials, right, visTrials);
            fflush(stdout);
        }
        printf("# CPU %.3f %% of a core\n", 100.0 * gCpu / gAudio);
        return 0;
    }
    if (abandon) {
        // ★ An abandoned picture, then the real one: the sender stops mode A a third of the way in,
        //   waits `gap` s and sends mode B. Was B decoded, and how well? (VIS-during-decode, 2026-10-05)
        printf("first\tsecond\tsnr\tgap\tpics\tsecond_found\trmse\tssim\tstatus\n");
        for (size_t a = 0; a < modeTags.size(); a++) for (size_t b = 0; b < modeTags.size(); b++) for (double snr : snrs) {
            const ModeDef* da = defOf(modeTags[a]); const ModeDef* db = defOf(modeTags[b]);
            const Img ta = haveImg ? resized(src, da->W, da->H) : card(da->W, da->H);
            const Img tb = haveImg ? resized(src, db->W, db->H) : card(db->W, db->H);
            auto sa = transmission(*da, ta); sa.resize(sa.size() / 3);
            sa.push_back({0.0, gapSec});
            auto sb = transmission(*db, tb);
            sa.insert(sa.end(), sb.begin(), sb.end());
            Channel ch; ch.fs = FS; ch.snrDb = snr; ch.fade = fade != 0; ch.seed = 4321 + (unsigned)(a * 31 + b * 7);
            const auto pics = decodeAll(transmit(sa, ch));
            int found = -1;
            for (size_t k = 0; k < pics.size(); k++) if (pics[k].W == db->W && pics[k].H == db->H && (k > 0 || modeTags[a] != modeTags[b])) found = (int)k;
            if (modeTags[a] == modeTags[b] && pics.size() >= 2) found = (int)pics.size() - 1;
            Score s; if (found >= 0) s = score(tb, pics[found].img, false);
            printf("%s\t%s\t%.0f\t%.1f\t%zu\t%s\t%.1f\t%.3f\t%s\n", modeTags[a].c_str(), modeTags[b].c_str(), snr, gapSec, pics.size(),
                   found >= 0 ? "yes" : "NO", s.rmse, s.ssim, found >= 0 ? pics[found].status.c_str() : "");
            fflush(stdout);
        }
        return 0;
    }
    printf("mode\tsnr\tppm\tshift\tfade\tseed\tpics\trmse\tpsnr\tssim\tstreak\tdx\tdy\tslant\toffset\tstatus\n");
    for (auto& m : modeTags) {
        const ModeDef* d = defOf(m); if (!d) { fprintf(stderr, "unknown mode %s\n", m.c_str()); continue; }
        const Img truth0 = haveImg ? resized(src, d->W, d->H) : card(d->W, d->H);
        for (double ppm : ppms) for (double sh : shifts) for (double snr : snrs) for (int sd = 0; sd < seeds; sd++) {
            auto sched = transmission(*d, truth0);
            Img truth = truth0; int barRows = d->H / 2;
            if (noVis || joinLines) sched.erase(sched.begin(), sched.begin() + kHeaderSegs);   // ★ the VIS lost
            if (joinLines) {   // ★ …and the first joinLines lines: the decoder JOINS part-way (cut at a line's own start)
                if (d->fam == SCOTTIE) sched.erase(sched.begin());
                const int rowsPer = d->fam == PD ? 2 : 1;
                sched.erase(sched.begin(), sched.begin() + segsPerLine(*d) * (joinLines / rowsPer));
                // the truth a joining decoder should show: the rows that were sent, from row 0
                Img t2; t2.W = d->W; t2.H = d->H; t2.rgb.assign(truth.rgb.size(), 0);
                const int skip = (joinLines / rowsPer) * rowsPer;
                std::memcpy(t2.rgb.data(), &truth.rgb[(size_t)skip * d->W * 3], (size_t)(d->H - skip) * d->W * 3);
                truth = t2; barRows = std::max(0, d->H / 2 - skip);
            }
            Channel ch; ch.fs = FS; ch.ppm = ppm; ch.snrDb = snr; ch.shiftHz = sh; ch.fade = fade != 0; ch.seed = 1234 + sd * 7919 + (unsigned)(snr * 10);
            const auto pics = decodeAll(transmit(sched, ch));
            Score s; std::string st = pics.empty() ? "NO PICTURE" : "[" + pics[0].mode + "] WRONG SIZE";
            if (!pics.empty() && pics[0].W == d->W && pics[0].H == d->H) { s = score(truth, pics[0].img, !haveImg, barRows); st = "[" + pics[0].mode + "] " + pics[0].status; }
            printf("%s\t%.0f\t%.0f\t%.0f\t%d\t%d\t%zu\t%.1f\t%.2f\t%.3f\t%.3f\t%d\t%d\t%.2f\t%.2f\t%s\n", m.c_str(), snr, ppm, sh, fade, sd, pics.size(),
                   s.rmse, s.psnr, s.ssim, s.streak, s.dx, s.dy, s.slant, s.offset, st.c_str());
            fflush(stdout);
            if (!outDir.empty() && !pics.empty()) {
                char nm[256]; snprintf(nm, sizeof nm, "%s/%s_snr%.0f_ppm%.0f_sh%.0f_f%d_s%d%s.ppm", outDir.c_str(), m.c_str(), snr, ppm, sh, fade, sd, joinLines ? "_join" : noVis ? "_novis" : "");
                Img o; o.W = pics[0].W; o.H = pics[0].H; o.rgb = pics[0].img; writePpm(nm, o);
            }
        }
    }
    printf("# CPU %.3f %% of a core (decoder, process time over %.0f s of audio)\n", 100.0 * gCpu / gAudio, gAudio);
    return 0;
}
