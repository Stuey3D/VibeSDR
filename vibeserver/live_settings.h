// live_settings.h — ★★★ WHICH SAVES NEED THE RADIO RESTARTED, AND WHICH DO NOT (b101, Stuart 2026-12-03).
//
// The RX888 Docker box, 02:17: Stuart edited only his ANTENNA description in Setup and pressed save. The radio's process
// printed "Configuration saved — restarting to apply it", exited, came back five seconds later with every listener
// dropped, and its quick tunnel came back on a NEW trycloudflare address — so the directory listed it as "could not
// reach this address yet" for another half a minute. About 45 s off air and off the directory for a line of text.
//
// ★★ The save path always restarted because SOME settings are read once at start (sample rate, driver, ports, the
//    channel method — "never switch methods live"). Most are not: the antenna text, the server's listing details, the
//    location, PSK Reporter, background decoding, the landing choices and the owner's gain rules all have live appliers
//    already (main.cpp's save path and its config watch). This header says which is which, so a save restarts only
//    when something in it NEEDS the radio reopened.
//
// ★★★ A WHITELIST, NOT A BLACKLIST. Every field below has a live applier that reaches every process that needs it
//     (the save path in the process that answered, the config watch in the others — see applyRadioLive /
//     applyServerLive in main.cpp). ANY OTHER FIELD — including every field added after this was written — is treated
//     as needing a restart. Forgetting to list a new live field costs an unnecessary restart; forgetting to list a new
//     restart field would silently not apply it. Only the first mistake is allowed to be possible.
//
// ★ Compared through toJson, the same function that writes the file, so "changed" means "the file would differ".
#pragma once

#include "vibeserver_config.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace vslive {

struct Verdict {
    bool restart = false;            ///< something changed that only a restart applies
    std::vector<std::string> why;    ///< what, for the owner: "rate (RTL-SDR)", "port", "a radio added or removed" …
};

