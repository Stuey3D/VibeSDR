// test-avi-msglog.cpp — ★★★ the datalink MESSAGE LOG (vibe_avi_service.h Tracker::msgsJson → vibe_avi_msglog.h, served at
// /vibeserver/avmsgs.json). beta97: every decoded message (two from one aircraft between reads → two), newest first with a
// sequence cursor (since=), the time window, bodies only for an asker with the right. ★★★ b101 (Stuart 11-30, "latest 500"
// at 5.4 messages/s; "RAM + disk, full 24 h"): the RAM ceiling from the box's RAM (never under 1500), EVERY message on disk
// in hourly files, read back after a restart with the numbers carrying on (even with every file gone), the 24 h trim, the
// disk bound, paging back (before=), one aircraft over the whole day (key=), the total, two radios on one folder, and the
// 256 MB box's budget.
//   c++ -std=c++17 -O2 -I../android/app/src/main/cpp test-avi-msglog.cpp -lpthread -o /tmp/t && /tmp/t
#include "vibe_avi_service.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails = 0, passes = 0;
static void ok(bool c, const std::string& w) { std::printf("  %s %s\n", c ? "ok  " : "FAIL", w.c_str()); if (!c) ++fails; else ++passes; }
static int count(const std::string& s, const char* k) { int n = 0; for (size_t p = 0; (p = s.find(k, p)) != std::string::npos; ++p) ++n; return n; }
static long long num(const std::string& j, const char* k) { const std::string key = std::string("\"") + k + "\":"; const size_t p = j.find(key); return p == std::string::npos ? -1 : std::atoll(j.c_str() + p + key.size()); }
static bool flag(const std::string& j, const char* k) { return j.find(std::string("\"") + k + "\":true") != std::string::npos; }
static std::vector<long long> ids(const std::string& j) { std::vector<long long> v; for (size_t p = 0; (p = j.find("{\"id\":", p)) != std::string::npos; p += 6) v.push_back(std::atoll(j.c_str() + p + 6)); return v; }
static std::string tmpDir(const char* tag) { char b[256]; std::snprintf(b, sizeof b, "%s/avmsglog-%s-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", tag, (int)getpid()); return b; }
static void rmTree(const std::string& d) {
    if (DIR* dp = opendir(d.c_str())) { while (dirent* e = readdir(dp)) { if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue; unlink((d + "/" + e->d_name).c_str()); } closedir(dp); }
    rmdir(d.c_str());
}
static vibeavi::MsgLog::Opts noThread(size_t ram = 0, uint64_t disk = vibeavi::MsgLog::kDiskMaxBytes) { vibeavi::MsgLog::Opts o; o.thread = false; o.ramMax = ram; o.diskMax = disk; return o; }
/** An aircraft's ACARS block: reg + flight, aircraft `i` of `n`. */
static vibeacars::Block blk(int ac, const char* text = "M", const char* label = "H1") {
    vibeacars::Block b; char r[16], f[16]; std::snprintf(r, sizeof r, ".G-T%03d", ac); std::snprintf(f, sizeof f, "TST%03d", ac);
    b.reg = r; b.flight = f; b.label = label; b.text = text; b.downlink = true; b.hz = 131.725e6; b.snrDb = 12; return b;
}
static vibeavi::MsgLog::Query qy(double win, size_t max, unsigned long long since = 0, unsigned long long before = 0, std::string key = "", bool text = true) {
    vibeavi::MsgLog::Query q; q.windowS = win; q.max = max; q.since = since; q.before = before; q.key = key; q.withText = text; return q;
}

