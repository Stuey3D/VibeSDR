#include "vibeserver_config.h"
#include "vibe_usrp_caps.h"   // ★ V12: a new USRP's default rate (header-only, no UHD)
#include "vibe_port_names.h"   // ★ V12: the owner's per-port antenna names (header-only)
#include "vibe_antenna_ports.h" // ★ b101: each port's coverage + preference + the auto toggle (header-only)
#include "vibe_serial.h"       // ★ configSerial — a serial with a space (an Icom's) migrated on read
#include "vibe_keep_store.h"   // ★★★ beta96 the landing map + keep-running modes (header-only, no DSP)
#include "vibe_landing_viewers.h"   // ★★ V12 beta98 maps + gallery on the landing / directory (the rule)
#include "vibe_other_servers.h"    // ★★★ "Other servers I host" (the rule)
#include "vibe_feeds.h"        // ★★ beta96 server-level aircraft feeds + the flight-tracker hub (the migration from feed radios)
#include <vector>
#include <algorithm>
#include <set>
#include <utility>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cerrno>
#include <string>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
// ★ <cstdint> BY NAME for uint64_t in radioId(). It arrives transitively on bookworm's g++ 12 and
//   on clang, and NOT on Ubuntu 24.04's g++ 13 — where the whole file fails. Found the first time
//   this was compiled on x86 (2026-08-20), the same shape as <cmath> in vibe_bands.h that morning.
#include <cstdint>
#include <cmath>     // ★ std::lround (rx888AgcTarget, ppm) by name, for the same reason

namespace vsconfig {
namespace {

// ── A small, dependency-free JSON reader for a FLAT object ────────────────────
// ★ Deliberately not a general parser. The config schema is one flat object of strings, numbers,
//   booleans and one array of strings, and keeping the reader to exactly that is what makes it
//   small enough to be obviously correct. If the schema ever needs nesting, take a real parser —
//   do not grow this one.

/** ★★ WHICH KEYS A READER ASKED FOR — set around one parse so the keys it never asked about can be KEPT (see
 *  RadioConfig::unknownKeys). Every getter goes through findKey, so this sees exactly what this version reads,
 *  with no second list to fall out of step with it. thread_local: config is read from more than one thread. */
thread_local std::set<std::string>* t_keysAsked = nullptr;

/** Find `"key"` at the top level and return the index just past its colon, or npos. */
size_t findKey(const std::string& s, const std::string& key) {
    if (t_keysAsked) t_keysAsked->insert(key);
    const std::string pat = "\"" + key + "\"";
    size_t i = 0;
    while ((i = s.find(pat, i)) != std::string::npos) {
        size_t j = i + pat.size();
        while (j < s.size() && isspace((unsigned char)s[j])) j++;
        if (j < s.size() && s[j] == ':') return j + 1;
        i = j;
    }
    return std::string::npos;
}

/** ★ The Broadcast FM defaults through findKey, so the keys count as ASKED (see t_keysAsked) and are never kept
 *  twice as "unknown"; the values themselves are read by vibefm::fromJson, the one reader. */
void fmFromJson(const std::string& s, vibefm::Defaults& d) {
    for (const char* k : { "fmDeemph", "fmStereo", "fmNr", "fmIms", "fmCeq", "fmAutoBw", "fmNb", "fmRemember",
                           "fmGNr", "fmGNrStrength", "fmGNrAuto" })   // ★★★ 12-12 the handheld's NR (Defaults::gNr)
        (void)findKey(s, k);
    vibefm::fromJson(s, d);
}

std::string unescape(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] != '\\' || i + 1 >= in.size()) { out += in[i]; continue; }
        switch (in[++i]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case '"': out += '"';  break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            default: out += in[i];
        }
    }
    return out;
}

bool getStr(const std::string& s, const std::string& key, std::string& out) {
    size_t p = findKey(s, key);
    if (p == std::string::npos) return false;
    while (p < s.size() && isspace((unsigned char)s[p])) p++;
    if (p >= s.size() || s[p] != '"') return false;
    std::string raw;
    for (size_t i = p + 1; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) { raw += s[i]; raw += s[i+1]; i++; continue; }
        if (s[i] == '"') { out = unescape(raw); return true; }
        raw += s[i];
    }
    return false;
}

bool getNum(const std::string& s, const std::string& key, double& out) {
    size_t p = findKey(s, key);
    if (p == std::string::npos) return false;
    while (p < s.size() && isspace((unsigned char)s[p])) p++;
    char* end = nullptr;
    const double v = strtod(s.c_str() + p, &end);
    if (end == s.c_str() + p) return false;
    out = v;
    return true;
}

bool getBool(const std::string& s, const std::string& key, bool& out) {
    size_t p = findKey(s, key);
    if (p == std::string::npos) return false;
    while (p < s.size() && isspace((unsigned char)s[p])) p++;
    if (s.compare(p, 4, "true") == 0)  { out = true;  return true; }
    if (s.compare(p, 5, "false") == 0) { out = false; return true; }
    return false;
}

/** ★★★ SPLIT A JSON ARRAY OF OBJECTS. The rest of this file is a FLAT key scanner — it searches
 *  the whole document for `"key"` and reads what follows — which is why it never needed nesting.
 *  A `radios` array does, and getting this wrong is not a parse error, it is one radio reading
 *  another radio's settings.
 *
 *  ★★ IT TRACKS STRINGS AND ESCAPES, not just braces. A label of `Loft { HF }` or a Windows-style
 *     path in any future field would otherwise unbalance the count and silently split one radio's
 *     object in half — and the flat getters would then happily answer from the wrong fragment
 *     rather than fail. Depth counting alone looks correct and is not.
 *
 *  Returns false only when the key is absent or the array is malformed; an EMPTY array is a
 *  perfectly good answer and means "this machine serves no radios". */
/** ★★ beta91 THE KEY AT THIS OBJECT's OWN LEVEL — never one inside a nested object. GET /vibeserver/config folds read-only
 *  status in (spotReportStatus since 11-21 carries its OWN "radios" list, ahead of the real one), and a caller that sends
 *  the GET body back — test-bg-decode does, as any script might — had its radios replaced by the status rows (no serial)
 *  and saved with NO RADIOS. Strings are skipped; depth counts { and [. npos when absent at depth 1. */
size_t findTopKey(const std::string& s, const std::string& key) {
    if (t_keysAsked) t_keysAsked->insert(key);
    const std::string pat = "\"" + key + "\"";
    int depth = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (c == '"') {
            if (depth == 1 && s.compare(i, pat.size(), pat) == 0) {
                size_t j = i + pat.size();
                while (j < s.size() && isspace((unsigned char)s[j])) j++;
                if (j < s.size() && s[j] == ':') return j + 1;
            }
            for (i++; i < s.size() && s[i] != '"'; i++) if (s[i] == '\\') i++;   // skip the string
            continue;
        }
        if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') depth--;
    }
    return std::string::npos;
}

bool getObjectArray(const std::string& s, const std::string& key,
                    std::vector<std::string>& out) {
    size_t p = findTopKey(s, key);
    if (p == std::string::npos && s.find('{') == std::string::npos) p = findKey(s, key);   // not an object: as before
    if (p == std::string::npos) return false;
    while (p < s.size() && isspace((unsigned char)s[p])) p++;
    if (p >= s.size() || s[p] != '[') return false;

    out.clear();
    int depth = 0;
    bool inStr = false, esc = false;
    size_t start = 0;
    for (size_t i = p + 1; i < s.size(); i++) {
        const char c = s[i];
        if (inStr) {
            if (esc)            esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"')  inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') { if (depth++ == 0) start = i; continue; }
        if (c == '}') {
            if (--depth < 0) return false;              // a closing brace with nothing open
            if (depth == 0) out.push_back(s.substr(start, i - start + 1));
            continue;
        }
        if (c == ']' && depth == 0) return true;        // the array ended cleanly
    }
    return false;                                        // ran off the end: unterminated
}

/** The end of the JSON value starting at s[i] (string, object, array or scalar), or npos if it is malformed. */
size_t skipValue(const std::string& s, size_t i) {
    if (i >= s.size()) return std::string::npos;
    if (s[i] == '"') {
        for (++i; i < s.size(); ++i) {
            if (s[i] == '\\') { ++i; continue; }
            if (s[i] == '"') return i + 1;
        }
        return std::string::npos;
    }
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0; bool inStr = false, esc = false;
        for (; i < s.size(); ++i) {
            const char c = s[i];
            if (inStr) { if (esc) esc = false; else if (c == '\\') esc = true; else if (c == '"') inStr = false; continue; }
            if (c == '"') { inStr = true; continue; }
            if (c == '{' || c == '[') depth++;
            else if ((c == '}' || c == ']') && --depth == 0) return i + 1;
        }
        return std::string::npos;
    }
    const size_t a = i;
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !isspace((unsigned char)s[i])) ++i;
    return i == a ? std::string::npos : i;
}

/** ★★ THE MEMBERS OF ONE OBJECT — its own keys only, never a nested object's — as raw text (the key between its
 *  quotes, the value exactly as written). False, and nothing to keep, if the object is not well formed. */
bool objectMembers(const std::string& s, std::vector<std::pair<std::string, std::string>>& out) {
    out.clear();
    auto ws = [&](size_t& i) { while (i < s.size() && isspace((unsigned char)s[i])) ++i; };
    size_t i = 0; ws(i);
    if (i >= s.size() || s[i] != '{') return false;
    ++i;
    for (;;) {
        ws(i);
        if (i >= s.size()) return false;
        if (s[i] == '}') return true;
        if (s[i] != '"') return false;
        const size_t ke = skipValue(s, i);
        if (ke == std::string::npos) return false;
        std::string key = s.substr(i + 1, ke - i - 2);
        i = ke; ws(i);
        if (i >= s.size() || s[i] != ':') return false;
        ++i; ws(i);
        const size_t ve = skipValue(s, i);
        if (ve == std::string::npos) return false;
        out.emplace_back(std::move(key), s.substr(i, ve - i));
        i = ve; ws(i);
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        if (i < s.size() && s[i] == '}') return true;
        return false;
    }
}

/** ★★★ KEEP WHAT WE DO NOT KNOW. The members of `obj` that this version neither asked for (`asked`) nor writes
 *  itself (`written`), merged into `keep`: a key already kept is updated in place, one not mentioned stays — a
 *  PATCH must not have an opinion about fields it does not mention, the same rule as everything else here. */
void keepUnknown(const std::string& obj, const std::set<std::string>& asked, const std::set<std::string>& written,
                 std::vector<std::pair<std::string, std::string>>& keep) {
    std::vector<std::pair<std::string, std::string>> m;
    if (!objectMembers(obj, m)) return;
    for (auto& kv : m) {
        if (asked.count(kv.first) || written.count(kv.first)) continue;
        bool found = false;
        for (auto& k : keep) if (k.first == kv.first) { k.second = kv.second; found = true; break; }
        if (!found) keep.push_back(std::move(kv));
    }
}

std::string esc(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out;
}

std::string num(double v) {
    char b[64];
    // Integers print as integers — a config a human may open should not be full of ".000000".
    if (v == (long long)v && v < 1e15 && v > -1e15) snprintf(b, sizeof b, "%lld", (long long)v);
    else snprintf(b, sizeof b, "%.6f", v);
    return b;
}

} // namespace

bool dabBlocked(const std::string& blockedModes) {
    std::string tok;
    for (size_t i = 0; i <= blockedModes.size(); ++i) {
        const char ch = i < blockedModes.size() ? blockedModes[i] : ',';
        if (ch == ',' || ch == ';' || ch == ' ' || ch == '\t') {
            if (tok == "dab") return true;
            tok.clear();
        } else tok += char(std::tolower((unsigned char)ch));
    }
    return false;
}

bool dropBlockedDabLanding(const std::string& blockedModes, int& ch, int& sid, std::string& service) {
    if (ch < 0 && sid == 0 && service.empty()) return false;
    if (!dabBlocked(blockedModes)) return false;
    ch = -1; sid = 0; service.clear();
    return true;
}

