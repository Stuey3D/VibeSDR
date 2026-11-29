// test-mesh-gallery.cpp — THE MESH NETWORKS' PUBLIC MESSAGES IN THE GALLERY (b98, vibe_mesh_gallery.h), below the server,
// on a fake clock. Stuart 2026-11-28: "store these public messages in a time stamped list in the gallery split every hour.
// same with the other mesh network public channel messages."
//
// ★★ WHAT THIS PINS:
//    · NEVER A WRITE PER MESSAGE: nothing on disk until a minute has passed (or 8 KB); flush() writes what is held.
//    · ONE ITEM PER NETWORK PER UTC HOUR: the turn of the hour starts a new item; an hour with nothing heard has none;
//      MeshCore and Meshtastic are separate items; the title "MeshCore public · 14:00–15:00 UTC · 3 messages", the index's
//      "mnet" / "mn" / "mx", the slot, the download name.
//    · UTC BOUNDARIES across the clock change (Europe/London, BST starts 2026-03-29 01:00 UTC): every item is one UTC hour.
//    · A RESTART: the open hour is found again and appended to; its count carries on.
//    · ONE LOG PER SERVER: two radio processes (two Stores on one directory) write ONE item; the same message heard by both
//      (other SNR, other hops) is one line — also across the turn of the hour; the same text 20 minutes on is a new one.
//    · ★★★ PUBLIC ONLY: through the real vibelora::MeshTable → DayLog chain, a LoRa APRS message to a callsign and a MeshCom
//      message to a callsign (both shown in the live list) are NOT stored; a broadcast is.
//    · THE CAP (measured on the Pi 500: busiest hour 58): 600 in an hour → 500 lines, a note, "100 more not stored" and
//      "mx":100; and by BYTES — the longest lines stop at 256 KB.
//    · THE SWITCH: off ("lora-meshlog" in the list) → nothing kept. Origin: background then a listener → "both".
//   clang++ -std=c++17 -O2 -I android/app/src/main/cpp -o /tmp/test-mesh-gallery vibeserver/test-mesh-gallery.cpp -lpthread
#include "vibe_ism_service.h"
#include "vibe_ism_gallery.h"
#include "vibe_lora_track.h"
#include "vibe_mesh_gallery.h"

#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); (c ? passes : fails)++; }

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/meshgal-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static std::string slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static std::vector<std::string> files(const std::string& dir) {
    std::vector<std::string> v;
    if (DIR* d = opendir(dir.c_str())) { while (dirent* e = readdir(d)) { std::string n = e->d_name; if (n[0] != '.' && n != "index.jsonl") v.push_back(n); } closedir(d); }
    return v;
}
static std::string everything(const std::string& dir) { std::string all; for (auto& f : files(dir)) all += slurp(dir + "/" + f) + "\n"; return all; }
static int countOf(const std::string& s, const std::string& w) { int n = 0; for (size_t p = 0; (p = s.find(w, p)) != std::string::npos; p += w.size()) ++n; return n; }
static void rmrf(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }

/** The live items of kind meshlog, oldest first, each as its index line. */
static std::vector<std::string> items(gallery::Store& st) {
    std::vector<std::string> v;
    const std::string idx = st.indexText();
    size_t p = 0;
    while (p < idx.size()) {
        size_t e = idx.find('\n', p); if (e == std::string::npos) e = idx.size();
        const std::string l = idx.substr(p, e - p);
        if (gallery::lineStr(l, "k") == "meshlog") v.push_back(l);
        p = e + 1;
    }
    return v;
}
static std::string bodyOf(gallery::Store& st, const std::string& line) { std::string b; st.readItem(gallery::lineStr(line, "f"), b); return b; }
static int msgLines(const std::string& body) {
    int n = 0; size_t p = 0; meshgal::Parsed q;
    while (p < body.size()) { size_t e = body.find('\n', p); if (e == std::string::npos) e = body.size(); if (meshgal::parseLine(body.substr(p, e - p), q)) ++n; p = e + 1; }
    return n;
}
static vibeism::MeshText mc(const std::string& from, const std::string& text, int hops = 0, double snr = 7.5) {
    vibeism::MeshText m; m.net = "meshcore"; m.channel = "Public"; m.from = from; m.text = text; m.hops = hops;
    m.route = hops > 0 ? "a3 9f" : ""; m.snr = snr; m.level = -42; m.freqHz = 869.525e6; return m;
}
static vibeism::MeshText mt(const std::string& from, const std::string& text) {
    vibeism::MeshText m; m.net = "meshtastic"; m.channel = "LongFast"; m.from = from; m.node = "!a1b2c3d4"; m.text = text; m.hops = 1;
    m.snr = -3.25; m.freqHz = 869.525e6; return m;
}
struct Box {   // one "radio process": its own Store (own cache) on the shared gallery directory, and its HourLog
    gallery::Store st;
    std::unique_ptr<meshgal::HourLog> log;
    Box(const std::string& dir, int64_t* clk, bool* on = nullptr) {
        st.setDir(dir); st.setLimitBytes(50ull << 20);
        meshgal::HourLog::Options o; o.clock = [clk] { return *clk; };
        if (on) o.on = [on] { return *on; };
        log.reset(new meshgal::HourLog(st, o));
    }
};

