// vibe_drm_report.h — THE DRM REPORT, {"type":"drm"}: what one listener's DRM receiver says, as the JSON the spectrum socket
// carries (docs/v12/DRM.md "The report"). Split out of vibe_drm_listener.h (2026-10-26) so the wire format is tested on
// its own (vibeserver/test-drm-report.cpp) — no thread, no codec, no socket.
//
// ★★ BACKWARD COMPATIBLE: every field an older client reads keeps its name, type and meaning. The Signal pane's fields
//    (V12, 2026-10-26) are NEW and OPTIONAL — a client that does not know them ignores them, and a field this receiver has
//    not measured yet is simply absent (never a placeholder number a client could mistake for a measurement).
// ★ Words where the standard has words; the numbers a DXer reads (MER, mode, QAM, rate) as numbers.
#pragma once
#include "decoders/drm/drm_receiver.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace vibe {

/** JSON string escape for labels and text that came off the air. */
inline std::string drmJsonStr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}

/** What the LISTENER knows beyond the receiver: its decoder, its audio counters, its queue. */
struct DrmReportExtras {
    bool canDecode = false;           // DrmAudioDecoder::canDecode for this station's codec
    bool decoderOpen = false;
    bool decoderTried = false;
    std::string why;                  // canDecode's sentence (when it cannot), else the decoder's own (when it failed to open)
    std::string backend;              // the decoder playing it ("FAAD2", "AudioToolbox", …) while open
    int64_t audioUnits = 0, audioBad = 0, concealed = 0, underruns = 0;
    uint64_t dropped = 0;             // IQ blocks the listener's queue dropped (the decoder thread fell behind)
    uint64_t gaps = 0;                // holes in the IQ before it reached the listener (DrmListener::noteGap), bridged
    double blanked = 0;               // fraction of samples the pulse blanker zeroed
    int psFix = 0;                    // ★ an out-of-spec PS station corrected: 1 re-centred, 2 blended to mono (DrmFaad::Fix)
    int playing = -1;                 // ★★ 12-16 the short id of the audio service being played (−1: none yet → drmFirstAudio)
};

/** ★★ 12-16 The first service the SDC calls audio (the default programme), −1 if none yet. */
inline int drmFirstAudio(const vibedrm::RxStatus& s) {
    for (int i = 0; i < 4; ++i) if (s.sdc.svc[size_t(i)].audio.present) return i;
    return -1;
}

