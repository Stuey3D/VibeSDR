// vibe_fm_defaults.h — the OWNER's Broadcast FM defaults, and when a listener gets them.
//
// ★★★ WHAT THIS IS (Stuart, 2026-11-03): "can the Broadcast FM options be able to be set by the owner in
//     the setup and have an option so that the server either remembers what the last user set or
//     defaults back to the server set defaults". The BROADCAST FM row of the audio menu — de-emphasis,
//     ST, NR, IMS, CEQ, AUTO BW, NB — had defaults written into the code and nothing the owner could
//     change, and on a shared dial whatever the last listener left was what the next one got, with no
//     way for the owner to say otherwise.
//
// ★★★ THE TWO POLICIES, AND EXACTLY WHEN "RETURN" HAPPENS
//   REMEMBER  the radio keeps what the last listener set. A new listener starts from it — on a shared
//             dial because the dial IS that state, on a locked range because their new channel is
//             seeded from the last values anyone set. Until the server restarts: a start (a reboot, a
//             settings save, an update) begins from the owner's defaults, exactly as the landing does.
//   RETURN    a NEW listener starts from the owner's defaults:
//               · shared dial / single-user radio — when a session arrives and NOBODY ELSE is on;
//               · locked range (each listener their own channel) — every new session's channel.
//             NEVER mid-session under someone: a joiner on an occupied shared dial takes the dial as
//             it is (the shared-dial contract: the server sends the full state, the client has no
//             vote), and nobody's channel is ever changed but by its own listener.
//   ★ A RETURNING session (the same tab reloading — its session id survives) gets its OWN last
//     settings back in both modes. A reload is not a new listener, and since the browser no longer
//     re-asserts its saved values on connect (that was the CEQ-off fault — see main.ts
//     pushSettingsToServer), this is what keeps a listener's choice across F5.
//
// ★★ Listeners still change every one of these for themselves exactly as before; this only decides
//    where they START. Header-only and free of the shim so the rules are unit-tested on their own
//    (vibeserver/test-fm-defaults.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace vibefm {

/** What a pipeline is running. De-emphasis in SECONDS, like the wire. */
struct State {
    double deemphTau = 50e-6;
    bool stereo = true;
    bool nr     = false;   // the OLD Broadcast FM NR (weak-signal processing: high-blend + high-cut) — `wsp` on the wire.
                           // ★★★ 12-12 never an OWNER default any more — setVibeServerFmDefaults forces it off everywhere,
                           //     the handheld included (its NR is G now: Defaults::gNr). Still a per-listener switch on the
                           //     wire for an older client on a server.
    bool ims    = true;
    bool ceq    = true;
    bool autobw = true;    // WFM's TEF-style AUTO BW (shared pipeline only — not offered per listener)
    bool nb     = true;
    bool operator==(const State& o) const {
        return std::fabs(deemphTau - o.deemphTau) < 1e-9 && stereo == o.stereo && nr == o.nr
            && ims == o.ims && ceq == o.ceq && autobw == o.autobw && nb == o.nb;
    }
    bool operator!=(const State& o) const { return !(*this == o); }
};

/** The owner's choice, as stored in the radio's config (flat keys: fmDeemph, fmStereo, …).
 *  ★ The defaults ARE today's behaviour except NR, which is OFF (Saber, 2026-11-03: "wouldn't it be a
 *    better idea to have the NR be off until someone enables it?"): it is a moving filter a strong
 *    station has no use for, and the listener who needs it is the one who will reach for it.
 *  ★ deemphUs -1 = BY REGION: 75 µs in ITU Region 2 (the Americas), 50 µs everywhere else. */
