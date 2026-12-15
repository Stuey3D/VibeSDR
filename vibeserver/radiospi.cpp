// radiospi.cpp — the RadioDNS SPI programme schedule, the fall-back when RadioVIS is silent. Why and how: radiospi.h.
// ★ A port of src/services/radioDnsProg.ts (the app's FM-DX / OWRX path) — same text, same image choice, same limits.
//   No std::regex (heavy on a Pi 2): plain finds over a ≤ 512 KB document, read once a day.
#include "radiospi.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace vsradiospi {

// ══ the pure parts ════════════════════════════════════════════════════════════════════════════

int64_t isoDurationMs(const std::string& in) {
    // P[nD][T[nH][nM][n(.n)S]]
    size_t i = 0;
    while (i < in.size() && std::isspace((unsigned char)in[i])) ++i;
    if (i >= in.size() || in[i] != 'P') return 0;
    ++i;
    double days = 0, h = 0, m = 0, sec = 0;
    bool inT = false, any = false;
    while (i < in.size() && !std::isspace((unsigned char)in[i])) {
        if (in[i] == 'T') { if (inT) return 0; inT = true; ++i; continue; }
        const char* p = in.c_str() + i;
        char* e = nullptr;
        const double v = std::strtod(p, &e);
        if (e == p || !e || !*e || v < 0) return 0;
        const char unit = *e;
        i = (size_t)(e - in.c_str()) + 1;
        if (!inT && unit == 'D') days = v;
        else if (inT && unit == 'H') h = v;
        else if (inT && unit == 'M') m = v;
        else if (inT && unit == 'S') sec = v;
        else return 0;
        any = true;
    }
    if (!any) return 0;
    return (int64_t)((((days * 24 + h) * 60 + m) * 60 + sec) * 1000.0 + 0.5);
}

/** Days since 1970-01-01 for a Gregorian UTC date, by the C library's own calendar (timegm), as satcat.cpp does.
 *  ★ 12-15: was a hand-written days_from_civil, which the provenance gate (rightly) can't tell from AIS-catcher's copy. */
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    std::tm t{};
    t.tm_year = (int)(y - 1900); t.tm_mon = (int)m - 1; t.tm_mday = (int)d; t.tm_hour = 12;
#ifdef _WIN32
    const long long s = (long long)_mkgmtime(&t);
#else
    const long long s = (long long)timegm(&t);
#endif
    return (int64_t)((s - 12 * 3600) / 86400);
}
/** The UTC date of a day number (days since 1970-01-01), by the C library (gmtime_r). */
static void civilFromDays(int64_t z, int& y, unsigned& m, unsigned& d) {
    const std::time_t s = (std::time_t)(z * 86400 + 12 * 3600);
    std::tm t{};
#ifdef _WIN32
    gmtime_s(&t, &s);
#else
    gmtime_r(&s, &t);
#endif
    y = t.tm_year + 1900; m = (unsigned)(t.tm_mon + 1); d = (unsigned)t.tm_mday;
}

int64_t isoTimeMs(const std::string& t) {
    int Y = 0, M = 0, D = 0, h = 0, mi = 0, n = 0;
    if (std::sscanf(t.c_str(), " %4d-%2d-%2dT%2d:%2d%n", &Y, &M, &D, &h, &mi, &n) != 5) return -1;
    if (M < 1 || M > 12 || D < 1 || D > 31 || h > 24 || mi > 59) return -1;
    size_t i = (size_t)n;
    double sec = 0;
    if (i < t.size() && t[i] == ':') {
        const char* p = t.c_str() + i + 1;
        char* e = nullptr;
        sec = std::strtod(p, &e);
        if (e == p || sec < 0 || sec >= 61) return -1;
        i = (size_t)(e - t.c_str());
    }
    int64_t offMin = 0;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
        int oh = 0, om = 0;
        const char sign = t[i];
        if (std::sscanf(t.c_str() + i + 1, "%2d:%2d", &oh, &om) != 2 && std::sscanf(t.c_str() + i + 1, "%2d%2d", &oh, &om) != 2) return -1;
        offMin = (oh * 60 + om) * (sign == '-' ? -1 : 1);
    }
    const int64_t days = daysFromCivil(Y, (unsigned)M, (unsigned)D);
    const int64_t s = ((days * 24 + h) * 60 + mi - offMin) * 60;
    return s * 1000 + (int64_t)(sec * 1000.0 + 0.5);
}

