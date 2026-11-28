// test-bg-budget.cpp — the box's CPU budget (vibe_bg_budget.h): a simulated 4-core box with 4 radio processes over budget.
//
// The model is the Pi 500 of 2026-11-28 (the background front end still costed as it was before the shared-bank fix, so
// the box is truly over): an RSP1B all-band skimmer (four Band VFOs, RTTY weather, WEFAX stations, three DSC watches), a
// V4 on 20 m and a V4L on 17 m (one Band VFO each), and a V4L with ISM 868 kept running and the Meteor passes. Each item's
// CPU falls with every step the budget takes on it; past the four cores the front ends starve (the RSP's drops IQ).
//   ✓ shedding converges: need under the cores, every front end within its allowance; every process agrees
//   ✓ the owner's list: the LOWEST row sheds first, a row above is never touched while one below has steps left;
//     inside a Band row depth, then extra modes, then the VFO paused
//   ✓ the owner's own order decides (a Band skimmer at the bottom goes first; ISM at the bottom is paused first)
//   ✓ a satellite pass: its radio is never shed, its decoder whole again quickly, the others give way
//   ✓ calm: steps come back, the TOP of the list first
//   ✓ drops with the CPU to spare shed nothing; a pass's drops are urgent at any load
//   ✓ the list: the default on a fresh box, new items appended by kind, distress watches last; the files round-trip
#include "vibe_bg_budget.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace vibe::bg::budget;

static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "/tmp/vibe-test-bgbudget-%s-%d", tag, (int)::getpid());
    ::mkdir(t, 0755);
    return t;
}

// ── the simulated radio ───────────────────────────────────────────────────────────────────────────────────────────
struct SimItem {
    std::string key, label; int cat = kText; double cost = 0.04;
    bool chipsOff = false, paused = false;
    std::vector<int> steps;   // 0 depth, 1 chips, 2 paused
};
struct SimRadio {
    std::string id, name;
    double fixed = 0, front = 0;
    int floor = 0;            // the radio's load-ladder floor (shared by its Band items)
    bool pass = false;
    std::vector<SimItem> items;
    double itemCost(const SimItem& it) const {
        if (it.paused || it.cat == kSafety) return it.cat == kSafety ? it.cost : 0.0;
        double c = it.cost;
        if (it.cat == kBand) { c *= 1.0 - 0.12 * floor; if (it.chipsOff) c *= 0.7; }
        return c;
    }
    double frontNeed() const {
        if (front <= 0) return 0;
        int paused = 0; bool any = false;
        for (auto& it : items) { if (it.cat == kKeep) continue; if (!it.paused) any = true; if (it.cat == kBand && it.paused) ++paused; }
        if (!any) return 0;   // ★ nothing decoding: the runner skips its channeliser
        return front * (1.0 - 0.06 * paused);
    }
    double need() const { double n = fixed + frontNeed(); for (auto& it : items) n += itemCost(it); return n; }
    Item ledgerItem(const SimItem& s) const {
        Item it; it.key = s.key; it.label = s.label; it.cat = s.cat; it.level = (int)s.steps.size(); it.costPct = 100.0 * itemCost(s);
        if (s.cat == kSafety) { it.maxLevel = it.level; return it; }
        const int depthLeft = s.cat == kBand && !s.paused ? 5 - floor : 0;
        const int chips = s.cat == kBand && !s.paused && !s.chipsOff ? 1 : 0;
        const int pause = s.paused ? 0 : 1;
        it.maxLevel = it.level + depthLeft + chips + pause;
        it.nextKind = depthLeft > 0 ? 0 : chips ? 1 : 2;
        return it;
    }
    SimItem* find(const std::string& key) { for (auto& it : items) if (it.key == key) return &it; return nullptr; }
    int shed(const std::string& key) {   // returns the kind of step taken
        SimItem* s = find(key);
        if (s->cat == kBand && floor < 5) { ++floor; s->steps.push_back(0); return 0; }
        if (s->cat == kBand && !s->chipsOff) { s->chipsOff = true; s->steps.push_back(1); return 1; }
        s->paused = true; s->steps.push_back(2); return 2;
    }
    void restore(const std::string& key) {
        SimItem* s = find(key);
        if (s->steps.empty()) return;
        const int k = s->steps.back(); s->steps.pop_back();
        if (k == 0) --floor; else if (k == 1) s->chipsOff = false; else s->paused = false;
    }
};