struct Defaults {
    int  deemphUs = -1;
    bool stereo = true, nr = false, ims = true, ceq = true, autobw = true, nb = true;
    bool remember = false;   // false = RETURN to these defaults (see the note at the top)
    /* ★★★ 12-12 THE HANDHELD'S NR (R36S — Stuart: "the r36s should get the new SDR based FM NR"). Its audio-menu NR slider
     *  runs G on broadcast FM stereo (vibe_handheld_fmg.h) and VoiceNR elsewhere, like the web's; the 11-12 request ("I
     *  prefer it on so I would want this to be remembered") now remembers THAT: on / the slider's strength (the wire's,
     *  0..2) / Adaptive. -1 = not said — every server (only the handheld ever writes them, adoptNr), and toJson leaves
     *  them out then, so no server's config changes shape. Keys fmGNr / fmGNrStrength / fmGNrAuto. */
    int    gNr = -1;             // 1 on, 0 off
    double gNrStrength = -1.0;   // the wire's strength (vfoDsp.ts nrStrength: 0..2)
    int    gNrAuto = -1;         // 1 Adaptive, 0 not
    bool operator==(const Defaults& o) const {
        return deemphUs == o.deemphUs && stereo == o.stereo && nr == o.nr && ims == o.ims
            && ceq == o.ceq && autobw == o.autobw && nb == o.nb && remember == o.remember
            && gNr == o.gNr && std::fabs(gNrStrength - o.gNrStrength) < 1e-6 && gNrAuto == o.gNrAuto;
    }
};

/** ★ 0, 50 and 75 are the only values; anything else is BY REGION. */
inline int cleanDeemphUs(int us) { return (us == 0 || us == 50 || us == 75) ? us : -1; }

/** ITU Region 2 (the Americas) broadcasts 75 µs; Regions 1 and 3 broadcast 50 µs. */
inline double regionTau(int ituRegion) { return ituRegion == 2 ? 75e-6 : 50e-6; }

inline State resolve(const Defaults& d, int ituRegion) {
    State s;
    const int us = cleanDeemphUs(d.deemphUs);
    s.deemphTau = us < 0 ? regionTau(ituRegion) : us * 1e-6;
    s.stereo = d.stereo; s.nr = d.nr; s.ims = d.ims; s.ceq = d.ceq; s.autobw = d.autobw; s.nb = d.nb;
    return s;
}

// ── The config's flat keys — ONE reader and ONE writer, used by every copy site ─────────────────────
/** Find `"key":` in a flat JSON object and return the text after the colon (nullptr = absent). */
inline const char* rawValue(const std::string& j, const char* key) {
    const std::string pat = std::string("\"") + key + "\"";
    size_t at = j.find(pat);
    while (at != std::string::npos) {
        size_t c = at + pat.size();
        while (c < j.size() && (j[c] == ' ' || j[c] == '\t' || j[c] == '\n' || j[c] == '\r')) ++c;
        if (c < j.size() && j[c] == ':') {
            ++c;
            while (c < j.size() && (j[c] == ' ' || j[c] == '\t' || j[c] == '\n' || j[c] == '\r')) ++c;
            return j.c_str() + c;
        }
        at = j.find(pat, at + 1);
    }
    return nullptr;
}
inline void readBool(const std::string& j, const char* key, bool& dst) {
    const char* v = rawValue(j, key);
    if (!v) return;
    if (!std::strncmp(v, "true", 4) || *v == '1') dst = true;
    else if (!std::strncmp(v, "false", 5) || *v == '0') dst = false;
}
inline void readInt(const std::string& j, const char* key, int& dst) {
    const char* v = rawValue(j, key);
    if (!v) return;
    char* end = nullptr;
    const double n = std::strtod(v, &end);
    if (end != v && std::isfinite(n)) dst = (int)std::lround(n);
}

