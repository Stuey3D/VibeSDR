// ★★★ "OTHER SERVERS I HOST" — the owner's links to their other SDR servers (Stuart 12-20: "select server type from
// dropdown list - add link - add description of what it serves"). They need not be on this machine, or be ours.
//
// Stored as ServerConfig::otherServers, a JSON LIST AS TEXT ("" = none), like aircraftFeeds:
//     [{"type":"ubersdr","url":"https://…","desc":"0-30MHz RX888"}]
// Published as a real list, `"otherServers":[…]`, in vibeserver.json, the front door's /vibeserver/radios and the
// directory listing; absent when there are none. The clients draw logo + description, never the raw link.
//
// ★ ONE RULE for every writer and reader on the server: parse() cleans, listJson() writes. A row whose link is not a plain
//   http(s) address is dropped (it becomes an href in a stranger's browser — see vsconfig::safeLinkUrl); a type this build
//   does not know becomes "other", so a newer Setup page never loses a row.
// ★ THE TYPE WORDS are also in src/utils/otherServers.ts (web + app), vibe_setup_page.h (OTHER_SERVER_TYPES),
//   directory/src/index.js and directory/public/index.html — scripts/test_other_servers.mjs fails until all agree.
// ★ These are LINKS, not radios: they never count in the radio list, the coverage, the occupancy or the PINs.
#pragma once

#include <string>
#include <vector>

#include "vibe_antswitch.h"   // the small JSON reader

namespace vibe { namespace otherservers {

constexpr size_t kMax = 12, kMaxUrl = 300, kMaxDesc = 80, kMaxText = 8000;

struct Entry { std::string type, url, desc; };

inline const std::vector<std::string>& types() {
    static const std::vector<std::string> t = { "ubersdr", "owrx", "kiwi", "web888", "fmdx", "vibeserver", "websdr",
                                                "phantomsdr", "novasdr", "fernsdr", "vertexsdr", "nosdr", "other" };
    return t;
}
inline std::string normType(const std::string& s) {
    for (const auto& t : types()) if (t == s) return t;
    return "other";
}
inline std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}
/** http(s) with a host, and no character that could end an attribute or split the line; else "". */
inline std::string safeUrl(const std::string& raw) {
    const std::string u = trimmed(raw);
    if (u.empty() || u.size() > kMaxUrl) return "";
    for (unsigned char c : u) if (c <= 0x20 || c == 0x7F || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\') return "";
    std::string low;
    for (size_t i = 0; i < u.size() && i < 8; ++i) low += char(u[i] >= 'A' && u[i] <= 'Z' ? u[i] + 32 : u[i]);
    const size_t n = low == "https://" ? 8 : low.compare(0, 7, "http://") == 0 ? 7 : 0;
    if (!n || u.size() <= n || u[n] == '/' || u[n] == '?' || u[n] == '#') return "";
    return u;
}
/** One line of text: control characters become spaces; cut at kMaxDesc characters, never inside a UTF-8 one. */
inline std::string cleanDesc(const std::string& raw) {
    std::string s = raw;
    for (char& c : s) if ((unsigned char)c < 0x20 || (unsigned char)c == 0x7F) c = ' ';
    s = trimmed(s);
    size_t chars = 0;
    for (size_t i = 0; i < s.size(); ++i)
        if (((unsigned char)s[i] & 0xC0) != 0x80 && ++chars > kMaxDesc) { s.resize(i); break; }
    return trimmed(s);
}
/** The stored text (or any writer's) → clean rows. Junk = none; a bad row is dropped, the rest stay. */
inline std::vector<Entry> parse(const std::string& text) {
    std::vector<Entry> out;
    if (text.empty() || text.size() > kMaxText) return out;
    antswitch::Json j;
    if (!antswitch::parseJson(text, j) || j.kind != antswitch::Json::Arr) return out;
    for (const auto& e : j.a) {
        if (out.size() >= kMax) break;
        if (e.kind != antswitch::Json::Obj) continue;
        Entry r{ normType(e.str("type")), safeUrl(e.str("url")), cleanDesc(e.str("desc")) };
        if (!r.url.empty()) out.push_back(r);
    }
    return out;
}
inline std::string quoted(const std::string& s) {
    std::string o = "\"";
    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 0x20) o += c; }
    return o + "\"";
}
inline std::string listJson(const std::vector<Entry>& v) {
    std::string o = "[";
    for (const auto& e : v)
        o += std::string(o.size() > 1 ? "," : "") + "{\"type\":" + quoted(e.type) + ",\"url\":" + quoted(e.url)
           + ",\"desc\":" + quoted(e.desc) + "}";
    return o + "]";
}
/** What is stored: the clean list as text, "" for none. */
inline std::string normalise(const std::string& text) {
    const auto v = parse(text);
    return v.empty() ? std::string() : listJson(v);
}
/** What is published: `,"otherServers":[…]`, or nothing at all. */
inline std::string field(const std::string& text) {
    const std::string n = normalise(text);
    return n.empty() ? std::string() : ",\"otherServers\":" + n;
}
/** The directory publisher: the list out of a vibeserver.json, cleaned again. ★ The key cannot be faked by owner text: a
 *  quote inside a JSON string is always written \" there, so `"otherServers":[` is only ever the key itself. */
inline std::string fieldFromIdent(const std::string& ident) {
    const std::string key = "\"otherServers\":[";
    const size_t a = ident.find(key);
    if (a == std::string::npos) return "";
    const size_t s = a + key.size() - 1;
    bool str = false;
    for (size_t i = s; i < ident.size(); ++i) {
        const char c = ident[i];
        if (str) { if (c == '\\') ++i; else if (c == '"') str = false; }
        else if (c == '"') str = true;
        else if (c == ']') return field(ident.substr(s, i - s + 1));
    }
    return "";
}

}}  // namespace vibe::otherservers