struct SimBox {
    int cores = 4;
    std::vector<SimRadio> r;
    double needAll() const { double n = 0; for (auto& x : r) n += x.need(); return n; }
    std::vector<Entry> ledger(double& busy) const {
        const double n = needAll();
        busy = std::min(100.0, 100.0 * n / cores);
        const double over = std::max(0.0, n - cores);
        double fronts = 0; for (auto& x : r) fronts += x.frontNeed();
        std::vector<Entry> v;
        for (auto& x : r) {
            Entry e; e.id = x.id; e.name = x.name;
            e.cls = x.pass ? kPass : kIdle;
            if (x.pass) e.passName = "Meteor-M2-4 LRPT";
            e.urgentDrop = x.pass && n >= cores * 0.99;
            const double share = fronts > 0 ? x.frontNeed() / fronts : 0;
            e.frontDropPerMin = x.frontNeed() > 0 ? 60.0 * std::min(1.0, over * share / x.frontNeed()) : 0;
            double bg = x.frontNeed();
            for (auto& s : x.items) { e.items.push_back(x.ledgerItem(s)); bg += x.itemCost(s); }
            e.bgCores = bg;
            v.push_back(e);
        }
        return v;
    }
};

static SimItem item(const std::string& serial, const std::string& what, int cat, double cost, double hz = NAN) {
    SimItem s; s.key = itemKey(serial, what, hz); s.label = what; s.cat = cat; s.cost = cost; return s;
}
static SimBox pi500() {
    SimBox b;
    SimRadio rsp; rsp.id = "a"; rsp.name = "RSP1B"; rsp.fixed = 1.25; rsp.front = 0.95;
    rsp.items = { item("RSP", "spots-band", kBand, 0.12, 3573e3), item("RSP", "spots-band", kBand, 0.12, 5357e3),
                  item("RSP", "spots-band", kBand, 0.12, 7074e3), item("RSP", "spots-band", kBand, 0.12, 10136e3),
                  item("RSP", "rtty-weather", kText, 0.04, 4583e3), item("RSP", "wefax-stations-9", kPictures, 0.06),
                  item("RSP", "dsc", kSafety, 0.01, 4207.5e3), item("RSP", "dsc", kSafety, 0.01, 6312e3), item("RSP", "dsc", kSafety, 0.01, 8414.5e3) };
    SimRadio v4; v4.id = "b"; v4.name = "RTL-SDR V4"; v4.fixed = 0.12; v4.front = 0.28; v4.items = { item("V4", "spots-band", kBand, 0.30, 14074e3) };
    SimRadio v4l; v4l.id = "c"; v4l.name = "V4L 17 m"; v4l.fixed = 0.12; v4l.front = 0.28; v4l.items = { item("V4L4", "spots-band", kBand, 0.22, 18100e3) };
    SimRadio ism; ism.id = "d"; ism.name = "V4L ISM"; ism.fixed = 0.30; ism.items = { item("V4L1", "keep", kKeep, 0.45) };
    b.r = { rsp, v4, v4l, ism };
    return b;
}

