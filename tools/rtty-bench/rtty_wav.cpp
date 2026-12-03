// rtty_wav — run a WAV through the server's RTTY / NAVTEX decoder (decoders/fsk_rx.h), exactly as the decoder host
// does (48 kHz mono int16), and print the text and the decoder's resync count. For before/after measurements on a
// real recording: build once against the old decoder and once against the new, run both on the same file.
//
//   rtty_wav in.wav [centre=1000] [shift=450] [baud=50] [framing=5N1.5] [inverted=1]
//   rtty_wav in.wav auto        — RttyAuto: finds shift, centre, baud and polarity itself
//   RTTY_CENTRE=1 rtty_wav …    — b101 manual as the decoder host runs it: RttyCentre moves it onto the tones
//   rtty_wav in.wav [centre] [shift] [baud] 4/7 [inverted] — NAVTEX: CCIR476 (SITOR-B FEC); the framing "4/7" picks it
//   rtty_wav in.wav CCIR476 [centre=500] [shift=170] [baud=100] [inverted=0] — the same, with NAVTEX's defaults
//   (★ 2026-10-04: the encoding argument was added for NAVTEX; the ITA2 and auto forms above are unchanged.)
//   (DWD weather RTTY: 450 Hz shift, 50 baud, inverted — the app's 'weather' preset.)
//   Convert first if needed:  ffmpeg -i rec.m4a -ac 1 -ar 48000 -c:a pcm_s16le in.wav
#include "decoders/fsk_rx.h"
#include "decoders/rtty_auto.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int runFsk(const std::vector<int16_t>& mono, size_t frames, double cf, double sh, double baud,
                  const std::string& fr, const std::string& enc, bool inv) {
    /* ★ NAVTEX_OPTS: switch one of NavtexRx's features off for an A/B on the same build, e.g. NAVTEX_OPTS=atc=0,ml=0 —
     *  keys inv (auto polarity), afc, atc (per-tone log-likelihood), imp (impulse-aware soft bits), ml (ML word over
     *  both copies), back (backfill at lock). */
    vibe::NavtexOptions no;
    if (const char* e = std::getenv("NAVTEX_OPTS")) {
        std::string o = e; o += ',';
        for (size_t a = 0, b; (b = o.find(',', a)) != std::string::npos; a = b + 1) {
            const std::string kv = o.substr(a, b - a); const size_t q = kv.find('=');
            if (q == std::string::npos) continue;
            const std::string k = kv.substr(0, q); const bool v = kv.substr(q + 1) != "0";
            if (k == "inv") no.autoInvert = v; else if (k == "afc") no.afc = v; else if (k == "atc") no.atc = v;
            else if (k == "imp") no.impulse = v; else if (k == "ml") no.mlFec = v; else if (k == "back") no.backfill = v;
        }
    }
    vibe::FskDecoder d(48000, cf, sh, baud, fr, enc, inv, &no);
    if (const char* e = std::getenv("RTTY_AFC")) d.setAfc(std::atoi(e) != 0);   // ★ RTTY_AFC=0: the decoder without AFC (A/B)
    std::string out; long chars = 0;
    d.onChar = [&](char32_t c) { chars++; if (c == U'\r') return; out += c < 128 ? (char)c : '?'; };
    // ★★ b101 RTTY_CENTRE=1: the decoder host's manual path — RttyCentre retunes onto the pair the shift describes
    const bool follow = !d.navtex() && std::getenv("RTTY_CENTRE") && std::atoi(std::getenv("RTTY_CENTRE")) != 0;
    vibe::RttyCentre rc(48000, sh);
    for (size_t i = 0; i < mono.size(); i += 960) {
        const int n = (int)std::min<size_t>(960, mono.size() - i);
        if (follow) { const double c = rc.process(&mono[i], n); if (c > 0 && std::fabs(c - d.centreHz()) > 8) d.retune(c); }
        d.process(&mono[i], n);
    }
    std::printf("%s\n", out.c_str());
    std::fprintf(stderr, "── %.1f s, %ld chars, resyncs %lu%s\n", frames / 48000.0, chars, d.resyncs(),
                 follow ? (" — tones found at " + std::to_string((int)std::lround(rc.centre())) + " Hz").c_str() : "");
    if (const vibe::NavtexRx* n = d.navtex()) {
        std::fprintf(stderr, "── NAVTEX: %lu clean, %lu repaired, %lu lost; %s polarity; AFC %+.1f Hz\n", n->total.clean,
                     n->total.repaired, n->total.failed, n->invertedNow() ? "inverted" : "normal", n->afcOffsetHz());
        // ★ beta96 (display only): the split by the two copies, and the SNR in the 100 Hz bit bandwidth
        double sg = 0, nz = 0;
        std::fprintf(stderr, "── NAVTEX beta96: %lu both copies agreed, %lu copies disagreed", n->total.agreed, n->total.disagreed);
        if (n->snrOf(n->total, sg, nz)) std::fprintf(stderr, "; SNR %.1f dB (signal %.1f dBFS, noise %.1f dBFS in 100 Hz)", sg - nz, sg, nz);
        std::fprintf(stderr, "\n");
    }
    else std::fprintf(stderr, "── RTTY AFC %+.1f Hz\n", d.afcOffsetHz());
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s in.wav [centre] [shift] [baud] [framing] [inverted]\n", argv[0]); return 2; }
    FILE* f = std::fopen(argv[1], "rb"); if (!f) { std::perror("open"); return 1; }
    std::vector<uint8_t> b; { uint8_t buf[65536]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n); }
    std::fclose(f);
    // Minimal RIFF walk: find "fmt " and "data".
    if (b.size() < 44 || std::memcmp(&b[0], "RIFF", 4) || std::memcmp(&b[8], "WAVE", 4)) { std::fprintf(stderr, "not a WAV\n"); return 1; }
    size_t p = 12; int ch = 0, rate = 0, bits = 0; const int16_t* pcm = nullptr; size_t frames = 0;
    while (p + 8 <= b.size()) {
        uint32_t sz; std::memcpy(&sz, &b[p + 4], 4);
        if (!std::memcmp(&b[p], "fmt ", 4)) { ch = b[p + 10] | b[p + 11] << 8; std::memcpy(&rate, &b[p + 12], 4); bits = b[p + 22] | b[p + 23] << 8; }
        if (!std::memcmp(&b[p], "data", 4)) { pcm = (const int16_t*)&b[p + 8]; frames = std::min<size_t>(sz, b.size() - p - 8) / 2 / (ch ? ch : 1); break; }
        p += 8 + sz + (sz & 1);
    }
    if (!pcm || bits != 16 || rate != 48000) { std::fprintf(stderr, "need 16-bit 48 kHz PCM (got %d-bit %d Hz) — convert with ffmpeg\n", bits, rate); return 1; }
    std::vector<int16_t> mono(frames);
    for (size_t i = 0; i < frames; i++) mono[i] = pcm[i * ch];
    if (argc > 2 && std::string(argv[2]) == "auto") {
        vibe::RttyAuto a(48000);
        std::string out;
        a.onChar = [&](char32_t c) { if (c == U'\r') return; out += c < 128 ? (char)c : '?'; };
        a.onTuneHint = [&](int hz) { std::fprintf(stderr, "── tune hint: %+d Hz (audio)\n", hz); };
        // ★ b101 RTTY_TONES=1: the listener's tone status (0x09) as it would be sent, with the second it was sent at
        size_t at = 0;
        if (const char* e = std::getenv("RTTY_TONES"); e && *e == '1')
            a.onTones = [&](const vibe::RttyAuto::ToneReport& r) {
                std::fprintf(stderr, "── tones %6.1f s: phase %d  %.1f / %.1f Hz  shift %.0f  baud %.2f%s%s\n", at / 48000.0, r.phase,
                             r.loHz, r.hiHz, r.shiftHz, r.baud, r.inv ? "  reverse" : "", r.oneStop ? "  1 stop" : "");
            };
        for (size_t i = 0; i < mono.size(); i += 960) { at = i; a.process(&mono[i], (int)std::min<size_t>(960, mono.size() - i)); }
        std::printf("%s\n", out.c_str());
        std::fprintf(stderr, "── auto chose: %s", a.chosen().empty() ? "nothing\n" : a.chosen().c_str());
        return 0;
    }
    if (argc > 2 && std::string(argv[2]) == "CCIR476") {
        const double cf = argc > 3 ? std::atof(argv[3]) : 500, sh = argc > 4 ? std::atof(argv[4]) : 170,
                     baud = argc > 5 ? std::atof(argv[5]) : 100;
        const bool inv = argc > 6 ? std::atoi(argv[6]) != 0 : false;
        return runFsk(mono, frames, cf, sh, baud, "4/7", "CCIR476", inv);
    }
    const double cf = argc > 2 ? std::atof(argv[2]) : 1000, sh = argc > 3 ? std::atof(argv[3]) : 450, baud = argc > 4 ? std::atof(argv[4]) : 50;
    const std::string fr = argc > 5 ? argv[5] : "5N1.5"; const bool inv = argc > 6 ? std::atoi(argv[6]) != 0 : true;
    // ★ RTTY_ENC=ASCII decodes 7/8-bit ASCII with the framing's parity (e.g. 7E1, 8N2) — the full RTTY spec, 2026-10-04.
    const char* encEnv = std::getenv("RTTY_ENC");
    return runFsk(mono, frames, cf, sh, baud, fr, fr == "4/7" ? "CCIR476" : (encEnv && *encEnv ? encEnv : "ITA2"), inv);
}