/** Read the fm* keys that are present; absent keys keep `d`'s value (an old config reads as today). */
inline void fromJson(const std::string& j, Defaults& d) {
    readInt(j, "fmDeemph", d.deemphUs); d.deemphUs = cleanDeemphUs(d.deemphUs);
    readBool(j, "fmStereo", d.stereo);  readBool(j, "fmNr", d.nr);
    readBool(j, "fmIms", d.ims);        readBool(j, "fmCeq", d.ceq);
    readBool(j, "fmAutoBw", d.autobw);  readBool(j, "fmNb", d.nb);
    readBool(j, "fmRemember", d.remember);
    // ★★★ 12-12 the handheld's NR (Defaults::gNr) — tri-state, absent = not said
    if (rawValue(j, "fmGNr"))   { bool v = false; readBool(j, "fmGNr", v); d.gNr = v ? 1 : 0; }
    if (rawValue(j, "fmGNrAuto")) { bool v = false; readBool(j, "fmGNrAuto", v); d.gNrAuto = v ? 1 : 0; }
    if (const char* v = rawValue(j, "fmGNrStrength")) {
        char* end = nullptr;
        const double n = std::strtod(v, &end);
        if (end != v && std::isfinite(n) && n >= 0) d.gNrStrength = std::min(2.0, n);
    }
}
/** The same keys, as a fragment to splice into an object: `"fmDeemph":-1,"fmStereo":true,…` (no braces). */
inline std::string toJson(const Defaults& d) {
    auto b = [](bool v) { return v ? "true" : "false"; };
    char buf[256];
    std::snprintf(buf, sizeof buf,
        "\"fmDeemph\":%d,\"fmStereo\":%s,\"fmNr\":%s,\"fmIms\":%s,\"fmCeq\":%s,\"fmAutoBw\":%s,\"fmNb\":%s,\"fmRemember\":%s",
        cleanDeemphUs(d.deemphUs), b(d.stereo), b(d.nr), b(d.ims), b(d.ceq), b(d.autobw), b(d.nb), b(d.remember));
    std::string out = buf;
    // ★★★ 12-12 the handheld's NR — only once said (never on a server: its config keeps today's shape)
    if (d.gNr >= 0) out += std::string(",\"fmGNr\":") + b(d.gNr == 1);
    if (d.gNrStrength >= 0) { char s[48]; std::snprintf(s, sizeof s, ",\"fmGNrStrength\":%.4f", d.gNrStrength); out += s; }
    if (d.gNrAuto >= 0) out += std::string(",\"fmGNrAuto\":") + b(d.gNrAuto == 1);
    return out;
}

// ── THE HANDHELD'S NR (Defaults::gNr) ────────────────────────────────────────────────────────────────
/** ★★★ 12-12 The strength a handheld that had the OLD FM NR (wsp) on starts its G at: NR75 on the web's slider
 *  (vfoDsp.ts nrStrength(75) = 75/80) — the level G was tuned by ear at — with Adaptive on. */
constexpr double kHandheldMigratedStrength = 75.0 / 80.0;
/** ★★★ 12-12 THE HANDHELD ONLY: the old FM 'NR' (wsp) is retired there too (NR in exactly one place — G), and an old
 *  card's fmNr ON (Stuart's 11-12 "I prefer it on") becomes G ON at NR75 Adaptive, until the owner next moves the NR
 *  slider (which writes fmGNr…, and fmNr false with it). Returns d with nr = false. A server never calls this (its fmNr
 *  is just forced off — setVibeServerFmDefaults). */
inline Defaults handheldNrFromOld(Defaults d) {
    if (d.gNr < 0 && d.nr) { d.gNr = 1; d.gNrStrength = kHandheldMigratedStrength; d.gNrAuto = 1; }
    d.nr = false;
    return d;
}
/** ★★★ 12-12 THE HANDHELD: the owner moved the NR slider / Adaptive — that becomes what the next power-on starts with
 *  (adoptAsDefaults' twin for the NR, which is not part of the FM row). `strength` < 0 = not said (keeps the old). */
inline Defaults adoptNr(const Defaults& cur, bool on, double strength, bool autoOn) {
    Defaults d = cur;
    d.gNr = on ? 1 : 0;
    // ★ rounded to what toJson writes (%.4f), so the re-read config is EQUAL and the watcher forgets nobody
    if (strength >= 0 && std::isfinite(strength)) d.gNrStrength = std::round(std::min(2.0, strength) * 1e4) / 1e4;
    d.gNrAuto = autoOn ? 1 : 0;
    d.nr = false;
    return d;
}

// ── THE HANDHELD: the owner's own change IS the owner's default ────────────────────────────────────
/* ★★★ Stuart, 2026-11-12, on the R36S: "the Broadcast FM noise reduction doesnt stay enabled on power off and on
 *     on the R36S. I prefer it on so I would want this to be remembered setting". The handheld's engine starts at
 *     every power-on, and a start begins from the owner's defaults (above) — which nobody on a handheld ever sets,
 *     because its one listener IS the owner and changes the row from the audio menu, never the setup page.
 *  ★★ So on the handheld ONLY (LocalSdrShim::handheld(), the R36S's radio process) a change to the row is written
 *     into this radio's owner defaults — its engine config (handheld/radio-<serial>.engine.json, the fm* keys), saved
 *     temp + rename through the config persist handler like a gain nudge. The next start begins there, the setup page
 *     shows it, and Start+Select (which deletes that file) puts the code's defaults back.
 *  ★★ NEVER on a server: there a listener's change is theirs, and the owner's defaults are the owner's
 *     (scripts/test-handheld-fm-persist.mjs proves a server still restarts from them).
 *  ★ REMEMBER / RETURN is kept as the owner left it; a de-emphasis that is still the region's own stays BY REGION,
 *    so taking the handheld abroad still follows the region unless the owner actually picked a value. */
