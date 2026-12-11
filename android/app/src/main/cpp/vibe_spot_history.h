// vibe_spot_history.h — 12-10 THE AMATEUR SPOTS TAB (Stuart 12-10): the gallery's spot SUMMARY cards (digital spots, the CW /
// PSK / RTTY skimmers' — vibe_bgdecode.h Ft8SummaryTap) are no longer listed one by one; the web gallery's AMATEUR SPOTS key
// shows a LIVE readout and one consolidated HISTORY instead. Presentation only: nothing on disk changes.
//
//  • gallery::spotSummaryLine(kind, line) (vibe_gallery.h) — is this index line a summary card (an hourly card or a "last 10 min" standing card)?
//    ft8 and rttyskim hold nothing else; cw and psk also hold a listener's decoded TEXT runs, which stay listed.
//    vibe_gallery.h sets Store::kSpotSum on the row, and gallery.json ?nosum=1 leaves those rows out (the new web only —
//    an older client asks without it and sees the cards as before).
//  • historyJson(store, sinceSec) — the HOURLY cards (never the standing last-10 cards), one row per UTC hour, band and mode
//    label: spots summed, countries the largest card's (a country is counted once per card; two cards on one band in an
//    hour — two radios' runs — cannot be told apart from the titles, so the larger is kept rather than a sum that would
//    count a country twice). From the index lines' titles alone — no item file is read. Bounded: kMaxRows newest.
//    ★★ 12-11 an hour the server's BAND LEDGER holds (vibe_spot_ledger.h) is drawn from the ledger instead: every band it
//    was set to decode that hour, zeros included ("hours"), each band's per-mode counts ("ms"); older hours as above.
//  • liveJson(store, now) — what the server is decoding NOW, from the shared last-10-minute windows every radio's summary
//    tap keeps (<gallery>/.shared/last10-*.state, vibe_bgdecode.h mergeShared: each spot once, whichever radio heard it,
//    rewritten at most once a minute): spots a minute and distinct countries per mode and in all, over the last 10 minutes.
//    The admin page's live line (Meta::liveSpots/liveCountries) is a RUN's running total, not a rate — this is the same
//    spots, read where every radio process can see them. Cached kLiveCacheSec, so many open tabs cost one read.
//    ★★ 12-11 …and by BAND ("bands"): every band the radios are set to decode now (their .bands files, read in the same
//    cached pass), zeros included, in the hours' order — so LIVE is the same table as an hour.
#pragma once
#include "vibe_gallery.h"
#include "vibe_gallery_shared.h"
#include "vibe_spot_report.h"
#include "vibe_spot_ledger.h"   // ★★ 12-11 the hourly band ledger (every band set to decode, zeros included)

#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>

