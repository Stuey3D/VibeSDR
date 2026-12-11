// ft8_wav — run VibeSDR's FT8/FT4 slot decoder (decoders/ft8_decoder.cpp) over a recording, slot by slot.
//
// ★ WHY (2026-10-05): every change to the FT8 decoder is judged on REAL audio against a WSJT-X-quality reference
//   (UberSDR's jt9 on the same receiver, same hour), not on a synthetic band — and on its CPU per slot, because the
//   decoder shares a Pi 2 with the radio. This drives the same Ft8SlotDecoder the server runs, with the same options.
//
//   ft8_wav FILE.wav START_UTC [--ft4|--ft2] [--passes N] [--iters N] [--cands N] [--minscore N] [--lead S] [--len S]
//                              [--from UTC] [--to UTC] [--live] [--osd1 0|1]
//     --live     the server's own options (Ft8Decoder::liveOptions: an unloaded box, three passes, Dig deeper on, the
//                a-priori book across the recording) — FT8 only; any option after it adjusts them
//     --osd1     the second look's last resort, OSD on the one-symbol set (Ft8SlotOptions::fineOsdOneSym; ft8-osd1)
//     START_UTC  UTC (unix seconds, fractional) of the file's first sample.
//     --lead     window start relative to the slot boundary (default: the decoder's own leadSec)
//     --len      seconds of the window to decode (default: the whole window) — --lead 0.8 --len 14.6 is the OLD decoder
//   Output: one line per decode "D <slot> <pass> <snr> <dt> <hz> <message>", one per slot
//           "S <slot> <passes> <ms1> <ms2> <ms3> <n1> <n2> <n3>".
//
//   Build: tools/ft8-bench/build.sh (-O2, like the server).
#include "decoders/ft8_decoder.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "ft8/message.h"
}

using namespace vibe;

// ★ The decoder's own shared table, so a hashed call resolves here exactly as it would in the server.
static bool htLookup(ftx_callsign_hash_type_t type, uint32_t hash, char* call) {
    const int bits = type == FTX_CALLSIGN_HASH_10_BITS ? 10 : type == FTX_CALLSIGN_HASH_12_BITS ? 12 : 22;
    return ft8CallHashes().lookup(bits, hash, call);
}
static void htSave(const char* call, uint32_t n22) { ft8CallHashes().save(call, n22); }
static ftx_callsign_hash_interface_t g_if = { htLookup, htSave };