std::string mdnsLabel(const std::string& friendly) {
    std::string out;
    bool lastDash = false;
    for (unsigned char c : friendly) {
        if (isalnum(c)) { out += (char)tolower(c); lastDash = false; }
        else if (!out.empty() && !lastDash) { out += '-'; lastDash = true; }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.empty()) out = "vibeserver";
    if (out.size() > 63) out.resize(63);          // one DNS label
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

#ifdef _WIN32
/* ★★ Windows: %ProgramData%\VibeServer (docs/WINDOWS-PORT-PLAN.md §4.2) — machine-wide, so the optional
 *    service of a later milestone and a user's own start read the SAME file. Forward slashes on purpose:
 *    Windows accepts them everywhere, and the core finds folders with rfind('/'). Created on first use;
 *    a fresh folder there belongs to the user who made it. */
const std::string& defaultDir() {
    static const std::string d = [] {
        std::string base;
        if (const char* p = std::getenv("ProgramData"); p && *p) base = p; else base = "C:/ProgramData";
        for (char& c : base) if (c == '\\') c = '/';
        const std::string dir = base + "/VibeServer";
        _mkdir(dir.c_str());
        return dir;
    }();
    return d;
}
const char* defaultPath() {
    static const std::string p = defaultDir() + "/config.json";
    return p.c_str();
}
#else
const char* defaultPath() { return "/etc/vibeserver/config.json"; }
#endif

std::string toJson(const Config& c) {
    std::string j = "{\n";
    auto S = [&](const char* k, const std::string& v, bool last = false) {
        j += "  \"" + std::string(k) + "\": \"" + esc(v) + "\"" + (last ? "\n" : ",\n"); };
    auto N = [&](const char* k, double v) {
        j += "  \"" + std::string(k) + "\": " + num(v) + ",\n"; };
    auto B = [&](const char* k, bool v) {
        j += "  \"" + std::string(k) + "\": " + (v ? "true" : "false") + ",\n"; };

    B("configured", c.configured);
    S("mode", c.mode == Mode::LockedRange ? "locked" : "single");
    S("sharing", c.sharing == Sharing::Public ? "public" : "local");
    S("name", c.name); S("place", c.place); S("country", c.country);
    S("locator", c.locator); S("lat", c.lat); S("lon", c.lon);
    B("mdnsAdvertise", c.mdnsAdvertise);
    S("mdnsName", c.mdnsName);
    S("pin", c.pin); S("adminPass", c.adminPass);
    N("sessionLimitMin", c.sessionLimitMin);
    N("adminIdleMin", c.adminIdleMin);
    N("updateSrvHour", c.updateSrvHour);
    N("updateSrvDay",  c.updateSrvDay);
    N("updateAllHour", c.updateAllHour);
    N("updateAllDay",  c.updateAllDay);
    N("freq", c.freq); N("rate", c.rate); N("lockFreq", c.lockFreq); N("lockRate", c.lockRate);
    N("dabChannel", c.dabChannel);
    N("dabSid", c.dabSid);   // ★ the station on that multiplex — always beside dabChannel
    N("gain", c.gain);
    N("lnaState", c.lnaState);
    N("ifGr", c.ifGr);
    N("ifAgc", c.ifAgc);
    S("demodMode", c.demodMode);
    N("landingFreq", c.landingFreq);
    // ★ The DAB landing station — see Config::landingDabChannel.
    N("landingDabChannel", c.landingDabChannel); N("landingDabSid", c.landingDabSid);
    S("landingDabService", c.landingDabService);
    {   // ★★★ b96-bgsplit written as ONE migrated set (vibekeep::migrate): a struct built in code with only the old keep words
        //     (beta95's pair, b96-keeprun's mapKeep) gets its background derived, and the mirrors always agree with bgMode
        vibekeep::Stored ks{ c.landingAdsb, c.adsbKeepRunning, c.landingMap, c.landingModes, c.mapKeep, c.bgMode,
                             !(c.bgMode.empty() && (c.mapKeep || c.adsbKeepRunning)) };
        vibekeep::migrate(ks);
        B("landingAdsb", ks.landingAdsb); B("adsbKeepRunning", ks.adsbKeepRunning);
        S("landingMap", ks.landingMap); S("landingModes", ks.landingModes); B("mapKeep", ks.mapKeep);
        S("bgMode", ks.bgMode);
    }
    S("singleMode", c.singleMode);   // ★★★ beta96 — see Config::singleMode
    j += "  " + vibefm::toJson(c.fm) + ",\n";   // ★ Broadcast FM defaults — see Config::fm
    N("users", c.users); N("maxBw", c.maxBw); N("maxFps", c.maxFps); N("fftRate", c.fftRate);
    N("uncompressed", c.uncompressed);
    B("releaseWhenIdle", c.releaseWhenIdle);
    N("idleGrace", c.idleGrace);
    B("alwaysOn", c.alwaysOn);   // ★★★ b101
    B("rfNotch", c.rfNotch); B("dabNotch", c.dabNotch); B("zoomSpectrum", c.zoomSpectrum); B("sharedExtras", c.sharedExtras);
    B("autoNotch", c.autoNotch); B("userNotch", c.userNotch);
    /* ★ The RSP sweep (GitHub #29). antennaPort is a NAME, not an index — see the note in the
     *  header for why it is not called `antenna`. */
    S("antennaPort", c.antennaPort); B("antennaPortLocked", c.antennaPortLocked);
    S("antennaMap", c.antennaMap);
    B("rspHdr", c.rspHdr); B("rspAmNotch", c.rspAmNotch); B("rspExtRef", c.rspExtRef);
    S("usrpClock", c.usrpClock); S("usrpTime", c.usrpTime);   // ★ V12 USRP owner options
    B("usrpDcOffset", c.usrpDcOffset); B("usrpIqBalance", c.usrpIqBalance); N("usrpRxBw", c.usrpRxBw);
    B("dcRepair", c.dcRepair);   // ★ b101 Hide DC spike
    B("rx888Randomiser", c.rx888Randomiser); B("rx888Dither", c.rx888Dither); N("rx888Ppm", c.rx888Ppm);   // ★ V12 RX888
    N("rx888AgcTarget", c.rx888AgcTarget);   // ★ b101 VibeAGC's RMS target
    B("autoStepDown", c.autoStepDown);   // ★ b101 RX888 / USRP: drop to a lower rate automatically (owner)
    S("icomPort", c.icomPort); N("icomBaud", c.icomBaud); N("icomCiv", c.icomCiv); S("icomAudio", c.icomAudio);
    N("icomScopeSpeed", c.icomScopeSpeed); B("icomTuneLock", c.icomTuneLock); B("icomRfOpen", c.icomRfOpen); B("icomTtyOk", c.icomTtyOk); B("icomPowerOn", c.icomPowerOn); N("icomOffDelayMin", c.icomOffDelayMin); B("icomAutoOff", c.icomAutoOff);
    B("dabAgcOverride", c.dabAgcOverride); N("dabAgcTarget", c.dabAgcTarget); B("rfAgc", c.rfAgc); B("rspDabDecim", c.rspDabDecim); N("rfAgcStart", c.rfAgcStart); N("rspVibeAgc", c.rspVibeAgc); N("agcSet", c.agcSet); B("agcSetLock", c.agcSetLock);
    S("cpuGovernor", c.cpuGovernor);
    S("trustedProxies", c.trustedProxies);
    B("oneRadioPerIp", c.oneRadioPerIp);
    N("maxRadiosPerIp", c.maxRadiosPerIp);
    N("decoderMax", c.decoderMax);
    N("rttySkimWorkers", c.rttySkimWorkers);
    N("port", c.port);
    j += "  \"web\": " + std::string(c.web ? "true" : "false") + "\n}\n";
    return j;
}

bool fromJson(const std::string& s, Config& c, std::string& err, bool validate) {
    if (s.find('{') == std::string::npos) { err = "not a JSON object"; return false; }
    double d;
    std::string t;
    // ★★ COUNT WHAT WE ACTUALLY RECOGNISED. A file containing a stray "{" parses as an EMPTY
    //    config: every getter quietly fails, validation passes, and the server starts on defaults
    //    having silently discarded every setting the owner wrote. That is the worst failure this
    //    file can have — not a refusal, which is visible, but a silent reversion nobody notices
    //    until they wonder why the receiver is on 9.41 MHz. So: if a non-empty file yielded
    //    nothing we understood, say so.
    size_t seen = 0;
    auto S2 = [&](const char* k, std::string& dst){ if (getStr(s, k, dst)) seen++; };
    auto B2 = [&](const char* k, bool& dst){ if (getBool(s, k, dst)) seen++; };
    auto N2 = [&](const char* k, double& dst){ if (getNum(s, k, dst)) { seen++; } };
    (void)S2; (void)B2; (void)N2;
    if (getBool(s, "configured", c.configured)) seen++;
    if (getStr(s, "mode", t)) c.mode = (t == "locked") ? Mode::LockedRange : Mode::SingleUser;
    // ★ Anything that is not exactly "public" reads as Local, including a missing field — so an
    //   existing config from before this setting behaves exactly as it did.
    if (getStr(s, "sharing", t)) c.sharing = (t == "public") ? Sharing::Public : Sharing::Local;
    getStr(s, "name", c.name);     getStr(s, "place", c.place);
    getStr(s, "country", c.country); getStr(s, "locator", c.locator);
    getStr(s, "lat", c.lat);       getStr(s, "lon", c.lon);
    getBool(s, "mdnsAdvertise", c.mdnsAdvertise);
    getStr(s, "mdnsName", c.mdnsName);
    getStr(s, "pin", c.pin);       getStr(s, "adminPass", c.adminPass);
    if (getNum(s, "sessionLimitMin", d)) c.sessionLimitMin = (int)d;
    if (getNum(s, "adminIdleMin", d)) c.adminIdleMin = (int)d;
    if (getNum(s, "updateSrvHour", d)) c.updateSrvHour = (int)d;
    if (getNum(s, "updateSrvDay",  d)) c.updateSrvDay  = (int)d;
    if (getNum(s, "updateAllHour", d)) c.updateAllHour = (int)d;
    if (getNum(s, "updateAllDay",  d)) c.updateAllDay  = (int)d;
    // ★ Read the SHORT-LIVED earlier shape too (one schedule + an updateAll flag). It only ever
    //   reached one machine, but a config we wrote is a config we must keep reading — silently
    //   dropping a setting the owner made is the worst kind of upgrade.
    {
        double h = -1, dd = -1; bool all = false;
        if (getNum(s, "updateHour", h)) {
            getNum(s, "updateDay", dd);
            getBool(s, "updateAll", all);
            if (all) { c.updateAllHour = (int)h; c.updateAllDay = (int)dd; }
            else     { c.updateSrvHour = (int)h; c.updateSrvDay = (int)dd; }
        }
    }
    if (getNum(s, "freq", d))        c.freq = d;
    if (getNum(s, "rate", d))        c.rate = d;
    if (getNum(s, "lockFreq", d))    c.lockFreq = d;
    if (getNum(s, "lockRate", d))    c.lockRate = d;
    if (getNum(s, "gain", d))        c.gain = (int)d;
    if (getNum(s, "lnaState", d))    c.lnaState = (int)d;
    if (getNum(s, "ifGr", d))        c.ifGr = (int)d;
    if (getNum(s, "ifAgc", d))       c.ifAgc = (int)d;
    getStr(s, "demodMode", c.demodMode);
    { double dch; if (getNum(s, "dabChannel", dch)) c.dabChannel = (int)dch; }
    { double dsid; if (getNum(s, "dabSid", dsid)) c.dabSid = (int)dsid; }
    if (getNum(s, "landingFreq", d)) c.landingFreq = d;
    { double v; if (getNum(s, "landingDabChannel", v)) c.landingDabChannel = (int)v;
                if (getNum(s, "landingDabSid", v))     c.landingDabSid = (int)v; }
    getStr(s, "landingDabService", c.landingDabService);
    {   // ★★★ beta96 the landing map — beta95's two migrate in (an older writer's words count for the ADS-B case only)
        const bool sawOld = getBool(s, "landingAdsb", c.landingAdsb) | getBool(s, "adsbKeepRunning", c.adsbKeepRunning);
        const bool sawNew = getStr(s, "landingMap", c.landingMap) | getStr(s, "landingModes", c.landingModes) | getBool(s, "mapKeep", c.mapKeep);
        const bool sawBg = getStr(s, "bgMode", c.bgMode);   // ★★★ b96-bgsplit
        vibekeep::Stored ks{ c.landingAdsb, c.adsbKeepRunning, c.landingMap, c.landingModes, c.mapKeep, c.bgMode, !(c.bgMode.empty() && c.mapKeep) };   // ★ seeded: bgMode stands unless this read carries the keep words (a keep with no bgMode was never derived)
        vibekeep::applyRead(ks, sawOld, sawNew, sawBg);
        c.landingAdsb = ks.landingAdsb; c.adsbKeepRunning = ks.adsbKeepRunning;
        c.landingMap = ks.landingMap; c.landingModes = ks.landingModes; c.mapKeep = ks.mapKeep; c.bgMode = ks.bgMode;
    }
    if (getStr(s, "singleMode", c.singleMode) && !vibekeep::singleOk(c.singleMode)) c.singleMode.clear();   // ★★★ beta96
    fmFromJson(s, c.fm);   // ★ Broadcast FM defaults — see Config::fm
    if (getNum(s, "users", d))       c.users = (int)d;
    if (getNum(s, "maxBw", d))       c.maxBw = d;
    { const bool hm = getNum(s, "maxFps", d);  if (hm) c.maxFps = d;
      const bool hr = getNum(s, "fftRate", d); if (hr) c.fftRate = d;
      legacyFps(hm, hr, c.maxFps, c.fftRate); }   // ★ the 10-fps default is for NEW servers only
    if (getNum(s, "uncompressed", d)) c.uncompressed = (int)d;
    getBool(s, "releaseWhenIdle", c.releaseWhenIdle);
    if (getNum(s, "idleGrace", d))   c.idleGrace = d;
    getBool(s, "alwaysOn", c.alwaysOn);   // ★★★ b101 absent = false
    getBool(s, "rfNotch", c.rfNotch);
    getBool(s, "dabNotch", c.dabNotch);
    getBool(s, "autoNotch", c.autoNotch);
    getBool(s, "userNotch", c.userNotch);
    getStr(s, "antennaPort", c.antennaPort);
    getStr(s, "antennaMap", c.antennaMap);
    getBool(s, "antennaPortLocked", c.antennaPortLocked);
    getBool(s, "rspHdr", c.rspHdr);
    getBool(s, "rspAmNotch", c.rspAmNotch);
    getBool(s, "rspExtRef", c.rspExtRef);
    getStr(s, "usrpClock", c.usrpClock); getStr(s, "usrpTime", c.usrpTime);   // ★ V12 USRP owner options
    getBool(s, "usrpDcOffset", c.usrpDcOffset); getBool(s, "usrpIqBalance", c.usrpIqBalance);
    getBool(s, "dcRepair", c.dcRepair);   // ★ b101 Hide DC spike
    { std::string gone; bool g2 = false; getStr(s, "agcStyle", gone); getBool(s, "agcBurstListen", g2); getBool(s, "dabTightIf", g2); }   // ★ b101 retired switches (the burst AGC; dabTightIf — the DAB AGC is now the RTL standard): read so they are dropped, never kept
    if (getNum(s, "usrpRxBw", d)) c.usrpRxBw = std::max(0, (int)d);
    getBool(s, "rx888Randomiser", c.rx888Randomiser); getBool(s, "rx888Dither", c.rx888Dither);   // ★ V12 RX888
    getBool(s, "autoStepDown", c.autoStepDown);   // ★ b101 RX888 / USRP
    if (getNum(s, "rx888Ppm", d)) c.rx888Ppm = std::max(-200.0, std::min(200.0, d));
    // ★ b101 VibeAGC's RMS target, whole dB within vibe_rx888_caps.h Agc::kTargetMin … kTargetMax (−25 … −14)
    if (getNum(s, "rx888AgcTarget", d)) c.rx888AgcTarget = std::max(-25, std::min(-14, (int)std::lround(d)));
    getStr(s, "icomPort", c.icomPort); getStr(s, "icomAudio", c.icomAudio);
    if (getNum(s, "icomBaud", d)) c.icomBaud = (int)d;
    if (getNum(s, "icomCiv", d)) c.icomCiv = (int)d;
    if (getNum(s, "icomScopeSpeed", d)) c.icomScopeSpeed = (int)d;
    getBool(s, "icomTuneLock", c.icomTuneLock); getBool(s, "icomRfOpen", c.icomRfOpen); getBool(s, "icomTtyOk", c.icomTtyOk); getBool(s, "icomPowerOn", c.icomPowerOn); getBool(s, "icomAutoOff", c.icomAutoOff);
    if (getNum(s, "icomOffDelayMin", d)) c.icomOffDelayMin = vsconfig::icomOffDelayValid((int)d);
    getBool(s, "dabAgcOverride", c.dabAgcOverride);
    if (getNum(s, "dabAgcTarget", d)) c.dabAgcTarget = (int)d;
    getBool(s, "rfAgc", c.rfAgc);
    getBool(s, "rspDabDecim", c.rspDabDecim);
    if (getNum(s, "rfAgcStart", d)) c.rfAgcStart = (int)d;
    if (getNum(s, "rspVibeAgc", d)) c.rspVibeAgc = std::max(0, std::min(2, (int)d));
    if (getNum(s, "agcSet", d)) c.agcSet = (int)d;
    getBool(s, "agcSetLock", c.agcSetLock);
    getBool(s, "zoomSpectrum", c.zoomSpectrum);
    getBool(s, "sharedExtras", c.sharedExtras);   // ★ b101
    /* ★★ THE RATE SWITCH, ON THE LIVE-SETTING PATH TOO (2026-10-24). The radio object reads it (radioFromJson) but this
     *  flat reader — the one the shim's persist patches go through — never did, so {"dabRateBoost":…} from the shim (the
     *  admin's live toggle, the boosted-rate guard switching it off) was dropped and the switch came back at the next
     *  start. Found by scripts/test-rate-guard.mjs. Absent = unchanged (getBool writes only when the key is present). */
    getBool(s, "dabRateBoost", c.dabRateBoost);
    /* ★ V12 the two 2.56 MS/s switches on the same live path ({"adsb256":…} / {"ism256":…} from a socket, or the rate
     *  guard switching ISM's off after a stall) — absent = unchanged, as above. */
    getBool(s, "adsb256", c.adsb256);
    getBool(s, "ism256", c.ism256);
    /* ★★ V12 AUTO-PPM's switch on the same live path (the owner's Turn off / on from a socket or the admin endpoint persists
     *  {"autoPpm":…}), and the manual ppm with it — {"ppm":…} from the radio menu was dropped here exactly as the rate
     *  switch was, so a manual ppm set live came back at the next start, and auto-PPM's saved value (learned ON TOP of
     *  the manual figure) would then be thrown away as learned on another one. */
    getBool(s, "autoPpm", c.autoPpm);
    if (getNum(s, "ppm", d)) c.ppm = (int)std::lround(d);
    getStr(s, "cpuGovernor", c.cpuGovernor);
    getStr(s, "trustedProxies", c.trustedProxies);
    // ★ Absent = true (the rule enforced). getBool only writes when the key is present, so an older
    //   config file keeps the safe behaviour rather than silently opening the server up.
    getBool(s, "oneRadioPerIp", c.oneRadioPerIp);
    // ★★★ THE OLD SWITCH CARRIES FORWARD, IT IS NOT REPLACED. Read the bool first so a config that
    //     predates the cap means exactly what it always did (true = 1, false = no limit), then let
    //     an explicit `maxRadiosPerIp` win. The bool is re-derived last so the two can never
    //     disagree in memory or in the next save.
    c.maxRadiosPerIp = c.oneRadioPerIp ? 1 : 0;
    if (getNum(s, "maxRadiosPerIp", d)) c.maxRadiosPerIp = (int)(d < 0 ? 0 : d);
    c.oneRadioPerIp = (c.maxRadiosPerIp != 0);
    if (getNum(s, "decoderMax", d)) c.decoderMax = (int)(d < 0 ? 0 : d);
    if (getNum(s, "rttySkimWorkers", d)) c.rttySkimWorkers = (int)(d < 0 ? 0 : d > 8 ? 8 : d);
    if (getNum(s, "uncompressed", d)) c.uncompressed = (int)d;
    if (getNum(s, "port", d))        c.port = (int)d;
    getBool(s, "web", c.web);

    // ★★ VALIDATE WHAT THE SERVER CANNOT SURVIVE, and only that. A config that would refuse to
    //    start is worse than one with an odd value in it, so the rule is: clamp the recoverable,
    //    reject only the contradictory.
    if (c.users < 1) c.users = 1;
    // ★ Blocking DAB removes the DAB landing — before the early return, so a live patch obeys it too.
    dropBlockedDabLanding(c.blockedModes, c.landingDabChannel, c.landingDabSid, c.landingDabService);
    if (!validate) return true;      // a live patch — see the note in the header
    // ★★★ MULTI-USER NO LONGER MEANS LOCKED. This rejected the FM-DX arrangement outright — an
    //     UNLOCKED radio with room for several listeners, all sharing one dial — which is now a
    //     first-class way to run a receiver rather than a contradiction (Stuart, 2026-08-20).
    //     The rule was correct when the only way to serve several people was to pin the window
    //     and give each of them their own VFO; it stopped being correct the moment the shim
    //     learned to share the dial instead. See vsSharedDial().
    //  ★ Nothing replaces it: both combinations are now legal, and which one you get is exactly
    //    what the two settings say.
    if (c.configured && c.adminPass.empty()) {
        err = "a configured server must have an admin password";
        return false;
    }
    // Did anything at all land? Count the fields most likely to be present in a real config.
    if (!c.name.empty() || !c.adminPass.empty() || c.lockFreq > 0 || c.users > 1
        || !c.pin.empty() || c.port != 0) seen++;
    if (seen == 0 && s.find_first_not_of(" \t\r\n{}") != std::string::npos) {
        err = "no settings recognised — is the JSON valid?";
        return false;
    }
    return true;
}

bool load(const std::string& path, Config& cfg, std::string& err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;                       // absent is not an error: it means "not set up"
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    Config parsed = cfg;                        // start from defaults, apply the file over them
    if (!fromJson(s, parsed, err)) return false;
    cfg = parsed;                               // ★ all-or-nothing: never half-apply a bad file
    return true;
}

bool save(const std::string& path, const Config& cfg, std::string& err) {
    // ★★★ ATOMIC OR NOT AT ALL. This file is read at every boot, so a torn write is a receiver
    //     that will not start — and it would be written by a browser click, i.e. by someone who
    //     is not at the machine and cannot fix it. Temp file in the SAME directory (rename is
    //     only atomic within a filesystem), fsync, then rename.
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { err = "cannot write " + tmp + ": " + strerror(errno); return false; }
    const std::string j = toJson(cfg);
    if (fwrite(j.data(), 1, j.size(), f) != j.size()) {
        err = "short write to " + tmp; fclose(f); unlink(tmp.c_str()); return false;
    }
    fflush(f);
    if (fsync(fileno(f)) != 0) { err = "fsync failed"; fclose(f); unlink(tmp.c_str()); return false; }
    // ★★★ 0600 BEFORE THE RENAME, NOT AFTER. This file contains the ADMIN PASSWORD and the PIN in
    //     clear, and on a public receiver it is the one file that must not be world-readable.
    //     Setting the mode after the rename would leave a window where it is not.
    fchmod(fileno(f), 0600);
    fclose(f);
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        err = std::string("rename failed: ") + strerror(errno);
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

// ── Several radios on one machine ────────────────────────────────────────────────────────────

namespace {

/** One radio's object. Shares the flat getters with everything else — each entry IS flat. */
void radioFromJson(const std::string& j, RadioConfig& r) {
    double n = 0; bool b = false; std::string t;
    auto S = [&](const char* k, std::string& dst) { if (getStr(j, k, t)) dst = t; };
    auto N = [&](const char* k, double& dst)      { if (getNum(j, k, n)) dst = n; };
    auto I = [&](const char* k, int& dst)         { if (getNum(j, k, n)) dst = (int)n; };
    auto B = [&](const char* k, bool& dst)        { if (getBool(j, k, b)) dst = b; };

    S("serial", r.serial); S("driver", r.driver); S("usbPath", r.usbPath); S("label", r.label);
    /* ★★★ A SERIAL THE CONFIG CANNOT HOLD IS MIGRATED ON READ (2026-11-03, the IC-7300 whose USB serial is
     *     "IC-7300 03001234"). validSerial refused it on sdr-change, but three other writers never asked: the TUI's
     *     setup and its 'd' adopt (straight from detectRadios), a settings POST (merged by serial below) and a hand
     *     edit. Such an entry could never start — vibeserver-radios refuses the unit name — and would never again
     *     match the radio, which detectRadios now reports in the config form. So it is read in that form
     *     (vibe::configSerial: '_' for each byte outside the alphabet, the number kept) and the next save writes it
     *     so. A serial that already fits is untouched. Both readers (a file load and a POST) pass through here, and
     *     the merge by serial folds a raw and a cleaned copy of the same radio into one. */
    if (!r.serial.empty() && !validSerial(r.serial)) {
        const std::string c = vibe::configSerial(r.serial);
        if (validSerial(c)) r.serial = c;
    }
    // ★ This radio's own PIN — see RadioConfig::pin. Read AND written (below): a field in only one
    //   of the two is the fault this file already records, and it is silent both ways.
    S("pin", r.pin);
    // ★ The SOCKET and the rule that picks it — distinct from `antenna`, the description below.
    S("antennaPort", r.antennaPort); S("antennaMap", r.antennaMap);
    B("antennaPortLocked", r.antennaPortLocked);
    /* ★★★ AND THE REST OF THE dx FRONT END, AT THE RADIO LEVEL TOO. These reached the top-level
     *  Config and the two merge helpers but NOT this pair of radio serialisers, so on a machine
     *  with more than one radio they were never written into the radio's own entry and never read
     *  back — set, saved, and gone. Exactly the shape AGENTS.md names: one rule, two readers, and
     *  only one of them updated. `rfNotch` two fields down is the template they should have
     *  followed from the start. */
    B("rspHdr", r.rspHdr); B("rspAmNotch", r.rspAmNotch); B("rspExtRef", r.rspExtRef);
    // ★ V12 USRP owner options — read AND written (radioToJson below)
    S("usrpClock", r.usrpClock); S("usrpTime", r.usrpTime);
    B("usrpDcOffset", r.usrpDcOffset); B("usrpIqBalance", r.usrpIqBalance); I("usrpRxBw", r.usrpRxBw);
    B("dcRepair", r.dcRepair);   // ★ b101 Hide DC spike
    { std::string gone; bool g2 = false; S("agcStyle", gone); B("agcBurstListen", g2); B("dabTightIf", g2); }   // ★ b101 retired switches (the burst AGC; dabTightIf — the DAB AGC is now the RTL standard): read so they are dropped, never kept
    if (r.usrpRxBw < 0) r.usrpRxBw = 0;
    B("rx888Randomiser", r.rx888Randomiser); B("rx888Dither", r.rx888Dither); N("rx888Ppm", r.rx888Ppm);   // ★ V12 RX888
    r.rx888Ppm = std::max(-200.0, std::min(200.0, r.rx888Ppm));
    I("rx888AgcTarget", r.rx888AgcTarget); r.rx888AgcTarget = std::max(-25, std::min(-14, r.rx888AgcTarget));   // ★ b101
    B("autoStepDown", r.autoStepDown);   // ★ b101 RX888 / USRP
    S("icomPort", r.icomPort); I("icomBaud", r.icomBaud); I("icomCiv", r.icomCiv); S("icomAudio", r.icomAudio);   // ★ Icom, read AND written
    I("icomScopeSpeed", r.icomScopeSpeed); B("icomTuneLock", r.icomTuneLock); B("icomRfOpen", r.icomRfOpen); B("icomTtyOk", r.icomTtyOk); B("icomPowerOn", r.icomPowerOn);
    I("icomOffDelayMin", r.icomOffDelayMin); B("icomAutoOff", r.icomAutoOff); r.icomOffDelayMin = icomOffDelayValid(r.icomOffDelayMin);
    S("antenna", r.antenna); S("antennaIcon", r.antennaIcon);
    // ★ The aerial's ranges and filters (2026-10-06) — read here AND written in radioToJson. Clamped
    //   rather than refused: an over-long list keeps its first entries instead of vanishing.
    S("antennaRanges", r.antennaRanges); S("antennaFilters", r.antennaFilters);
    S("antennaSwitch", r.antennaSwitch);                         // ★ the external switch — written in radioToJson too
    if (r.antennaSwitch.size() > 4000) r.antennaSwitch.clear();  // a corrupt or hostile blob is dropped, never half-applied
    // ★ V12 the owner's per-port names — read AND written (radioToJson). Cleaned and bounded here, whatever the file says.
    S("antennaNames", r.antennaNames); r.antennaNames = vibe::portnames::normalise(r.antennaNames);
    // ★ b101 each port's coverage + preference + the auto toggle — read AND written; cleaned and bounded here too.
    S("antennaPorts", r.antennaPorts); r.antennaPorts = vibe::antports::normalise(r.antennaPorts);
    //   Cut at the last whole entry (`;`), so a clamp never leaves half a name or half a UTF-8 glyph.
    for (std::string* t : { &r.antennaRanges, &r.antennaFilters }) {
        if (t->size() <= 800) continue;
        const size_t cut = t->rfind(';', 800);
        t->resize(cut == std::string::npos ? 0 : cut);
    }
    B("enabled", r.enabled); B("configured", r.configured);
    I("order", r.order);   // ★ display only — see RadioConfig::order. Written below too.
    I("port", r.port);
    // ★ SAME VOCABULARY AS THE TOP-LEVEL FIELD — "locked"/"single", not a second spelling.
    //   Mode is about the radio's WINDOW (does the owner pin it); how many people may listen is
    //   `users`. Stuart's RSP is locked + users 30; the RTL and Airspy are single + users 1.
    if (getStr(j, "mode", t)) r.mode = (t == "locked") ? Mode::LockedRange : Mode::SingleUser;
    N("freq", r.freq); N("rate", r.rate); N("lockFreq", r.lockFreq); N("lockRate", r.lockRate);
    I("gain", r.gain); I("lnaState", r.lnaState); I("ifGr", r.ifGr); I("ifAgc", r.ifAgc);
    S("demodMode", r.demodMode); N("landingFreq", r.landingFreq);
    I("dabChannel", r.dabChannel);   // the mux this radio was left on
    I("dabSid", r.dabSid);           // ...and the station on it
    // ★ The DAB landing station — read AND written (radioToJson), the pair this file keeps losing.
    I("landingDabChannel", r.landingDabChannel); I("landingDabSid", r.landingDabSid);
    S("landingDabService", r.landingDabService);
    {   // ★★★ beta96 the landing map — read AND written; beta95's two migrate in (vibekeep::applyRead)
        bool sawOld = false, sawNew = false, sawBg = false;
        if (getStr(j, "bgMode", t)) { r.bgMode = t; sawBg = true; }   // ★★★ b96-bgsplit
        if (getBool(j, "landingAdsb", b)) { r.landingAdsb = b; sawOld = true; }
        if (getBool(j, "adsbKeepRunning", b)) { r.adsbKeepRunning = b; sawOld = true; }
        if (getStr(j, "landingMap", t)) { r.landingMap = t; sawNew = true; }
        if (getStr(j, "landingModes", t)) { r.landingModes = t; sawNew = true; }
        if (getBool(j, "mapKeep", b)) { r.mapKeep = b; sawNew = true; }
        vibekeep::Stored ks{ r.landingAdsb, r.adsbKeepRunning, r.landingMap, r.landingModes, r.mapKeep, r.bgMode, !(r.bgMode.empty() && r.mapKeep) };   // ★ seeded: bgMode stands unless this read carries the keep words (a keep with no bgMode was never derived)
        vibekeep::applyRead(ks, sawOld, sawNew, sawBg);
        r.landingAdsb = ks.landingAdsb; r.adsbKeepRunning = ks.adsbKeepRunning;
        r.landingMap = ks.landingMap; r.landingModes = ks.landingModes; r.mapKeep = ks.mapKeep; r.bgMode = ks.bgMode;
    }
    if (getStr(j, "singleMode", t)) r.singleMode = vibekeep::singleOk(t) ? t : std::string();   // ★★★ beta96 read AND written
    fmFromJson(j, r.fm);   // ★ Broadcast FM defaults — read AND written (radioToJson)
    S("allowRanges", r.allowRanges); S("blockRanges", r.blockRanges);
    S("gainLimits", r.gainLimits); S("ifBwLimits", r.ifBwLimits); I("restGain", r.restGain); I("agcLock", r.agcLock);
    // ★ The three that turn a ceiling into a setting — added to BOTH writers, see the note below.
    B("gainLock", r.gainLock); S("gainLocks", r.gainLocks);
    S("ifGrLimits", r.ifGrLimits); S("gainSplits", r.gainSplits); S("gainCurves", r.gainCurves);
    B("rateLock", r.rateLock); B("dabRateBoost", r.dabRateBoost); B("adsb256", r.adsb256); B("ism256", r.ism256);
    I("rawIq", r.rawIq); I("rawIqMax", r.rawIqMax); I("nbWide", r.nbWide); I("vfoB", r.vfoB);
    I("rawIqLanMaxHz", r.rawIqLanMaxHz);
    S("blockedModes", r.blockedModes);
    // ★ Absent keeps the safe defaults (AGC off, protection on) — B() only assigns when present.
    B("rtlAgc", r.rtlAgc); B("tunerBwAuto", r.tunerBwAuto);
    I("users", r.users); N("maxBw", r.maxBw);
    { double v = 0; const bool hm = getNum(j, "maxFps", v);  if (hm) r.maxFps = v;
      const bool hr = getNum(j, "fftRate", v); if (hr) r.fftRate = v;
      legacyFps(hm, hr, r.maxFps, r.fftRate); }   // ★ the 10-fps default is for NEW radios only
    B("fpsFollow", r.fpsFollow);   // ★★★ beta96 b96-setupux — absent = false (the radio's own rate, as before)
    I("uncompressed", r.uncompressed);
    B("releaseWhenIdle", r.releaseWhenIdle);
    N("idleGrace", r.idleGrace);
    B("alwaysOn", r.alwaysOn);   // ★★★ b101 absent = false
    B("rfNotch", r.rfNotch);
    B("dabNotch", r.dabNotch); B("zoomSpectrum", r.zoomSpectrum); B("sharedExtras", r.sharedExtras);
    B("autoNotch", r.autoNotch); B("userNotch", r.userNotch);
    B("dabAgcOverride", r.dabAgcOverride); I("dabAgcTarget", r.dabAgcTarget); B("rfAgc", r.rfAgc); B("rspDabDecim", r.rspDabDecim); I("rfAgcStart", r.rfAgcStart); I("rspVibeAgc", r.rspVibeAgc);
    I("agcSet", r.agcSet); B("agcSetLock", r.agcSetLock);
    B("biasT", r.biasT);
    I("ppm", r.ppm); I("ppb", r.ppb); I("directSampling", r.directSampling);
    B("autoPpm", r.autoPpm);   // ★ V12 auto-PPM — read AND written (radioToJson); absent = on
    B("autoDirectSampling", r.autoDirectSampling); N("directSamplingBelowHz", r.directSamplingBelowHz);
    N("converterOffsetHz", r.converterOffsetHz);
    N("converterInputLoHz", r.converterInputLoHz); N("converterInputHiHz", r.converterInputHiHz);
    B("spectrogram", r.spectrogram);
    I("sessionLimitMin", r.sessionLimitMin); B("sessionLimitSoft", r.sessionLimitSoft);
    B("askBeforeTuning", r.askBeforeTuning);   // ★ and written in radioToJson below — the setup page reads that one
    S("bgDecode", r.bgDecode);                 // ★ V12 background decoding — written in radioToJson below too
    if (r.bgDecode.size() > 8000) r.bgDecode.clear();   // a corrupt or hostile blob is dropped, never half-applied
    S("dxScan", r.dxScan);                     // ★★★ V12 the idle DX scanner — written in radioToJson below too
    if (r.dxScan.size() > 1000) r.dxScan.clear();
    S("adsbFeed", r.adsbFeed);                 // ★★ V12 beta96 sharing ADS-B with flight trackers — written in radioToJson too
    if (r.adsbFeed.size() > 4000) r.adsbFeed.clear();
    S("beastIn", r.beastIn);                   // ★★ V12 beta96 a Beast feed radio's source — written in radioToJson too
    if (r.beastIn.size() > 300) r.beastIn.clear();
    S("tefPort", r.tefPort); S("tefAudio", r.tefAudio); I("tefDeemph", r.tefDeemph); I("tefAgc", r.tefAgc);   // ★★ driver "tef" (tef_source.h)
    S("tefInput", r.tefInput); S("tefMixer", r.tefMixer);
    if (r.tefInput.size() > 64) r.tefInput.clear();
    if (r.tefMixer.size() > 600) r.tefMixer.clear();
    S("tefLevelMode", r.tefLevelMode); S("tefLevelCal", r.tefLevelCal); B("tefClipGuard", r.tefClipGuard);   // ★★ 12-10
    if (r.tefLevelMode != "auto" && r.tefLevelMode != "manual") r.tefLevelMode.clear();
    if (r.tefLevelCal.size() > 400) r.tefLevelCal.clear();
    S("tefLevelRanges", r.tefLevelRanges);   // ★★ 12-10 the auto setup's own ranges
    if (r.tefLevelRanges.size() > 32 || r.tefLevelRanges.find_first_not_of("abcdefghijklmnopqrstuvwxyz,") != std::string::npos) r.tefLevelRanges.clear();
    if (r.tefPort.size() > 200) r.tefPort.clear();
    if (r.tefAudio.size() > 200) r.tefAudio.clear();
    I("idleKickMin", r.idleKickMin);
    I("dabScanLabels", r.dabScanLabels);
    I("dabOwnStation", r.dabOwnStation);   // ★★ V12 own station per listener (docs/v12/DAB-OWN-STATION.md)
    dropBlockedDabLanding(r.blockedModes, r.landingDabChannel, r.landingDabSid, r.landingDabService);
}

std::string radioToJson(const RadioConfig& r) {
    std::string o = "{";
    auto S = [&](const char* k, const std::string& v) { o += "\"" + std::string(k) + "\":\"" + esc(v) + "\","; };
    auto N = [&](const char* k, double v) { o += "\"" + std::string(k) + "\":" + num(v) + ","; };
    auto B = [&](const char* k, bool v)   { o += "\"" + std::string(k) + "\":" + (v ? "true" : "false") + ","; };
    S("serial", r.serial); S("driver", r.driver); S("usbPath", r.usbPath); S("label", r.label);
    S("pin", r.pin);          // ★ see the reader above
    S("antennaPort", r.antennaPort); S("antennaMap", r.antennaMap);
    B("antennaPortLocked", r.antennaPortLocked);
    /* ★★★ AND THE REST OF THE dx FRONT END, AT THE RADIO LEVEL TOO. These reached the top-level
     *  Config and the two merge helpers but NOT this pair of radio serialisers, so on a machine
     *  with more than one radio they were never written into the radio's own entry and never read
     *  back — set, saved, and gone. Exactly the shape AGENTS.md names: one rule, two readers, and
     *  only one of them updated. `rfNotch` two fields down is the template they should have
     *  followed from the start. */
    B("rspHdr", r.rspHdr); B("rspAmNotch", r.rspAmNotch); B("rspExtRef", r.rspExtRef);
    S("usrpClock", r.usrpClock); S("usrpTime", r.usrpTime);   // ★ V12 USRP owner options — see the reader
    B("usrpDcOffset", r.usrpDcOffset); B("usrpIqBalance", r.usrpIqBalance); N("usrpRxBw", r.usrpRxBw);
    B("dcRepair", r.dcRepair);   // ★ b101 Hide DC spike
    B("rx888Randomiser", r.rx888Randomiser); B("rx888Dither", r.rx888Dither); N("rx888Ppm", r.rx888Ppm);   // ★ V12 RX888
    N("rx888AgcTarget", r.rx888AgcTarget);   // ★ b101
    B("autoStepDown", r.autoStepDown);   // ★ b101 RX888 / USRP
    S("icomPort", r.icomPort); N("icomBaud", r.icomBaud); N("icomCiv", r.icomCiv); S("icomAudio", r.icomAudio);   // ★ Icom, read AND written
    N("icomScopeSpeed", r.icomScopeSpeed); B("icomTuneLock", r.icomTuneLock); B("icomRfOpen", r.icomRfOpen); B("icomTtyOk", r.icomTtyOk); B("icomPowerOn", r.icomPowerOn); N("icomOffDelayMin", r.icomOffDelayMin); B("icomAutoOff", r.icomAutoOff);
    // ★ The aerial. Written HERE as well as read above — the setup page reads this writer, and
    //   the note further down records what a field in only one of them costs.
    S("antenna", r.antenna); S("antennaIcon", r.antennaIcon);
    S("antennaRanges", r.antennaRanges); S("antennaFilters", r.antennaFilters);   // ★ see the reader
    S("antennaSwitch", r.antennaSwitch);                                             // ★ see the reader
    S("antennaNames", r.antennaNames);                                               // ★ see the reader
    S("antennaPorts", r.antennaPorts);                                               // ★ see the reader
    B("enabled", r.enabled); B("configured", r.configured);
    N("order", r.order);
    N("port", r.port);
    S("mode", r.mode == Mode::LockedRange ? "locked" : "single");
    N("freq", r.freq); N("rate", r.rate); N("lockFreq", r.lockFreq); N("lockRate", r.lockRate);
    N("gain", r.gain); N("lnaState", r.lnaState); N("ifGr", r.ifGr); N("ifAgc", r.ifAgc);
    S("demodMode", r.demodMode); N("landingFreq", r.landingFreq);
    N("dabChannel", r.dabChannel);   // the mux this radio was left on
    N("dabSid", r.dabSid);
    N("landingDabChannel", r.landingDabChannel); N("landingDabSid", r.landingDabSid);
    S("landingDabService", r.landingDabService);
    {   // ★★★ b96-bgsplit written as ONE migrated set (vibekeep::migrate): a struct built in code with only the old keep words
        //     (beta95's pair, b96-keeprun's mapKeep) gets its background derived, and the mirrors always agree with bgMode
        vibekeep::Stored ks{ r.landingAdsb, r.adsbKeepRunning, r.landingMap, r.landingModes, r.mapKeep, r.bgMode,
                             !(r.bgMode.empty() && (r.mapKeep || r.adsbKeepRunning)) };
        vibekeep::migrate(ks);
        B("landingAdsb", ks.landingAdsb); B("adsbKeepRunning", ks.adsbKeepRunning);
        S("landingMap", ks.landingMap); S("landingModes", ks.landingModes); B("mapKeep", ks.mapKeep);
        S("bgMode", ks.bgMode);
    }
    S("singleMode", r.singleMode);
    o += vibefm::toJson(r.fm) + ",";   // ★ Broadcast FM defaults — see the reader
    // ★★★ THE BAND LISTS MUST TRAVEL. There are TWO radio writers — one for the file and one for
    //     the config API — and only the file one had these. The setup page reads the API, so the
    //     lists it showed were always empty and the ones it saved were always blank: an owner set
    //     "FM and AM broadcast only" and got a receiver that tuned anywhere (Stuart, 2026-08-08).
    //     A field added to one writer and not the other is invisible until someone trusts it.
    S("allowRanges", r.allowRanges); S("blockRanges", r.blockRanges);
    // ★ BOTH WRITERS, as the note above insists: the setup page reads the API one.
    S("gainLimits", r.gainLimits); S("ifBwLimits", r.ifBwLimits); N("restGain", r.restGain); N("agcLock", r.agcLock);
    B("gainLock", r.gainLock); S("gainLocks", r.gainLocks);
    S("ifGrLimits", r.ifGrLimits); S("gainSplits", r.gainSplits); S("gainCurves", r.gainCurves);
    B("rateLock", r.rateLock); B("dabRateBoost", r.dabRateBoost); B("adsb256", r.adsb256); B("ism256", r.ism256);
    N("rawIq", r.rawIq); N("rawIqMax", r.rawIqMax); N("nbWide", r.nbWide); N("vfoB", r.vfoB);
    N("rawIqLanMaxHz", r.rawIqLanMaxHz);
    S("blockedModes", r.blockedModes);
    B("rtlAgc", r.rtlAgc); B("tunerBwAuto", r.tunerBwAuto);
    N("users", r.users); N("maxBw", r.maxBw); N("maxFps", r.maxFps); N("fftRate", r.fftRate);
    B("fpsFollow", r.fpsFollow);   // ★★★ beta96 b96-setupux
    N("uncompressed", r.uncompressed);
    B("releaseWhenIdle", r.releaseWhenIdle);
    N("idleGrace", r.idleGrace);
    B("alwaysOn", r.alwaysOn);   // ★★★ b101 absent = false
    B("rfNotch", r.rfNotch); B("dabNotch", r.dabNotch); B("zoomSpectrum", r.zoomSpectrum); B("sharedExtras", r.sharedExtras);
    B("autoNotch", r.autoNotch); B("userNotch", r.userNotch);
    B("dabAgcOverride", r.dabAgcOverride); N("dabAgcTarget", r.dabAgcTarget); B("rfAgc", r.rfAgc); B("rspDabDecim", r.rspDabDecim); N("rfAgcStart", r.rfAgcStart); N("rspVibeAgc", r.rspVibeAgc);
    N("agcSet", r.agcSet); B("agcSetLock", r.agcSetLock);
    B("biasT", r.biasT);
    N("ppm", r.ppm); N("ppb", r.ppb); N("directSampling", r.directSampling);
    B("autoPpm", r.autoPpm);
    B("autoDirectSampling", r.autoDirectSampling); N("directSamplingBelowHz", r.directSamplingBelowHz);
    N("converterOffsetHz", r.converterOffsetHz);
    N("converterInputLoHz", r.converterInputLoHz); N("converterInputHiHz", r.converterInputHiHz);
    B("spectrogram", r.spectrogram);
    N("sessionLimitMin", r.sessionLimitMin); B("sessionLimitSoft", r.sessionLimitSoft);
    B("askBeforeTuning", r.askBeforeTuning);
    S("bgDecode", r.bgDecode);                 // ★ V12 — see the reader
    S("dxScan", r.dxScan);                     // ★★★ V12 — see the reader
    S("adsbFeed", r.adsbFeed);                 // ★★ V12 beta96 — see the reader
    S("beastIn", r.beastIn);                   // ★★ V12 beta96 — see the reader
    S("tefPort", r.tefPort); S("tefAudio", r.tefAudio); N("tefDeemph", r.tefDeemph); N("tefAgc", r.tefAgc); S("tefInput", r.tefInput); S("tefMixer", r.tefMixer);   // ★★ driver "tef" — see the reader
    S("tefLevelMode", r.tefLevelMode); S("tefLevelCal", r.tefLevelCal); B("tefClipGuard", r.tefClipGuard);   // ★★ 12-10
    S("tefLevelRanges", r.tefLevelRanges);
    N("idleKickMin", r.idleKickMin);
    N("dabScanLabels", r.dabScanLabels);
    N("dabOwnStation", r.dabOwnStation);
    // ★★★ AND WHAT A NEWER VERSION WROTE, back exactly as it was (see RadioConfig::unknownKeys). Last, after every
    //     key this version owns — and a kept key is never one of ours, so the flat reader cannot be misled.
    for (const auto& kv : r.unknownKeys) o += "\"" + kv.first + "\":" + kv.second + ",";
    if (!o.empty() && o.back() == ',') o.pop_back();
    return o + "}";
}

/** The keys this version's radio writer emits — computed from the writer itself, once, so they cannot drift. */
const std::set<std::string>& writtenRadioKeys() {
    static const std::set<std::string> k = [] {
        std::set<std::string> out; std::vector<std::pair<std::string, std::string>> m;
        if (objectMembers(radioToJson(RadioConfig{}), m)) for (auto& kv : m) out.insert(kv.first);
        return out;
    }();
    return k;
}

/** ★★★ TODAY'S FILE, READ AS A ONE-RADIO MACHINE. Every install in the field has this shape, and
 *  the upgrade must be invisible to them.
 *  ★★ enabled AND configured both TRUE — never defaulted. These gates are NEW, and a receiver that
 *     has been working for months must not go dark because it has not ticked a box that did not
 *     exist when it was set up. Exactly the fault that took the demo off the air when config.json
 *     itself was introduced: a test on a FRESH server can never catch it. */
void migrateSingleRadio(const std::string& json, ServerConfig& out) {
    Config one;
    std::string ignored;
    fromJson(json, one, ignored, /*validate=*/false);

    out.configured   = one.configured;
    // ★★★ DECIDE THE MODE FROM WHAT THE SERVER WAS ALREADY DOING. The switch did not exist when
    //     this file was written, so it cannot have been chosen — and defaulting every install to
    //     one answer would change what half of them do. A pinned window, several listeners, or a
    //     public listing are all things a SIMPLE receiver never has.
    out.fullMode     = (one.mode == Mode::LockedRange) || (one.users > 1)
                       || (one.sharing == Sharing::Public);
    out.sharing      = one.sharing;
    out.name         = one.name;
    out.place        = one.place;   out.country = one.country;
    out.locator      = one.locator; out.lat = one.lat; out.lon = one.lon;
    out.mdnsAdvertise= one.mdnsAdvertise; out.mdnsName = one.mdnsName;
    out.pin          = one.pin;     out.adminPass = one.adminPass;
    out.sessionLimitMin = one.sessionLimitMin;
    out.updateSrvHour= one.updateSrvHour; out.updateSrvDay = one.updateSrvDay;
    out.updateAllHour= one.updateAllHour; out.updateAllDay = one.updateAllDay;
    out.adminIdleMin = one.adminIdleMin;
    out.cpuGovernor  = one.cpuGovernor;
    out.trustedProxies = one.trustedProxies;
    out.oneRadioPerIp = one.oneRadioPerIp;
    out.maxRadiosPerIp = one.maxRadiosPerIp;
    out.decoderMax   = one.decoderMax;
    out.rttySkimWorkers = one.rttySkimWorkers;
    out.port         = one.port;
    out.web          = one.web;

    RadioConfig r;
    r.label = one.name;
    r.enabled = true;
    r.configured = one.configured;   // ★ it was serving, so it is configured
    r.mode = one.mode;
    r.freq = one.freq; r.rate = one.rate; r.lockFreq = one.lockFreq; r.lockRate = one.lockRate;
    r.gain = one.gain; r.lnaState = one.lnaState; r.ifGr = one.ifGr; r.ifAgc = one.ifAgc;
    r.demodMode = one.demodMode; r.landingFreq = one.landingFreq;
    r.dabChannel = one.dabChannel; r.dabSid = one.dabSid;
    r.landingDabChannel = one.landingDabChannel; r.landingDabSid = one.landingDabSid;
    r.landingDabService = one.landingDabService;
    r.landingAdsb = one.landingAdsb; r.adsbKeepRunning = one.adsbKeepRunning;
    r.landingMap = one.landingMap; r.landingModes = one.landingModes; r.mapKeep = one.mapKeep;   // ★★★ beta96
    r.bgMode = one.bgMode;   // ★★★ b96-bgsplit
    r.singleMode = one.singleMode;
    r.fm = one.fm;   // ★ Broadcast FM defaults
    r.users = one.users; r.maxBw = one.maxBw; r.maxFps = one.maxFps; r.fftRate = one.fftRate;
    r.uncompressed = one.uncompressed;
    r.releaseWhenIdle = one.releaseWhenIdle;
    r.idleGrace = one.idleGrace;
    r.alwaysOn = one.alwaysOn;
    r.rfNotch = one.rfNotch; r.dabNotch = one.dabNotch; r.zoomSpectrum = one.zoomSpectrum; r.sharedExtras = one.sharedExtras;
    r.autoNotch = one.autoNotch; r.userNotch = one.userNotch;
    // ★ The RSP sweep (GitHub #29) — carried with its neighbours so a single-radio config and a
    //   multi-radio one cannot disagree about the aerial.
    r.antennaPort = one.antennaPort; r.antennaPortLocked = one.antennaPortLocked;
    r.antennaMap = one.antennaMap;
    r.rspHdr = one.rspHdr; r.rspAmNotch = one.rspAmNotch; r.rspExtRef = one.rspExtRef;
    r.usrpClock = one.usrpClock; r.usrpTime = one.usrpTime; r.usrpDcOffset = one.usrpDcOffset;
    r.dcRepair = one.dcRepair;   // ★ b101 Hide DC spike
    r.usrpIqBalance = one.usrpIqBalance; r.usrpRxBw = one.usrpRxBw;
    r.rx888Randomiser = one.rx888Randomiser; r.rx888Dither = one.rx888Dither; r.rx888Ppm = one.rx888Ppm;   // ★ V12 RX888
    r.rx888AgcTarget = one.rx888AgcTarget;   // ★ b101
    r.autoStepDown = one.autoStepDown;   // ★ b101
    r.icomPort = one.icomPort; r.icomBaud = one.icomBaud; r.icomCiv = one.icomCiv; r.icomAudio = one.icomAudio;
    r.icomScopeSpeed = one.icomScopeSpeed; r.icomTuneLock = one.icomTuneLock; r.icomRfOpen = one.icomRfOpen; r.icomTtyOk = one.icomTtyOk; r.icomPowerOn = one.icomPowerOn; r.icomOffDelayMin = one.icomOffDelayMin; r.icomAutoOff = one.icomAutoOff;
    r.dabAgcOverride = one.dabAgcOverride; r.dabAgcTarget = one.dabAgcTarget; r.rfAgc = one.rfAgc; r.rspDabDecim = one.rspDabDecim; r.rfAgcStart = one.rfAgcStart; r.rspVibeAgc = one.rspVibeAgc;
    r.agcSet = one.agcSet; r.agcSetLock = one.agcSetLock;
    r.allowRanges = one.allowRanges; r.blockRanges = one.blockRanges;
    r.gainLimits = one.gainLimits; r.ifBwLimits = one.ifBwLimits; r.restGain = one.restGain; r.agcLock = one.agcLock;
    r.gainLock = one.gainLock; r.gainLocks = one.gainLocks;
    r.ifGrLimits = one.ifGrLimits; r.gainSplits = one.gainSplits; r.gainCurves = one.gainCurves;
    r.rateLock = one.rateLock;
    r.dabRateBoost = one.dabRateBoost;   // ★ and the other direction — see the note in the flatten
    r.adsb256 = one.adsb256;
    r.ism256 = one.ism256;
    r.rtlAgc = one.rtlAgc; r.tunerBwAuto = one.tunerBwAuto;   // ★ the same holes on migration
    r.rawIq = one.rawIq; r.rawIqMax = one.rawIqMax; r.nbWide = one.nbWide; r.vfoB = one.vfoB;
    r.rawIqLanMaxHz = one.rawIqLanMaxHz;
    r.blockedModes = one.blockedModes;
    r.sessionLimitMin = one.sessionLimitMin;
    r.biasT = one.biasT;
    r.ppm = one.ppm; r.ppb = one.ppb; r.directSampling = one.directSampling;
    r.autoPpm = one.autoPpm;
    r.autoDirectSampling = one.autoDirectSampling;
    r.directSamplingBelowHz = one.directSamplingBelowHz;
    r.converterOffsetHz = one.converterOffsetHz;
    r.converterInputLoHz = one.converterInputLoHz; r.converterInputHiHz = one.converterInputHiHz;
    r.port = one.port;
    out.radios.push_back(r);
}

} // namespace

std::string toJson(const ServerConfig& c) {
    std::string o = "{\n";
    auto S = [&](const char* k, const std::string& v) { o += "  \"" + std::string(k) + "\": \"" + esc(v) + "\",\n"; };
    auto N = [&](const char* k, double v) { o += "  \"" + std::string(k) + "\": " + num(v) + ",\n"; };
    auto B = [&](const char* k, bool v)   { o += "  \"" + std::string(k) + "\": " + (v ? "true" : "false") + ",\n"; };
    B("configured", c.configured);
    B("serverSetUp", c.serverSetUp);   // ★ b101 the SERVER tab was saved (first-setup progress only)
    B("fullMode", c.fullMode);
    S("sharing", c.sharing == Sharing::Public ? "public" : "local");
    S("name", c.name); S("place", c.place); S("country", c.country);
    S("locator", c.locator); S("lat", c.lat); S("lon", c.lon);
    B("mdnsAdvertise", c.mdnsAdvertise); S("mdnsName", c.mdnsName);
    B("dirList", c.dirList); S("dirName", c.dirName);
    N("dirShareSec", (double)c.dirShareSec); S("dirPublicUrl", c.dirPublicUrl);
    B("dirAlias", c.dirAlias);
    B("dirResume", c.dirResume);
    if (c.tunnelResume >= 0) B("tunnelResume", c.tunnelResume == 1);   // ★ absent = never chosen (see the header)
    B("locFollow", c.locFollow);
    S("homeLocator", c.homeLocator); B("onTour", c.onTour);   // ★★ b101 ON TOUR
    N("batteryPauseAt", c.batteryPauseAt); N("batteryResumeAt", c.batteryResumeAt);
    S("pin", c.pin); S("adminPass", c.adminPass);
    N("sessionLimitMin", c.sessionLimitMin);
    N("updateSrvHour", c.updateSrvHour); N("updateSrvDay", c.updateSrvDay);
    N("updateAllHour", c.updateAllHour); N("updateAllDay", c.updateAllDay);
    N("adminIdleMin", c.adminIdleMin);
    S("cpuGovernor", c.cpuGovernor);
    B("heatShed", c.heatShed); N("heatShedC", c.heatShedC);   // ★★★ b101 the owner's heat rule (Setup › CPU)
    S("trustedProxies", c.trustedProxies);
    B("oneRadioPerIp", c.oneRadioPerIp);
    N("maxRadiosPerIp", c.maxRadiosPerIp);
    N("decoderMax", c.decoderMax);
    N("rttySkimWorkers", c.rttySkimWorkers);
    if (!c.bgPriority.empty()) S("bgPriority", c.bgPriority);   // ★★★ b97 the background priority list (absent = default)
    // ★★ V12 the gallery — machine-level, read below too.
    N("galleryMb", c.galleryMb); B("galleryPublic", c.galleryPublic); B("gallerySaveLive", c.gallerySaveLive);
    B("communityMap", c.communityMap);   // ★★ V12 beta94 the community map — off unless the owner says
    S("landingLinks", c.landingLinks); S("landingLinksWhere", c.landingLinksWhere);   // ★★ V12 beta98 maps + gallery on the landing / directory
    S("communityOff", c.communityOff);
    S("aircraftFeeds", c.aircraftFeeds); S("adsbShare", c.adsbShare);   // ★★ V12 beta96 server-level feeds + flight-tracker hub
    N("mapViewers", c.mapViewers); N("mapTimeMin", c.mapTimeMin);   // ★★ V12 beta96 the standalone AIR & SEA map's limits
    N("galleryLiveViewers", c.galleryLiveViewers);   // ★★ b101 LIVE NOW's limit (vibe_gallery_live.h)
    // ★★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup — machine-level, see ServerConfig.
    B("pskrOn", c.pskrOn); S("pskrCall", c.pskrCall); S("pskrAntenna", c.pskrAntenna); B("wsprnetOn", c.wsprnetOn); S("wsprnetCall", c.wsprnetCall); B("pskrStatsOn", c.pskrStatsOn);
    B("dmrIdLookup", c.dmrIdLookup);
    // ★ The owner's standing message for the landing screen, and its link. See ServerConfig.
    S("landingMessage", c.landingMessage);
    S("landingLinkUrl", c.landingLinkUrl); S("landingLinkLabel", c.landingLinkLabel);
    S("otherServers", c.otherServers);   // ★★★ "Other servers I host" (vibe_other_servers.h)
    N("port", c.port); B("web", c.web);
    N("fpsDefault", c.fpsDefault);   // ★★★ beta96 b96-setupux the machine's frame rate
    // ★★★ Top-level keys a newer version wrote, kept as written (see RadioConfig::unknownKeys) — after every key this
    //     version owns, before `radios`.
    for (const auto& kv : c.unknownKeys) o += "  \"" + kv.first + "\": " + kv.second + ",\n";
    o += "  \"radios\": [";
    for (size_t i = 0; i < c.radios.size(); i++) {
        o += (i ? ",\n    " : "\n    ");
        o += radioToJson(c.radios[i]);
    }
    o += c.radios.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return o;
}

namespace {
const std::set<std::string>& writtenTopKeys() {
    static const std::set<std::string> k = [] {
        std::set<std::string> out; std::vector<std::pair<std::string, std::string>> m;
        ServerConfig c; c.tunnelResume = 1;              // ★ the one key written only when set
        if (objectMembers(toJson(c), m)) for (auto& kv : m) out.insert(kv.first);
        return out;
    }();
    return k;
}
/** Records the keys asked for while it lives (nesting-safe: puts the outer recorder back). */
struct AskedKeys {
    std::set<std::string> keys;
    std::set<std::string>* outer;
    AskedKeys() : outer(t_keysAsked) { t_keysAsked = &keys; }
    ~AskedKeys() { t_keysAsked = outer; }
};
} // namespace

/** ★★ V12 beta96 FEEDS ARE NOT RADIOS (Stuart 11-26). Idempotent, run on every read:
 *   1. a Beast feed RADIO (driver "beast", b96-adsbfeed) becomes a server-level source {beast, connect, its beastIn,
 *      ADS-B, named after the radio} — unless that host:port is already one — and its radio entry is dropped;
 *   2. every radio's flight-tracker settings (RadioConfig::adsbFeed) merge into the server-level hub (adsbShare): the
 *      local server on if any radio served (the first such port; "any address" if any radio had it), push on if any
 *      pushed, the destinations once each by host:port (the first entry's UUID and switch win) — then cleared.
 *  A list that does not parse is left exactly as it is (never half-rewritten). */
bool migrateAircraftFeeds(ServerConfig& c) {
    bool anyOld = false;
    for (const auto& r : c.radios) if (r.driver == "beast" || !r.adsbFeed.empty()) anyOld = true;
    if (!anyOld) return false;
    std::vector<vibe::feeds::SourceCfg> src; std::string e;
    if (!vibe::feeds::parseSources(c.aircraftFeeds, src, e)) return false;
    vibe::beast::Config hub;
    if (!vibe::beast::parseConfig(c.adsbShare, hub, e)) return false;
    bool servedSeen = hub.serve;
    for (auto it = c.radios.begin(); it != c.radios.end();) {
        RadioConfig& r = *it;
        if (!r.adsbFeed.empty()) {
            vibe::beast::Config rc; std::string re;
            if (vibe::beast::parseConfig(r.adsbFeed, rc, re)) {
                if (rc.serve && !servedSeen) { hub.serve = true; hub.port = rc.port; servedSeen = true; }
                hub.open = hub.open || (rc.serve && rc.open);
                hub.push = hub.push || rc.push;
                for (const auto& d : rc.feeds) {
                    bool dup = false;
                    for (const auto& h : hub.feeds) {
                        std::string a = h.host, b = d.host;
                        for (auto& ch : a) ch = char(std::tolower((unsigned char)ch));
                        for (auto& ch : b) ch = char(std::tolower((unsigned char)ch));
                        if (a == b && h.port == d.port) dup = true;
                    }
                    if (!dup && (int)hub.feeds.size() < vibe::beast::kMaxFeeds) hub.feeds.push_back(d);
                }
            }
            r.adsbFeed.clear();
        }
        if (r.driver == "beast") {
            std::string h; int p = 0, pt = 0; std::string pe;
            if (vibe::beast::parseHostPort(r.beastIn, h, p, pe)) {
                bool have = false;
                for (const auto& s2 : src) if (s2.dir == "connect" && s2.host == h && s2.port == p) have = true;
                if (!have && (int)src.size() < vibe::feeds::kMaxSources) {
                    vibe::feeds::SourceCfg n; n.fmt = "beast"; n.dir = "connect"; n.host = h; n.port = p; n.label = "adsb";
                    n.name = r.label.substr(0, 40);
                    src.push_back(n);
                }
            }
            (void)pt;
            it = c.radios.erase(it);
            continue;
        }
        ++it;
    }
    c.aircraftFeeds = src.empty() ? std::string() : vibe::feeds::sourcesJson(src);
    c.adsbShare = hub.any() || hub.push || !hub.feeds.empty() ? vibe::beast::toJson(hub) : std::string();
    return true;
}

/** ★★★ V12 beta98 `j` with its TOP-LEVEL array `key` emptied ("radios":[…] → "radios":[]) — string- and depth-aware, so a
 *  machine-level read never lands inside a radio entry. Unchanged when there is no such array. */
static std::string withoutTopArray(const std::string& j, const char* key) {
    const std::string want = std::string("\"") + key + "\"";
    int depth = 0;
    auto skipStr = [&](size_t i) { for (i = i + 1; i < j.size(); i++) { if (j[i] == '\\') { i++; continue; } if (j[i] == '"') return i; } return j.size(); };
    for (size_t i = 0; i < j.size(); i++) {
        const char ch = j[i];
        if (ch == '"') {
            if (depth == 1 && j.compare(i, want.size(), want) == 0) {
                size_t k = i + want.size();
                while (k < j.size() && isspace((unsigned char)j[k])) k++;
                if (k < j.size() && j[k] == ':') {
                    k++;
                    while (k < j.size() && isspace((unsigned char)j[k])) k++;
                    if (k < j.size() && j[k] == '[') {
                        int d = 0;
                        for (size_t m = k; m < j.size(); m++) {
                            if (j[m] == '"') { m = skipStr(m); continue; }
                            if (j[m] == '[' || j[m] == '{') d++;
                            else if ((j[m] == ']' || j[m] == '}') && --d == 0) return j.substr(0, k + 1) + j.substr(m);
                        }
                        return j;
                    }
                }
            }
            i = skipStr(i);
            continue;
        }
        if (ch == '{' || ch == '[') depth++;
        else if (ch == '}' || ch == ']') depth--;
    }
    return j;
}

bool fromJson(const std::string& j, ServerConfig& c, std::string& err) {
    AskedKeys asked;   // ★ for the keys to KEEP — see just before the radios are merged
    std::vector<std::string> objs;
    const bool haveRadios = getObjectArray(j, "radios", objs);
    if (!haveRadios && c.radios.empty()) {
        // ★ No array, and we hold none: this is today's single-radio FILE. See migrateSingleRadio.
        migrateSingleRadio(j, c);
        return true;
    }
    // ★★★ NO RADIOS IN THE DOCUMENT, BUT WE ALREADY HAVE SOME — THIS IS A PATCH, NOT A FILE.
    //
    //     The server persists live changes as fragments: an admin nudges the gain and the daemon
    //     writes {"gain":123}. That has no radios array, and treating it as an old-format config
    //     ran the migration over a machine that already had three — inventing a radio from the
    //     fragment's DEFAULTS and marking every radio `configured`, which put two receivers that
    //     had never been set up onto the landing page claiming to be serving.
    //
    // ★★ A PATCH MUST NOT HAVE AN OPINION ABOUT FIELDS IT DOES NOT MENTION. Exactly the lesson
    //    the live-persist path learned from the other side, and the same one the TUI learned:
    //    re-read, change only what you were told, write back.
    /* ★★★ V12 beta98 THE MACHINE'S KEYS ARE READ FROM THE MACHINE'S OBJECT ONLY (Stuart 11-28, the PIN rule). The key finder
     *  matches a key ANYWHERE in the text, so a file with no top-level "pin" read the first RADIO's "pin" as the SERVER's —
     *  a radio's own PIN locked the whole server, its gallery, maps and directory links (and "sessionLimitMin" and the other
     *  keys a radio entry shares did the same). The radios array is blanked first: a key the machine does not state is
     *  absent, and absent keeps the default (no server PIN). The radios are read from `objs` below, as ever. */
    const std::string top = haveRadios ? withoutTopArray(j, "radios") : j;
    double n = 0; bool b = false; std::string t;
    auto S = [&](const char* k, std::string& dst) { if (getStr(top, k, t)) dst = t; };
    auto I = [&](const char* k, int& dst)         { if (getNum(top, k, n)) dst = (int)n; };
    auto B = [&](const char* k, bool& dst)        { if (getBool(top, k, b)) dst = b; };
    B("configured", c.configured);
    B("serverSetUp", c.serverSetUp);
    B("fullMode", c.fullMode);
    if (getStr(top, "sharing", t)) c.sharing = (t == "public") ? Sharing::Public : Sharing::Local;
    S("name", c.name); S("place", c.place); S("country", c.country);
    S("locator", c.locator); S("lat", c.lat); S("lon", c.lon);
    B("mdnsAdvertise", c.mdnsAdvertise); S("mdnsName", c.mdnsName);
    B("dirList", c.dirList); S("dirName", c.dirName); S("dirPublicUrl", c.dirPublicUrl);
    B("dirAlias", c.dirAlias);
    { double d2; if (getNum(top, "dirShareSec", d2)) c.dirShareSec = (long long)d2; }
    B("dirResume", c.dirResume);
    { bool tr; if (getBool(top, "tunnelResume", tr)) c.tunnelResume = tr ? 1 : 0; }
    B("locFollow", c.locFollow);
    S("homeLocator", c.homeLocator); B("onTour", c.onTour);   // ★★ b101 ON TOUR
    S("pin", c.pin); S("adminPass", c.adminPass);
    I("sessionLimitMin", c.sessionLimitMin);
    I("batteryPauseAt", c.batteryPauseAt); I("batteryResumeAt", c.batteryResumeAt);
    I("updateSrvHour", c.updateSrvHour); I("updateSrvDay", c.updateSrvDay);
    I("updateAllHour", c.updateAllHour); I("updateAllDay", c.updateAllDay);
    I("adminIdleMin", c.adminIdleMin);
    S("cpuGovernor", c.cpuGovernor);
    B("heatShed", c.heatShed); I("heatShedC", c.heatShedC);   // ★★★ b101 the owner's heat rule — absent = off, 90 °C
    c.heatShedC = std::max(40, std::min(125, c.heatShedC));
    S("trustedProxies", c.trustedProxies);
    // ★ B() only assigns when the key is PRESENT, so a config written before this existed keeps the
    //   safe default (the rule enforced) rather than reading as "switched off".
    B("oneRadioPerIp", c.oneRadioPerIp);
    // ★★★ SAME ORDER AS THE OTHER READER, AND FOR THE SAME REASON: legacy bool first so an older
    //     file keeps its meaning, explicit cap second, bool re-derived last so the pair cannot
    //     drift apart. Two readers of one setting is exactly the shape that ends up disagreeing.
    c.maxRadiosPerIp = c.oneRadioPerIp ? 1 : 0;
    I("maxRadiosPerIp", c.maxRadiosPerIp);
    if (c.maxRadiosPerIp < 0) c.maxRadiosPerIp = 0;
    c.oneRadioPerIp = (c.maxRadiosPerIp != 0);
    I("decoderMax", c.decoderMax);
    if (c.decoderMax < 0) c.decoderMax = 0;
    I("rttySkimWorkers", c.rttySkimWorkers);
    c.rttySkimWorkers = std::max(0, std::min(8, c.rttySkimWorkers));
    S("bgPriority", c.bgPriority);   // ★★★ b97
    if (c.bgPriority.size() > 16000) c.bgPriority.clear();
    I("galleryMb", c.galleryMb); B("galleryPublic", c.galleryPublic); B("gallerySaveLive", c.gallerySaveLive);
    B("communityMap", c.communityMap); S("communityOff", c.communityOff);
    S("landingLinks", c.landingLinks); S("landingLinksWhere", c.landingLinksWhere);   // ★★ V12 beta98 (vibe_landing_viewers.h)
    c.landingLinks = vibe::landingview::normWhat(c.landingLinks);
    c.landingLinksWhere = vibe::landingview::normWhere(c.landingLinksWhere);
    S("aircraftFeeds", c.aircraftFeeds); S("adsbShare", c.adsbShare);
    if (c.aircraftFeeds.size() > 8000) c.aircraftFeeds.clear();
    if (c.adsbShare.size() > 8000) c.adsbShare.clear();
    I("mapViewers", c.mapViewers); I("mapTimeMin", c.mapTimeMin);
    c.mapViewers = std::max(0, std::min(1000, c.mapViewers));
    c.mapTimeMin = std::max(0, std::min(1440, c.mapTimeMin));
    I("galleryLiveViewers", c.galleryLiveViewers);   // ★★ b101 LIVE NOW's limit
    c.galleryLiveViewers = std::max(0, std::min(1000, c.galleryLiveViewers));
    if (c.galleryMb < 0) c.galleryMb = 0;
    if (c.galleryMb > 1024 * 1024) c.galleryMb = 1024 * 1024;
    B("pskrOn", c.pskrOn); S("pskrCall", c.pskrCall); S("pskrAntenna", c.pskrAntenna); B("wsprnetOn", c.wsprnetOn); S("wsprnetCall", c.wsprnetCall); B("pskrStatsOn", c.pskrStatsOn);
    B("dmrIdLookup", c.dmrIdLookup);
    if (c.pskrCall.size() > 20) c.pskrCall.resize(20);   // ★ the receiver's name, ≤ 20 (vibe_spot_report.h)
    if (c.wsprnetCall.size() > 15) c.wsprnetCall.resize(15);   // ★ WSPRnet's own callsign (vibe_spot_report.h wsprCallOf)
    if (c.pskrAntenna.size() > 64) c.pskrAntenna.resize(64);
    S("landingMessage", c.landingMessage);
    S("landingLinkUrl", c.landingLinkUrl); S("landingLinkLabel", c.landingLinkLabel);
    S("otherServers", c.otherServers);   // ★★★ "Other servers I host" (vibe_other_servers.h)
    // ★★★ WHATEVER THE SOURCE, IT PASSES THROUGH HERE — a hand-edited file, a restored backup or
    //     an older build that had no check all arrive by this path. See safeLinkUrl().
    c.landingLinkUrl = safeLinkUrl(c.landingLinkUrl);
    c.otherServers = vibe::otherservers::normalise(c.otherServers);
    I("uncompressed", c.uncompressed);
    I("port", c.port); B("web", c.web);
    // ★★★ beta96 b96-setupux the machine's frame rate — a sane rate or the default (a hand-edited 0 / 500 never runs)
    { double f = 0; if (getNum(top, "fpsDefault", f)) c.fpsDefault = (f >= 1 && f <= 60) ? f : 10; }

    // ★★★ THE TOP-LEVEL KEYS THIS VERSION NEVER ASKED FOR, KEPT (11.0.10-4 — going back from a V12 beta must not cost
    //     the owner the settings V12 wrote). Only a document with a radios array: an old single-radio file is
    //     MIGRATED above, and its leftovers are the old shape, not a newer version's settings.
    if (haveRadios) keepUnknown(j, asked.keys, writtenTopKeys(), c.unknownKeys);

    if (haveRadios) {
        // ★★★ MERGE BY SERIAL — NEVER REPLACE THE LIST. Replacing it meant one bad save could
        //     delete every radio on the machine, and one did: a page holding a stale (or empty)
        //     view posted `radios: []` and the config came back with NOTHING in it. The receiver
        //     then had no radios at all and the landing page had nothing to show.
        //
        // ★★ A CONFIG API UPDATES RADIOS; IT DOES NOT DEFINE WHICH EXIST. What exists is decided by
        //    the hardware and by the owner in the setup screen. Removal is a deliberate act there,
        //    not a side effect of a settings save that happened to omit one.
        // ★ An entry we have never seen is still ADDED — that is how a newly attached radio
        //   arrives — so this is not "ignore the client", it is "do not let it delete".
        for (const auto& o : objs) {
            RadioConfig incoming;
            {
                AskedKeys ra;
                radioFromJson(o, incoming);
                double ordAsk = 0; (void)getNum(o, "order", ordAsk);   // ★ read by the merge below, so it is ours
                keepUnknown(o, ra.keys, writtenRadioKeys(), incoming.unknownKeys);
            }
            if (incoming.serial.empty()) continue;      // cannot be matched, cannot be trusted
            bool merged = false;
            // ★ A page or app that predates the display order posts no `order`; that must not
            //   undo an order the owner set. Absent keeps what is there — the patch rule above.
            double ordN = 0;
            const bool hasOrder = getNum(o, "order", ordN);
            for (auto& existing : c.radios)
                if (existing.serial == incoming.serial) {
                    if (!hasOrder) incoming.order = existing.order;
                    // ★★ A page that posts the radio knows nothing of the kept keys: keep the existing ones,
                    //    updated by any the post did carry (the patch rule, one level down).
                    auto kept = existing.unknownKeys;
                    for (auto& kv : incoming.unknownKeys) {
                        bool f = false;
                        for (auto& k : kept) if (k.first == kv.first) { k.second = kv.second; f = true; break; }
                        if (!f) kept.push_back(kv);
                    }
                    incoming.unknownKeys = std::move(kept);
                    existing = incoming; merged = true; break;
                }
            if (!merged) c.radios.push_back(incoming);
        }
    }
    migrateAircraftFeeds(c);
    (void)err;
    return true;
}

bool needsFrontDoor(const ServerConfig& cfg) { return cfg.fullMode; }

std::string safeLinkUrl(const std::string& url) {
    std::string u = url;
    // Trim: a pasted URL very often arrives with surrounding whitespace.
    while (!u.empty() && (unsigned char)u.front() <= ' ') u.erase(u.begin());
    while (!u.empty() && (unsigned char)u.back()  <= ' ') u.pop_back();
    if (u.empty()) return "";
    // ★ Nothing we cannot vouch for. A quote would break out of the attribute; a control character
    //   has no business in a URL and is how a "URL" smuggles a second thing.
    for (unsigned char ch : u)
        if (ch < 0x20 || ch == 0x7F || ch == '"' || ch == '\'' || ch == '<' || ch == '>') return "";
    // ★ Scheme test is CASE-INSENSITIVE: "JavaScript:" is the same scheme, and a lowercase-only
    //   comparison is the classic way this check is passed by something that should not.
    auto startsWithNoCase = [&](const char* pre) {
        const size_t n = strlen(pre);
        if (u.size() < n) return false;
        for (size_t i = 0; i < n; i++)
            if (tolower((unsigned char)u[i]) != (unsigned char)pre[i]) return false;
        return true;
    };
    if (startsWithNoCase("https://") || startsWithNoCase("http://")) return u;
    return "";
}

bool canDrawSpectrogram(const RadioConfig& r) {
    // ★ Fixed window, kept, and actually served. Any one of those missing and the picture would
    //   have holes the viewer cannot account for — which is worse than no picture.
    return r.enabled && r.configured
        && r.mode == Mode::LockedRange
        && !r.releaseWhenIdle;
}

int spectrogramRadio(const ServerConfig& cfg) {
    for (size_t i = 0; i < cfg.radios.size(); i++)
        if (cfg.radios[i].spectrogram && canDrawSpectrogram(cfg.radios[i])) return (int)i;
    return -1;   // ★ A real answer: no radio can draw one, so the page must not pretend.
}

std::vector<size_t> displayOrder(const ServerConfig& cfg) {
    std::vector<size_t> idx(cfg.radios.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
    auto key = [&](size_t i) -> long long {
        return cfg.radios[i].order >= 0 ? cfg.radios[i].order : (long long)i;
    };
    std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return key(a) < key(b); });
    return idx;
}

bool validSerial(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    auto alnum = [](unsigned char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
    };
    const unsigned char first = (unsigned char)s[0];
    if (!(alnum(first) || first == '_' || first == ':')) return false;
    for (unsigned char ch : s)
        if (!(alnum(ch) || ch == '.' || ch == '_' || ch == ':' || ch == '-')) return false;
    return true;
}

bool applySdrChange(ServerConfig& cfg, const std::string& action, const std::string& serial,
                    const std::string& newSerial, const std::string& newDriver,
                    const std::string& newLabel, std::string& err) {
    if (!validSerial(serial)) { err = "that is not a usable serial"; return false; }
    auto find = [&](const std::string& s) -> int {
        for (size_t i = 0; i < cfg.radios.size(); i++) if (cfg.radios[i].serial == s) return (int)i;
        return -1;
    };
    if (action == "add") {
        if (find(serial) >= 0) { err = "that radio is already set up here"; return false; }
        if (newDriver.empty()) { err = "no driver for the new radio"; return false; }
        RadioConfig nr;
        nr.serial = serial; nr.driver = newDriver;
        // ★★ ITS OWN RATE, not the RTL default (Stuart's HF+, 2026-10-10: added at 2.4 MS/s, which an HF+ cannot do;
        //    the setup page then offered that first). The first rate each driver's own list offers.
        nr.rate = newDriver == "airspyhf" ? 912000 : newDriver == "sdrplay" ? 2000000 : newDriver == "hackrf" ? 2000000
                : newDriver == "airspy" ? 2500000
                // ★ V12 USRP B2xx: the host's default (vibe_usrp_caps.h — 2.4 MS/s on arm64, 4 on x86-64 / the Mac)
                : newDriver == "usrp" ? (int)vibe::usrpcaps::defaultRate(vibe::usrpcaps::thisHost())
                // ★ V12 RX888: the complex rate of the default ADC 64.8 MS/s (129.6 is the owner's advanced choice)
                : newDriver == "rx888" ? 32400000 : nr.rate;
        nr.label = newLabel.empty() ? newDriver : newLabel;
        nr.enabled = true;       // ★ they plugged it in and pressed ADD: that is "serve it"
        nr.configured = false;   // ★ …but it goes on air only once its tab is saved, as everywhere
        cfg.radios.push_back(nr);
        return true;
    }
    const int i = find(serial);
    if (i < 0) { err = "no radio with that serial is set up here"; return false; }
    auto& r = cfg.radios[(size_t)i];
    if (action == "remove") {
        // ★ Array order shifts; ports follow the array (portForRadio), exactly as they already do
        //   when a radio is switched off. The display order of the rest is untouched.
        cfg.radios.erase(cfg.radios.begin() + i);
        return true;
    }
    if (action == "pause")  { r.enabled = false; return true; }
    if (action == "resume") { r.enabled = true;  return true; }
    if (action == "replace") {
        if (!validSerial(newSerial)) { err = "the new radio's serial is not usable"; return false; }
        if (find(newSerial) >= 0) { err = "the new radio is already set up here"; return false; }
        if (!newDriver.empty() && newDriver != r.driver) {
            err = "a radio can only be replaced by one of the same kind — its settings are for that driver";
            return false;
        }
        r.serial = newSerial;
        r.usbPath.clear();   // ★ the old socket says nothing about the new radio
        return true;
    }
    err = "unknown action";
    return false;
}

bool setDisplayOrder(ServerConfig& cfg, const std::vector<std::string>& serials, std::string& err) {
    std::vector<int> pos(cfg.radios.size(), -1);
    for (size_t k = 0; k < serials.size(); k++) {
        int hit = -1;
        for (size_t i = 0; i < cfg.radios.size(); i++)
            if (cfg.radios[i].serial == serials[k]) { hit = (int)i; break; }
        if (hit < 0) { err = "unknown radio in the order"; return false; }
        if (pos[(size_t)hit] >= 0) { err = "a radio is listed twice in the order"; return false; }
        pos[(size_t)hit] = (int)k;
    }
    // ★ Anything not listed follows, in its current display order — never dropped, never shuffled.
    int next = (int)serials.size();
    for (size_t i : displayOrder(cfg)) if (pos[i] < 0) pos[i] = next++;
    for (size_t i = 0; i < cfg.radios.size(); i++) cfg.radios[i].order = pos[i];
    return true;
}

/* ★★★ ARRAY ORDER, NEVER RadioConfig::order — see the note there. Reordering the cards on the setup
 *  page must not make a different radio the primary. */
int primaryRadio(const ServerConfig& cfg) {
    for (size_t i = 0; i < cfg.radios.size(); i++)
        if (cfg.radios[i].enabled && cfg.radios[i].configured) return (int)i;
    return -1;
}

int portForRadio(const ServerConfig& cfg, size_t index) {
    // ★★★ ARRAY ORDER ONLY. RadioConfig::order is for display and must never move a port.
    const int base = cfg.port > 0 ? cfg.port : 48000;
    if (index >= cfg.radios.size()) return base;
    // ★ An explicit per-radio port always wins. ★ Behind the front door it answers this machine only (127.0.0.1,
    //   see RadioConfig::port), so a router rule to it reaches nothing — the door's port is the one to forward.
    if (cfg.radios[index].port > 0) return cfg.radios[index].port;

    // ★★ WITH A FRONT DOOR, NO RADIO TAKES THE PUBLIC PORT. The front door has it, and every radio
    //    queues behind: 48001, 48002, 48003. There is no "primary" to be special about, which is
    //    the whole reason this is cleaner — one shape for every radio.
    if (needsFrontDoor(cfg)) {
        int offset = 1;
        for (size_t i = 0; i < index && i < cfg.radios.size(); i++)
            if (cfg.radios[i].enabled && cfg.radios[i].configured) offset++;
        return base + offset;
    }

    const int primary = primaryRadio(cfg);
    if ((int)index == primary) return base;
    // Everyone else takes base+1, base+2 … in ARRAY order, skipping the primary. Counting only
    // the radios before this one keeps a receiver's port stable when a LATER radio is switched off.
    int offset = 1;
    for (size_t i = 0; i < index && i < cfg.radios.size(); i++)
        if ((int)i != primary) offset++;
    return base + offset;
}

/** ★★★ NO SERIAL NUMBERS ON A PUBLIC PAGE. The default label a radio gets is the name the driver
 *      reports, and for two of the three that name CARRIES THE SERIAL — "SDRplay RSP1B 240513CA60",
 *      "Airspy HF+ (DD52B980BE4946DA)". On the setup and admin pages that is exactly right and the
 *      reason it is there: with two identical dongles it is the only way to tell them apart. On the
 *      LANDING PAGE, which is the one strangers see, it is the owner's hardware identity published
 *      to anyone who loads the site (Stuart, 2026-08-09).
 *
 *  ★★ STRIPS A SERIAL, NOT A NAME. A trailing hex blob, in brackets or bare, of six characters or
 *     more. "RSP1B" survives because R, S and P are not hex digits; so does "V4", being too short.
 *     An owner who has typed their own label keeps every character of it — this only ever removes
 *     something that cannot be anything but a serial.
 *  ★ The serial still travels in the JSON and in the /r/<serial>/ route, because that is how a
 *    client reaches a radio at all. This is about what is DISPLAYED. */
std::string publicLabel(const std::string& in) {
    auto isHexRun = [](const std::string& t) {
        if (t.size() < 6) return false;
        for (char c : t) if (!std::isxdigit((unsigned char)c)) return false;
        return true;
    };
    std::string s = in;
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    // "... (DEADBEEF12)"
    if (!s.empty() && s.back() == ')') {
        const size_t open = s.rfind('(');
        if (open != std::string::npos && isHexRun(s.substr(open + 1, s.size() - open - 2))) {
            s.erase(open);
            while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
            return s;
        }
    }
    // "... DEADBEEF12"
    const size_t sp = s.rfind(' ');
    if (sp != std::string::npos && isHexRun(s.substr(sp + 1))) {
        s.erase(sp);
        while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    }
    return s;
}

std::string radioId(const std::string& serial) {
    if (serial.empty()) return "";
    // ★ FNV-1a, because this needs to be stable and short, not cryptographic — and pulling in a
    //   hash library for eight hex characters would be the wrong trade.
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : serial) { h ^= c; h *= 1099511628211ULL; }
    char buf[17];
    std::snprintf(buf, sizeof buf, "%08x", (unsigned)(h ^ (h >> 32)));
    return buf;
}