/** The machine-level fields a running server applies live. See the header note: a whitelist. */
inline void copyHotServer(vsconfig::ServerConfig& to, const vsconfig::ServerConfig& from) {
    // ★ The listing (g_applyDirectory — the door's save path and BOTH config watches) and the resume choices, which are
    //   read only at the next boot by design.
    to.dirList = from.dirList; to.dirName = from.dirName; to.dirShareSec = from.dirShareSec;
    to.dirPublicUrl = from.dirPublicUrl; to.dirAlias = from.dirAlias; to.dirResume = from.dirResume;
    to.tunnelResume = from.tunnelResume; to.locFollow = from.locFollow;
    // ★ Where the receiver is (applyLocationLive: /location, the receiver position, the band region, the DAB country).
    to.place = from.place; to.country = from.country; to.locator = from.locator; to.lat = from.lat; to.lon = from.lon;
    // ★ The landing screen's standing message and link (setLandingInfo; /vibeserver/radios reads the file per request).
    to.landingMessage = from.landingMessage; to.landingLinkUrl = from.landingLinkUrl; to.landingLinkLabel = from.landingLinkLabel;
    to.otherServers = from.otherServers;
    // ★ The gallery, the community map, the landing links, the aircraft feeds, the AIR & SEA map's limits.
    to.galleryMb = from.galleryMb; to.galleryPublic = from.galleryPublic; to.gallerySaveLive = from.gallerySaveLive;
    to.communityMap = from.communityMap; to.landingLinks = from.landingLinks; to.landingLinksWhere = from.landingLinksWhere;
    to.communityOff = from.communityOff; to.aircraftFeeds = from.aircraftFeeds; to.adsbShare = from.adsbShare;
    to.mapViewers = from.mapViewers; to.mapTimeMin = from.mapTimeMin;
    to.galleryLiveViewers = from.galleryLiveViewers;   // ★★ b101 LIVE NOW's limit
    // ★ PSK Reporter / WSPRnet (applySpotReporting re-reads the file in every radio process).
    to.pskrOn = from.pskrOn; to.pskrCall = from.pskrCall; to.pskrAntenna = from.pskrAntenna;
    to.wsprnetOn = from.wsprnetOn; to.wsprnetCall = from.wsprnetCall; to.pskrStatsOn = from.pskrStatsOn;
    // ★ The background priority list has its own card and its own save (the save path keeps the file's copy).
    to.bgPriority = from.bgPriority;
    // ★★★ b101 the owner's heat rule (Setup › CPU) — applyServerLive stores it in every process's vibethermal atomics.
    to.heatShed = from.heatShed; to.heatShedC = from.heatShedC;
    // ★ b101 "the SERVER tab was saved" — the setup page's progress mark; read by nothing that runs (vibeserver_config.h).
    to.serverSetUp = from.serverSetUp;
    /* ★★ KEYS THIS VERSION DOES NOT KNOW cannot need this version restarted — it never reads them. They are kept in the
     *  file for a downgrade (keepUnknown), and a client that posts the config GET's answer back (the app's Icom card)
     *  sends the GET's extras with it (dirStatus, radioCaps, the stray "restart" …) — none of that is a change. */
    to.unknownKeys = from.unknownKeys;
    /* ★★ THE NAME, ONLY WHILE THE .local NAME STAYS THE SAME. The listing, the landing page and /location take a new
     *  name live; the mDNS advert is started once, from mdnsName or — when that is blank — from the name. So a rename
     *  that would change the advertised .local name still restarts (the advert must follow it), and one that would not
     *  (a separate mDNS name is set, or advertising is off, or only case/punctuation changed) does not. */
    const auto label = [](const vsconfig::ServerConfig& c) {
        return c.mdnsAdvertise ? vsconfig::mdnsLabel(c.mdnsName.empty() ? c.name : c.mdnsName) : std::string("-");
    };
    // ★ The page writes mdnsName = the name on every save (it mirrors the box), so the mDNS fields ride the same rule.
    if (label(to) == label(from)) { to.name = from.name; to.mdnsName = from.mdnsName; to.mdnsAdvertise = from.mdnsAdvertise; }
}

/** One radio's OWNER settings its own process applies live (applyRadioLive in main.cpp). A whitelist — see the header
 *  note. Also the key the config watch compares, so a radio re-applies them only when one of THESE changed. */