inline int tauToUs(double tau) {
    if (std::fabs(tau) < 1e-9) return 0;
    if (std::fabs(tau - 50e-6) < 1e-9) return 50;
    if (std::fabs(tau - 75e-6) < 1e-9) return 75;
    return -1;
}
inline Defaults adoptAsDefaults(const Defaults& cur, const State& s, int ituRegion) {
    Defaults d = cur;
    const bool stillRegion = cleanDeemphUs(cur.deemphUs) < 0 && std::fabs(s.deemphTau - regionTau(ituRegion)) < 1e-9;
    d.deemphUs = stillRegion ? -1 : tauToUs(s.deemphTau);
    d.stereo = s.stereo; d.nr = s.nr; d.ims = s.ims; d.ceq = s.ceq; d.autobw = s.autobw; d.nb = s.nb;
    // ★ (12-12 the handheld's nr is always false now — its wsp is held off; its NR is G: adoptNr / gNr, carried as is)
    return d;
}

// ── The rules ─────────────────────────────────────────────────────────────────────────────────────
/** ★ Not thread-safe on its own: the shim holds it under a mutex. */
class Memory {
public:
    static constexpr size_t kSessions = 64;   // ★ bounded — the 256 MB floor (no unbounded maps)

    void configure(const Defaults& d, int ituRegion) {
        d_ = d; region_ = ituRegion;
        haveLast_ = false;      // ★ a (re)configure is a start: begin from the owner's word
        ses_.clear();
    }
    /** ★ THE HANDHELD (adoptAsDefaults): the owner's defaults become what the owner just chose — WITHOUT the
     *  forgetting configure() does, because nothing restarted. */
    void adoptDefaults(const Defaults& d) { d_ = d; }
    /** ★ The region only decides a BY-REGION de-emphasis; changing it forgets nobody. */
    void setRegion(int ituRegion) { region_ = ituRegion; }
    const Defaults& defaults() const { return d_; }
    State owner() const { return resolve(d_, region_); }
    bool remember() const { return d_.remember; }

    /** A listener changed something; `s` is what their pipeline now runs. Empty session = an older
     *  client with no id: it still counts as "the last listener" but has no memory of its own. */
    void note(const std::string& session, const State& s) {
        last_ = s; haveLast_ = true;
        if (session.empty()) return;
        for (size_t i = 0; i < ses_.size(); ++i)
            if (ses_[i].first == session) { ses_.erase(ses_.begin() + (long)i); break; }
        ses_.emplace_back(session, s);
        if (ses_.size() > kSessions) ses_.erase(ses_.begin());
    }
    bool known(const std::string& session, State& out) const {
        if (session.empty()) return false;
        for (const auto& kv : ses_) if (kv.first == session) { out = kv.second; return true; }
        return false;
    }

    /** ★★ ONE SHARED PIPELINE (shared dial, or a one-listener radio): a session arrives.
     *  @param othersOn listeners already here, NOT counting this session's own sockets.
     *  @return true and `out` = what the pipeline should now run; false = leave the dial alone. */
    bool sharedArrival(const std::string& session, int othersOn, State& out) const {
        if (othersOn > 0) return false;   // never under someone — the joiner adopts the dial
        if (d_.remember) return false;    // the dial IS the last listener's settings
        if (known(session, out)) return true;   // a reload: their own, not the owner's
        out = owner();
        return true;
    }
    /** ★★ A LOCKED RANGE: a new listener's own channel is being built — what it starts with. */
    State channelStart(const std::string& session) const {
        State s;
        if (known(session, s)) return s;
        if (d_.remember && haveLast_) return last_;
        return owner();
    }

private:
    Defaults d_;
    int region_ = 1;
    State last_;
    bool haveLast_ = false;
    std::vector<std::pair<std::string, State>> ses_;   // oldest first
};

}  // namespace vibefm
