// ft8nn — the FT8 soft-symbol network's offline tool (V12 12-10, branch ft8-nn; docs/v12/FT8-NN.md).
//
// ★ WHY: the plan (Stuart 12-10) is a small net that gives per-symbol soft LLRs into our EXISTING LDPC + CRC — never a
//   denoiser in front. This tool is the C++ half of that experiment, built only from the server's own decoder:
//
//   ft8nn decode IN(.wav|.f32) START_UTC [--profile live|nodeep|noap|max] [ft8_wav's options]
//                [--labels L.txt] [--labfeat L.bin] [--fails F.bin] [--from UTC] [--to UTC]
//       The server's slot decoder (Ft8SlotDecoder, the live options for an unloaded box — Ft8Decoder::liveOptions),
//       one book across the file, exactly as ft8_wav prints ("D …" / "S …"). Then, per decode:
//         --labels   the message RE-ENCODED to its 79 tones (the free, exact label) + where it was found
//         --labfeat  the second look's matched filter at that place, on the audio as the finding pass saw it:
//                    79 symbols × 8 tones complex (Rec below) + the tones — the training example
//         --fails    the same features for every candidate the second look could NOT decode (any pass, the audio as that
//                    pass saw it) — what the scorer hands to a net
//   ft8nn llr IN.f32 [--osd 24 --osd2 40 --near 12]
//       N × 174 float LLRs (log p(1)/p(0), codeword order) → our real BP (25 its, stall 5) then OSD (near misses only, as
//       fineDecode), CRC-14 unchanged, the unpack check, ft8OsdPlausible on OSD — one line each: "i bpErr how text".
//
//   Build: tools/ft8-nn/build.sh (-O2, the server's sources).
#include "decoders/ft8_decoder.h"
#include "decoders/ftx_fine.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/ldpc.h"
#include "ft8/crc.h"
#include "ft8/constants.h"
}

using namespace vibe;

static bool htLookup(ftx_callsign_hash_type_t type, uint32_t hash, char* call) {
    const int bits = type == FTX_CALLSIGN_HASH_10_BITS ? 10 : type == FTX_CALLSIGN_HASH_12_BITS ? 12 : 22;
    return ft8CallHashes().lookup(bits, hash, call);
}
static void htSave(const char* call, uint32_t n22) { ft8CallHashes().save(call, n22); }
static ftx_callsign_hash_interface_t g_if = { htLookup, htSave };

// ★ One example, fixed size (5,176 bytes), little-endian: what tools/ft8-nn/*.py read (REC in ft8nnlib.py).
#pragma pack(push, 1)
struct Rec {
    double  slot;               // UTC of the slot boundary
    float   dt, hz;             // decode: WSJT-X DT / Hz of tone 0; fail: the coarse place
    float   start, f0;          // the fine place the features were measured at (audio sample in the window, Hz)
    int32_t snr, kind, pass, syncHits;   // kind: 1 = a decode (tones valid), 0 = a failed candidate
    uint8_t tones[80];          // 79 channel tones (re-encoded), 0 for a fail
    float   re[79 * 8], im[79 * 8];      // [symbol][tone] matched-filter outputs (FtxFine::symRe/symIm)
};
#pragma pack(pop)
static_assert(sizeof(Rec) == 5176, "Rec layout");

static bool readWav(const char* path, std::vector<float>& out, int& rate) {
    const size_t L = std::strlen(path);
    if (L > 4 && !std::strcmp(path + L - 4, ".f32")) {      // ★ raw float32 at 12 kHz (ft8tap.py's hour files)
        FILE* f = std::fopen(path, "rb"); if (!f) return false;
        std::vector<float> buf(1 << 16); size_t got;
        while ((got = std::fread(buf.data(), 4, buf.size(), f)) > 0) out.insert(out.end(), buf.begin(), buf.begin() + (long)got);
        std::fclose(f); rate = 12000; return true;
    }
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
            std::vector<int16_t> buf(1 << 16); size_t got;
            while ((got = std::fread(buf.data(), 2, buf.size(), f)) > 0)
                for (size_t i = 0; i < got; ++i) out.push_back(buf[i] / 32768.0f);
            std::fclose(f);
            return rate > 0;
        } else {
            std::fseek(f, sz + (sz & 1), SEEK_CUR);
        }
    }
    std::fclose(f);
    return false;
}