inline std::string drmReportJson(const vibedrm::RxStatus& s, const DrmReportExtras& x) {
    std::string j = "{\"type\":\"drm\"";
    auto b = [&](const char* k, bool v) { j += std::string(",\"") + k + "\":" + (v ? "true" : "false"); };
    char buf[512];
    b("sync", s.timeSync); b("freq", s.freqSync); b("frame", s.frameSync); b("fac", s.facOk); b("sdc", s.sdcOk); b("msc", s.mscOk);
    b("locked", s.locked);
    if (s.mode != vibedrm::Mode::None) { j += ",\"robustness\":\""; j += vibedrm::modeLetter(s.mode); j += "\""; }
    if (s.locked) {
        static const double bwKhz[6] = { 4.5, 5, 9, 10, 18, 20 };
        std::snprintf(buf, sizeof buf, ",\"bwKhz\":%g,\"mscQam\":%d,\"sdcQam\":%d,\"interleave\":\"%s\",\"codeRate\":%.2f,"
                      "\"snr\":%.1f,\"mscMer\":%.1f,\"offsetHz\":%.1f,\"clockPpm\":%.1f",
                      s.so >= 0 && s.so < 6 ? bwKhz[s.so] : 0.0, 1 << (2 * s.mscLevels), 1 << (2 * s.sdcLevels),
                      s.longInterleave ? "long" : "short", s.codeRateB, s.facMerDb, s.mscMerDb, s.freqOffsetHz, s.sroPpm);
        j += buf;
        // ── ★★ V12 the Signal pane: the signal's own parameters ──
        if (s.so >= 0) { std::snprintf(buf, sizeof buf, ",\"so\":%d", s.so); j += buf; }
        if (s.codeRateA > 0) { std::snprintf(buf, sizeof buf, ",\"codeRateA\":%.2f", s.codeRateA); j += buf; }
        if (s.sdcRate > 0) { std::snprintf(buf, sizeof buf, ",\"sdcRate\":%.2f", s.sdcRate); j += buf; }
        if (s.sdcMerDb != 0) { std::snprintf(buf, sizeof buf, ",\"sdcMer\":%.1f", double(s.sdcMerDb)); j += buf; }
        if (s.delayMs >= 0) { std::snprintf(buf, sizeof buf, ",\"delayMs\":%.2f", double(s.delayMs)); j += buf; }
        if (s.dopplerHz >= 0) { std::snprintf(buf, sizeof buf, ",\"dopplerHz\":%.2f", double(s.dopplerHz)); j += buf; }
        // ★★ 12-16 THE SERVICE BEING PLAYED, not whichever one the last FAC happened to describe (the FAC takes the services
        //    in turn — on a two-programme station the name flickered between them). Its own FAC once one has come.
        int pi = x.playing >= 0 ? x.playing : drmFirstAudio(s);
        if (pi < 0) pi = s.fac.shortId & 3;
        const vibedrm::Fac& pf = (s.facSeen >> pi) & 1 ? s.facSvc[size_t(pi)] : s.fac;
        if (pf.serviceId) { std::snprintf(buf, sizeof buf, ",\"serviceId\":\"%06X\"", unsigned(pf.serviceId)); j += buf; }
        const vibedrm::ServiceSdc& sv = s.sdc.svc[size_t(pi)];
        if (!sv.label.empty()) j += ",\"label\":" + drmJsonStr(sv.label);
        const char* lang = vibedrm::languageName(pf.language);
        if (*lang) j += ",\"language\":" + drmJsonStr(lang);
        if (!sv.lang3.empty()) j += ",\"lang3\":" + drmJsonStr(sv.lang3);
        if (!sv.country2.empty()) j += ",\"country\":" + drmJsonStr(sv.country2);
        if (!pf.isData) { const char* pty = vibedrm::programmeTypeName(pf.descriptor); if (*pty) j += ",\"programme\":" + drmJsonStr(pty); }
        /* ★★ 12-16 EVERY SERVICE ON THE SIGNAL — sent only when the FAC says there is more than one, so a one-programme
         *  station's report is exactly as before. "svc" = the short id playing; "services" = [{i, label, lang, audio, id}],
         *  in short-id order, each as far as it is known yet (the FAC and SDC describe them in turn). Clients show a
         *  picker when two or more are audio and send {"type":"drm_svc","i":n}. */
        if (s.fac.audioServices() + s.fac.dataServices() > 1) {
            std::snprintf(buf, sizeof buf, ",\"svc\":%d,\"services\":[", pi); j += buf;
            bool first = true;
            for (int i = 0; i < 4; ++i) {
                const vibedrm::ServiceSdc& si = s.sdc.svc[size_t(i)];
                const bool seen = (s.facSeen >> i) & 1;
                if (!seen && si.label.empty() && !si.audio.present) continue;
                const vibedrm::Fac& fi = s.facSvc[size_t(i)];
                const bool audio = si.audio.present || (seen && !fi.isData);
                std::snprintf(buf, sizeof buf, "%s{\"i\":%d,\"audio\":%s", first ? "" : ",", i, audio ? "true" : "false"); j += buf;
                first = false;
                if (!si.label.empty()) j += ",\"label\":" + drmJsonStr(si.label);
                if (seen) {
                    const char* li = vibedrm::languageName(fi.language);
                    if (*li) j += ",\"lang\":" + drmJsonStr(li);
                    if (fi.serviceId) { std::snprintf(buf, sizeof buf, ",\"id\":\"%06X\"", unsigned(fi.serviceId)); j += buf; }
                }
                j += "}";
            }
            j += "]";
        }
        if (!s.text.empty()) j += ",\"text\":" + drmJsonStr(s.text);
        if (s.sdc.haveTime) { std::snprintf(buf, sizeof buf, ",\"utc\":\"%02d:%02d\"", s.sdc.hour, s.sdc.minute); j += buf; }
        if (sv.audio.present) {
            j += ",\"codec\":" + drmJsonStr(sv.audio.codecName()) + ",\"audioMode\":" + drmJsonStr(sv.audio.modeName());
            std::snprintf(buf, sizeof buf, ",\"audioRate\":%d,\"bitrate\":%d", sv.audio.sampleRateHz(), s.bitrateBps); j += buf;
            // ★ SBR and parametric stereo are AAC's (the SDC's flags, §6.4.3.10); xHE-AAC carries its own tools in its config
            if (sv.audio.coding == 0) { b("sbr", sv.audio.sbr != 0); b("ps", sv.audio.audioMode == 1); }
            b("playable", x.canDecode && x.decoderOpen);
            if (!x.canDecode) j += ",\"why\":" + drmJsonStr(x.why);
            else if (!x.decoderOpen && x.decoderTried) j += ",\"why\":" + drmJsonStr(x.why);
            if (x.decoderOpen) j += ",\"decoder\":" + drmJsonStr(x.backend);
            // ★★ Stuart 12-03: the station sends parametric stereo out of spec and the server is correcting it —
            //    "recentre" (PAN pinned at the end of the scale, applied 7 the other way) or "mono" (any other held
            //    imbalance, folded). Sent only while it is: the clients show the note and the RAW / CORRECTED choice then,
            //    nothing otherwise. Each listener's choice is theirs ({"type":"drm_ps","raw":0|1}).
            if (x.psFix == 1) j += ",\"psFix\":\"recentre\"";
            else if (x.psFix == 2) j += ",\"psFix\":\"mono\"";
            std::snprintf(buf, sizeof buf, ",\"audioUnits\":%lld,\"audioBad\":%lld,\"concealed\":%lld,\"underruns\":%lld",
                          (long long)x.audioUnits, (long long)x.audioBad, (long long)x.concealed, (long long)x.underruns);
            j += buf;
        }
        std::snprintf(buf, sizeof buf, ",\"sdcOk\":%lld,\"sdcBad\":%lld,\"superFrames\":%lld",
                      (long long)s.sdcGood, (long long)s.sdcBad, (long long)s.superFrames);
        j += buf;
    }
    // ── ★★ V12 the Signal pane's lock group: sent while searching too — it is how the pane shows a re-acquisition ──
    if (s.timeSync) {
        j += ",\"lockS\":[";
        for (int i = 0; i < 6; ++i) { std::snprintf(buf, sizeof buf, "%s%.1f", i ? "," : "", s.lockS[i] < 0 ? -1.0 : s.lockS[i]); j += buf; }
        j += "]";
    }
    std::snprintf(buf, sizeof buf, ",\"reacq\":%lld", (long long)s.reacquisitions); j += buf;
    // ★★ b104 the search while it is dark (before the lock): its last look, looks taken, passes thrown away and why
    if (!s.locked && s.searchLooks > 0) {
        std::snprintf(buf, sizeof buf, ",\"srch\":{\"pk\":%.3f,\"fl\":%.3f,\"m\":\"%c\",\"n\":%lld,\"rs\":%lld", double(s.searchPeak),
                      double(s.searchFloor), s.searchMode ? s.searchMode : '-', (long long)s.searchLooks, (long long)s.searchRestarts);
        j += buf;
        if (!s.searchLastFail.empty()) j += ",\"why\":" + drmJsonStr(s.searchLastFail);
        j += "}";
    }
    if (!s.lastLoss.empty()) { j += ",\"lostWhy\":" + drmJsonStr(s.lastLoss); std::snprintf(buf, sizeof buf, ",\"lostAtS\":%.1f", s.lastLossAtS); j += buf; }
    if (x.gaps > 0) { std::snprintf(buf, sizeof buf, ",\"iqGaps\":%llu", (unsigned long long)x.gaps); j += buf; }
    if (x.blanked > 0) { std::snprintf(buf, sizeof buf, ",\"blankedPct\":%.2f", x.blanked * 100.0); j += buf; }
    std::snprintf(buf, sizeof buf, ",\"facOk\":%lld,\"facBad\":%lld,\"dropped\":%llu}", (long long)s.facGood, (long long)s.facBad,
                  (unsigned long long)x.dropped);
    j += buf;
    return j;
}

