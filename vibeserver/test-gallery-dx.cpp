// test-gallery-dx.cpp — ★★ b101 THE GALLERY'S DX KEY AND SEARCH (vibe_gallery_dx.h + vibe_gallery.h; Stuart 12-04: "add a DX
// button, that would be great" — Tokyo JMH was missed among dozens of everyday Pinneberg / Northwood charts).
//
// What this pins:
//   · THE DISTANCE: great-circle km; every WEFAX station has a position; Tokyo / Bangkok / Boston / Northwood from Stuart's
//     place (52.29, -0.85, the RX888's) land where an atlas puts them; the station is found by the title (as label()
//     writes it), else by the dial; two stations on one frequency, or no receiver place, = not measured.
//   · NAVTEX by the title's letter + name + band ("B · Oostende, Belgium 🇧🇪 · …"); an "or" pair / "Station G" = none.
//   · NDB: left out of DX (Stuart 12-04) — an NDB card is never measured, so no badge and no DX match.
//   · THE STORE: "dx" written at save; an older line (no "dx") measured on read once a place is set; a line's own "dx"
//     wins over a new place (a server on tour); gallery.json's "dxMax", "find":true; ?dx= narrows the page and "total";
//     ?find= matches title / frequency / a WEFAX station's country, every word, any case; sort=dx is furthest first;
//     the pages keep working under each; the filtered delete (matching) sees exactly the same view.
#include "vibe_gallery.h"
#include "vibe_gallery_rotate.h"
#include "vibe_gallery_shift.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/galdx-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static void rmTree(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }
static int num(const std::string& j, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    const size_t p = j.find(k);
    return p == std::string::npos ? -1 : std::atoi(j.c_str() + p + k.size());
}
/** The ANSWER's own member (after the items): the last occurrence. */
static int numLast(const std::string& j, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    const size_t p = j.rfind(k);
    return p == std::string::npos ? -1 : std::atoi(j.c_str() + p + k.size());
}
static int count(const std::string& j, const std::string& what) {
    int n = 0; for (size_t p = 0; (p = j.find(what, p)) != std::string::npos; p += what.size()) n++;
    return n;
}

static const double LA = 52.29, LO = -0.85;   // Stuart's (the RX888's) place