static void fillRec(Rec& r, const FtxFine& f) {
    std::memcpy(r.re, f.symRe(), sizeof r.re);
    std::memcpy(r.im, f.symIm(), sizeof r.im);
}

namespace {
bool plainCrc(const uint8_t* plain174, uint8_t a91[FTX_LDPC_K_BYTES]) {
    std::memset(a91, 0, FTX_LDPC_K_BYTES);
    for (int i = 0; i < FTX_LDPC_K; ++i) if (plain174[i]) a91[i / 8] |= (uint8_t)(0x80u >> (i % 8));
    const uint16_t rx = ftx_extract_crc(a91);
    uint8_t t[FTX_LDPC_K_BYTES]; std::memcpy(t, a91, sizeof t);
    t[9] &= 0xF8; t[10] = 0; t[11] = 0;
    return ftx_compute_crc(t, 96 - 14) == rx;
}
void a91Msg(const uint8_t* a91, ftx_message_t& msg) {
    ftx_message_init(&msg);
    for (int b = 0; b < 10; ++b) msg.payload[b] = a91[b];
    msg.payload[9] &= 0xF8;
    uint8_t t[FTX_LDPC_K_BYTES]; std::memcpy(t, a91, sizeof t); t[9] &= 0xF8; t[10] = 0; t[11] = 0;
    msg.hash = ftx_compute_crc(t, 96 - 14);
}
}