Config effectiveFor(const ServerConfig& s, const RadioConfig& r) {
    Config c;
    c.configured = s.configured && r.configured;
    c.sharing = s.sharing;
    // ★ The radio's own label is what listeners see; the machine's name heads the landing page.
    // ★★★ AND THE SAME APPLIES TO THE NAME ON THE RECEIVER SCREEN. Stripping the serial from the
    //     landing page's list was only half of it: this is the name a LISTENER sees painted across
    //     the waterfall once they are connected, and it was still reading "SDRplay RSP1B
    //     240513CA60" (Stuart, 2026-08-09). Same rule, same function, one implementation.
    c.name = publicLabel(r.label.empty() ? s.name : r.label);
    c.place = s.place; c.country = s.country;
    c.locator = s.locator; c.lat = s.lat; c.lon = s.lon;
    c.mdnsAdvertise = s.mdnsAdvertise; c.mdnsName = s.mdnsName;
    /* ★★★ BOTH PINS TRAVEL, AND THE RADIO'S DOES NOT REPLACE THE MASTER. RadioConfig::pin has
     *  existed since the per-radio config landed and was never read anywhere — the effective
     *  config simply took the server's and the field sat there being written and ignored.
     *  ★★ Either one opens THIS radio; only the master opens the others. Substituting instead of
     *     adding would lock the master out of any radio that set its own, so "master" would be a
     *     promise the code did not keep (Stuart's club: the committee holds the master, a member
     *     licensed for HF holds only the HF radio's PIN). */
    c.pin = s.pin; c.radioPin = r.pin; c.adminPass = s.adminPass;
    // ★ The radio's own limit, falling back to the machine-wide one a pre-per-radio
    //   config would have carried — so an existing server keeps the limit it had.
    c.sessionLimitMin = r.sessionLimitMin > 0 ? r.sessionLimitMin : s.sessionLimitMin;
    c.updateSrvHour = s.updateSrvHour; c.updateSrvDay = s.updateSrvDay;
    c.updateAllHour = s.updateAllHour; c.updateAllDay = s.updateAllDay;
    c.adminIdleMin = s.adminIdleMin;
    c.cpuGovernor = s.cpuGovernor;
    c.trustedProxies = s.trustedProxies;
    c.oneRadioPerIp = s.oneRadioPerIp;
    c.maxRadiosPerIp = s.maxRadiosPerIp;
    c.decoderMax = s.decoderMax;
    c.web = s.web;

    c.mode = r.mode;
    c.freq = r.freq; c.rate = r.rate; c.lockFreq = r.lockFreq; c.lockRate = r.lockRate;
    c.gain = r.gain; c.lnaState = r.lnaState; c.ifGr = r.ifGr; c.ifAgc = r.ifAgc;
    c.demodMode = r.demodMode; c.landingFreq = r.landingFreq;
    c.dabChannel = r.dabChannel; c.dabSid = r.dabSid;
    c.landingDabChannel = r.landingDabChannel; c.landingDabSid = r.landingDabSid;
    c.landingDabService = r.landingDabService;
    c.landingAdsb = r.landingAdsb; c.adsbKeepRunning = r.adsbKeepRunning;   // ★ V12 — or the worker never sees them
    c.landingMap = r.landingMap; c.landingModes = r.landingModes; c.mapKeep = r.mapKeep;   // ★★★ beta96 likewise
    c.bgMode = r.bgMode;   // ★★★ b96-bgsplit
    c.singleMode = r.singleMode;
    c.fm = r.fm;   // ★ Broadcast FM defaults — or the worker never sees them
    // ★★★ AN UNLOCKED RADIO STARTS WHERE ITS LISTENERS WILL. A locked radio's centre is the
    //     owner's fixed window and must not move. An unlocked one has no window to protect, and
    //     leaving the capture on `freq` meant the radio sat on a band nobody was going to use —
    //     an RTL with a landing of 648 kHz still opened at 145 MHz, so before anyone connected the
    //     waterfall, the spectrogram and the landing page all showed the wrong band, and the first
    //     listener paid for a retune across 144 MHz to get where the owner had already said.
    // ★ Only when the owner actually set one: 0 means "same as freq", which is already true.
    if (r.mode != Mode::LockedRange && r.landingFreq > 0) c.freq = r.landingFreq;
    c.users = r.users; c.maxBw = r.maxBw; c.maxFps = r.maxFps; c.fftRate = r.fftRate;
    // ★★★ beta96 b96-setupux "Use the server's frame rate": the radio runs at the machine's rate — both numbers, as the
    //     page has written them since 2026-09-24 (the rate AND its ceiling), so a listener's ask is held to it too.
    if (r.fpsFollow) c.maxFps = c.fftRate = effectiveFps(s, r);
    // ★ The MACHINE's choice wins — one uplink, one answer. A file that only carries the old
    //   per-radio value still works and is migrated up on the next save.
    c.uncompressed = s.uncompressed ? s.uncompressed : r.uncompressed;
    //   still counts, so an upgrade does not quietly switch it off.
    c.releaseWhenIdle = r.releaseWhenIdle;
    c.idleGrace = r.idleGrace;
    c.alwaysOn = r.alwaysOn;
    c.rfNotch = r.rfNotch; c.dabNotch = r.dabNotch; c.zoomSpectrum = r.zoomSpectrum; c.sharedExtras = r.sharedExtras;
    c.autoNotch = r.autoNotch; c.userNotch = r.userNotch;
    /* ★ The RADIO's own answer wins where it has one — a three-socket RSPdx and a one-socket
     *  dongle on the same machine cannot share a server-wide aerial setting. Falls back to the
     *  server-wide value so a single-radio config still works the way it always did. */
    if (!r.antennaPort.empty()) c.antennaPort = r.antennaPort;
    if (!r.antennaMap.empty())  c.antennaMap  = r.antennaMap;
    if (r.antennaPortLocked)    c.antennaPortLocked = true;
    c.rspHdr = r.rspHdr; c.rspAmNotch = r.rspAmNotch; c.rspExtRef = r.rspExtRef;
    c.usrpClock = r.usrpClock; c.usrpTime = r.usrpTime; c.usrpDcOffset = r.usrpDcOffset;   // ★ V12 USRP owner options
    c.dcRepair = r.dcRepair;   // ★ b101 Hide DC spike
    c.usrpIqBalance = r.usrpIqBalance; c.usrpRxBw = r.usrpRxBw;
    c.rx888Randomiser = r.rx888Randomiser; c.rx888Dither = r.rx888Dither; c.rx888Ppm = r.rx888Ppm;   // ★ V12 RX888
    c.rx888AgcTarget = r.rx888AgcTarget;   // ★ b101
    c.autoStepDown = r.autoStepDown;   // ★ b101
    c.icomPort = r.icomPort; c.icomBaud = r.icomBaud; c.icomCiv = r.icomCiv; c.icomAudio = r.icomAudio;
    c.icomScopeSpeed = r.icomScopeSpeed; c.icomTuneLock = r.icomTuneLock; c.icomRfOpen = r.icomRfOpen; c.icomTtyOk = r.icomTtyOk; c.icomPowerOn = r.icomPowerOn; c.icomOffDelayMin = r.icomOffDelayMin; c.icomAutoOff = r.icomAutoOff;
    c.dabAgcOverride = r.dabAgcOverride; c.dabAgcTarget = r.dabAgcTarget; c.rfAgc = r.rfAgc; c.rspDabDecim = r.rspDabDecim; c.rfAgcStart = r.rfAgcStart; c.rspVibeAgc = r.rspVibeAgc;
    c.agcSet = r.agcSet; c.agcSetLock = r.agcSetLock;
    c.allowRanges = r.allowRanges; c.blockRanges = r.blockRanges;
    c.gainLimits = r.gainLimits; c.ifBwLimits = r.ifBwLimits; c.restGain = r.restGain; c.agcLock = r.agcLock;
    c.gainLock = r.gainLock; c.gainLocks = r.gainLocks;
    c.ifGrLimits = r.ifGrLimits; c.gainSplits = r.gainSplits; c.gainCurves = r.gainCurves;
    c.rateLock = r.rateLock;
    /* ★★★ AND dabRateBoost — THE SAME HOLE AGAIN (2026-09-19). Saved per radio, parsed back by
     *     radioFromJson, read by main() into the shim — and never copied HERE, so a Full-mode radio
     *     process always ran with it off. The DAB override "worked" only through the phone app's
     *     live message; from the config it never had. Found on the first VibeServer Lite: DAB button
     *     absent on a radio pinned to 1.024 MS/s with the override set. vibeserver.json said
     *     "dabBoost":false beside "dabBoostUseful":true. */
    c.dabRateBoost = r.dabRateBoost;
    c.adsb256 = r.adsb256;
    c.ism256 = r.ism256;
    c.rawIq = r.rawIq; c.rawIqMax = r.rawIqMax;   // ★ raw IQ out — the last link, as the note below says
    c.rawIqLanMaxHz = r.rawIqLanMaxHz;
    c.nbWide = r.nbWide;
    c.vfoB = r.vfoB;
    /* ★★★ THE MODES LIST WAS THE tunerBwAuto FAULT AGAIN — saved, parsed, stored against the right
     *     radio, and never copied here, so the worker offered everything however the owner had
     *     set it (Stuart, 2026-09-15: "I went in, disabled WFM/ADV RDS/DAB … and they've been
     *     ignored"). The file on the Pi held "wfm,rds,dab"; the radio never saw it. */
    c.blockedModes = r.blockedModes;
    // ★★ And the rule that goes with it, on the flattened copy the worker actually reads — a
    //    radio entry that somehow says both (hand-edited, or written by an older page) still
    //    never lands on DAB.
    dropBlockedDabLanding(c.blockedModes, c.landingDabChannel, c.landingDabSid, c.landingDabService);
    /* ★★★ THE LAST LINK IN THE CHAIN, AND THE ONE THAT WAS MISSING. This function flattens a
     *     RADIO's settings into the server-level Config that the worker process actually reads, so
     *     a per-radio field that is not copied here simply never arrives — however correctly it is
     *     saved. `tunerBwAuto` was written by the setup page, stored in config.json against the
     *     right radio, parsed back by radioFromJson, and read at startup by main() — and every one
     *     of those five hops worked while the tuner stayed manual, because the value never crossed
     *     from RadioConfig into Config. The owner saved it three times.
     *  ★★ AND `rtlAgc`, WHICH HAD THE SAME HOLE WITH A DIFFERENT SYMPTOM. Only `agcLock` was
     *     copied across, and the worker computes `rtlAgc || agcLock == 1` — so switching the AGC
     *     ON in the setup page did nothing and only LOCKING it worked, which is exactly what
     *     Stuart reported: "its only when I lock the agc in the setup". Checked before changing
     *     it: the server-level copy is absent from config.json entirely (so it reads false), which
     *     is why nothing currently on can be switched off by honouring the radio's own value.
     *  ★ `overloadProtect` USED to be the next one in this position; it is gone now — see the note
     *    where its field was. An old config that still carries the key is simply ignored. */
    c.tunerBwAuto = r.tunerBwAuto;
    c.rtlAgc      = r.rtlAgc;
    c.biasT = r.biasT;
    c.ppm = r.ppm; c.ppb = r.ppb; c.directSampling = r.directSampling;
    c.autoPpm = r.autoPpm;
    c.autoDirectSampling = r.autoDirectSampling;
    c.directSamplingBelowHz = r.directSamplingBelowHz;
    c.converterOffsetHz = r.converterOffsetHz;
    c.converterInputLoHz = r.converterInputLoHz; c.converterInputHiHz = r.converterInputHiHz;
    c.port = r.port;
    return c;
}