static bool readWav(const char* path, std::vector<int16_t>& out, int& rate) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char hdr[12];
    if (std::fread(hdr, 1, 12, f) != 12 || std::memcmp(hdr, "RIFF", 4) || std::memcmp(hdr + 8, "WAVE", 4)) { std::fclose(f); return false; }
    int ch = 1, bits = 16; rate = 0;
    for (;;) {
        char id[4]; uint32_t sz;
        if (std::fread(id, 1, 4, f) != 4 || std::fread(&sz, 4, 1, f) != 1) break;
        if (!std::memcmp(id, "fmt ", 4)) {
            std::vector<uint8_t> b(sz); if (std::fread(b.data(), 1, sz, f) != sz) break;
            ch = b[2] | b[3] << 8; rate = (int)(b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24); bits = b[14] | b[15] << 8;
        } else if (!std::memcmp(id, "data", 4)) {
            if (ch != 1 || bits != 16) { std::fclose(f); return false; }
            // a recorder that never finalised its header writes 0 or 0xFFFFFFFF: read to the end
            std::vector<int16_t> buf(1 << 16); size_t got;
            while ((got = std::fread(buf.data(), 2, buf.size(), f)) > 0) out.insert(out.end(), buf.begin(), buf.begin() + (long)got);
            std::fclose(f);
            return rate > 0;
        } else {
            std::fseek(f, sz + (sz & 1), SEEK_CUR);
        }
    }
    std::fclose(f);
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: ft8_wav FILE.wav START_UTC [options]\n"); return 2; }
    std::vector<int16_t> pcm; int rate = 0;
    if (!readWav(argv[1], pcm, rate)) { std::fprintf(stderr, "cannot read %s (mono s16 WAV)\n", argv[1]); return 2; }
    const double fileStart = std::atof(argv[2]);
    bool useAp = false;  // ★ a-priori decoding with a book that persists across the recording, as the live decoder's
    int repeat = 1;      // ★ decode the recording this many times (a profiler's sample needs a longer run)
    bool ft4 = false, ft2 = false; double lead = NAN, len = 0, from = 0, to = 1e18;
    Ft8SlotOptions o;
    bool deepSync = false;   // ★ --deep: the second look's lower gate is FT8's only (Ft8Decoder::runDecode)
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        auto nxt = [&] { return i + 1 < argc ? std::atof(argv[++i]) : 0.0; };
        if (a == "--ft4") ft4 = true;
        else if (a == "--ft2") ft2 = ft4 = true;
        else if (a == "--passes") o.maxPasses = (int)nxt();
        else if (a == "--iters") o.ldpcIters = (int)nxt();
        else if (a == "--cands") o.maxCandidates = (int)nxt();
        else if (a == "--minscore") o.minScore = (int)nxt();
        else if (a == "--osd") o.osdMaxErrors = (int)nxt();
        else if (a == "--osdscore") o.osdMinScore = (int)nxt();
        else if (a == "--fine") o.fine = (int)nxt();
        else if (a == "--stall") o.bpStall = (int)nxt();
        else if (a == "--repeat") repeat = (int)nxt();
        else if (a == "--submin") o.subtractMinSnr = (int)nxt();
        else if (a == "--osd2") o.osdPairSpan = (int)nxt();
        else if (a == "--ap") useAp = (int)nxt() != 0;
        else if (a == "--changed") o.onlyChanged = (int)nxt() != 0;
        else if (a == "--aposd2") o.apOsdPairSpan = (int)nxt();
        else if (a == "--apk") o.apMaxCands = (int)nxt();
        else if (a == "--fineonly") o.fineOnly = (int)nxt() != 0;
        else if (a == "--subneed") o.subtractNeeded = (int)nxt() != 0;
        else if (a == "--osdnear") o.fineOsdMaxBpErr = (int)nxt();
        else if (a == "--apnear") o.apMaxBpErr = (int)nxt();
        else if (a == "--finesync") o.fineMinSync = (int)nxt();
        else if (a == "--rep") o.apRepeat = (int)nxt() != 0;          // ★ beta91 deep tier: repeat detection
        else if (a == "--repnear") o.apRepeatMaxBpErr = (int)nxt();
        else if (a == "--live") {          // ★ ft8-osd1 (12-11): the server's options, as ft8nn decode --profile live
            Ft8Decoder::deepTier().store(true);
            o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, nullptr);
            useAp = true;           // the book below, as liveOptions would set it
        }
        else if (a == "--osd1") o.fineOsdOneSym = (int)nxt() != 0;
        else if (a == "--deep") { o.apRepeat = true; o.apMaxCands = Ft8Decoder::kDeepApCands; deepSync = true; }   // ★ as runDecode
        else if (a == "--lead") lead = nxt();
        else if (a == "--len") len = nxt();
        else if (a == "--from") from = nxt();
        else if (a == "--to") to = nxt();
    }
    if (deepSync && !ft4 && o.fineMinSync == 0) o.fineMinSync = Ft8Decoder::kDeepFineMinSync;
    Ft8SlotDecoder dec(rate, ft2 ? FtxMode::FT2 : ft4 ? FtxMode::FT4 : FtxMode::FT8);
    FtxApBook book(ft4, ft2 ? 160 : ft4 ? 80 : 40);    // ten minutes of slots
    if (useAp) o.ap = &book;
    if (std::isnan(lead)) lead = Ft8SlotDecoder::leadSec(ft4);
    const double period = ft2 ? kFt2SlotTime : ft4 ? 7.5 : 15.0;
    const int win = dec.windowSamples();
    const int use = len > 0 ? std::min(win, (int)std::lround(len * rate)) : win;
    std::vector<float> w((size_t)win);
    const double fileEnd = fileStart + (double)pcm.size() / rate;
    double totMs = 0; int slots = 0;
    double stage[3][Ft8SlotStats::kStages] = {}; int passRuns[3] = {}; long cands[3] = {}, osdN[3] = {}, fT[3] = {}, fP[3] = {}, fD[3] = {}, aT[3] = {}, aD[3] = {}, o1T[3] = {}, o1D[3] = {};
    for (int rep = 0; rep < repeat; ++rep)
    for (double S = std::ceil((fileStart - lead) / period) * period; S + lead + (double)use / rate <= fileEnd; S += period) {
        if (S < from || S >= to) continue;
        const long i0 = std::lround((S + lead - fileStart) * rate);
        std::fill(w.begin(), w.end(), 0.0f);
        for (int i = 0; i < use; ++i) w[(size_t)i] = pcm[(size_t)(i0 + i)] / 32768.0f;
        std::vector<Ft8Result> res; Ft8SlotStats st;
        dec.decode(w.data(), win, o, res, st);
        for (const Ft8Result& r : res) {
            char text[64] = {};
            ftx_message_t m = r.msg;
            ftx_message_offsets_t offs;
            if (ftx_message_decode(&m, &g_if, text, &offs) != FTX_MESSAGE_RC_OK) std::snprintf(text, sizeof text, "?");
            std::printf("D %.1f %d%s%s %d %.2f %.1f %s\n", S, r.pass, r.fine ? "f" : "", r.osd ? "o" : r.ap ? (r.ap == 1 ? "a1" : r.ap == 2 ? "a2" : r.ap == 3 ? "a3" : r.ap == 4 ? "a4" : r.ap == 5 ? "a5" : "a6") : "", r.snr, r.dt + (lead - Ft8SlotDecoder::leadSec(ft4)), r.hz, text);
        }
        std::printf("S %.1f %d %.2f %.2f %.2f %d %d %d\n", S, st.passes, st.passMs[0], st.passMs[1], st.passMs[2],
                    st.passDecodes[0], st.passDecodes[1], st.passDecodes[2]);
        totMs += st.passMs[0] + st.passMs[1] + st.passMs[2]; ++slots;
        for (int p = 0; p < st.passes; ++p) {
            ++passRuns[p]; cands[p] += st.candidates[p]; osdN[p] += st.osdTried[p];
            fT[p] += st.fineTried[p]; fP[p] += st.finePassed[p]; fD[p] += st.fineDecodes[p];
            aT[p] += st.apTried[p]; aD[p] += st.apDecodes[p];
            o1T[p] += st.osd1Tried[p]; o1D[p] += st.osd1Decodes[p];
            for (int k = 0; k < Ft8SlotStats::kStages; ++k) stage[p][k] += st.stageMs[p][k];
        }
    }
    std::fprintf(stderr, "%d slots, %.1f ms/slot mean\n", slots, slots ? totMs / slots : 0.0);
    // ★ The profile (2026-10-25): mean ms per slot that ran the pass, by stage.
    std::fprintf(stderr, "pass  runs  subtract waterfall   search     ldpc      osd     post     fine   | cands  osd-tried  fine-tried passed decoded | ap-tried decoded | osd1-tried decoded(total)\n");
    for (int p = 0; p < 3; ++p) {
        if (!passRuns[p]) continue;
        const double r = passRuns[p];
        std::fprintf(stderr, "  %d  %5d  %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f   | %5.1f  %5.1f  %6.1f %6.1f %6.2f | %6.1f %6.2f | %6.2f %ld\n", p + 1, passRuns[p],
                     stage[p][0] / r, stage[p][1] / r, stage[p][2] / r, stage[p][3] / r, stage[p][4] / r, stage[p][5] / r, stage[p][6] / r,
                     cands[p] / r, osdN[p] / r, fT[p] / r, fP[p] / r, fD[p] / r, aT[p] / r, aD[p] / r, o1T[p] / r, o1D[p]);
    }
    return 0;
}