int main() {
    using gallerydx::dxKm;
    std::printf("THE DISTANCE\n");
    ok(std::fabs(gallerydx::km(0, 0, 0, 90) - 10007.5) < 1, "a quarter of the equator is ~10,008 km");
    for (const auto& s : wefaxst::stations()) {
        if (!gallerydx::placeOk(s.lat, s.lon)) ok(false, std::string("a position for ") + s.name);
    }
    ok(true, "every WEFAX station has a position");
    const int tokyo = dxKm("wefax", 7793100, "WEFAX \xc2\xb7 Tokyo JMH 7795.0 kHz \xc2\xb7 1809\xc3\x97" "1200", LA, LO);
    ok(tokyo > 9300 && tokyo < 9700, "Tokyo JMH from Stuart's: " + std::to_string(tokyo) + " km (~9,500)");
    const int bkk = dxKm("wefax", 7395000, "WEFAX \xc2\xb7 Bangkok HSW64 7396.9 kHz \xc2\xb7 1809\xc3\x97" "79", LA, LO);
    ok(bkk > 9300 && bkk < 9700, "Bangkok HSW64: " + std::to_string(bkk) + " km");
    const int bos = dxKm("wefax", 6338600, "WEFAX \xc2\xb7 Boston NMF 6340.5 kHz \xc2\xb7 1809\xc3\x97" "800", LA, LO);
    ok(bos > 5100 && bos < 5400, "Boston NMF: " + std::to_string(bos) + " km");
    const int gya = dxKm("wefax", 4608100, "WEFAX \xc2\xb7 Northwood GYA 4610.0 kHz \xc2\xb7 1809\xc3\x97" "1290", LA, LO);
    ok(gya > 30 && gya < 120, "Northwood GYA is local: " + std::to_string(gya) + " km");
    const int dwd = dxKm("wefax", 3853100, "WEFAX \xc2\xb7 Pinneberg (DWD) 3855.0 kHz \xc2\xb7 1809\xc3\x97" "1296", LA, LO);
    ok(dwd > 600 && dwd < 800, "Pinneberg (DWD), named without its call signs: " + std::to_string(dwd) + " km");
    ok(dxKm("wefax", 7793100, "WEFAX chart \xc2\xb7 1809\xc3\x97" "1200", LA, LO) == tokyo, "no station in the title: the one station on dial + 1.9 kHz");
    ok(dxKm("wefax", 7790000, "WEFAX chart \xc2\xb7 1809\xc3\x97" "1200", LA, LO) == 0, "…and a dial that is no station's: not measured");
    ok(dxKm("wefax", 17144500, "WEFAX \xc2\xb7 New Orleans NMG / Valpara\xc3\xadso CBV 17146.4 kHz \xc2\xb7 1809\xc3\x97" "900", LA, LO) == 0,
       "two stations on one frequency: not measured (cannot say which)");
    ok(dxKm("wefax", 7793100, "WEFAX \xc2\xb7 Tokyo JMH 7795.0 kHz", NAN, NAN) == 0, "no receiver place: not measured");
    ok(dxKm("sstv", 14230000, "SSTV \xc2\xb7 Scottie 1", LA, LO) == 0 && dxKm("ft8", 14074000, "FT8 \xc2\xb7 furthest VK2 16000 km", LA, LO) == 0,
       "SSTV / FT8 summaries: not measured");

    std::printf("NAVTEX + NDB\n");
    const int oos = dxKm("navtex", 489500, "B \xc2\xb7 Oostende, Belgium \xf0\x9f\x87\xa7\xf0\x9f\x87\xaa \xc2\xb7 Nav warning \xc2\xb7 #70", LA, LO);
    ok(oos > 250 && oos < 400, "B Oostende on 490: " + std::to_string(oos) + " km");
    ok(dxKm("navtex", 518000, "B \xc2\xb7 Suspected Bodo, Norway \xf0\x9f\x87\xb3\xf0\x9f\x87\xb4 \xc2\xb7 Met warning \xc2\xb7 #12", LA, LO) > 1500,
       "\"Suspected Bodo\" on 518 is measured");
    ok(dxKm("navtex", 518000, "Start lost \xc2\xb7 B \xc2\xb7 Bodo, Norway \xf0\x9f\x87\xb3\xf0\x9f\x87\xb4", LA, LO) > 1500, "…and a start-lost one");
    ok(dxKm("navtex", 489500, "B \xc2\xb7 Bodo, Norway \xf0\x9f\x87\xb3\xf0\x9f\x87\xb4 \xc2\xb7 Nav warning", LA, LO) == 0, "the wrong band for that letter + name: none");
    ok(dxKm("navtex", 490000, "A \xc2\xb7 Ayora \xf0\x9f\x87\xaa\xf0\x9f\x87\xa8 or La Paloma \xf0\x9f\x87\xba\xf0\x9f\x87\xbe? \xc2\xb7 Met", LA, LO) == 0, "an \"or\" pair: none");
    ok(dxKm("navtex", 518000, "Station G \xc2\xb7 Nav warning \xc2\xb7 #01", LA, LO) == 0, "\"Station G\": none");
    ok(dxKm("ndb", 362500, "NDB 23:00\xe2\x80\x93" "00:00 UTC \xc2\xb7 19 beacons \xc2\xb7 furthest TS 9477 km \xc2\xb7 best HEN 20 dB", LA, LO) == 0,
       "NDB is left out of DX: a card's \"furthest TS 9477 km\" is not measured");
    ok(dxKm("ndb", 362500, "NDB \xc2\xb7 2026-12-04 \xc2\xb7 map of the 14 beacons heard", LA, LO) == 0, "an NDB map card: none");

    std::printf("THE SEARCH WORDS\n");
    { auto w = gallery::Store::findWords("  Tokyo  7795 ");
      ok(w.size() == 2 && w[0] == "tokyo" && w[1] == "7795", "\"  Tokyo  7795 \" → tokyo, 7795"); }
    ok(gallery::Store::findWords("").empty() && gallery::Store::findWords("   ").empty(), "empty / blank = no search");

    std::printf("THE STORE\n");
    const std::string dir = tmpDir("store");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    auto add = [&](const char* kind, double hz, const std::string& title, int64_t t, bool place) {
        gallery::Meta m; m.kind = kind; m.origin = "background"; m.freqHz = hz; m.mode = "usb"; m.decoder = kind; m.title = title; m.utc = t;
        if (place) { m.lat = LA; m.lon = LO; }
        return s.add(m, "txt", title);
    };
    const int64_t T = gallery::nowUtc() - 3600;
    // an OLDER build's items first: no place, so no "dx" in their lines
    add("wefax", 7793100, "WEFAX \xc2\xb7 Tokyo JMH 7795.0 kHz \xc2\xb7 1809\xc3\x97" "1100", T - 100, false);
    add("wefax", 4608100, "WEFAX \xc2\xb7 Northwood GYA 4610.0 kHz \xc2\xb7 1809\xc3\x97" "1290", T - 90, false);
    {   const std::string j = s.listJson("", 25, 0);
        ok(num(j, "dxMax") == 0 && j.find("\"find\":true") != std::string::npos, "no place yet: dxMax 0 (the clients draw no DX key), find:true");
        ok(s.indexText().find("\"dx\":") == std::string::npos, "…and no \"dx\" written"); }
    s.setHome(LA, LO);
    {   const std::string j = s.listJson("", 25, 0);
        ok(num(j, "dxMax") == tokyo, "a place set: the older Tokyo line is measured on read (dxMax " + std::to_string(num(j, "dxMax")) + ")");
        ok(count(j, "\"dx\":") == 2, "…each measured item carries \"dx\" in gallery.json"); }
    // new items, saved with the place
    for (int i = 0; i < 30; i++) add("wefax", 3853100, "WEFAX \xc2\xb7 Pinneberg (DWD) 3855.0 kHz \xc2\xb7 1809\xc3\x97" + std::to_string(1000 + i), T + i, true);
    add("wefax", 6338600, "WEFAX \xc2\xb7 Boston NMF 6340.5 kHz \xc2\xb7 1809\xc3\x97" "800", T + 40, true);
    add("wefax", 7395000, "WEFAX \xc2\xb7 Bangkok HSW64 7396.9 kHz \xc2\xb7 1809\xc3\x97" "1628", T + 41, true);
    add("navtex", 489500, "B \xc2\xb7 Oostende, Belgium \xf0\x9f\x87\xa7\xf0\x9f\x87\xaa \xc2\xb7 Nav warning \xc2\xb7 #70", T + 42, true);
    add("ft8", 14074000, "FT8 \xc2\xb7 14.074 MHz \xc2\xb7 120 spots", T + 43, true);
    ok(count(s.indexText(), "\"dx\":") == 33, "\"dx\" written at save for the 33 new measured items (+ none for FT8)");
    {   const std::string j = s.listJson("", 25, 0, std::string(), 0, 0, 0, gallery::ListView{ 2000, {}, false });
        ok(num(j, "total") == 3 && numLast(j, "dx") == 2000, "DX ≥ 2,000 km: Tokyo, Boston, Bangkok (total 3), the answer says dx 2000");
        ok(j.find("Pinneberg") == std::string::npos && j.find("Northwood") == std::string::npos && j.find("FT8") == std::string::npos, "…and nothing local / unmeasured");
        ok(j.find("Bangkok") < j.find("Boston") && j.find("Boston") < j.find("Tokyo"), "…newest first"); }
    { // ★★ 12-04 (Stuart) every measured item carries its distance, however near — the DX key alone uses the threshold
        const std::string j = s.listJson("", 1, 0, std::string(), 0, 0, 0, gallery::ListView{ 0, gallery::Store::findWords("pinneberg"), false });
        const size_t p = j.find("\"dx\":");
        const int d = p == std::string::npos ? 0 : std::atoi(j.c_str() + p + 5);
        ok(d == dwd, "a near item (Pinneberg, " + std::to_string(d) + " km) carries its dx too — the clients' plain distance chip"); }
    {   const std::string j = s.listJson("", 25, 0, std::string(), 0, 0, 0, gallery::ListView{ 2000, {}, true });
        // ★ 12-04 JMH's verified site (ITU, Kagoshima pref.) is a little further than Bangkok's: the order follows the numbers
        const bool tokyoFirst = tokyo > bkk; const std::string a = tokyoFirst ? "Tokyo" : "Bangkok", b2 = tokyoFirst ? "Bangkok" : "Tokyo";
        ok(j.find(a) < j.find(b2) && j.find(b2) < j.find("Boston") && j.find("\"sort\":\"dx\"") != std::string::npos,
           "furthest first: " + a + ", " + b2 + " (Tokyo " + std::to_string(tokyo) + ", Bangkok " + std::to_string(bkk) + "), Boston"); }
    {   const std::string j = s.listJson("", 25, 0, std::string(), 0, 0, 0, gallery::ListView{ 5000, {}, false });
        ok(num(j, "total") == 3, "DX ≥ 5,000 km: still those three");
        const std::string k = s.listJson("wefax", 25, 0, std::string(), 0, 0, 0, gallery::ListView{ 9000, {}, false });
        ok(num(k, "total") == 2, "WEFAX + DX ≥ 9,000 km: Tokyo and Bangkok"); }
    {   // pages under the DX key: 25 a page, the second page the rest
        const gallery::ListView v{ 250, {}, false };
        const std::string p1 = s.listJson("", 25, 0, std::string(), 0, 0, 0, v), p2 = s.listJson("", 25, 25, std::string(), 0, 0, 0, v);
        ok(num(p1, "total") == 34 && count(p1, "\"f\":") == 25 && count(p2, "\"f\":") == 9,
           "DX ≥ 250 km pages: total 34 (every one but Northwood + FT8), 25 then 9"); }
    auto words = [](const char* q) { return gallery::ListView{ 0, gallery::Store::findWords(q), false }; };
    {   const std::string j = s.listJson("", 25, 0, std::string(), 0, 0, 0, words("tokyo"));
        ok(num(j, "total") == 1 && j.find("Tokyo") != std::string::npos, "find \"tokyo\": the Tokyo chart (any case)"); }
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("JMH")), "total") == 1, "find \"JMH\": by call sign");
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("7795")), "total") == 1, "find \"7795\": by frequency");
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("japan")), "total") == 1, "find \"japan\": a WEFAX station's country");
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("14.074")), "total") == 1, "find \"14.074\": the FT8 card by its frequency");
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("pinneberg 3855")), "total") == 30, "find \"pinneberg 3855\": every word, 30");
    ok(num(s.listJson("", 25, 0, std::string(), 0, 0, 0, words("pinneberg 7880")), "total") == 0, "find \"pinneberg 7880\": none");
    {   const gallery::ListView v = words("pinneberg");
        const std::string p2 = s.listJson("", 25, 25, std::string(), 0, 0, 0, v);
        ok(num(p2, "total") == 30 && count(p2, "\"f\":") == 5, "the search's second page: the last 5 of 30"); }
    {   size_t total = 0; uint64_t bytes = 0;
        s.matching("", std::string(), 0, 0, 0, gallery::nowUtc() + 10, 0, &total, &bytes, gallery::ListView{ 2000, {}, false });
        ok(total == 3, "the filtered delete's count sees the DX view (3)");
        const auto names = s.matching("", std::string(), 0, 0, 0, gallery::nowUtc() + 10, 100, &total, nullptr, words("tokyo"));
        ok(total == 1 && names.size() == 1, "…and the search (1 name)"); }
    {   // a line's own "dx" is kept when the place moves (on tour); an older line follows the new place
        s.setHome(40.0, -83.0);   // Ohio
        const std::string j = s.listJson("wefax", 100, 0, std::string(), 0, 0, 0, gallery::ListView{ 0, {}, true });
        ok(j.find("\"dx\":" + std::to_string(bos)) != std::string::npos && j.find("\"dx\":" + std::to_string(tokyo)) == std::string::npos
           && j.find("Tokyo") < j.find("Bangkok"),
           "the place moves (Ohio): Boston keeps its saved " + std::to_string(bos) + " km; the old Tokyo line is measured from Ohio (now furthest)");
        s.setHome(LA, LO); }
    {   const std::string j = s.listJson("", 25, 0);
        ok(j.find("\"total\":36") != std::string::npos && j.find("\"dx\":2000") == std::string::npos && j.find("\"sort\"") == std::string::npos,
           "no view: the list as before (total 36, no dx / sort echoed)"); }
    {   // ★ NDB left out of DX (Stuart 12-04): saved with a place, its card carries no "dx" and never matches the DX key
        const std::string n = add("ndb", 362500, "NDB \xc2\xb7 2026-12-03 \xc2\xb7 131 beacons heard \xc2\xb7 furthest TS 9477 km", T + 50, true);
        ok(s.indexText().find("furthest TS 9477 km\"") != std::string::npos && count(s.indexText(), "\"dx\":") == 33, "an NDB card saved with a place: no \"dx\" written");
        const std::string j = s.listJson("", 25, 0, std::string(), 0, 0, 0, gallery::ListView{ 1000, {}, false });
        ok(j.find(n) == std::string::npos && num(s.listJson("ndb", 25, 0), "total") == 1, "…and DX ≥ 1,000 km leaves it out (it is still listed under NDB)");
        ok(num(s.listJson("", 25, 0), "dxMax") == std::max(tokyo, bkk), "…nor does it raise dxMax (still the furthest chart, " + std::to_string(std::max(tokyo, bkk)) + " km, not the NDB's 9,477)"); }
    rmTree(dir);

    std::printf("STRONGEST FIRST (?sort=snr, 12-13)\n");
    {   const std::string d2 = tmpDir("snr");
        gallery::Store g; g.setDir(d2); g.setLimitBytes(50u << 20);
        const int64_t T2 = gallery::nowUtc() - 3600;
        // ★ each kind's margin over its own need: LRPT needs +4, NAVTEX +6, SSTV 0 — the ranking is by MARGIN
        auto put = [&](const char* kind, const std::string& title, int64_t t, const char* sm, double a) {
            gallery::Meta m; m.kind = kind; m.origin = "background"; m.freqHz = 137900000; m.mode = "nfm"; m.decoder = kind;
            m.title = title; m.utc = t;
            if (sm) { char b[160]; std::snprintf(b, sizeof b, ",\"cq\":{\"v\":1,\"sm\":\"%s\",\"a\":%.1f}", sm, a); m.capJson = b; }
            return g.add(m, "txt", title);
        };
        put("lrpt", "LRPT weak", T2 + 1, "lrpt", 5.0);        // margin  1.0
        put("lrpt", "LRPT strong", T2 + 2, "lrpt", 14.5);     // margin 10.5
        put("wefax", "WEFAX none", T2 + 3, nullptr, 0);       // no record: last
        put("navtex", "NAVTEX mid", T2 + 4, "navtex", 12.0);  // margin  6.0
        put("lrpt", "LRPT strong twin", T2 + 5, "lrpt", 14.5);// margin 10.5, newer: before its twin
        put("sstv", "SSTV low", T2 + 6, "sstv", -2.0);        // margin −2.0
        gallery::ListView sv; sv.sortSnr = true;
        const std::string j = g.listJson("", 25, 0, std::string(), 0, 0, 0, sv);
        const size_t a1 = j.find("LRPT strong twin"), a2 = j.find("LRPT strong\""), a3 = j.find("NAVTEX mid"),
                     a4 = j.find("LRPT weak"), a5 = j.find("SSTV low"), a6 = j.find("WEFAX none");
        ok(a1 < a2 && a2 < a3 && a3 < a4 && a4 < a5 && a5 < a6 && a6 != std::string::npos,
           "best margin first (twins newest first), a negative margin after, no record last");
        ok(j.find("\"sort\":\"snr\"") != std::string::npos && j.find("\"snrSort\":true") != std::string::npos, "…the answer says sort snr, and snrSort:true");
        ok(numLast(j, "total") == 6, "…every item still listed (total 6)");
        const std::string p = g.listJson("", 2, 2, std::string(), 0, 0, 0, sv);
        ok(p.find("NAVTEX mid") != std::string::npos && p.find("LRPT weak") != std::string::npos && p.find("twin") == std::string::npos,
           "page 2 of 2-a-page: the 3rd and 4th strongest");
        const std::string n = g.listJson("", 25, 0);
        ok(n.find("SSTV low") < n.find("NAVTEX mid") && n.find("\"sort\"") == std::string::npos && n.find("\"snrSort\":true") != std::string::npos,
           "no sort: newest first as before, and snrSort:true still offered");
        rmTree(d2); }

    std::printf("ROTATE (?rot=, vibe_gallery_rotate.h — the DWD schedule is sent sideways)\n");
    {   // a 3 × 2 grey picture: 1 2 3 / 4 5 6
        const uint8_t px[6] = { 10, 20, 30, 40, 50, 60 };
        const std::string png = vibe::png::encode(3, 2, 1, px);
        auto px3 = [](const std::string& p, int& w, int& h) { std::vector<uint8_t> rgb; const std::string e = vibelrpt::burn::decodeRgb(p, w, h, rgb);
                                                              std::vector<int> g; if (e.empty()) for (size_t i = 0; i < rgb.size(); i += 3) g.push_back(rgb[i]); return g; };
        std::string err; int w = 0, h = 0;
        const auto r90 = px3(galrot::rotated(png, 90, err), w, h);
        ok(w == 2 && h == 3 && r90 == std::vector<int>({ 40, 10, 50, 20, 60, 30 }), "90° clockwise: 2 × 3, the left column becomes the top row");
        const auto r180 = px3(galrot::rotated(png, 180, err), w, h);
        ok(w == 3 && h == 2 && r180 == std::vector<int>({ 60, 50, 40, 30, 20, 10 }), "180°");
        const auto r270 = px3(galrot::rotated(png, 270, err), w, h);
        ok(w == 2 && h == 3 && r270 == std::vector<int>({ 30, 60, 20, 50, 10, 40 }), "270°");
        const std::string once = galrot::rotated(png, 90, err);
        const std::string four = galrot::rotated(galrot::rotated(galrot::rotated(once, 90, err), 90, err), 90, err);
        ok(px3(four, w, h) == std::vector<int>({ 10, 20, 30, 40, 50, 60 }) && w == 3, "four quarter turns = the picture as saved");
        ok(once.size() > 8 && (uint8_t)once[25] == 0, "a grey chart stays grey (1 channel)");
        ok(galrot::rotated(png, 45, err).empty() && galrot::degOf("45") == 0 && galrot::degOf("270") == 270 && galrot::degOf("") == 0,
           "only 90 / 180 / 270 (anything else is served as saved)");
        ok(galrot::rotated("not a png", 90, err).empty() && !err.empty(), "not our PNG: refused, the original served");
    }
    std::printf("SHIFT + SLANT (?shift=&slant=, vibe_gallery_shift.h — a weak WEFAX chart saved split round its bar)\n");
    {   // a 10 × 3 grey picture, each line 0 1 2 … 9 (+ 100 × line)
        std::vector<uint8_t> px(30);
        for (int y = 0; y < 3; y++) for (int x = 0; x < 10; x++) px[(size_t)y * 10 + x] = (uint8_t)(x + 100 * y);
        const std::string png = vibe::png::encode(10, 3, 1, px.data());
        auto grey = [](const std::string& p, int& w, int& h) { std::vector<uint8_t> rgb; const std::string e = vibelrpt::burn::decodeRgb(p, w, h, rgb);
                                                               std::vector<int> g; if (e.empty()) for (size_t i = 0; i < rgb.size(); i += 3) g.push_back(rgb[i]); return g; };
        std::string err; int w = 0, h = 0;
        const auto s3 = grey(galshift::shifted(png, 3, 0, err), w, h);
        ok(w == 10 && h == 3 && s3[0] == 3 && s3[6] == 9 && s3[7] == 0 && s3[10] == 103 && s3[29] == 202, "SHIFT 3: every line starts 3 px in, the rest wraps round");
        const auto sm = grey(galshift::shifted(png, -2, 0, err), w, h);
        ok(sm[0] == 8 && sm[2] == 0, "a negative shift moves the other way");
        const auto s13 = grey(galshift::shifted(png, 13, 0, err), w, h);
        ok(s13 == s3, "a shift past the width wraps (13 on a 10-px line = 3)");
        const auto k = grey(galshift::shifted(png, 0, 1000, err), w, h);   // 1 px a line
        ok(k[0] == 0 && k[10] == 101 && k[20] == 202, "SLANT 1000 per 1000 lines: line y moved y px");
        std::vector<uint8_t> big((size_t)100 * 2001, 0);
        for (int y = 0; y < 2001; y++) big[(size_t)y * 100] = 255;     // a mark at column 0 on every line
        galshift::apply(big.data(), 100, 2001, 0, -5);                  // −5 px per 1000 lines
        ok(big[0] == 255 && big[(size_t)1000 * 100 + 5] == 255 && big[(size_t)2000 * 100 + 10] == 255, "SLANT −5: line 1000 moved 5 px right, line 2000 10 px");
        ok(galshift::shifted(png, 0, 0, err).empty(), "nothing asked: the original served");
        ok(galshift::shifted("not a png", 4, 0, err).empty() && !err.empty(), "not our PNG: refused, the original served");
        ok(galshift::intOf("120", 8000) == 120 && galshift::intOf("-99999", 8000) == -8000 && galshift::intOf("12x", 8000) == 0 && galshift::intOf("", 300) == 0,
           "the query: whole numbers, clamped; junk = 0");
        const std::string once = galshift::shifted(png, 3, 0, err);
        ok(once.size() > 25 && (uint8_t)once[25] == 0, "a grey chart stays grey (1 channel)");
        const auto both = grey(galrot::rotated(galshift::shifted(png, 3, 0, err), 180, err), w, h);
        ok(w == 10 && h == 3 && both[29] == 3, "shift then ROTATE (the server's order): the turn carries the shift");
    }
    std::printf(fails ? "\n%d FAILED\n" : "\nALL PASSED (0 failed)\n", fails);
    return fails ? 1 : 0;
}