static void putUtf8(std::string& o, uint32_t c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 0x3F)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
}

/** CDATA unwrapped and entities decoded (the app's decodeXml). */
static std::string decodeXml(const std::string& in) {
    std::string s;
    s.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        if (in.compare(i, 9, "<![CDATA[") == 0) {
            const size_t e = in.find("]]>", i + 9);
            if (e == std::string::npos) { s.append(in, i + 9, std::string::npos); break; }
            s.append(in, i + 9, e - i - 9);
            i = e + 3;
            continue;
        }
        if (in[i] == '&') {
            const size_t semi = in.find(';', i);
            if (semi != std::string::npos && semi - i <= 10) {
                const std::string ent = in.substr(i + 1, semi - i - 1);
                long v = -1;
                if (ent.size() > 2 && ent[0] == '#' && (ent[1] == 'x' || ent[1] == 'X')) v = std::strtol(ent.c_str() + 2, nullptr, 16);
                else if (ent.size() > 1 && ent[0] == '#') v = std::strtol(ent.c_str() + 1, nullptr, 10);
                if (v >= 0) { if (v > 31 && v < 0x110000 && !(v >= 0xD800 && v < 0xE000)) putUtf8(s, (uint32_t)v); else s += ' '; i = semi + 1; continue; }
                const char* rep = ent == "quot" ? "\"" : ent == "apos" ? "'" : ent == "lt" ? "<" : ent == "gt" ? ">" : ent == "amp" ? "&" : nullptr;
                if (rep) { s += rep; i = semi + 1; continue; }
            }
        }
        s += in[i++];
    }
    return s;
}

std::string cleanText(const std::string& in) {
    const std::string d = decodeXml(in);
    std::string o;
    o.reserve(d.size());
    bool sp = false;
    for (unsigned char c : d) {
        const bool ws = c < 0x20 || c == 0x7F || c == ' ';
        if (ws) { sp = !o.empty(); continue; }
        if (sp) { o += ' '; sp = false; }
        o += (char)c;
    }
    if (o.size() > 200) {
        size_t n = 200;
        while (n > 0 && ((unsigned char)o[n] & 0xC0) == 0x80) --n;   // never cut inside a UTF-8 character
        o.resize(n);
        while (!o.empty() && o.back() == ' ') o.pop_back();
    }
    return o;
}