int main() {
    std::printf("── the beta97 rules (RAM only) ──\n");
    {
        vibeavi::Tracker t(true, noThread());
        vibeacars::Block b; b.reg = ".G-EZAB"; b.label = "H1"; b.flight = "EZY12"; b.text = "FIRST"; b.downlink = true; b.hz = 131.725e6; b.snrDb = 12;
        t.addAcars(b, 1000);
        b.text = "SECOND"; b.label = "QA";
        t.addAcars(b, 1001);
        std::string j = t.msgsJson(1002, 0, 3600, 300, true);
        ok(count(j, "\"id\":") == 2 && j.find("FIRST") != std::string::npos && j.find("SECOND") != std::string::npos, "two messages from one aircraft between reads: two entries");
        ok(j.find("\"seq\":2") != std::string::npos && j.find("\"id\":2") < j.find("\"id\":1"), "newest first, with the sequence cursor");
        ok(j.find("\"v\":2") != std::string::npos && num(j, "total") == 2 && !flag(j, "more") && j.find("\"disk\":false") != std::string::npos, "\"v\":2 marks the new server; total 2, no more, RAM only");
        std::string j2 = t.msgsJson(1002, 1, 3600, 300, true);
        ok(count(j2, "\"id\":") == 1 && j2.find("SECOND") != std::string::npos, "since=1: only what came after");
        std::string j3 = t.msgsJson(1002, 0, 3600, 300, false);
        ok(j3.find("FIRST") == std::string::npos && j3.find("\"label\":\"H1\"") != std::string::npos, "no bodies for an asker without the right (labels stay)");
        std::string j4 = t.msgsJson(5000, 0, 3600, 300, true);
        ok(count(j4, "\"id\":") == 0 && num(j4, "total") == 0, "outside the window: none (total 0)");
        vibeavi::Tracker nb(false, noThread());
        nb.addAcars(b, 1000);
        ok(nb.msgsJson(1001, 0, 3600, 300, true).find("SECOND") == std::string::npos, "bodies switch off: no body kept at all");
    }

    std::printf("── the RAM ceiling follows the box (never under 1500) ──\n");
    {
        vibe::mapceil::setRamMbForTest(256);  { vibeavi::MsgLog l(noThread()); ok(l.ramMax() == 4096, "256 MB box: 4 096 in RAM (" + std::to_string(l.ramMax()) + ")"); ok(l.ramMax() * vibeavi::MsgLog::kBytesPerRow <= (256u << 20) / 128, "…its share: ≤ 2 MB (RAM / 128)"); }
        vibe::mapceil::setRamMbForTest(1024); { vibeavi::MsgLog l(noThread()); ok(l.ramMax() == 16384, "1 GB: 16 384 (" + std::to_string(l.ramMax()) + ")"); }
        vibe::mapceil::setRamMbForTest(3072); { vibeavi::MsgLog l(noThread()); ok(l.ramMax() == 49152, "3 GB (the XCover): 49 152 (" + std::to_string(l.ramMax()) + ")"); }
        vibe::mapceil::setRamMbForTest(8192); { vibeavi::MsgLog l(noThread()); ok(l.ramMax() == 65536, "8 GB: 65 536 (the hard max) (" + std::to_string(l.ramMax()) + ")"); }
        vibe::mapceil::setRamMbForTest(64);   { vibeavi::MsgLog l(noThread()); ok(l.ramMax() == 1500, "a tiny box: the floor, 1 500 (" + std::to_string(l.ramMax()) + ")"); }
        vibe::mapceil::setRamMbForTest(256);
        vibeavi::Tracker t(false, noThread());
        for (int i = 0; i < 6000; ++i) t.addAcars(blk(i % 40), 2000 + i * 0.01);
        std::string j = t.msgsJson(2100, 0, 86400, 5000, true);
        ok(t.log().ramSize() == 4096, "RAM only: the newest 4 096 kept (" + std::to_string(t.log().ramSize()) + ")");
        ok(count(j, "\"id\":") == 1500 && flag(j, "trunc") && flag(j, "more") && num(j, "total") == 4096, "one answer: at most 1 500, trunc/more say so, total = what is held (4 096)");
        vibe::mapceil::setRamMbForTest(0);
    }

    // ── DISK ──
    const double T0 = 1796000400;   // 2026-11-30 01:00 UTC (an hour's start)
    const std::string D = tmpDir("a");
    rmTree(D);
    std::printf("── every message on disk, hourly files ──\n");
    {
        vibeavi::Tracker t(true, noThread(2000));
        t.setLogDir(D);
        // 3 hours at 1 message a second, 40 aircraft taking turns; the bodies on
        for (int i = 0; i < 3 * 3600; ++i) {
            t.addAcars(blk(i % 40, (i % 7) ? "BODY" : "TAB\tAND\nNEWLINE"), T0 + i);
            if (i % 5 == 4) t.log().flush(T0 + i);
        }
        const double now = T0 + 3 * 3600;
        std::string j = t.msgsJson(now, qy(86400, 300));
        ok(t.log().seq() == 10800 && num(j, "seq") == 10800, "10 800 messages numbered 1 … 10 800");
        ok(t.log().files() == 3, "three hourly files (" + std::to_string(t.log().files()) + ")");
        ok(t.log().ramSize() == 2000, "RAM holds its ceiling (2 000), the rest is on disk");
        ok(num(j, "total") == 10800 && flag(j, "more") && j.find("\"disk\":true") != std::string::npos, "total over the window: 10 800 (RAM + disk), more, disk");
        { struct stat sb{}; char b[64]; std::snprintf(b, sizeof b, "/20261130-01.tsv"); ok(stat((D + b).c_str(), &sb) == 0 && sb.st_size > 3600 * 50 && sb.st_size < 3600 * 140, "the 01:00 hour's file: " + std::to_string((long long)sb.st_size) + " bytes for 3 600 messages"); }
        // ★ paging back through ALL of it, 1 500 at a time, contiguous and never twice
        std::set<long long> seen; long long before = 0; int pages = 0; bool contiguous = true; long long last = 10801;
        for (;;) {
            std::string p = t.msgsJson(now, qy(86400, 1500, 0, (unsigned long long)before));
            auto v = ids(p); ++pages;
            for (long long id : v) { if (id != last - 1) contiguous = false; last = id; seen.insert(id); }
            if (v.empty() || !flag(p, "more")) break;
            before = v.back();
            if (pages > 20) break;
        }
        ok(seen.size() == 10800 && contiguous && pages == 8, "before= pages back through every one: " + std::to_string(seen.size()) + " in " + std::to_string(pages) + " pages, contiguous");
        // ★ one aircraft over the whole window (RAM and disk): aircraft 7 = every 40th
        std::string k = t.msgsJson(now, qy(86400, 1500, 0, 0, ".G-T007"));
        auto kv = ids(k);
        ok(num(k, "total") == 270 && kv.size() == 270 && kv.back() == 8 && !flag(k, "more"), "key=<registration>: all 270 of its messages over 3 h, back to its first (#" + std::to_string(kv.empty() ? -1 : kv.back()) + ")");
        ok(num(t.msgsJson(now, qy(86400, 50, 0, 0, "TST007")), "total") == 270, "key=<flight>: the same 270");
        std::string kp = t.msgsJson(now, qy(86400, 100, 0, 0, ".G-T007"));
        ok(ids(kp).size() == 100 && flag(kp, "more"), "a filtered page of 100: more");
        ok(num(t.msgsJson(now, qy(3600, 10, 0, 0, ".G-T007")), "total") == 90, "key + 1 h window: 90");
        ok(num(t.msgsJson(now, qy(3600, 10)), "total") == 3600, "1 h window total: 3 600");
        ok(num(t.msgsJson(now, qy(5400, 10)), "total") == 5400, "1.5 h (the edge inside an hour file, counted line by line): 5 400");
        std::string s = t.msgsJson(now, qy(86400, 300, 10790));
        ok(ids(s).size() == 10 && ids(s).front() == 10800, "since=10790: the 10 newest");
        ok(k.find("TAB AND NEWLINE") != std::string::npos || t.msgsJson(now, qy(86400, 1500, 0, 0, ".G-T000")).find("TAB AND NEWLINE") != std::string::npos, "a body's tab / line break stored as spaces (one line a message)");
        ok(t.msgsJson(now, qy(86400, 50, 0, 0, "", false)).find("BODY") == std::string::npos, "no bodies from disk either, for an asker without the right");
        ok(t.log().indexBytes() < 64 * 1024, "the index for 10 800 messages: " + std::to_string(t.log().indexBytes()) + " bytes");
    }
    std::printf("── a restart ──\n");
    {
        vibeavi::Tracker t(true, noThread(2000));
        t.setLogDir(D);
        const double now = T0 + 3 * 3600 + 30;
        std::string j = t.msgsJson(now, qy(86400, 300));
        ok(num(j, "seq") == 10800 && num(j, "total") == 10800 && ids(j).front() == 10800, "read back: seq 10 800, all 10 800 counted, the newest first");
        ok(t.log().ramSize() == 2000, "the newest 2 000 back in RAM");
        t.addAcars(blk(3), now);
        std::string j2 = t.msgsJson(now + 1, qy(86400, 300, 10800));
        ok(ids(j2).size() == 1 && ids(j2).front() == 10801, "the numbers carry on: 10 801 (a client's cursor stays good)");
    }
    std::printf("── two radios, one folder ──\n");
    {
        vibeavi::Tracker a(false, noThread(5000)), b(false, noThread(5000));
        a.setLogDir(D); b.setLogDir(D);
        const double now = T0 + 3 * 3600 + 60;
        for (int i = 0; i < 100; ++i) { a.addAcars(blk(50), now + i * 0.1); b.addAcars(blk(51), now + i * 0.1 + 0.05); if (i % 10 == 9) { a.log().flush(now + i * 0.1); b.log().flush(now + i * 0.1 + 0.05); } }
        std::string ja = a.msgsJson(now + 11, qy(600, 1500, 10800)), jb = b.msgsJson(now + 11, qy(600, 1500, 10800));
        auto va = ids(ja), vb = ids(jb);
        std::set<long long> u(va.begin(), va.end());
        bool contig = true; for (size_t i = 1; i < va.size(); ++i) if (va[i] != va[i - 1] - 1) contig = false;
        ok(va.size() == 201 && u.size() == 201 && contig && va.front() == 11001, "200 from two radios (+1 before): numbered once each, contiguous, 10 802 … 11 001 (" + std::to_string(va.size()) + " " + std::to_string(u.size()) + " " + std::to_string(contig) + " " + std::to_string(va.empty() ? -1 : va.front()) + " … " + std::to_string(va.empty() ? -1 : va.back()) + ")");
        ok(va == vb, "each radio's answer holds the other's messages, the same numbers");
        ok(num(a.msgsJson(now + 11, qy(600, 10, 0, 0, ".G-T051")), "total") == 100, "radio A finds radio B's aircraft by key");
    }
    std::printf("── the 24 h trim, and the numbers after a day switched off ──\n");
    {
        vibeavi::Tracker t(false, noThread(2000));
        t.setLogDir(D);
        const double now = T0 + 3 * 3600 + 86400 + 600;   // a day on: the first two hours are past the 24 h
        std::string j = t.msgsJson(now, qy(86400, 10));
        ok(t.log().files() <= 2 && num(j, "total") <= 3600 + 201 + 1, "hours past 24 h removed: " + std::to_string(t.log().files()) + " files, total " + std::to_string(num(j, "total")));
        vibeavi::Tracker u(false, noThread(2000));
        u.setLogDir(D);
        const double later = now + 3 * 86400;   // everything past the 24 h
        std::string k = u.msgsJson(later, qy(86400, 10));
        ok(num(k, "total") == 0 && u.log().files() == 0, "three days on: no files, total 0");
        u.addAcars(blk(1), later);
        std::string k2 = u.msgsJson(later + 1, qy(86400, 10));
        ok(num(k2, "seq") == 11002, "…and the next message is 11 002 (<dir>/.seq kept the high-water): " + std::to_string(num(k2, "seq")));
    }
    rmTree(D);
    std::printf("── the disk bound ──\n");
    {
        const std::string E = tmpDir("b"); rmTree(E);
        vibeavi::Tracker t(true, noThread(1500, 300 * 1024));   // a 300 KB folder
        t.setLogDir(E);
        for (int i = 0; i < 6 * 3600; i += 2) { t.addAcars(blk(i % 40, "A LONGER BODY OF SOME FIFTY CHARACTERS OR SO, TO FILL"), T0 + i); if (i % 20 == 18) t.log().flush(T0 + i); }
        std::string j = t.msgsJson(T0 + 6 * 3600 + 120, qy(86400, 10));
        ok(t.log().diskBytes() <= 300 * 1024 + 400 * 1024, "the folder stays near its bound (whole hours go): " + std::to_string(t.log().diskBytes()) + " bytes");
        ok(flag(j, "spaceTrim") && num(j, "total") < 10800, "spaceTrim:true — hours inside the 24 h went for space; total says what is held (" + std::to_string(num(j, "total")) + ")");
        rmTree(E);
    }
    std::printf("── the log's own thread writes (never the decoder's) ──\n");
    {
        const std::string E = tmpDir("d"); rmTree(E);
        {
            vibeavi::Tracker t(false);   // the production options: a thread
            t.setLogDir(E);
            const double w = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            for (int i = 0; i < 20; ++i) t.addAcars(blk(i), w);
            ok(t.log().pending() == 20 && t.log().seq() == 0, "heard: pending, not yet numbered or written (the decoder's call returns at once)");
            for (int i = 0; i < 80 && t.log().pending(); ++i) usleep(100 * 1000);
            ok(t.log().pending() == 0 && t.log().seq() == 20 && t.log().diskBytes() > 0, "within ~5 s the log's thread numbered and wrote them");
            t.addAcars(blk(99), w + 1);
        }
        vibeavi::Tracker u(false, noThread());
        u.setLogDir(E);
        const double w = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        ok(num(u.msgsJson(w, qy(3600, 10)), "total") == 21, "the one still pending at exit was written as the process ended (21)");
        rmTree(E);
    }
    std::printf("── the 256 MB box on a busy day ──\n");
    {
        vibe::mapceil::setRamMbForTest(256);
        const std::string E = tmpDir("c"); rmTree(E);
        vibeavi::Tracker t(false, noThread());
        t.setLogDir(E);
        // 6 hours at 5.4 a second (the XCover's VDL2), 300 aircraft
        const int n = (int)(6 * 3600 * 5.4);
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) { const double at = T0 + i / 5.4; t.addAcars(blk(i % 300), at); if (i % 27 == 26) t.log().flush(at); }
        const double wr = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double now = T0 + 6 * 3600 + 1;
        t0 = std::chrono::steady_clock::now();
        std::string j = t.msgsJson(now, qy(86400, 500));
        std::string k = t.msgsJson(now, qy(86400, 1500, 0, 0, ".G-T123"));
        std::string p = t.msgsJson(now, qy(86400, 500, 0, 50000));
        const double rd = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        ok(num(j, "total") == n && ids(j).size() == 500, std::to_string(n) + " messages in 6 h held and counted");
        const long long n123 = (n - 1 - 123) / 300 + 1;
        ok(num(k, "total") == n123 && (long long)ids(k).size() == n123, "one aircraft's " + std::to_string(n123) + " over the 6 h");
        ok(ids(p).size() == 500 && ids(p).front() == 49999, "a page from the middle (before=50 000)");
        const size_t ram = t.log().ramSize() * vibeavi::MsgLog::kBytesPerRow, idx = t.log().indexBytes();
        ok(ram + idx * 4 <= (256u << 20) / 128 + 2 * 1024 * 1024, "RAM " + std::to_string(ram / 1024) + " KB + index " + std::to_string(idx / 1024) + " KB (×4 for a whole day) within the 256 MB box's budget");
        const uint64_t disk = t.log().diskBytes();
        ok(disk * 4 <= 96ull << 20, "disk for 6 h: " + std::to_string(disk / 1024) + " KB → a busy day ≈ " + std::to_string(disk * 4 / (1 << 20)) + " MB (no bodies)");
        std::printf("    (writing %d messages: %.2f s; three questions over the 6 h: %.3f s)\n", n, wr, rd);
        rmTree(E);
        vibe::mapceil::setRamMbForTest(0);
    }
    std::printf("server log: %d passed, %s\n", passes, fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