static int cmdLlr(int argc, char** argv) {
    int osd = 24, osd2 = 40, near = 12;
    for (int i = 3; i + 1 < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--osd") osd = std::atoi(argv[++i]);
        else if (a == "--osd2") osd2 = std::atoi(argv[++i]);
        else if (a == "--near") near = std::atoi(argv[++i]);
    }
    FILE* f = std::fopen(argv[2], "rb");
    if (!f) { std::fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    float L[FTX_LDPC_N], W[FTX_LDPC_N];
    uint8_t plain[FTX_LDPC_N], a91[FTX_LDPC_K_BYTES];
    for (long i = 0; std::fread(L, sizeof(float), FTX_LDPC_N, f) == FTX_LDPC_N; ++i) {
        std::memcpy(W, L, sizeof W);
        int err = 0; const char* how = "-";
        bp_decode_ex(W, 25, 5, plain, &err);
        bool ok = err == 0 && plainCrc(plain, a91);
        if (ok) how = "bp";
        else if (osd > 0 && err <= near) {
            std::memcpy(W, L, sizeof W);
            if (ft8Osd(W, osd, osd2, a91) >= 0) { ok = true; how = "osd"; }
        }
        char text[64] = "";
        if (ok) {
            ftx_message_t m; a91Msg(a91, m);
            ftx_message_t t = m; ftx_message_offsets_t offs; char tx[FTX_MAX_MESSAGE_LENGTH];
            if (ftx_message_decode(&t, nullptr, tx, &offs) != FTX_MESSAGE_RC_OK) ok = false;   // ★ not a message people send
            else if (!std::strcmp(how, "osd") && !ft8OsdPlausible(m)) ok = false;
            else if (ftx_message_decode(&m, &g_if, text, &offs) != FTX_MESSAGE_RC_OK) std::snprintf(text, sizeof text, "?");
        }
        std::printf("%ld %d %s %s\n", i, err, ok ? how : "-", ok ? text : "");
    }
    std::fclose(f);
    return 0;
}

// ★ ft8nn feat IN START_UTC LABELS.txt OUT.bin — the training examples from a labels file (the hour's decode, AP and all):
//   each label line whose slot lies in IN is measured on IN's ORIGINAL audio at its DT / Hz → a Rec with its tones.
static int cmdFeat(int argc, char** argv) {
    if (argc < 6) return 2;
    std::vector<float> pcm; int rate = 0;
    if (!readWav(argv[2], pcm, rate)) { std::fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    const double fileStart = std::atof(argv[3]);
    FILE* lf = std::fopen(argv[4], "r"); FILE* out = std::fopen(argv[5], "ab");
    if (!lf || !out) return 2;
    Ft8SlotDecoder dec(rate, FtxMode::FT8);
    const int win = dec.windowSamples(), nsps = rate * 160 / 1000;
    FtxFine fz(0, rate, nsps, win);
    std::vector<float> w((size_t)win);
    double have = -1; char line[512]; Rec rec; long n = 0;
    while (std::fgets(line, sizeof line, lf)) {
        double S; char tag[16]; int snr; float dt, hz; char tones[100];
        if (std::sscanf(line, "L %lf %15s %d %f %f %99s", &S, tag, &snr, &dt, &hz, tones) != 6 || std::strlen(tones) != 79) continue;
        const long i0 = std::lround((S - fileStart) * rate);
        if (i0 < 0 || i0 + win > (long)pcm.size()) continue;
        if (S != have) { for (int i = 0; i < win; ++i) w[(size_t)i] = pcm[(size_t)(i0 + i)]; fz.invalidate(); fz.ensure(w.data(), win); have = S; }
        FtxFine::Meas M;
        fz.measure((dt + 0.5) * rate, hz, 0, M);
        std::memset(&rec, 0, sizeof rec);
        rec.slot = S; rec.dt = dt; rec.hz = hz; rec.start = (float)M.start; rec.f0 = (float)M.f0; rec.snr = snr;
        rec.kind = 1 + (std::strchr(tag, 'a') || std::strchr(tag, 'r') ? 2 : 0) + (std::strchr(tag, 'o') ? 4 : 0) + (std::strchr(tag, 'f') ? 8 : 0);
        rec.pass = tag[0] - '0'; rec.syncHits = M.syncHits;
        for (int k = 0; k < 79; ++k) rec.tones[k] = (uint8_t)(tones[k] - '0');
        fillRec(rec, fz);
        std::fwrite(&rec, sizeof rec, 1, out); ++n;
    }
    std::fclose(lf); std::fclose(out);
    std::fprintf(stderr, "feat: %ld examples\n", n);
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && !std::strcmp(argv[1], "llr")) return cmdLlr(argc, argv);
    if (argc >= 3 && !std::strcmp(argv[1], "feat")) return cmdFeat(argc, argv);
    if (argc < 4 || std::strcmp(argv[1], "decode")) {
        std::fprintf(stderr, "usage: ft8nn decode IN START_UTC [options] | ft8nn llr IN.f32 [--osd N --osd2 N --near N]\n");
        return 2;
    }
    std::vector<float> pcm; int rate = 0;
    if (!readWav(argv[2], pcm, rate)) { std::fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    const double fileStart = std::atof(argv[3]);
    std::string profile = "live", labPath, featPath, failPath;
    double from = 0, to = 1e18;
    FtxApBook book(false, 40);
    Ft8Nn net;
    // ★ The live options of an UNLOADED box (depth 0, three passes) — what the Lenovo/Air run on a quiet CPU
    Ft8Decoder::deepTier().store(true); Ft8Decoder::deepPlus().store(true);
    Ft8SlotOptions o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, &book);
    for (int i = 4; i < argc; ++i) if (std::string(argv[i]) == "--profile" && i + 1 < argc) profile = argv[i + 1];
    if (profile == "nodeep") { Ft8Decoder::deepTier().store(false); o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, &book); }
    else if (profile == "noap") { Ft8Decoder::deepTier().store(false); o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, nullptr); }
    else if (profile == "max") {           // ★ everything turned up: the CPU is no object (offline headroom only)
        o.maxCandidates = 300; o.minScore = 6; o.ldpcIters = 50; o.bpStall = 0; o.onlyChanged = false;
        o.fineMinSync = 6; o.fineOsdMaxBpErr = 20; o.apMaxBpErr = 30; o.apRepeatMaxBpErr = 60; o.apMaxCands = 12;
    } else if (profile == "maxnoap") {
        o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, nullptr);
        o.maxCandidates = 300; o.minScore = 6; o.ldpcIters = 50; o.bpStall = 0; o.onlyChanged = false;
        o.fineMinSync = 6; o.fineOsdMaxBpErr = 20;
    }
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        auto nxt = [&] { return i + 1 < argc ? std::atof(argv[++i]) : 0.0; };
        auto nxs = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--profile") ++i;
        else if (a == "--labels") labPath = nxs();
        else if (a == "--labfeat") featPath = nxs();
        else if (a == "--fails") failPath = nxs();
        else if (a == "--from") from = nxt();
        else if (a == "--to") to = nxt();
        else if (a == "--passes") o.maxPasses = (int)nxt();
        else if (a == "--cands") o.maxCandidates = (int)nxt();
        else if (a == "--minscore") o.minScore = (int)nxt();
        else if (a == "--finesync") o.fineMinSync = (int)nxt();
        else if (a == "--nn") { if (!net.loadFile(nxs().c_str())) { std::fprintf(stderr, "bad net\n"); return 2; } o.nn = &net; }
        else if (a == "--combine") o.combine = (int)nxt();
        else if (a == "--robust") o.robust = (int)nxt();
        else if (a == "--robhi") o.robHi = (float)nxt();
        else if (a == "--roblo") o.robLo = (float)nxt();
        else if (a == "--roberr") o.robMaxErr = (int)nxt();
        else if (a == "--refit") o.refit = (int)nxt();
        else if (a == "--nnsync") o.nnMinSync = (int)nxt();
        else if (a == "--nnosd") o.nnOsdMaxBpErr = (int)nxt();
        else if (a == "--aperr") o.apMaxBpErr = (int)nxt();
        else if (a == "--reperr") o.apRepeatMaxBpErr = (int)nxt();
        else if (a == "--osderr") o.fineOsdMaxBpErr = (int)nxt();
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    FILE* lab = labPath.empty() ? nullptr : std::fopen(labPath.c_str(), "w");
    FILE* feat = featPath.empty() ? nullptr : std::fopen(featPath.c_str(), "wb");
    FILE* fail = failPath.empty() ? nullptr : std::fopen(failPath.c_str(), "wb");
    Ft8SlotDecoder dec(rate, FtxMode::FT8);
    const double period = 15.0, lead = Ft8SlotDecoder::leadSec(false);
    const int win = dec.windowSamples(), nsps = rate * 160 / 1000;   // FT8: 0.16 s a symbol
    std::vector<float> w((size_t)win);
    const double fileEnd = fileStart + (double)pcm.size() / rate;
    double curSlot = 0;
    Rec rec;
    if (fail) o.onFineFail = [&](int pass, double start, double f0, FtxFine& fz) {
        FtxFine::Meas M;
        fz.measure(start, f0, 0, M);          // ★ every symbol, even when the sync test said noise
        std::memset(&rec, 0, sizeof rec);
        rec.slot = curSlot; rec.dt = (float)(start / rate - 0.5); rec.hz = (float)f0;
        rec.start = (float)M.start; rec.f0 = (float)M.f0; rec.kind = 0; rec.pass = pass; rec.syncHits = M.syncHits;
        fillRec(rec, fz);
        std::fwrite(&rec, sizeof rec, 1, fail);
    };
    // ★ label features on the audio AS THE FINDING PASS SAW IT (a pass-2 decode lies under what pass 1 took out — on the
    //   original audio the fine sync lands on that stronger signal: the 12-11 label check, 104 of 183 at SER > 0.5)
    FtxFine passF(0, rate, nsps, win);
    int passOf = -1;
    struct PassMeas { FtxFine::Meas M; std::vector<float> re, im; };
    std::vector<PassMeas> pm;
    if (feat) o.onDecode = [&](int pass, const float* audio, int n, size_t idx, double start, double f0) {
        if (pass != passOf) { passF.invalidate(); passF.ensure(audio, n); passOf = pass; }
        if (pm.size() <= idx) pm.resize(idx + 1);
        passF.measure(start, f0, 0, pm[idx].M);
        pm[idx].re.assign(passF.symRe(), passF.symRe() + 632); pm[idx].im.assign(passF.symIm(), passF.symIm() + 632);
    };
    int slots = 0; long total = 0, nnT = 0, nnD = 0; double ms = 0;
    for (double S = std::ceil((fileStart - lead) / period) * period; S + lead + (double)win / rate <= fileEnd; S += period) {
        if (S < from || S >= to) continue;
        curSlot = S;
        const long i0 = std::lround((S + lead - fileStart) * rate);
        bool silent = true;
        for (int i = 0; i < win; ++i) { w[(size_t)i] = pcm[(size_t)(i0 + i)]; silent &= w[(size_t)i] == 0.0f; }
        if (silent) continue;                // ★ a gap in the tap's hour file
        std::vector<Ft8Result> res; Ft8SlotStats st;
        passOf = -1; pm.clear();
        dec.decode(w.data(), win, o, res, st);
        for (size_t ri = 0; ri < res.size(); ++ri) {
            const Ft8Result& r = res[ri];
            char text[64] = {};
            ftx_message_t m = r.msg;
            ftx_message_offsets_t offs;
            if (ftx_message_decode(&m, &g_if, text, &offs) != FTX_MESSAGE_RC_OK) std::snprintf(text, sizeof text, "?");
            const char* tag = r.ap == 6 ? "r" : r.ap ? "a" : r.osd ? "o" : "";
            std::printf("D %.1f %d%s%s %d %.2f %.1f %s\n", S, r.pass, r.fine ? "f" : "", tag, r.snr, r.dt, r.hz, text);
            uint8_t tones[FT8_NN];
            ft8_encode(r.msg.payload, tones);          // ★ THE LABEL: what was sent, exactly
            if (lab) {
                std::fprintf(lab, "L %.1f %d%s%s %d %.2f %.1f ", S, r.pass, r.fine ? "f" : "", tag, r.snr, r.dt, r.hz);
                for (int k = 0; k < FT8_NN; ++k) std::fputc('0' + tones[k], lab);
                std::fprintf(lab, " %s\n", text);
            }
            if (feat && ri < pm.size()) {
                const FtxFine::Meas& M = pm[ri].M;
                std::memset(&rec, 0, sizeof rec);
                rec.slot = S; rec.dt = r.dt; rec.hz = r.hz; rec.start = (float)M.start; rec.f0 = (float)M.f0;
                rec.snr = r.snr; rec.kind = 1 + (r.ap ? 2 : 0) + (r.osd ? 4 : 0) + (r.fine ? 8 : 0); rec.pass = r.pass; rec.syncHits = M.syncHits;
                std::memcpy(rec.tones, tones, FT8_NN);
                std::memcpy(rec.re, pm[ri].re.data(), sizeof rec.re); std::memcpy(rec.im, pm[ri].im.data(), sizeof rec.im);
                std::fwrite(&rec, sizeof rec, 1, feat);
            }
        }
        std::printf("S %.1f %d %.2f %.2f %.2f %d %d %d\n", S, st.passes, st.passMs[0], st.passMs[1], st.passMs[2],
                    st.passDecodes[0], st.passDecodes[1], st.passDecodes[2]);
        for (int k = 0; k < 3; ++k) { nnT += st.nnTried[k]; nnD += st.nnDecodes[k]; }
        ++slots; total += (long)res.size(); ms += st.passMs[0] + st.passMs[1] + st.passMs[2];
    }
    std::fprintf(stderr, "ft8nn %s: %d slots, %ld decodes, %.1f ms/slot\n", profile.c_str(), slots, total, slots ? ms / slots : 0.0);
    if (o.nn) std::fprintf(stderr, "  net: %ld tried, %ld decodes (%ld k MACs each)\n", nnT, nnD, net.macs() / 1000);
    for (FILE* x : { lab, feat, fail }) if (x) std::fclose(x);
    return 0;
}