bool loadServer(const std::string& path, ServerConfig& cfg, std::string& err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string body;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
    fclose(f);
    return fromJson(body, cfg, err);
}

/* ★★★ A RADIO'S PIN MAY NOT BE THE MASTER PIN. Stuart, 2026-09-24: "individual PIN's need to
 *     unlock radios with the lockout that you cannot set a radio to the same pin as master, but
 *     multiple radios can have the same pin."
 *
 *  ★★ WHY IT IS A TRAP AND NOT A TIDINESS RULE: the unlock handler tries the MASTER first, so a
 *     radio PIN equal to the master opens EVERY radio on the server. An owner who set "1234" on
 *     the HF rig to keep the VHF one private would have handed out the keys to both, and the
 *     setup page would show exactly what they intended. The one place that could tell them is
 *     here.
 *  ★ Multiple radios sharing a PIN is allowed and is a real case — the club's two HF rigs on one
 *    code. Only collision with the MASTER is refused.
 *  ★★ ENFORCED AT THE SAVE, not at the setup page alone: vibeserver.conf is hand-edited, and a
 *     rule that only the web form knows is a rule the file does not have. */
bool pinCollidesWithMaster(const ServerConfig& cfg, const std::string& radioPin) {
    return !radioPin.empty() && !cfg.pin.empty() && radioPin == cfg.pin;
}