inline void copyLiveRadio(vsconfig::RadioConfig& to, const vsconfig::RadioConfig& from) {
    // ★ The aerial: the description, picture, ranges and filters shown to listeners and the directory; the port names,
    //   the external switch, the per-band aerial list and its lock.
    to.antenna = from.antenna; to.antennaIcon = from.antennaIcon;
    to.antennaRanges = from.antennaRanges; to.antennaFilters = from.antennaFilters;
    to.antennaNames = from.antennaNames; to.antennaSwitch = from.antennaSwitch;
    to.antennaPorts = from.antennaPorts;   // ★ b101 coverage + preference + "Switch aerial automatically by band"
    to.antennaMap = from.antennaMap; to.antennaPortLocked = from.antennaPortLocked;
    to.order = from.order;   // ★ the landing cards' order (sdr-change "order" never restarted either)
    // ★ Where the next listener lands, and what the radio does with nobody here — read at a NEW session.
    to.landingFreq = from.landingFreq; to.landingDabChannel = from.landingDabChannel; to.landingDabSid = from.landingDabSid;
    to.landingDabService = from.landingDabService; to.landingAdsb = from.landingAdsb; to.adsbKeepRunning = from.adsbKeepRunning;
    to.landingMap = from.landingMap; to.landingModes = from.landingModes; to.mapKeep = from.mapKeep;
    to.bgMode = from.bgMode; to.singleMode = from.singleMode; to.fm = from.fm;
    // ★ The owner's gain and bandwidth rules — they exist to protect the front end NOW, so they never waited for one.
    to.gainLimits = from.gainLimits; to.ifBwLimits = from.ifBwLimits; to.gainLocks = from.gainLocks; to.gainLock = from.gainLock;
    to.ifGrLimits = from.ifGrLimits; to.gainSplits = from.gainSplits; to.gainCurves = from.gainCurves;
    to.rateLock = from.rateLock; to.restGain = from.restGain; to.rtlAgc = from.rtlAgc; to.tunerBwAuto = from.tunerBwAuto;
    to.agcLock = from.agcLock;
    // ★ The RSP's AGC set point and its lock (setIfAgcSetPoint / setVibeServerAgcSetLock — the same setters start-up uses;
    //   the page writes the slider's value over the "never chosen" -999 on its first save), and the modes switched off
    //   (setVibeServerBlockedModes — the admin menu changes them live already; the page also re-derives them from what
    //   the radio can do).
    to.agcSet = from.agcSet; to.agcSetLock = from.agcSetLock; to.blockedModes = from.blockedModes;
    to.allowRanges = from.allowRanges; to.blockRanges = from.blockRanges;
    // ★ The USRP's and the RX888's owner options (setUsrpOptions / setRx888Options — "no restart" by design).
    to.usrpClock = from.usrpClock; to.usrpTime = from.usrpTime; to.usrpDcOffset = from.usrpDcOffset;
    to.usrpIqBalance = from.usrpIqBalance; to.usrpRxBw = from.usrpRxBw;
    to.dcRepair = from.dcRepair;   // ★ b101 "Hide DC spike" — display only, setDcSpikeRepair applies it to the next row
    to.rx888Randomiser = from.rx888Randomiser; to.rx888Dither = from.rx888Dither; to.rx888Ppm = from.rx888Ppm;
    to.rx888AgcTarget = from.rx888AgcTarget;
    to.autoStepDown = from.autoStepDown;   // ★ b101 the owner's step-down choice (setUsbAutoStepDown — live)
    // ★ An Icom's power settings (setIcomPowerOptions, live in the config watch).
    to.icomPowerOn = from.icomPowerOn; to.icomAutoOff = from.icomAutoOff; to.icomOffDelayMin = from.icomOffDelayMin;
    // ★ Background decoding, the DX scanner, sharing ADS-B with flight trackers.
    to.bgDecode = from.bgDecode; to.dxScan = from.dxScan; to.adsbFeed = from.adsbFeed;
    // ★ The session etiquette: a soft limit, ask before tuning, the idle prompt.
    to.sessionLimitSoft = from.sessionLimitSoft; to.askBeforeTuning = from.askBeforeTuning; to.idleKickMin = from.idleKickMin;
}

/** One radio's RUNTIME state — see below. */
inline void copyRuntimeRadio(vsconfig::RadioConfig& to, const vsconfig::RadioConfig& from) {
    // ★★ RUNTIME STATE, NOT OWNER SETTINGS — the radio writes these itself as it is used (the persist handler: where it
    //    was left, the gain an admin set), and the page echoes them back. Never a reason to restart on their own.
    to.freq = from.freq; to.gain = from.gain; to.lnaState = from.lnaState; to.ifGr = from.ifGr; to.ifAgc = from.ifAgc;
    to.demodMode = from.demodMode; to.dabChannel = from.dabChannel; to.dabSid = from.dabSid;
    to.unknownKeys = from.unknownKeys;   // ★ never read by this version — see copyHotServer
}

/** The keys that differ between two toJson()s ("  \"rate\": 2400000," → "rate"). A multiset difference
 *  of the lines, not a line-by-line walk: a key written only when set (tunnelResume, bgPriority) shifts every line after it. */