int main() {
    std::printf("test-mesh-gallery — the mesh networks' public messages, an item per network per UTC hour\n");
    setenv("TZ", "Europe/London", 1); tzset();   // ★ the server's local zone must never shape an hour
    const int64_t H14 = 20785LL * 86400 + 14 * 3600;   // 2026-11-28 14:00:00 UTC
    // ── 1. the buffer, the title, the index ────────────────────────────────────────────────────────────────────────
    {
        std::printf(" the RAM buffer, the line, the title\n");
        const std::string dir = tmpDir("buf");
        int64_t clk = H14 + 3 * 60 + 12;
        Box b(dir, &clk);
        b.log->add(mc("Alice", "hello from the hill"), "background", "Profile 1");
        clk += 5; b.log->add(mc("Bob", "a \xc2\xb7 dot inside", 2), "background");
        clk += 5; b.log->add(mt("Carol", "LongFast check"), "background");
        b.log->tick();
        ok(items(b.st).empty() && b.log->pending() == 3, "nothing on disk before a minute has passed (3 held)");
        clk += 60; b.log->tick();
        auto v = items(b.st);
        ok(v.size() == 2 && b.log->pending() == 0, "a minute on: ONE append — one item per network (" + std::to_string(v.size()) + ")");
        std::string mcl, mtl; for (auto& l : v) (gallery::lineStr(l, "mnet") == "meshcore" ? mcl : mtl) = l;
        ok(gallery::lineStr(mcl, "title") == "MeshCore public \xc2\xb7 14:00\xe2\x80\x93" "15:00 UTC \xc2\xb7 2 messages", "the title: " + gallery::lineStr(mcl, "title"));
        ok(gallery::lineNum(mcl, "mn") == 2 && gallery::lineNum(mcl, "mx") == 0 && gallery::lineStr(mcl, "s") == "meshlog-meshcore-2026-11-28-14"
           && gallery::lineNum(mcl, "t") == H14 && gallery::lineStr(mcl, "o") == "background", "the index: mnet / mn / mx, the slot, listed at the hour's start, BACKGROUND");
        ok(gallery::lineStr(mcl, "dn") == "MeshCore public 2026-11-28 1400 UTC.txt", "the download name: " + gallery::lineStr(mcl, "dn"));
        const std::string body = bodyOf(b.st, mcl);
        ok(body.find("14:03:12 \xc2\xb7 Public \xc2\xb7 Alice \xc2\xb7 - \xc2\xb7 0 \xc2\xb7 - \xc2\xb7 7.5 \xc2\xb7 -42 \xc2\xb7 869.525 \xc2\xb7 hello from the hill\n") != std::string::npos,
           "the line: time · channel · sender · id · hops · route · SNR · level · MHz · text");
        meshgal::Parsed q; bool found = false;
        size_t p = body.find("14:03:17"); if (p != std::string::npos) found = meshgal::parseLine(body.substr(p, body.find('\n', p) - p), q);
        ok(found && q.text == "a \xc2\xb7 dot inside" && q.from == "Bob", "a \" · \" inside a message is still the message (the last field)");
        ok(msgLines(bodyOf(b.st, mtl)) == 1 && bodyOf(b.st, mtl).find("!a1b2c3d4") != std::string::npos, "Meshtastic: its own item, the sender's id kept");
        ok(body.find("Direct and private messages are never decoded") != std::string::npos, "the head says what is (and is not) kept");
        rmrf(dir);
    }
    // ── 2. the hour turns; an empty hour has no item ────────────────────────────────────────────────────────────────
    {
        std::printf(" the turn of the hour, an empty hour\n");
        const std::string dir = tmpDir("roll");
        int64_t clk = H14 + 59 * 60 + 50;
        Box b(dir, &clk);
        b.log->add(mc("Alice", "just before three"), "live");
        clk = H14 + 3600 + 10;
        b.log->add(mc("Alice", "just after three"), "live");
        ok(items(b.st).size() == 1, "the turn: the old hour is written at once when the next hour's first message arrives");
        clk += 61; b.log->tick();
        clk = H14 + 3 * 3600 + 30;   // 17:00 — nothing at 16:00
        b.log->add(mc("Dave", "after a quiet hour"), "live");
        clk += 61; b.log->tick();
        auto v = items(b.st);
        std::string slots; for (auto& l : v) slots += gallery::lineStr(l, "s").substr(28) + " ";
        ok(v.size() == 3 && slots == "14 15 17 ", "items for 14:00, 15:00 and 17:00 only — the empty 16:00 has none (" + slots + ")");
        ok(msgLines(bodyOf(b.st, v[0])) == 1 && msgLines(bodyOf(b.st, v[1])) == 1, "each message in its own hour");
        rmrf(dir);
    }
    // ── 3. UTC across the clock change ──────────────────────────────────────────────────────────────────────────────
    {
        std::printf(" UTC hours across the clock change (BST starts 2026-03-29 01:00 UTC)\n");
        const std::string dir = tmpDir("dst");
        const int64_t D = 20541LL * 86400;   // 2026-03-29 00:00 UTC
        int64_t clk = D + 30 * 60;
        Box b(dir, &clk);
        for (int64_t t : { D + 30 * 60, D + 59 * 60 + 59, D + 3600, D + 3600 + 1800, D + 7200 + 60 }) { clk = t; b.log->add(mc("Eve", "t" + std::to_string(t)), "live"); }
        b.log->flush();
        auto v = items(b.st);
        std::string t; for (auto& l : v) t += gallery::lineStr(l, "title").substr(19, 13) + "|";
        ok(v.size() == 3, "three UTC hours, three items (" + std::to_string(v.size()) + ")");
        ok(t == "00:00\xe2\x80\x93" "01:00|01:00\xe2\x80\x93" "02:00|02:00\xe2\x80\x93" "03:00|", "each exactly one UTC hour, never 0 or 2 (" + t + ")");
        ok(msgLines(bodyOf(b.st, v[0])) == 2 && msgLines(bodyOf(b.st, v[1])) == 2 && msgLines(bodyOf(b.st, v[2])) == 1, "the messages by UTC hour: 2 · 2 · 1");
        rmrf(dir);
    }
    // ── 4. a restart ────────────────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf(" a restart\n");
        const std::string dir = tmpDir("restart");
        int64_t clk = H14 + 600;
        {
            Box a(dir, &clk);
            a.log->add(mc("Alice", "one"), "background"); a.log->add(mc("Bob", "two"), "background");
        }   // ★ the process ends (a clean shutdown writes what is held)
        clk = H14 + 1800;
        Box b(dir, &clk);
        b.log->add(mc("Carol", "three"), "background");
        b.log->flush();
        auto v = items(b.st);
        ok(v.size() == 1 && msgLines(bodyOf(b.st, v[0])) == 3, "the open hour is found again and APPENDED to (one item, 3 lines)");
        ok(gallery::lineNum(v[0], "mn") == 3 && gallery::lineStr(v[0], "title").find("3 messages") != std::string::npos, "its count carries on: 3");
        rmrf(dir);
    }
    // ── 5. one log per server: two radios ───────────────────────────────────────────────────────────────────────────
    {
        std::printf(" two radios, one log\n");
        const std::string dir = tmpDir("tworadio");
        int64_t clk = H14 + 1200;
        Box a(dir, &clk), b(dir, &clk);
        a.log->add(mc("Alice", "heard by both", 0, 9.0), "background");
        a.log->flush();
        clk += 3;
        b.log->add(mc("Alice", "heard by both", 2, -4.0), "live");   // the relayed copy, on the other radio
        b.log->add(mc("Bob", "only radio B"), "live");
        b.log->flush();
        auto v = items(a.st);
        ok(v.size() == 1, "ONE item for the hour, whichever radio heard it");
        const std::string body = v.empty() ? "" : bodyOf(a.st, v[0]);
        ok(msgLines(body) == 2 && countOf(body, "heard by both") == 1, "the same message from two radios is ONE line (2 lines)");
        ok(body.find("\xc2\xb7 0 \xc2\xb7 - \xc2\xb7 9.0") != std::string::npos, "…and it is the first radio's line (first-hand, 9 dB)");
        ok(!v.empty() && gallery::lineNum(v[0], "mn") == 2 && gallery::lineStr(v[0], "o") == "both", "the shared count (2) and origin (both)");
        clk += 20 * 60;
        b.log->add(mc("Alice", "heard by both"), "live");
        b.log->flush();
        ok(msgLines(bodyOf(a.st, items(a.st)[0])) == 3, "the same text 20 minutes on is a new message");
        // across the hour's turn
        clk = H14 + 3600 - 2;
        a.log->add(mc("Zed", "on the stroke of three"), "background"); a.log->flush();
        clk = H14 + 3600 + 2;
        b.log->add(mc("Zed", "on the stroke of three"), "live"); b.log->flush();
        auto w = items(a.st);

        ok(w.size() == 1, "…and a message one radio heard at 14:59:58 and the other at 15:00:02 makes no 15:00 item of its own");
        rmrf(dir);
    }
    // ── 6. ★★★ public only, through the real list → the gallery ─────────────────────────────────────────────────────
    {
        std::printf(" public only (vibelora::MeshTable → DayLog → the hourly log)\n");
        const std::string dir = tmpDir("public");
        int64_t clk = H14 + 300;
        gallery::Store st; st.setDir(dir); st.setLimitBytes(50ull << 20);
        meshgal::HourLog::Options mo; mo.clock = [&clk] { return clk; };
        auto mesh = std::make_shared<meshgal::HourLog>(st, mo);
        ismgal::DayLog::Options o; const vibeism::Band* band = vibeism::bandById("868");
        o.bandId = band->id; o.bandName = band->name; o.bandHz = band->centreHz; o.origin = "live"; o.clock = [&clk] { return clk; }; o.mesh = mesh;
        auto day = std::make_shared<ismgal::DayLog>(st, o);
        vibelora::MeshTable tab;
        auto feed = [&](const vibelora::Msg& m) {
            std::vector<vibelora::Event> ev; std::vector<vibelora::Fix> fx; std::vector<vibelora::PubText> pt;
            tab.accept(m, double(clk), &ev, &fx, &pt);
            for (const auto& p : pt) { vibeism::MeshText x; x.net = p.net; x.channel = p.channel; x.from = p.from; x.node = p.node; x.text = p.text;
                                       x.hops = p.hops; x.route = p.route; x.snr = p.snr; x.level = p.level; x.freqHz = p.freqHz; day->meshText(x); }
            clk += 2;
        };
        vibelora::Msg aprsDm; aprsDm.proto = "loraaprs"; aprsDm.node = "M0ABC-7"; aprsDm.what = "message"; aprsDm.text = "SECRET-APRS-DM meet at 6";
        aprsDm.channel = "G4XYZ"; aprsDm.from = "M0ABC-7"; aprsDm.broadcast = false; aprsDm.freqHz = 433.775e6;
        vibelora::Msg comDm; comDm.proto = "meshcom"; comDm.node = "OE1ABC-1"; comDm.what = "text"; comDm.text = "SECRET-MESHCOM-DM to you";
        comDm.channel = "DL1XYZ"; comDm.from = "OE1ABC-1"; comDm.broadcast = false; comDm.freqHz = 433.175e6;
        vibelora::Msg priv; priv.proto = "meshtastic"; priv.node = "!0badc0de"; priv.what = "private"; priv.privateCh = true; priv.freqHz = 869.525e6;
        vibelora::Msg privText = priv; privText.text = "SECRET-PRIVATE-CHANNEL"; privText.broadcast = true;   // ★ belt and braces: even if text slipped through
        vibelora::Msg pub; pub.proto = "meshtastic"; pub.node = "!a1b2c3d4"; pub.what = "text"; pub.text = "PUBLIC hello LongFast";
        pub.channel = "LongFast"; pub.broadcast = true; pub.hopStart = 3; pub.hopLimit = 1; pub.snrDb = 4.5f; pub.levelDb = -51; pub.freqHz = 869.525e6;
        vibelora::Msg bln; bln.proto = "loraaprs"; bln.node = "M0ABC-7"; bln.what = "bulletin"; bln.text = "PUBLIC bulletin: net tonight";
        bln.channel = "BLN1"; bln.from = "M0ABC-7"; bln.broadcast = true; bln.freqHz = 433.775e6;
        for (const auto* m : { &aprsDm, &comDm, &priv, &privText, &pub, &bln }) feed(*m);
        const std::string list = tab.msgsJson(double(clk));
        ok(list.find("SECRET-APRS-DM") != std::string::npos && list.find("SECRET-MESHCOM-DM") != std::string::npos,
           "the live list still shows the amateur messages addressed to a callsign (as it always has)");
        clk += 61; day->tick(); day->finish();
        const std::string all = everything(dir) + st.indexText();
        ok(all.find("SECRET-APRS-DM") == std::string::npos && all.find("SECRET-MESHCOM-DM") == std::string::npos && all.find("SECRET-PRIVATE") == std::string::npos,
           "★★★ a message to a callsign, or on a private channel, is in NO hourly log");
        auto v = items(st);
        std::string nets; for (auto& l : v) nets += gallery::lineStr(l, "mnet") + " ";
        ok(v.size() == 2 && nets.find("meshtastic") != std::string::npos && nets.find("loraaprs") != std::string::npos, "the broadcasts are kept: Meshtastic, a LoRa APRS bulletin (" + nets + ")");
        std::string mtb; for (auto& l : v) if (gallery::lineStr(l, "mnet") == "meshtastic") mtb = bodyOf(st, l);
        ok(mtb.find("LongFast \xc2\xb7 !a1b2c3d4 \xc2\xb7 !a1b2c3d4 \xc2\xb7 2 \xc2\xb7 - \xc2\xb7 4.5 \xc2\xb7 -51 \xc2\xb7 869.525 \xc2\xb7 PUBLIC hello LongFast") != std::string::npos,
           "hops (hop start − hop limit), SNR and level from the frame");
        feed(pub); day = nullptr; mesh->flush();
        ok(countOf(everything(dir), "PUBLIC hello LongFast") == 1, "a flood's relayed copy (the list folds it) is not a second line");
        rmrf(dir);
    }
    {
        // ★★ b100 (Stuart 11-29: "meshcore messages all seem to get tagged listener yet these are all background for the most
        //    part") a LISTENER's ISM run goes on after they leave: what it hears with nobody connected is background
        std::printf(" who was here (DayLog::Options::listenerHere)\n");
        const std::string dir = tmpDir("whohere");
        int64_t clk = H14 + 300; bool here = false;
        gallery::Store st; st.setDir(dir); st.setLimitBytes(50ull << 20);
        meshgal::HourLog::Options mo; mo.clock = [&clk] { return clk; };
        auto mesh = std::make_shared<meshgal::HourLog>(st, mo);
        ismgal::DayLog::Options o; const vibeism::Band* band = vibeism::bandById("868");
        o.bandId = band->id; o.bandName = band->name; o.bandHz = band->centreHz; o.origin = "live"; o.clock = [&clk] { return clk; }; o.mesh = mesh;
        o.listenerHere = [&here] { return here; };
        auto day = std::make_shared<ismgal::DayLog>(st, o);
        auto say = [&](const char* t) { vibeism::MeshText x; x.net = "meshcore"; x.channel = "Public"; x.from = "Alice"; x.text = t; x.freqHz = 869.618e6; day->meshText(x); clk += 2; };
        say("heard with nobody here");                       // 14:05, nobody connected
        clk = H14 + 3600 + 300; here = true; say("heard with a listener here");   // 15:05, a listener on
        clk += 61; mesh->flush();
        std::string o14, o15;
        for (auto& l : items(st)) { const std::string sl = gallery::lineStr(l, "s"); (sl.find("-14") == sl.size() - 3 ? o14 : o15) = gallery::lineStr(l, "o"); }
        ok(o14 == "background", "a listener's run, nobody connected: the hour is background (" + o14 + ")");
        ok(o15 == "live", "…with somebody connected: live (" + o15 + ")");
        day = nullptr; rmrf(dir);
    }
    // ── 7. the cap ──────────────────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf(" bounded: %zu messages an hour\n", meshgal::HourLog::kMaxPerHour);
        const std::string dir = tmpDir("cap");
        int64_t clk = H14 + 10;
        Box b(dir, &clk);
        for (int i = 0; i < 600; ++i) { b.log->add(mc("Spam", "message number " + std::to_string(i) + " with some padding to look like chat"), "background"); if (i % 2 == 0) clk += 1; b.log->tick(); }
        b.log->flush();
        auto v = items(b.st);
        const std::string body = v.empty() ? "" : bodyOf(b.st, v[0]);
        ok(v.size() == 1 && msgLines(body) == 500, "600 heard → 500 lines kept (" + std::to_string(msgLines(body)) + ")");
        ok(!v.empty() && gallery::lineNum(v[0], "mx") == 100 && gallery::lineStr(v[0], "title").find("500 messages \xc2\xb7 100 more not stored") != std::string::npos,
           "the title and \"mx\" say 100 more were not stored: " + (v.empty() ? std::string() : gallery::lineStr(v[0], "title")));
        ok(countOf(body, "This hour's list is full") == 1, "…and the item says so, once");
        rmrf(dir);
    }
    {
        std::printf(" bounded by bytes too: %zu KB of messages an hour\n", meshgal::HourLog::kMaxBytes / 1024);
        const std::string dir = tmpDir("capb");
        int64_t clk = H14 + 10;
        Box b(dir, &clk);
        // ★ the longest a line can be: a 400-byte message, a 200-byte route, 48-byte names
        vibeism::MeshText big = mc(std::string(60, 'S'), std::string(450, 'x'), 7);
        big.route = std::string(250, 'a'); big.node = std::string(30, 'n'); big.channel = std::string(40, 'c');
        for (int i = 0; i < 600; ++i) { big.text = std::to_string(i) + std::string(450, 'x'); b.log->add(big, "background"); b.log->tick(); clk += 1; }
        b.log->flush();
        auto v = items(b.st);
        const std::string body = v.empty() ? "" : bodyOf(b.st, v[0]);
        const int kept = msgLines(body);
        ok(v.size() == 1 && kept > 300 && kept < 500, "long lines: the byte cap binds first (" + std::to_string(kept) + " kept)");
        ok(body.size() <= meshgal::HourLog::kMaxBytes + 2048, "the hour's item stays within " + std::to_string(meshgal::HourLog::kMaxBytes / 1024)
           + " KB (+ its head): " + std::to_string(body.size() / 1024) + " KB");
        ok(!v.empty() && (int)gallery::lineNum(v[0], "mx") == 600 - kept, "the rest counted as not stored (" + std::to_string((int)gallery::lineNum(v[0], "mx")) + ")");
        rmrf(dir);
    }
    // ── 8. the owner's switch ───────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf(" the owner's switch\n");
        const std::string dir = tmpDir("off");
        int64_t clk = H14 + 10; bool on = false;
        Box b(dir, &clk, &on);
        b.log->add(mc("Alice", "not kept"), "background");
        b.log->flush();
        ok(items(b.st).empty() && files(dir).empty(), "switched off: nothing kept, no file");
        on = true; b.log->add(mc("Alice", "kept"), "background"); b.log->flush();
        ok(items(b.st).size() == 1, "switched on again: kept at once");
        vibeism::MeshText odd = mc("x", "y"); odd.net = "lorawan";
        b.log->add(odd, "background"); vibeism::MeshText empty = mc("x", ""); b.log->add(empty, "background"); b.log->flush();
        ok(items(b.st).size() == 1, "not a mesh network, or no text: never an item");
        rmrf(dir);
    }
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