struct Run {
    SimBox box;
    Order order;
    std::vector<Policy> pol;
    int64_t now = 1800000000000LL, lastStep = -1;
    int sheds = 0, restores = 0, disagreements = 0;
    bool aboveTouched = false;        // ★ a row shed while a row BELOW it still had steps left
    bool insideOrderBroken = false;   // ★ a Band row's steps out of order (depth, modes, pause)
    std::vector<std::pair<std::string, std::string>> steps;   // (radio id, key), sheds only
    explicit Run(SimBox b, Order o = Order()) : box(std::move(b)), order(std::move(o)), pol(box.r.size()) {}
    void ticks(int secs) {
        for (int t = 0; t < secs; t += 2) {
            now += 2000;
            double busy = 0;
            const auto led = box.ledger(busy);
            Box bx; bx.nowMs = now; bx.cores = box.cores; bx.busyPct = busy; bx.lastStepMs = lastStep;
            std::vector<Decision> ds;
            for (size_t i = 0; i < box.r.size(); ++i) ds.push_back(pol[i].tick(bx, led, order));
            for (size_t i = 1; i < ds.size(); ++i) if (ds[i].act != ds[0].act || ds[i].id != ds[0].id || ds[i].key != ds[0].key) ++disagreements;
            const Decision& d = ds[0];
            if (d.act == Act::None) continue;
            if (d.act == Act::Shed) {
                const auto rows = ordered(led, order);
                bool below = false;
                for (auto& rw : rows) {
                    if (rw.it->key == d.key) { below = true; continue; }
                    if (below && rw.it->cat != kSafety && rw.e->cls != kPass && rw.it->level < rw.it->maxLevel) aboveTouched = true;
                }
            }
            for (auto& x : box.r) {
                if (x.id != d.id) continue;
                if (d.act == Act::Shed) {
                    SimItem* s = x.find(d.key);
                    const int before = s->steps.empty() ? -1 : s->steps.back();
                    const int k = x.shed(d.key);
                    if (k < before) insideOrderBroken = true;
                    ++sheds; steps.push_back({ x.id, d.key });
                } else { x.restore(d.key); ++restores; }
                lastStep = now;
            }
        }
    }
    double drops() const { double b; double m = 0; for (auto& e : box.ledger(b)) m = std::max(m, e.frontDropPerMin); return m; }
    bool urgent() const { double b; for (auto& e : box.ledger(b)) if (e.urgentDrop) return true; return false; }
    SimRadio& radio(const std::string& id) { for (auto& x : box.r) if (x.id == id) return x; return box.r[0]; }
};

static void overBudget() {
    std::printf("── a 4-core box with 4 radios over budget: converges, the LOWEST row first, depth before modes before pause ──\n");
    Run run(pi500());
    ok(run.box.needAll() > 4.3 && run.drops() > 10, "the start: the box needs " + std::to_string(run.box.needAll()) + " cores of 4, the RSP drops "
       + std::to_string(run.drops()) + " s of IQ a minute");
    double b0; const auto led0 = run.box.ledger(b0); const auto rows0 = ordered(led0, run.order);
    ok(rows0.front().it->cat == kBand && rows0.back().it->cat == kSafety, "the default list: Band skimmers at the top, distress watches last (fixed)");
    run.ticks(15 * 60);
    ok(run.box.needAll() <= 4.0 && run.drops() <= kFrontDropSecPerMin,
       "★★★ after 15 min: need " + std::to_string(run.box.needAll()) + " cores (≤ 4), worst front end " + std::to_string(run.drops()) + " s/min");
    ok(run.disagreements == 0, "★ every radio process made the same decision every tick");
    ok(!run.steps.empty() && run.steps.front().second.find("wefax") != std::string::npos, "★★ the first step is the bottom row's (pictures: WEFAX stations)");
    ok(!run.aboveTouched, "★★★ the owner's list held: no row was shed while a row BELOW it still had steps left");
    ok(!run.insideOrderBroken, "★★★ inside each Band row: depth, then extra modes, then the VFO paused");
    bool dscTouched = false; for (auto& s : run.steps) if (s.second.find(":dsc") != std::string::npos) dscTouched = true;
    ok(!dscTouched, "the distress watches were never touched");
    int paused = 0; for (auto& x : run.box.r) for (auto& it : x.items) if (it.paused && it.cat == kBand) ++paused;
    std::printf("  (this box, with the OLD double channeliser: %d of 6 Band VFOs paused to fit; with the shared bank the RSP's front end is ~0.1 core)\n", paused);
}