inline std::vector<std::string> changedKeys(const std::string& a, const std::string& b) {
    std::map<std::string, int> count;
    auto each = [](const std::string& s, const std::function<void(const std::string&)>& f) {
        size_t p = 0;
        // ★ A radio is written on ONE line ({"serial":"…","rate":…,…}), so a line is split again at each `,"` — an
        //   escaped quote inside a value is `\"`, never `,"`.
        while (p < s.size()) {
            size_t q = s.find('\n', p); if (q == std::string::npos) q = s.size();
            const size_t c = s.find(",\"", p);
            if (c != std::string::npos && c < q) { f(s.substr(p, c - p)); p = c + 1; continue; }
            f(s.substr(p, q - p)); p = q + 1;
        }
    };
    each(a, [&](const std::string& l) { count[l]++; });
    each(b, [&](const std::string& l) { count[l]--; });
    auto keyOf = [](const std::string& l) {
        const size_t q1 = l.find('"'); if (q1 == std::string::npos) return std::string();
        const size_t q2 = l.find('"', q1 + 1); if (q2 == std::string::npos) return std::string();
        return l.substr(q1 + 1, q2 - q1 - 1);
    };
    std::vector<std::string> keys;
    for (const auto& [line, n] : count) {
        if (n == 0) continue;
        std::string k = keyOf(line);
        if (k.empty()) continue;   // ★ brackets and braces: the keys around them say it
        bool dup = false; for (const auto& e : keys) dup = dup || e == k;
        if (!dup) keys.push_back(k);
        if (keys.size() >= 8) break;   // ★ a sentence for the owner, not a diff
    }
    return keys;
}

/** The key a radio process compares to decide whether to re-apply its live settings (only THESE fields, so the radio's
 *  own state writes — where it was left, an admin's gain — never re-apply anything). */
inline std::string radioLiveKey(const vsconfig::RadioConfig& r) {
    vsconfig::ServerConfig s; s.radios.emplace_back();
    copyLiveRadio(s.radios[0], r);
    return vsconfig::toJson(s);
}

/** ★★★ Does going from `before` (the file as it was) to `after` (what is about to be written) need a restart? */
inline Verdict classify(const vsconfig::ServerConfig& before, const vsconfig::ServerConfig& after) {
    Verdict v;
    vsconfig::ServerConfig a = after;
    copyHotServer(a, before);
    // ★ A radio added, removed or re-pointed is never live: the set of radio processes (and their ports) changes.
    bool sameRadios = a.radios.size() == before.radios.size();
    for (size_t i = 0; sameRadios && i < a.radios.size(); i++)
        sameRadios = a.radios[i].serial == before.radios[i].serial && a.radios[i].driver == before.radios[i].driver;
    if (!sameRadios) {
        v.restart = true;
        v.why.push_back("a radio added, removed or replaced");
        return v;
    }
    for (size_t i = 0; i < a.radios.size(); i++) { copyLiveRadio(a.radios[i], before.radios[i]); copyRuntimeRadio(a.radios[i], before.radios[i]); }
    const std::string jb = vsconfig::toJson(before);
    if (vsconfig::toJson(a) == jb) return v;
    v.restart = true;
    // ★ Say WHAT, per radio, so the owner can tell which edit is the one that bounces listeners.
    {
        vsconfig::ServerConfig s = a; s.radios = before.radios;   // the machine's own fields only
        for (const auto& k : changedKeys(jb, vsconfig::toJson(s))) v.why.push_back(k);
    }
    for (size_t i = 0; i < a.radios.size(); i++) {
        vsconfig::ServerConfig s = before; s.radios[i] = a.radios[i];
        const std::string js = vsconfig::toJson(s);
        if (js == jb) continue;
        const auto& r = before.radios[i];
        const std::string who = r.label.empty() ? r.driver : r.label;
        for (const auto& k : changedKeys(jb, js)) v.why.push_back(k + " (" + who + ")");
    }
    if (v.why.empty()) v.why.push_back("settings");
    return v;
}

}  // namespace vslive
