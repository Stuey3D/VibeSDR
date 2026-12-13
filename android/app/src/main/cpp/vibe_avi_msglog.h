// vibe_avi_msglog.h — ★★★ b101 THE DATALINK MESSAGE LOG, IN RAM AND ON DISK, A FULL 24 HOURS (docs/v12/AVMSGS-24H.md).
//
// ★★★ b101 digi-msgs: the ENGINE is vibe_msglog.h now (shared with the digital spots' log, vibe_digi_msglog.h); this file is
//     the datalink's RECORD (its line, its keys, its JSON) and MsgLog, the engine over it. Behaviour unchanged.
//
// ★★★ WHY (Stuart, 2026-11-30, his XCover server on VDL2 at ~5.4 messages/s): the AIR & SEA map's MESSAGES tab said
//     "latest 500" and never went higher, and the history "appears to reset". The beta97 log (vibe_avi_service.h) kept the
//     newest 1500 in RAM — about 4.5 minutes at that rate. Stuart chose "RAM + disk, full 24 h":
//
//  • RAM: the newest messages, a RAM-SCALED ceiling (vibe::mapceil::rows, kBytesPerRow honest, never fewer than 1500).
//  • DISK: EVERY message, appended to one file per UTC clock hour in <gallery>/.avmsgs/ (YYYYMMDD-HH.tsv), 24 hours kept,
//    older hours removed, the whole folder bounded (kDiskMaxBytes, and it gives way before the disk fills).
//  • A RESTART loses nothing written: the files are read back (their index, and the newest messages into RAM) and the
//    message numbers carry on from the highest ever written (the files, else <dir>/.seq) — numbers never go backwards.
//  • ONE LOG PER SERVER (feedback_logs_server_wide_except_dxlog): every radio process on the box appends to the SAME files,
//    under an exclusive flock on <dir>/.lock, numbering under the same lock (the highest number in the files + 1), so the
//    file order IS the number order. Each process reads the others' lines back (only the bytes after what it has read).
//  • NEVER A WRITE PER MESSAGE: messages wait in RAM (pending) and go to disk in one append when 8 KB or 5 s old — by this
//    log's own thread (or the asker's, when it asks), never the decoder's or the audio's (Network > Audio > Spectrum >
//    Decoders). A message is numbered when it is written, so a client's cursor never skips one written late by another
//    radio; it is served from then on.
//  • BODIES: a message's text is kept only while the owner's bodies switch is on (vibe_avi_service.h, kLogTextMax), and
//    served only to an asker with the right — the same rule as before; on disk as in RAM.
//  • ASKING (msgsJson): newest first within a time window; after a cursor (since=), before a number (before= — paging
//    back), for one aircraft (key= ICAO address / registration / flight, the whole 24 h), with `total` (how many match the
//    window and the filter, RAM and disk) and `more` (older ones match past this page). Old clients' window / since / max
//    are unchanged; "v":2 marks this server for new clients.
//
// ── The file ─────────────────────────────────────────────────────────────────────────────────────────────────────
//   one message a line, tab-separated, 11 fields:  seq  t  icao  reg  flight  src  via  label  snr  snrMode  text
//   (t: UTC seconds with a tenth; icao: 6 hex or empty; snr: dB or empty; text: empty unless bodies were on; tabs and
//    line breaks inside a field become spaces). About 110 bytes a message without a body, up to ~330 with one.
//
// ── Bounds (★★★ NO OOM EVER — the 256 MB floor) ─────────────────────────────────────────────────────────────────────
//   RAM rows  = mapceil::rows(512 B, 1500, 65536): 256 MB → 4 096 · 1 GB → 16 384 · 3 GB → 49 152 · 8 GB+ → 65 536
//   index     = per hour: a mark every 64 lines (16 B) + each aircraft key's count (8 B) — a busy day ~0.3 MB
//   disk      = 24 h, at most kDiskMaxBytes (96 MB), and never past (free space − kDiskFloorBytes)
//   an answer = at most kPageMax messages; a filtered scan reads one hour file at a time, line by line.
#pragma once
#include "vibe_msglog.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibeavi {

/** One message of the log. */
struct LogMsg {
    unsigned long long seq = 0;
    double t = 0;
    uint32_t icao = 0;
    std::string reg, flight, src, via, label, text, snrMode;
    float snr = NAN;
};

inline uint32_t logHash(const std::string& s) { return vibe::msglog::hash(s); }
inline std::string icaoHex(uint32_t icao) { char b[8]; std::snprintf(b, sizeof b, "%06X", icao & 0xFFFFFF); return b; }
/** The keys an aircraft's message answers to (key=): its ICAO address (upper-case hex), registration, flight. */
inline bool logMsgHasKey(const LogMsg& m, const std::string& key) {
    if (key.empty()) return true;
    if (m.icao && key.size() == 6) { const std::string h = icaoHex(m.icao); bool eq = true; for (int i = 0; i < 6; ++i) if (std::toupper((unsigned char)key[i]) != h[i]) { eq = false; break; } if (eq) return true; }
    return (!m.reg.empty() && m.reg == key) || (!m.flight.empty() && m.flight == key);
}
/** A key as the index counts it: an ICAO address upper-cased, anything else as it is. */
inline std::string logKeyNorm(const std::string& k) {
    if (k.size() == 6 && std::all_of(k.begin(), k.end(), [](unsigned char c) { return std::isxdigit(c); })) { std::string u = k; for (char& c : u) c = (char)std::toupper((unsigned char)c); return u; }
    return k;
}

/** The datalink's record for the engine (vibe_msglog.h).
 *  ── The file ── one message a line, tab-separated, 11 fields:  seq  t  icao  reg  flight  src  via  label  snr  snrMode  text
 *  (t: UTC seconds with a tenth; icao: 6 hex or empty; snr: dB or empty; text: empty unless bodies were on; tabs and
 *   line breaks inside a field become spaces). About 110 bytes a message without a body, up to ~330 with one. */
struct AviRec {
    using Msg = LogMsg;
    static constexpr size_t kBytesPerRow = 512;                  ///< one RAM row, honestly: the struct, 7 strings, a body
    static constexpr size_t kRamFloor = 1500;                    ///< the beta97 log's whole size: never fewer
    static constexpr size_t kRamHardMax = 65536;                 ///< bounds the work of one answer on a big box
    static constexpr uint64_t kDiskMaxBytes = 96ull << 20;       ///< the folder's ceiling (Stuart: 50–100 MB on a busy day)
    static constexpr bool kExactKeyIndex = true;                 ///< the index counts exactly the keys hasKey matches