bool saveServer(const std::string& path, const ServerConfig& cfg, std::string& err) {
    for (const auto& r : cfg.radios) {
        if (pinCollidesWithMaster(cfg, r.pin)) {
            err = "the PIN for \"" + (r.label.empty() ? r.serial : r.label)
                + "\" is the same as the server PIN, which would open every radio rather than "
                  "just that one — give it a different PIN, or clear it";
            return false;
        }
    }
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { err = std::string("cannot write ") + tmp + ": " + strerror(errno); return false; }
    const std::string j = toJson(cfg);
    if (fwrite(j.data(), 1, j.size(), f) != j.size()) {
        err = "short write to " + tmp; fclose(f); unlink(tmp.c_str()); return false;
    }
    fflush(f);
    if (fsync(fileno(f)) != 0) { err = "fsync failed"; fclose(f); unlink(tmp.c_str()); return false; }
    fchmod(fileno(f), 0600);       // ★ before the rename — it holds the admin password in clear
    fclose(f);
    /* ★★★ KEEP THE LAST GOOD COPY (2026-10-10, the pocket box — "its power WILL be pulled"). The file
     *  being replaced was read and written whole by this same code, so it is a known-good config; it
     *  becomes config.json.bak by a HARD LINK (no copy, no second write of the password) before the new
     *  one is renamed over it. loadServerOrBackup() falls back to it. Every install benefits: a config
     *  that cannot be read is the one failure that locks an owner out of their own receiver. */
    {
        const std::string bak = path + ".bak";
        struct stat cur{};
        if (::lstat(path.c_str(), &cur) == 0 && S_ISREG(cur.st_mode) && cur.st_size > 0) {
            ::unlink(bak.c_str());
            if (::link(path.c_str(), bak.c_str()) != 0) { /* a FS without hard links: no backup, not an error */ }
        }
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        err = std::string("rename failed: ") + strerror(errno);
        unlink(tmp.c_str()); return false;
    }
    /* ★★ AND MAKE THE RENAME ITSELF DURABLE. fsync of the file makes its BYTES safe; the rename lives
     *  in the directory, and until the directory is synced a power cut can bring back the OLD name —
     *  or, on some filesystems, neither. One fsync of the directory closes that. */
    {
        std::string dir = path;
        const size_t slash = dir.rfind('/');
        dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : dir.substr(0, slash));
        const int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    }
    return true;
}