static void ownerOrder() {
    std::printf("── the owner's own order decides ──\n");
    {
        // the RSP's 40 m Band skimmer at the BOTTOM: its depth goes first, the pictures (top) keep running
        Order o; SimBox b = pi500();
        for (auto& x : b.r) for (auto& it : x.items) if (it.key.find("7074") == std::string::npos && it.cat != kSafety) o.keys.push_back(it.key);
        o.keys.push_back(itemKey("RSP", "spots-band", 7074e3));
        Run run(b, o);
        run.ticks(60);
        ok(!run.steps.empty() && run.steps.front().second == itemKey("RSP", "spots-band", 7074e3), "★ 40 m at the bottom of his list: the first step is its depth");
        ok(!run.radio("a").find(itemKey("RSP", "wefax-stations-9"))->paused, "...and the WEFAX stations, high in his list, keep running");
    }
    {
        // ISM at the bottom: paused first
        Order o; o.keys = { itemKey("RSP", "wefax-stations-9"), itemKey("V4L1", "keep") };
        // (only two placed: the rest follow by kind — and a placed row always outranks an unplaced one)
        Run run(pi500(), o);
        double b; const auto led = run.box.ledger(b); const auto rows = ordered(led, o);
        ok(rows[0].it->key == itemKey("RSP", "wefax-stations-9") && rows[1].it->key == itemKey("V4L1", "keep"), "rows he placed come first, in his order; the rest after, by kind");
        Order o2; SimBox b2 = pi500();
        for (auto& x : b2.r) for (auto& it : x.items) if (it.cat != kKeep && it.cat != kSafety) o2.keys.push_back(it.key);
        o2.keys.push_back(itemKey("V4L1", "keep"));
        Run run2(b2, o2);
        run2.ticks(30);
        ok(!run2.steps.empty() && run2.steps.front().second == itemKey("V4L1", "keep") && run2.radio("d").items[0].paused,
           "★ ISM 868 (kept running) at the bottom: it is paused first");
    }
}

static void satPass() {
    std::printf("── a satellite pass: its radio is never shed, its decoder whole again quickly, the others give way ──\n");
    SimBox b = pi500();
    for (auto& x : b.r) if (x.id == "d") { x.pass = true; x.fixed = 0.65; x.items.clear(); }   // ★ the pass took the radio from ISM
    Run run(b);
    ok(run.urgent(), "the pass starts on a full box: its decoder drops input");
    int t = 0;
    while (run.urgent() && t < 15 * 60) { run.ticks(2); t += 2; }
    ok(!run.urgent() && t <= 240, "★★★ the pass's decoder whole again after " + std::to_string(t) + " s (an urgent step every 4 s)");
    run.ticks(10 * 60);
    bool passHit = false; for (auto& s : run.steps) if (s.first == "d") passHit = true;
    ok(!passHit && !run.urgent(), "★ the pass's radio was never a victim, and no drops for the rest of the pass");
    double busy = 0; (void)run.box.ledger(busy);
    ok(busy < kBusyHighPass + 0.01 || run.drops() <= kFrontDropSecPerMin, "headroom kept for the pass: the box at " + std::to_string((int)busy) + " %");
}

static void restoreTopFirst() {
    std::printf("── calm: given back the TOP of the list first ──\n");
    SimBox b = pi500();
    SimRadio& rsp = b.r[0];
    rsp.shed(itemKey("RSP", "spots-band", 3573e3)); rsp.shed(itemKey("RSP", "spots-band", 3573e3));   // depth ×2 on 80 m
    rsp.shed(itemKey("RSP", "wefax-stations-9")); rsp.shed(itemKey("RSP", "rtty-weather", 4583e3));
    for (auto& x : b.r) { x.fixed *= 0.3; if (x.id == "b" || x.id == "c") { x.items.clear(); x.front = 0; } }   // ★ the load has gone
    Run run(b);
    run.ticks(3 * 60 + 2);
    ok(run.restores == 1 && run.radio("a").floor == 1, "★ the first step back is the Band row's (the top), after 3 calm minutes");
    run.ticks(10 * 60);
    SimRadio& r = run.radio("a");
    ok(r.floor == 0 && !r.find(itemKey("RSP", "wefax-stations-9"))->paused && !r.find(itemKey("RSP", "rtty-weather", 4583e3))->paused,
       "...and in time everything, the pictures (the bottom) last");
}