namespace vibe {
namespace spothistory {

static constexpr size_t kMaxRows = 6000, kMaxCards = 12;
static constexpr int64_t kLiveWindowSec = 10 * 60, kLiveCacheSec = 5;

/** The number just before `word` in a title ("222 spots" → 222); -1 when absent. */
inline long numBefore(const std::string& t, const char* word) {
    const size_t p = t.find(word);
    if (p == std::string::npos || p == 0) return -1;
    size_t b = p;
    while (b > 0 && isdigit((unsigned char)t[b - 1])) --b;
    return b == p ? -1 : std::atol(t.substr(b, p - b).c_str());
}

/** The hourly history as JSON: {"rows":[{"h":hour,"b":"20m","m":"FT8+FT4","s":spots,"c":countries,"n":cards,"p":partial,
 *  "fs":[cards],"ms":{per mode},"f","k","o","hz","t": the band-hour's busiest card, so the tab can open it}…],
 *  "hours":[{"h":hour,"bands":[…]}…], "since":…, "more":bool} — newest hour first, a band-hour's rows low → high band.
 *  `sinceSec` 0 = everything kept. */
inline std::string historyJson(const gallery::Store& st, int64_t sinceSec, int64_t now = gallery::nowUtc()) {
    /* ★★ 12-11 ONE ROW A BAND-HOUR (Stuart: "these hourly summaries should show all bands … click the line to expand them to
     *  get the full per mode breakdown"). It was one per (band, mode LABEL), so a band came back once per card — a restart
     *  or a second run starts a new card with its own label. Now the labels are joined (the modes, busiest card's first),
     *  and "fs" lists the band-hour's cards (≤ kMaxCards) so the tab can read their per-mode counts when a row is opened;
     *  f/k/o/hz/t are the BUSIEST card's.
     * ★★ 12-11 (later) THE BAND LEDGER (vibe_spot_ledger.h): an hour the ledger holds is drawn FROM it — every band the
     *  server was set to decode then, zeros included ("hours"), each band's per-mode counts ("ms", no card read). A card of
     *  such an hour the ledger does not name (written by a version before it, inside the hour it was installed) is added
     *  from its title as before, and that row then has no "ms" (the tab reads its cards). Hours before the ledger: the
     *  cards' titles alone, as before. A ledger card the gallery has since dropped is not offered to open. */
    struct Card { std::string f, k; long s = 0; };
    struct Cell { long s = 0, c = 0, top = -1; int n = 0; bool p = false, msOk = true; std::string f, k, o; double hz = 0; int64_t t = 0;
                  std::vector<std::pair<std::string, long>> modes; std::map<std::string, long> ms; std::vector<Card> cards; };
    std::map<std::tuple<int64_t, std::string>, Cell> cells;   // (hour, band)
    const int64_t cutoff = sinceSec > 0 ? now - sinceSec : 0;
    const int64_t fromHour = cutoff ? cutoff - (cutoff % 3600) : 0;   // ★ the hour that holds the cutoff stays
    auto addModes = [](Cell& x, const std::string& md, long n) {
        if (md.empty()) return;
        for (auto& pm : x.modes) if (pm.first == md) { pm.second += n; return; }
        x.modes.emplace_back(md, n);
    };
    auto addCard = [](Cell& x, const std::string& fn, const std::string& kind, long s, const std::string& o, double hz, int64_t t) {
        if (!fn.empty() && x.cards.size() < kMaxCards) x.cards.push_back({ fn, kind, s });
        if (s > x.top) { x.top = s; x.f = fn; x.k = kind; x.o = o; x.hz = hz; x.t = t; }
    };
    // ── the ledger: its hours, their configured bands, and its band-hours ──
    const std::string shared = gallery::sharedday::stateDir(st);
    std::map<int64_t, std::set<std::string>> ledgerBands;    // hour → bands (cfg ∪ figures)
    std::set<std::string> ledgerCards;                       // cards the ledger names (their hour is drawn from it)
    size_t seen = 0; bool more = false;
    spotledger::forEachLine(shared, fromHour, [&](const std::string& l, int64_t h) {
        std::set<std::string>& hb = ledgerBands[h];
        if (l.find("\"cfg\":[") != std::string::npos) { for (const auto& b : spotledger::cfgOf(l)) if (spotreport::bandIndex(b) >= 0) hb.insert(b); return; }
        if (++seen > kMaxRows * 8) { more = true; return; }
        const long s = (long)gallery::lineNum(l, "s");
        std::string band = gallery::lineStr(l, "b");
        if (s <= 0 || band.empty() || band.size() > 8) return;
        hb.insert(band);
        Cell& x = cells[std::make_tuple(h, band)];
        x.s += s; x.c = std::max(x.c, (long)gallery::lineNum(l, "c")); x.n++;
        if (l.find(",\"p\":1") != std::string::npos) x.p = true;
        for (const auto& m : spotledger::modesOf(l)) { x.ms[m.first] += m.second; addModes(x, m.first, m.second); }
        const std::string fn = gallery::lineStr(l, "f"), kind = gallery::lineStr(l, "k"), o = gallery::lineStr(l, "o");
        const int64_t t = (int64_t)gallery::lineNum(l, "t");
        if (!fn.empty()) ledgerCards.insert(fn);
        addCard(x, fn, kind, s, o.empty() ? std::string("background") : o, gallery::lineNum(l, "hz"), t > 0 ? t : h);
    });
    // ── the cards: an hour not in the ledger is drawn from them; in a ledger hour, a card the ledger does not name is added ──
    std::set<std::string> liveCards;
    for (const char* kind : { "ft8", "cw", "psk", "rttyskim" }) {
        st.forEachLive(kind, [&](const std::string& l) {
            if (l.find(",\"s\":\"") != std::string::npos) return;                 // a standing last-10 card: not an hour
            const std::string title = gallery::lineStr(l, "title");
            if (!gallery::spotSummaryLine(kind, l) || !gallery::summaryTitle(title)) return;
            const int64_t t = (int64_t)gallery::lineNum(l, "t");
            if (t <= 0 || (cutoff && t - (t % 3600) + 3600 <= cutoff)) return;
            const std::string fn = gallery::lineStr(l, "f");
            if (ledgerCards.count(fn)) { liveCards.insert(fn); return; }
            if (++seen > kMaxRows * 8) { more = true; return; }
            const long s = numBefore(title, " spot");
            if (s < 0) return;
            const long c = std::max(0L, numBefore(title, " countr"));
            std::string label = title.substr(0, title.find(' '));
            std::string band = spotreport::bandOf(gallery::lineNum(l, "hz"));
            if (band.empty()) band = "other";
            const int64_t h = t - (t % 3600);
            auto lb = ledgerBands.find(h);
            if (lb != ledgerBands.end()) lb->second.insert(band);
            Cell& x = cells[std::make_tuple(h, band)];
            x.s += s; x.c = std::max(x.c, c); x.n++; x.msOk = false;   // ★ a card's title has no per-mode counts
            if (l.find(",\"partial\":true") != std::string::npos) x.p = true;
            for (size_t a = 0; a <= label.size();) {                       // the label's modes, weighted by this card's spots
                size_t e = label.find('+', a); if (e == std::string::npos) e = label.size();
                const std::string md = label.substr(a, e - a); a = e + 1;
                addModes(x, md, s);
            }
            addCard(x, fn, kind, s, gallery::lineStr(l, "o"), gallery::lineNum(l, "hz"), t);
        });
    }
    // ── out: newest hour first; inside an hour, the fixed band order ──
    struct Out { int64_t h; std::string b; const Cell* x; };
    std::vector<Out> outs;
    for (const auto& kv : cells) outs.push_back({ std::get<0>(kv.first), std::get<1>(kv.first), &kv.second });
    std::sort(outs.begin(), outs.end(), [](const Out& a, const Out& b) { return a.h != b.h ? a.h > b.h : spotledger::before(a.b, b.b); });
    std::string o = "{\"rows\":[";
    size_t n = 0;
    int64_t lastHour = 0;
    for (const Out& u : outs) {
        if (n == kMaxRows) { more = true; break; }
        Cell x = *u.x;
        // ★ a ledger card the gallery no longer holds is not offered (its figures stay)
        if (!x.cards.empty() && ledgerBands.count(u.h)) {
            std::vector<Card> keep;
            for (const Card& cd : x.cards) if (!ledgerCards.count(cd.f) || liveCards.count(cd.f)) keep.push_back(cd);
            x.cards.swap(keep);
            if (!x.f.empty() && ledgerCards.count(x.f) && !liveCards.count(x.f)) {
                x.f.clear();
                long best = -1;
                for (const Card& cd : x.cards) if (cd.s > best) { best = cd.s; x.f = cd.f; x.k = cd.k; }
            }
        }
        if (n++) o += ',';
        lastHour = u.h;
        std::stable_sort(x.modes.begin(), x.modes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        std::string label;
        for (const auto& pm : x.modes) label += (label.empty() ? "" : "+") + pm.first;
        std::string fs;
        for (const Card& cd : x.cards) fs += std::string(fs.empty() ? "" : ",") + "{\"f\":\"" + gallery::jsonEsc(cd.f) + "\",\"k\":\"" + cd.k
                                             + "\",\"s\":" + std::to_string(cd.s) + "}";
        o += "{\"h\":" + std::to_string((long long)u.h) + ",\"b\":\"" + gallery::jsonEsc(u.b)
           + "\",\"m\":\"" + gallery::jsonEsc(label) + "\",\"s\":" + std::to_string(x.s) + ",\"c\":" + std::to_string(x.c)
           + ",\"fs\":[" + fs + "]";
        if (x.msOk && !x.ms.empty()) {
            std::string ms;
            for (const auto& pm : x.modes) { const auto it = x.ms.find(pm.first); if (it != x.ms.end()) ms += std::string(ms.empty() ? "" : ",") + "\"" + gallery::jsonEsc(pm.first) + "\":" + std::to_string(it->second); }
            o += ",\"ms\":{" + ms + "}";
        }
        o += ",\"n\":" + std::to_string(x.n) + (x.p ? ",\"p\":true" : "") + ",\"f\":\"" + gallery::jsonEsc(x.f) + "\",\"k\":\"" + x.k
           + "\",\"o\":\"" + gallery::jsonEsc(x.o) + "\",\"hz\":" + std::to_string((long long)std::llround(x.hz)) + ",\"t\":" + std::to_string((long long)x.t) + "}";
    }
    // ── the ledger hours' band lists: the configured bands ∪ every band with figures; the hour still open adds what the radios
    //    are set to decode now (its "cfg" is written when it closes) ──
    o += "],\"hours\":[";
    const int64_t curHour = now - now % 3600;
    std::vector<std::string> nowBands;
    bool nowRead = false;
    size_t hn = 0;
    for (auto it = ledgerBands.rbegin(); it != ledgerBands.rend(); ++it) {
        if (more && n && it->first < lastHour) break;   // ★ no hour older than the rows sent
        std::vector<std::string> v(it->second.begin(), it->second.end());
        if (it->first == curHour) {
            if (!nowRead) { nowBands = spotledger::currentBands(shared, now); nowRead = true; }
            v.insert(v.end(), nowBands.begin(), nowBands.end());
        }
        std::sort(v.begin(), v.end(), spotledger::before);
        v.erase(std::unique(v.begin(), v.end()), v.end());
        if (hn++) o += ',';
        o += "{\"h\":" + std::to_string((long long)it->first) + ",\"bands\":[";
        for (size_t i = 0; i < v.size(); i++) o += std::string(i ? "," : "") + "\"" + gallery::jsonEsc(v[i]) + "\"";
        o += "]}";
    }
    o += "],\"now\":" + std::to_string((long long)now) + (sinceSec > 0 ? ",\"since\":" + std::to_string((long long)sinceSec) : std::string())
       + (more ? ",\"more\":true" : "") + "}";
    return o;
}

/** One spot line of a shared window (t, writer, mode, call, grid, ctry, km, rf, wpm). */
struct LiveTally {
    std::map<std::string, long> spots;
    std::map<std::string, std::set<std::string>> ctry;
    std::set<std::string> all;
    long total = 0;
    int64_t newest = 0;
    void addText(const std::string& text, int64_t now) {
        size_t p = 0;
        while (p < text.size()) {
            size_t e = text.find('\n', p); if (e == std::string::npos) e = text.size();
            const std::vector<std::string> f = gallery::sharedday::splitTabs(text.substr(p, e - p)); p = e + 1;
            if (f.size() != 9) continue;
            const int64_t t = std::atoll(f[0].c_str());
            if (t <= now - kLiveWindowSec || t > now + 60) continue;
            const std::string& m = f[2];
            if (m.empty() || m.size() > 12) continue;
            ++total; spots[m]++;
            newest = std::max(newest, t);
            if (!f[5].empty()) { if (ctry[m].size() < 400) ctry[m].insert(f[5]); if (all.size() < 400) all.insert(f[5]); }
            // ★★ 12-11 …and by BAND, from the spot's own frequency (a line with none is in the totals only)
            const double rf = std::atof(f[7].c_str());
            if (rf > 0) {
                const char* b = spotreport::bandOf(rf);
                const std::string band = *b ? std::string(b) : std::string("other");
                bandSpots[band]++;
                if (!f[5].empty() && bandCtry[band].size() < 400) bandCtry[band].insert(f[5]);
            }
        }
    }
    std::map<std::string, long> bandSpots;
    std::map<std::string, std::set<std::string>> bandCtry;
    /** ★★ 12-11 THE SAME BAND TABLE AS THE HOURS: every band the radios are set to decode now (`cfg`), zeros included, and
     *  any other band spots came in on — 2200m … 10m, then VHF/UHF, then "other". */
    std::string bandsJson(const std::vector<std::string>& cfg) const {
        std::vector<std::string> v(cfg.begin(), cfg.end());
        for (const auto& kv : bandSpots) v.push_back(kv.first);
        std::sort(v.begin(), v.end(), spotledger::before);
        v.erase(std::unique(v.begin(), v.end()), v.end());
        const double mins = kLiveWindowSec / 60.0;
        std::string o = ",\"bands\":[";
        for (size_t i = 0; i < v.size(); i++) {
            const auto s = bandSpots.find(v[i]);
            const auto c = bandCtry.find(v[i]);
            const long n = s == bandSpots.end() ? 0 : s->second;
            o += std::string(i ? "," : "") + "{\"b\":\"" + gallery::jsonEsc(v[i]) + "\",\"perMin\":" + num1(n / mins) + ",\"spots\":" + std::to_string(n)
               + ",\"countries\":" + std::to_string(c == bandCtry.end() ? 0 : c->second.size()) + "}";
        }
        return o + "]";
    }
    static std::string num1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
    std::string json(bool on, const std::vector<std::string>* cfgBands = nullptr) const {
        const double mins = kLiveWindowSec / 60.0;
        std::string o = std::string("{\"on\":") + (on ? "true" : "false") + ",\"windowMin\":" + std::to_string(kLiveWindowSec / 60)
                      + ",\"total\":" + num1(total / mins) + ",\"spots\":" + std::to_string(total)
                      + ",\"countries\":" + std::to_string(all.size()) + ",\"modes\":{";
        bool first = true;
        for (const auto& kv : spots) {
            if (!first) o += ','; first = false;
            const auto c = ctry.find(kv.first);
            o += "\"" + gallery::jsonEsc(kv.first) + "\":{\"perMin\":" + num1(kv.second / mins) + ",\"spots\":" + std::to_string(kv.second)
               + ",\"countries\":" + std::to_string(c == ctry.end() ? 0 : c->second.size()) + "}";
        }
        return o + "}" + (newest ? ",\"newest\":" + std::to_string((long long)newest) : std::string()) + (cfgBands ? bandsJson(*cfgBands) : std::string()) + "}";
    }
};

/** Every shared last-10 window under `dir` (<gallery>/.shared), read lock-free (each is written tmp + rename). */
inline std::string liveJsonFromDir(const std::string& dir, int64_t now) {
    LiveTally t;
    bool on = false;
    if (DIR* dp = dir.empty() ? nullptr : ::opendir(dir.c_str())) {
        while (dirent* e = ::readdir(dp)) {
            const std::string n = e->d_name;
            if (n.rfind("last10-", 0) != 0 || n.size() < 13 || n.compare(n.size() - 6, 6, ".state") != 0) continue;
            const std::string p = dir + "/" + n;
            struct stat sb{};
            if (::stat(p.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode) || now - (int64_t)sb.st_mtime > 2 * kLiveWindowSec) continue;
            on = true;   // ★ a window written lately = a spotting decoder is running (it rewrites once a minute while spots come)
            FILE* f = std::fopen(p.c_str(), "rb");
            if (!f) continue;
            std::string text; char b[8192];
            for (size_t k; (k = std::fread(b, 1, sizeof b, f)) > 0 && text.size() < (4u << 20);) text.append(b, k);
            std::fclose(f);
            t.addText(text, now);
        }
        ::closedir(dp);
    }
    const std::vector<std::string> cfg = spotledger::currentBands(dir, now);   // ★★ 12-11 the bands set to decode now (tiny files, same cache)
    return t.json(on || t.total > 0, &cfg);
}
/** The live readout, cached kLiveCacheSec. */
inline std::string liveJson(const gallery::Store& st, int64_t now = gallery::nowUtc()) {
    static std::mutex m; static int64_t at = 0; static std::string body, forDir;
    const std::string dir = gallery::sharedday::stateDir(st);
    std::lock_guard<std::mutex> lk(m);
    if (body.empty() || dir != forDir || now - at >= kLiveCacheSec || now < at) { body = liveJsonFromDir(dir, now); at = now; forDir = dir; }
    return body;
}

}  // namespace spothistory
}  // namespace vibe