    static void field(std::string& o, const std::string& s) { for (char c : s) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c; }
    static void line(const LogMsg& m, std::string& o) {
        char b[64];
        std::snprintf(b, sizeof b, "%llu\t%.1f\t", m.seq, m.t); o += b;
        if (m.icao) o += icaoHex(m.icao);
        o += '\t'; field(o, m.reg); o += '\t'; field(o, m.flight); o += '\t'; field(o, m.src); o += '\t'; field(o, m.via);
        o += '\t'; field(o, m.label); o += '\t';
        if (!std::isnan(m.snr)) { std::snprintf(b, sizeof b, "%.1f", m.snr); o += b; }
        o += '\t'; field(o, m.snrMode); o += '\t'; field(o, m.text); o += '\n';
    }
    /** A line back into a message (false: not one of ours — skipped). `full`: the strings too (else seq, t and the keys). */
    static bool parse(const char* p, size_t n, LogMsg& m, bool full = true) {
        const char* f[11]; size_t len[11]; size_t k = 0; const char* s = p;
        for (size_t i = 0; i <= n && k < 11; ++i) if (i == n || p[i] == '\t') { f[k] = s; len[k] = (size_t)(p + i - s); ++k; s = p + i + 1; }
        if (k != 11) return false;
        char nb[32];
        auto num = [&](int i) -> const char* { const size_t l = std::min<size_t>(len[i], sizeof nb - 1); std::memcpy(nb, f[i], l); nb[l] = 0; return nb; };
        m.seq = std::strtoull(num(0), nullptr, 10); if (!m.seq) return false;
        m.t = std::atof(num(1));
        m.icao = len[2] ? (uint32_t)std::strtoul(num(2), nullptr, 16) : 0;
        m.reg.assign(f[3], len[3]); m.flight.assign(f[4], len[4]);
        if (!full) return true;
        m.src.assign(f[5], len[5]); m.via.assign(f[6], len[6]); m.label.assign(f[7], len[7]);
        m.snr = len[8] ? (float)std::atof(num(8)) : NAN;
        m.snrMode.assign(f[9], len[9]); m.text.assign(f[10], len[10]);
        return true;
    }
    static bool hasKey(const LogMsg& m, const std::string& key) { return logMsgHasKey(m, key); }
    static std::string keyNorm(const std::string& k) { return logKeyNorm(k); }
    template <class F> static void keys(const LogMsg& m, F f) {
        if (m.icao) f(icaoHex(m.icao));
        if (!m.reg.empty()) f(m.reg);
        if (!m.flight.empty() && m.flight != m.reg) f(m.flight);
    }
    static uint32_t queryHash(const std::string& key) { return logHash(key); }
    static size_t approxBytes(const LogMsg& m) { return 110 + m.text.size(); }
};

/** The log's options (0 RAM rows = the box's ceiling). */
using MsgLogOpts = vibe::msglog::Opts;

/** The datalink message log: the engine over the datalink's record, and its JSON (a body only for an asker with the right). */
/** ★★★ b104 a message's TYPE for "who sees the text" (Off / Admin only / Everybody per type — local_sdr_shim.cpp vsTextReach):
 *  one bit each, from the source name ("ACARS" / "VDL2" / "HFDL") or a row's `via` ("VDL2 136.975", "HFDL 8977 …", else ACARS). */
constexpr unsigned kTextAcars = 1u, kTextVdl2 = 2u, kTextHfdl = 4u, kTextAll = 7u;
inline unsigned textBitOf(const std::string& srcOrVia) {
    return srcOrVia.compare(0, 4, "VDL2") == 0 ? kTextVdl2 : srcOrVia.compare(0, 4, "HFDL") == 0 ? kTextHfdl : kTextAcars;
}

class MsgLog : public vibe::msglog::Log<AviRec> {
public:
    using Base = vibe::msglog::Log<AviRec>;
    explicit MsgLog(Opts o = Opts()) : Base(o) {}
    template <class Name, class Esc>
    std::string json(double now, const Query& q, Name labelName, Esc esc) {
        const bool withText = q.withText;
        const unsigned textMask = q.textMask;   // ★★★ b104 which types' bodies this asker may read
        return jsonWith(now, q, [&](std::string& o, const LogMsg& m) {
            if (m.icao) o += ",\"icao\":\"" + icaoHex(m.icao) + "\"";
            if (!m.reg.empty()) o += ",\"reg\":\"" + esc(m.reg) + "\"";
            if (!m.flight.empty()) o += ",\"flight\":\"" + esc(m.flight) + "\"";
            o += ",\"src\":\"" + esc(m.src) + "\"";
            if (!m.via.empty()) o += ",\"via\":\"" + esc(m.via) + "\"";
            o += ",\"label\":\"" + esc(m.label) + "\"";
            { const char* nm = labelName(m.label); if (nm && *nm) o += ",\"name\":\"" + esc(nm) + "\""; }
            if (withText && (textMask & textBitOf(m.src)) && !m.text.empty()) o += ",\"text\":\"" + esc(m.text) + "\"";
            if (!std::isnan(m.snr)) { char sn[64]; std::snprintf(sn, sizeof sn, ",\"snr\":%.1f,\"snrMode\":\"%s\"", m.snr, esc(m.snrMode).c_str()); o += sn; }
        });
    }
};

} // namespace vibeavi