/** ★★ V12 THE CONSTELLATION (2026-11-12): {"type":"drm_iq"} — a NEW message type, sent only to a socket that asked for it
 *  ({"type":"drm_scopes","on":1}), so an older client never sees one and an older server never sends one (the clients then
 *  simply draw no constellation). x/y int8 pairs, an ideal unit-power point at radius `scale`:
 *    {"type":"drm_iq","scale":60,"mscQam":16,"sdcQam":4,"msc":[x,y,…],"sdc":[…],"fac":[…]}
 *  A channel this super frame did not decode is absent, never an empty or stale array. */
inline std::string drmCellsJson(const vibedrm::Constellation& c) {
    std::string j;
    j.reserve(32 + (c.msc.size() + c.sdc.size() + c.fac.size()) * 5);
    char buf[96];
    std::snprintf(buf, sizeof buf, "{\"type\":\"drm_iq\",\"scale\":%d", int(vibedrm::Constellation::kScale));
    j += buf;
    auto arr = [&](const char* k, const std::vector<int8_t>& v) {
        if (v.empty()) return;
        j += ",\""; j += k; j += "\":[";
        for (size_t i = 0; i < v.size(); ++i) { if (i) j += ','; j += std::to_string(int(v[i])); }
        j += ']';
    };
    if (!c.msc.empty() && c.mscQam) { std::snprintf(buf, sizeof buf, ",\"mscQam\":%d", c.mscQam); j += buf; }
    if (!c.sdc.empty() && c.sdcQam) { std::snprintf(buf, sizeof buf, ",\"sdcQam\":%d", c.sdcQam); j += buf; }
    arr("msc", c.msc); arr("sdc", c.sdc); arr("fac", c.fac);
    j += '}';
    return j;
}

}  // namespace vibe