static std::string lowerAscii(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

/** The value of attribute `name` in a start tag ("" when absent). The name must stand on its own: `time` never
 *  matches inside `actualTime`. */
static std::string attr(const std::string& tag, const char* name) {
    const std::string key = std::string(name) + "=\"";
    for (size_t at = tag.find(key); at != std::string::npos; at = tag.find(key, at + 1)) {
        if (at == 0 || !std::isspace((unsigned char)tag[at - 1])) continue;
        const size_t v = at + key.size();
        const size_t e = tag.find('"', v);
        if (e == std::string::npos) return {};
        return tag.substr(v, e - v);
    }
    return {};
}

/** The position of the next start tag `<name` (followed by space, '/' or '>') at or after `from`; npos if none. */
static size_t findTag(const std::string& s, const char* name, size_t from) {
    const std::string open = std::string("<") + name;
    for (size_t at = s.find(open, from); at != std::string::npos; at = s.find(open, at + 1)) {
        const size_t k = at + open.size();
        if (k < s.size() && (s[k] == ' ' || s[k] == '>' || s[k] == '/' || s[k] == '\t' || s[k] == '\n' || s[k] == '\r')) return at;
    }
    return std::string::npos;
}

/** The text of the first <name>…</name> element in `b`; false when there is none. */
static bool element(const std::string& b, const char* name, std::string& out) {
    const size_t at = findTag(b, name, 0);
    if (at == std::string::npos) return false;
    const size_t gt = b.find('>', at);
    if (gt == std::string::npos) return false;
    if (b[gt - 1] == '/') { out.clear(); return true; }
    const size_t end = b.find(std::string("</") + name + ">", gt + 1);
    if (end == std::string::npos) return false;
    out = b.substr(gt + 1, end - gt - 1);
    return true;
}

static bool goodUrl(const std::string& u) {
    size_t p = 0;
    if (u.compare(0, 7, "http://") == 0 || u.compare(0, 7, "HTTP://") == 0) p = 7;
    else if (u.compare(0, 8, "https://") == 0 || u.compare(0, 8, "HTTPS://") == 0) p = 8;
    else return false;
    const size_t rest = u.size() - p;
    if (rest < 4 || rest > 1000) return false;
    for (size_t i = p; i < u.size(); ++i) {
        const unsigned char c = (unsigned char)u[i];
        if (c <= 0x20 || c == 0x7F || c == '"' || c == '\'' || c == '<' || c == '>') return false;
    }
    return true;
}

/** One image for a programme: the smallest at least 320 px wide (a 600 × 320 slide, not the 2048 px square), else the
 *  widest offered. http(s) only. */
static std::string pickImage(const std::string& b) {
    std::string best, fall;
    long bestW = 0, fallW = -1;
    for (size_t at = findTag(b, "multimedia", 0); at != std::string::npos; at = findTag(b, "multimedia", at + 1)) {
        const size_t gt = b.find('>', at);
        if (gt == std::string::npos) break;
        const std::string tag = b.substr(at, gt - at + 1);
        const std::string url = decodeXml(attr(tag, "url"));
        if (!goodUrl(url)) continue;
        const long w = std::strtol(attr(tag, "width").c_str(), nullptr, 10);
        if (w >= 320 && (best.empty() || w < bestW)) { best = url; bestW = w; }
        if (w > fallW) { fall = url; fallW = w; }
    }
    return best.empty() ? fall : best;
}

std::vector<Programme> parseSchedule(const std::string& xml) {
    std::vector<Programme> out;
    if (xml.empty() || xml.size() > kMaxDoc) return out;
    for (size_t at = findTag(xml, "programme", 0); at != std::string::npos; at = findTag(xml, "programme", at + 1)) {
        const size_t gt = xml.find('>', at);
        if (gt == std::string::npos) break;
        const size_t end = xml.find("</programme>", gt);
        if (end == std::string::npos) break;
        const std::string b = xml.substr(gt + 1, end - gt - 1);
        std::string name, desc;
        if (!element(b, "longName", name) && !element(b, "mediumName", name)) element(b, "shortName", name);
        if (!element(b, "shortDescription", desc)) element(b, "longDescription", desc);
        std::string timeTag;
        const size_t tAt = findTag(b, "time", 0);
        if (tAt != std::string::npos) { const size_t tg = b.find('>', tAt); if (tg != std::string::npos) timeTag = b.substr(tAt, tg - tAt + 1); }
        std::string startS = attr(timeTag, "actualTime");
        if (startS.empty()) startS = attr(timeTag, "time");
        std::string durS = attr(timeTag, "actualDuration");
        if (durS.empty()) durS = attr(timeTag, "duration");
        const int64_t start = isoTimeMs(startS), dur = isoDurationMs(durS);
        at = end;
        if (start < 0 || dur <= 0) continue;
        const std::string n = cleanText(name), d = cleanText(desc);
        std::string text;
        if (!n.empty() && !d.empty() && lowerAscii(d) != lowerAscii(n)) text = cleanText(n + " \xE2\x80\x94 " + d);   // " — "
        else text = n.empty() ? d : n;
        const std::string img = pickImage(b);
        if (text.empty() && img.empty()) continue;
        out.push_back(Programme{start, start + dur, text, img});
    }
    std::stable_sort(out.begin(), out.end(), [](const Programme& a, const Programme& b) { return a.startMs < b.startMs; });
    return out;
}

const Programme* progAt(const std::vector<Programme>& list, int64_t nowMs) {
    for (const auto& p : list) if (p.startMs <= nowMs && nowMs < p.stopMs) return &p;
    return nullptr;
}

static std::vector<std::string> splitDots(const std::string& s, char sep) {
    std::vector<std::string> v;
    size_t a = 0;
    for (;;) {
        const size_t b = s.find(sep, a);
        v.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return v;
}
static bool hexish(const std::string& s) {
    if (s.empty() || s.size() > 8) return false;
    for (char c : s) if (!std::isxdigit((unsigned char)c)) return false;
    return true;
}

std::string pathFromFqdn(const std::string& fqdnIn) {
    const std::string f = lowerAscii(fqdnIn);
    const auto p = splitDots(f, '.');
    // dab: <scids>.<sid>.<eid>.<gcc>.dab.radiodns.org — fm: <freq>.<pi>.<gcc>.fm.radiodns.org
    if (p.size() == 7 && p[4] == "dab" && p[5] == "radiodns" && p[6] == "org") {
        for (int i = 0; i < 4; ++i) if (!hexish(p[i])) return {};
        return "dab/" + p[3] + "/" + p[2] + "/" + p[1] + "/" + p[0];
    }
    if (p.size() == 6 && p[3] == "fm" && p[4] == "radiodns" && p[5] == "org") {
        for (int i = 0; i < 3; ++i) if (!hexish(p[i])) return {};
        return "fm/" + p[2] + "/" + p[1] + "/" + p[0];
    }
    return {};
}

std::string fqdnFromPath(const std::string& path) {
    const auto p = splitDots(lowerAscii(path), '/');
    if (p.size() == 5 && p[0] == "dab") {
        for (int i = 1; i < 5; ++i) if (!hexish(p[i])) return {};
        return p[4] + "." + p[3] + "." + p[2] + "." + p[1] + ".dab.radiodns.org";
    }
    if (p.size() == 4 && p[0] == "fm") {
        for (int i = 1; i < 4; ++i) if (!hexish(p[i])) return {};
        return p[3] + "." + p[2] + "." + p[1] + ".fm.radiodns.org";
    }
    return {};
}

std::string piUrl(const std::string& base, const std::string& path, int64_t dayMs) {
    if (base.empty() || path.empty() || dayMs <= 0) return {};
    int y = 0; unsigned m = 0, d = 0;
    civilFromDays(dayMs / 86400000LL, y, m, d);
    char ymd[16];
    std::snprintf(ymd, sizeof ymd, "%04d%02u%02u", y, m, d);
    std::string b = base;
    while (!b.empty() && b.back() == '/') b.pop_back();
    return b + "/radiodns/spi/3.1/" + path + "/" + ymd + "_PI.xml";
}

// ══ the cache ═════════════════════════════════════════════════════════════════════════════════

Schedules::Entry Schedules::fetch(const std::string& fqdn, int64_t now) {
    auto prev = cache_.find(fqdn);
    auto fail = [&]() {
        Entry e;
        e.kind = Fail; e.atMs = now;
        e.fails = (prev != cache_.end() && prev->second.kind == Fail ? prev->second.fails : 0) + 1;
        const int64_t back = std::min<int64_t>(kFailMaxMs, kFailBaseMs << std::min(e.fails - 1, 10));
        e.retryAtMs = now + back;
        return e;
    };
    Entry miss; miss.kind = Miss; miss.atMs = now;
    const std::string path = pathFromFqdn(fqdn);
    if (path.empty()) return miss;
    bool transient = false;
    const std::string base = base_ ? base_(fqdn, transient) : std::string();
    if (base.empty()) {
        std::fprintf(stderr, "[radiospi] %s: %s\n", fqdn.c_str(), transient ? "no answer from DNS (retry later)" : "no SPI service");
        return transient ? fail() : miss;
    }
    // ★ Today's file (UTC); if nothing in it covers now, the neighbouring day's (a schedule can be cut at local midnight).
    std::vector<Programme> list;
    bool anyOk = false, hardFail = false;
    const int64_t hourUtc = (now / 3600000LL) % 24;
    const int64_t days[2] = {now, now + (hourUtc >= 12 ? 1 : -1) * 86400000LL};
    for (int64_t day : days) {
        const std::string url = piUrl(base, path, day);
        const Fetched r = get_ ? get_(url) : Fetched{};
        if (r.status == 0) {
            std::fprintf(stderr, "[radiospi] %s: %s — no answer\n", fqdn.c_str(), url.c_str());
            return fail();
        }
        size_t got = 0;
        if (r.status >= 200 && r.status < 300) {
            anyOk = true;
            const auto part = parseSchedule(r.body);
            got = part.size();
            list.insert(list.end(), part.begin(), part.end());
        } else if (r.status >= 500 || r.status == 429) hardFail = true;
        std::fprintf(stderr, "[radiospi] %s: %s → %d, %zu bytes, %zu programmes\n", fqdn.c_str(), url.c_str(), r.status,
                     r.body.size(), got);
        if (progAt(list, now)) break;
    }
    std::stable_sort(list.begin(), list.end(), [](const Programme& a, const Programme& b) { return a.startMs < b.startMs; });
    if (progAt(list, now)) { Entry e; e.kind = Hit; e.atMs = now; e.list = std::move(list); return e; }
    if (hardFail && !anyOk) return fail();
    miss.tagline = taglineFor(base, path, now);   // ★★ 12-14 no schedule: the station's tagline, if its SI.xml has one
    if (!miss.tagline.empty()) std::fprintf(stderr, "[radiospi] %s: no schedule — tagline \"%s\"\n", fqdn.c_str(), miss.tagline.c_str());
    return miss;   // 404 / 401 / empty: none published
}

std::string bearerFromPath(const std::string& path) {
    const size_t k = path.find('/');
    if (k == std::string::npos || k == 0 || k + 1 >= path.size()) return {};
    std::string rest = path.substr(k + 1);
    for (char& c : rest) if (c == '/') c = '.';
    return path.substr(0, k) + ":" + rest;
}

std::map<std::string, std::string> parseTaglines(const std::string& xml) {
    std::map<std::string, std::string> out;
    if (xml.empty() || xml.size() > kMaxSi) return out;
    auto textOf = [](const std::string& block, const char* tag) -> std::string {
        const std::string o = std::string("<") + tag;
        size_t i = 0;
        while ((i = block.find(o, i)) != std::string::npos) {
            const char after = i + o.size() < block.size() ? block[i + o.size()] : '\0';
            if (after != '>' && after != ' ') { i += o.size(); continue; }
            const size_t gt = block.find('>', i);
            const size_t e = gt == std::string::npos ? gt : block.find(std::string("</") + tag + ">", gt);
            if (e == std::string::npos) return {};
            const std::string t = cleanText(block.substr(gt + 1, e - gt - 1));
            if (!t.empty()) return t;
            i = e;
        }
        return {};
    };
    size_t i = 0;
    while ((i = xml.find("<service", i)) != std::string::npos) {
        // ★ exactly <service> / <service …>: "<service" is a prefix of <serviceInformation>, <serviceProvider>, <services>
        const char after = i + 8 < xml.size() ? xml[i + 8] : '\0';
        if (after != '>' && after != ' ' && after != '\t' && after != '\r' && after != '\n') { i += 8; continue; }
        size_t end = xml.find("</service>", i);
        if (end == std::string::npos) break;
        const std::string block = xml.substr(i, end - i);
        i = end + 10;
        std::string tag = textOf(block, "shortDescription");
        if (tag.empty()) tag = textOf(block, "longDescription");
        if (tag.empty()) continue;
        size_t b = 0;
        while ((b = block.find("<bearer", b)) != std::string::npos) {
            const size_t gt = block.find('>', b);
            if (gt == std::string::npos) break;
            const std::string t = block.substr(b, gt - b);
            b = gt;
            const size_t q = t.find("id=\"");
            if (q == std::string::npos) continue;
            const size_t q2 = t.find('"', q + 4);
            if (q2 == std::string::npos) continue;
            std::string id = t.substr(q + 4, q2 - q - 4);
            for (char& c : id) c = (char)std::tolower((unsigned char)c);
            out.emplace(id, tag);
        }
    }
    return out;
}

std::string Schedules::taglineFor(const std::string& base, const std::string& path, int64_t now) {
    const std::string bearer = bearerFromPath(path);
    if (bearer.empty() || !get_) return {};
    auto it = si_.find(base);
    if (it == si_.end() || now - it->second.atMs >= 24LL * 3600 * 1000) {
        std::string b = base;
        while (!b.empty() && b.back() == '/') b.pop_back();
        const Fetched r = get_(b + "/radiodns/spi/3.1/SI.xml");
        Si si; si.atMs = now;
        if (r.status >= 200 && r.status < 300) si.taglines = parseTaglines(r.body);
        else if (r.status == 0) si.atMs = now - 23LL * 3600 * 1000;   // ★ no answer: ask again in an hour, not a day
        std::fprintf(stderr, "[radiospi] %s/radiodns/spi/3.1/SI.xml → %d, %zu bytes, %zu taglines\n", b.c_str(), r.status,
                     r.body.size(), si.taglines.size());
        if (si_.size() >= 32 && !si_.count(base)) si_.clear();
        it = si_.insert_or_assign(base, std::move(si)).first;
    }
    auto t = it->second.taglines.find(bearer);
    return t == it->second.taglines.end() ? std::string() : t->second;
}

bool Schedules::current(const std::string& fqdn, int64_t now, Programme& out, int64_t& nextMs, bool* fetched) {
    if (fetched) *fetched = false;
    auto it = cache_.find(fqdn);
    bool fresh = false;
    if (it != cache_.end()) {
        const Entry& e = it->second;
        fresh = e.kind == Hit ? (now - e.atMs < kHitTtlMs && progAt(e.list, now))
              : e.kind == Miss ? now - e.atMs < kMissTtlMs
              : now < e.retryAtMs;
    }
    if (!fresh) {
        Entry e = fetch(fqdn, now);
        if (fetched) *fetched = true;
        // ★ bounded: a server hears a few dozen stations a day; past 256 the cache simply starts again
        if (cache_.size() >= 256 && !cache_.count(fqdn)) cache_.clear();
        it = cache_.insert_or_assign(fqdn, std::move(e)).first;
    }
    const Entry& e = it->second;
    const Programme* cur = e.kind == Hit ? progAt(e.list, now) : nullptr;
    const int64_t next = cur ? cur->stopMs - now + 1000
                       : e.kind == Miss ? e.atMs + kMissTtlMs - now
                       : e.kind == Fail ? e.retryAtMs - now
                       : kMissTtlMs;
    nextMs = now + std::max<int64_t>(30000, std::min<int64_t>(3600000, next));
    if (!cur && e.kind == Miss && !e.tagline.empty()) {   // ★★ 12-14 the tagline in place of a programme
        out = Programme{};
        out.startMs = e.atMs; out.stopMs = e.atMs + kMissTtlMs; out.text = e.tagline; out.tagline = true;
        return true;
    }
    if (!cur) return false;
    out = *cur;
    return true;
}

std::string Schedules::kindOf(const std::string& fqdn) const {
    auto it = cache_.find(fqdn);
    if (it == cache_.end()) return {};
    return it->second.kind == Hit ? "hit" : it->second.kind == Miss ? "miss" : "fail";
}

}  // namespace vsradiospi