bool loadServerOrBackup(const std::string& path, ServerConfig& cfg, std::string& err, bool& usedBackup) {
    usedBackup = false;
    // ★ "Readable" means it opened, parsed, and is not EMPTY — a zero-length file (a cut on a filesystem
    //   without data journalling) parses as "nothing recognised" or not at all.
    auto good = [](const std::string& p, ServerConfig& out, std::string& e) {
        struct stat st{};
        if (::stat(p.c_str(), &st) != 0 || st.st_size == 0) return false;
        /* ★★ A WHOLE OBJECT, OR NOT AT ALL. fromJson is deliberately lenient — a file with no radios
         *  array is read as the old single-radio shape and ANYTHING parses that way — so garbage, or a
         *  file cut off half way, would be "read" as defaults with no admin password. Every file this
         *  code writes starts with '{' and ends with "}\n"; a truncated one has no closing brace. */
        {
            FILE* f = std::fopen(p.c_str(), "rb");
            if (!f) return false;
            std::string body; char buf[4096]; size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && body.size() < (1u << 20)) body.append(buf, n);
            std::fclose(f);
            const size_t a = body.find_first_not_of(" \t\r\n"), z = body.find_last_not_of(" \t\r\n");
            if (a == std::string::npos || body[a] != '{' || body[z] != '}') return false;
        }
        ServerConfig tmp; e.clear();
        if (!loadServer(p, tmp, e) || !e.empty()) return false;
        out = tmp; return true;
    };
    if (good(path, cfg, err)) return true;
    std::string e2;
    if (good(path + ".bak", cfg, e2)) { usedBackup = true; err.clear(); return true; }
    return false;
}

void tefLevelFromPatch(const std::string& patch, RadioConfig& r) {
    std::string t; bool b = false;
    if (getStr(patch, "tefMixer", t) && t.size() <= 600) r.tefMixer = t;
    if (getStr(patch, "tefLevelMode", t) && (t == "auto" || t == "manual" || t.empty())) r.tefLevelMode = t;
    if (getStr(patch, "tefLevelCal", t) && t.size() <= 400) r.tefLevelCal = t;
    if (getBool(patch, "tefClipGuard", b)) r.tefClipGuard = b;
}

} // namespace vsconfig