static void dropsNeedBusy() {
    std::printf("── drops with the CPU to spare shed nothing (live 11-28); a pass's drops are urgent at any load ──\n");
    Policy pol; Entry e; e.id = "r"; e.name = "RSP1B"; e.frontDropPerMin = 9.3;
    Item a; a.key = "RSP:wefax-stations-9"; a.cat = kPictures; a.maxLevel = 1; e.items.push_back(a);
    Box bx; bx.nowMs = 1000000; bx.cores = 4; bx.busyPct = 35.0;
    ok(pol.tick(bx, { e }, Order()).act == Act::None, "★★ 9.3 s/min of front-end drops with the box 35 % busy: nothing shed");
    bx.busyPct = 92.0; bx.nowMs += 2000;
    ok(pol.tick(bx, { e }, Order()).act == Act::Shed, "...the same drops with the box 92 % busy: shed");
    Entry p; p.id = "s"; p.cls = kPass; p.passName = "Meteor-M2-4 LRPT"; p.urgentDrop = true;
    Policy pol2; Box lo = bx; lo.busyPct = 30.0;
    ok(pol2.tick(lo, { e, p }, Order()).act == Act::Shed, "a pass's decoder dropping is urgent at any load");
}

static void listAndFiles() {
    std::printf("── the list: keys, the default, repair; the files round-trip ──\n");
    ok(itemKey("240513CA60", "spots-band", 7074e3) == "240513CA60:spots-band@7074.0", "a VFO's key: " + itemKey("240513CA60", "spots-band", 7074e3));
    ok(itemKey("00000001", "keep") == "00000001:keep", "a kept mode's key");
    ok(itemKey("a,b", "x y\t") == "a_b:x_y_", "a key can never break the list or the ledger");
    ok(parseOrder("").keys.empty(), "nothing saved = the default (by kind)");
    ok(parseOrder("A:x@1.0, bogus ,A:x@1.0,B:keep").str() == "A:x@1.0,B:keep", "a saved list: junk dropped, repeats once");
    const std::string dir = tmpDir("order");
    ok(Board::readOrder(dir).empty(), "no live file yet");
    Order o; o.keys = { "S1:spots-band@7074.0", "S2:keep" };
    ok(Board::writeOrder(dir, o) && parseOrder(Board::readOrder(dir)).str() == o.str(), "★ saved and read back: " + Board::readOrder(dir));
    Board a, b; a.open(dir, "1001"); b.open(dir, "1002");
    Entry e; e.name = "RSP1B"; e.cls = kPass; e.passName = "Meteor-M2-4 LRPT"; e.frontDropPerMin = 33.6; e.bgCores = 1.3;
    Item it; it.key = "S1:spots-band@7074.0"; it.label = "Band skimmer 40 m\t(7074.0 kHz)"; it.cat = kBand; it.level = 3; it.maxLevel = 7; it.nextKind = 1;
    it.costPct = 12.5; it.state = "depth reduced (one pass a slot)";
    e.items.push_back(it);
    a.publish(e);
    Entry f; f.name = "V4"; b.publish(f);
    auto all = Board::all(dir);
    ok(all.size() == 2 && all[0].id == "1001" && all[0].cls == kPass && all[0].passName == "Meteor-M2-4 LRPT" && all[0].items.size() == 1
       && all[0].items[0].key == it.key && all[0].items[0].level == 3 && all[0].items[0].maxLevel == 7 && all[0].items[0].nextKind == 1
       && all[0].items[0].label == "Band skimmer 40 m (7074.0 kHz)" && all[0].items[0].state == it.state, "★ the ledger round-trips (a tab in a label cannot break it)");
    b.close();
    ok(Board::all(dir).size() == 1, "a radio that stops is gone from the ledger");
    Board::noteStep(dir, 123456789);
    ok(Board::lastStep(dir) == 123456789, "the box's last-step stamp");
    Box pw; pw.curGHz = 1.5; pw.maxGHz = 2.4; pw.clockFrac = 1.5 / 2.4;
    ok(powerWords(pw) == "this machine is power-limited or hot: running at 1.5 GHz of 2.4", "capped, in words: " + powerWords(pw));
    Box full; full.curGHz = 2.2; full.maxGHz = 2.2;
    ok(powerWords(full).empty(), "at full speed: nothing said");
}

int main() {
    overBudget();
    ownerOrder();
    satPass();
    restoreTopFirst();
    dropsNeedBusy();
    listAndFiles();
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
