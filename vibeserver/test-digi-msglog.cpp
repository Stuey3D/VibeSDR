// test-digi-msglog.cpp — ★★★ b101 THE DIGITAL SPOTS' MESSAGE LOG (vibe_digi_msglog.h over vibe_msglog.h, served at
// /vibeserver/digimsgs.json — docs/v12/DIGI-MSGS.md). Stuart 11-30: "save the ft8 etc messages and view them in the list on
// the map". Every decode kept (cleaned, the second copy of one decode dropped), newest first, the cursor, the window, the
// RAM ceiling, hourly files read back after a restart with the numbers carrying on, the 24 h trim, the disk bound, paging
// back, one STATION over the day (its call, its locator, and the messages sent TO it), the total, two radios on one folder,
// the bytes a message, a busy all-band day's size, and the 256 MB box's budget.
//   c++ -std=c++17 -O2 -I../android/app/src/main/cpp test-digi-msglog.cpp -lpthread -o /tmp/t && /tmp/t
#include "vibe_digi_msglog.h"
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
static std::string tmpDir(const char* tag) { char b[256]; std::snprintf(b, sizeof b, "%s/digimsglog-%s-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", tag, (int)getpid()); return b; }
static void rmTree(const std::string& d) {
    if (DIR* dp = opendir(d.c_str())) { while (dirent* e = readdir(dp)) { if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue; unlink((d + "/" + e->d_name).c_str()); } closedir(dp); }
    rmdir(d.c_str());
}
using vibedigi::DigiLog;
static DigiLog::Opts noThread(size_t ram = 0, uint64_t disk = 0) { DigiLog::Opts o; o.thread = false; o.ramMax = ram; o.diskMax = disk; return o; }
static DigiLog::Query qy(double win, size_t max, unsigned long long since = 0, unsigned long long before = 0, std::string key = "") {
    DigiLog::Query q; q.windowS = win; q.max = max; q.since = since; q.before = before; q.key = key; return q;
}
/** Station `i` of a synthetic band: a call, a locator, a message of the three FT8 kinds. */
static std::string callOf(int i) { char b[16]; std::snprintf(b, sizeof b, "G%dT%c%c", i % 10, 'A' + (i / 10) % 26, 'A' + (i / 260) % 26); return b; }
static std::string gridOf(int i) { char b[8]; std::snprintf(b, sizeof b, "%c%c%d%d", 'I' + i % 3, 'O' - i % 2, i % 10, (i / 10) % 10); return b; }
static void ft8(DigiLog& l, int i, double t, const char* band = "20m") {
    const std::string c = callOf(i % 400), g = gridOf(i % 400);
    std::string msg = (i % 3 == 0) ? "CQ " + c + " " + g : (i % 3 == 1) ? callOf((i + 1) % 400) + " " + c + " -12" : callOf((i + 7) % 400) + " " + c + " RR73";
    l.note("FT8", c, g, band, -12 + i % 20, 14074000 + (i % 2500), t, 0.1f, msg);
}

int main() {
    std::printf("── a decode, kept as sent (RAM only) ──\n");
    {
        DigiLog l(noThread());
        ok(l.note("FT8", "dl7arv", "JO62", "20m", -12, 14075123, 1000, 0.2f, "CQ DX DL7ARV JO62"), "a FT8 decode noted");
        ok(!l.note("FT8", "DL7ARV", "JO62", "20m", -11, 14075124, 1000.2, 0.1f, "CQ DX DL7ARV JO62"), "the SAME decode again (a listener's run and background decoding, one slot): dropped");
        ok(l.note("FT8", "DL7ARV", "JO62", "20m", -12, 14075123, 1015, 0.2f, "CQ DX DL7ARV JO62"), "the same message in the NEXT slot: kept (a new transmission)");
        ok(l.note("FT8", "DL7ARV", "JO62", "40m", -12, 7075123, 1015, 0.2f, "CQ DX DL7ARV JO62"), "the same slot on another band: kept");
        ok(l.note("WSPR", "K1ABC", "FN42", "30m", -24, 10140200, 1020, -1.1f, "K1ABC FN42 37"), "a WSPR decode");
        ok(l.note("PSK31", "OH2BH", "", "20m", 9, 14070500, 1021.7, NAN, "", "CQ"), "a PSK skimmer's spot: no message, its how");
        ok(!l.note("FT8", "", "JO62", "20m", 0, 14074000, 1022, 0, "x"), "no call: not a spot");
        ok(!l.note("FT8", "G4ABC", "", "20m", 0, 14074000, NAN, 0, "x"), "no time: refused");
        l.note("FT8", "M0XYZ", "", "20m", -5, 14074000, 1023, 0.0f, "M0XYZ \"<script>\\ \x01\x7f  RR73");
        std::string j = l.json(1030, qy(3600, 300));
        ok(count(j, "\"id\":") == 6 && num(j, "total") == 6 && l.dups() == 1, "six kept, one duplicate counted (" + std::to_string(l.dups()) + ")");
        ok(j.find("\"call\":\"DL7ARV\"") != std::string::npos && j.find("\"msg\":\"CQ DX DL7ARV JO62\"") != std::string::npos && j.find("\"dt\":0.20") != std::string::npos
           && j.find("\"hz\":14075123") != std::string::npos && j.find("\"band\":\"20m\"") != std::string::npos, "the message, the call (upper case), DT, RF, band");
        ok(j.find("\"how\":\"CQ\"") != std::string::npos && j.find("\"id\":5,\"t\":1021.7,\"mode\":\"PSK31\",\"call\":\"OH2BH\",\"band\":\"20m\",\"snr\":9,\"hz\":14070500,\"how\":\"CQ\"}") != std::string::npos,
           "a PSK spot: its how, no grid / dt / msg fields");
        ok(j.find("\\\"<script>\\\\") != std::string::npos && j.find('\x01') == std::string::npos && j.find('\x7f') == std::string::npos, "off-air text: quotes and backslashes escaped, control bytes dropped");
        ok(j.find("\"id\":6") < j.find("\"id\":1,"), "newest first");
        ok(count(l.json(1030, qy(3600, 300, 4)), "\"id\":") == 2, "since=4: only what came after");
        ok(num(l.json(1030, qy(3600, 300, 0, 0, "dl7arv")), "total") == 3, "key=<call> (any case): its three");
        ok(num(l.json(1030, qy(3600, 300, 0, 0, "JO62")), "total") == 3, "key=<locator>: the same three");
        ok(num(l.json(1030, qy(3600, 300, 0, 0, "<K1ABC>")), "total") == 1, "a hashed call's brackets are not part of the key");
        ok(num(l.json(10000, qy(3600, 300)), "total") == 0, "outside the window: none");
    }

    std::printf("── a station's messages: what it sent AND what was sent to it ──\n");
    {
        DigiLog l(noThread());
        l.note("FT8", "G4ABC", "IO91", "20m", -3, 14074500, 2000, 0.1f, "CQ G4ABC IO91");
        l.note("FT8", "DL7ARV", "", "20m", -10, 14074900, 2015, 0.2f, "G4ABC DL7ARV JO62");
        l.note("FT8", "G4ABC", "", "20m", -4, 14074500, 2030, 0.1f, "DL7ARV G4ABC -05");
        l.note("FT8", "DL7ARV", "", "20m", -9, 14074900, 2045, 0.2f, "G4ABC DL7ARV R-10");
        l.note("FT8", "G4ABC", "", "20m", -3, 14074500, 2060, 0.1f, "DL7ARV G4ABC RR73");
        l.note("FT8", "EA1XX", "IN53", "20m", -15, 14075600, 2060, 0.4f, "CQ EA1XX IN53");
        ok(num(l.json(2100, qy(3600, 300, 0, 0, "G4ABC")), "total") == 5, "G4ABC: its three and the two DL7ARV sent it (the QSO both ways)");
        ok(num(l.json(2100, qy(3600, 300, 0, 0, "IO91")), "total") == 1, "IO91: the CQ that carried it");
        ok(num(l.json(2100, qy(3600, 300, 0, 0, "EA1XX")), "total") == 1, "EA1XX: its CQ only");
        ok(num(l.json(2100, qy(3600, 300, 0, 0, "-05")), "total") == 0, "a report is not a station");
    }

    std::printf("── the RAM ceiling follows the box (never under 1500) ──\n");
    {
        vibe::mapceil::setRamMbForTest(256);  { DigiLog l(noThread()); ok(l.ramMax() == 5461, "256 MB box: 5 461 in RAM (" + std::to_string(l.ramMax()) + ")"); ok(l.ramMax() * DigiLog::kBytesPerRow <= (256u << 20) / 128, "…its share: ≤ 2 MB (RAM / 128)"); }
        vibe::mapceil::setRamMbForTest(1024); { DigiLog l(noThread()); ok(l.ramMax() == 21845, "1 GB: 21 845 (" + std::to_string(l.ramMax()) + ")"); }
        vibe::mapceil::setRamMbForTest(8192); { DigiLog l(noThread()); ok(l.ramMax() == 65536, "8 GB: 65 536 (the hard max)"); }
        vibe::mapceil::setRamMbForTest(64);   { DigiLog l(noThread()); ok(l.ramMax() == 1500, "a tiny box: the floor, 1 500"); }
        vibe::mapceil::setRamMbForTest(0);
        { DigiLog l(noThread()); ok(l.diskMax() == (128ull << 20), "the folder's bound: 128 MB"); }
    }

    const double T0 = 1796000400;   // 2026-11-30 01:00 UTC (an hour's start)
    const std::string D = tmpDir("a");
    rmTree(D);
    std::printf("── every message on disk, hourly files ──\n");
    {
        DigiLog l(noThread(2000));
        l.setDir(D);
        // 3 hours at 1 decode a second (an FT8 band's busy evening), 400 stations
        for (int i = 0; i < 3 * 3600; ++i) { ft8(l, i, T0 + i); if (i % 5 == 4) l.flush(T0 + i); }
        const double now = T0 + 3 * 3600;
        std::string j = l.json(now, qy(86400, 300));
        ok(l.seq() == 10800 && num(j, "seq") == 10800, "10 800 decodes numbered 1 … 10 800");
        ok(l.files() == 3 && l.ramSize() == 2000, "three hourly files; RAM holds its ceiling (2 000), the rest on disk");
        ok(num(j, "total") == 10800 && flag(j, "more") && j.find("\"disk\":true") != std::string::npos, "total over the window: 10 800 (RAM + disk)");
        struct stat sb{};
        const bool st = stat((D + "/20261130-01.tsv").c_str(), &sb) == 0;
        const double per = st ? (double)sb.st_size / 3600 : 0;
        ok(st && per > 40 && per < 90, "the 01:00 hour's file: " + std::to_string((long long)sb.st_size) + " bytes for 3 600 decodes (" + std::to_string((int)std::lround(per)) + " B a message)");
        std::printf("    (a busy all-band skimmer, 20 decodes/s = 1.73 M a day: %.0f MB on disk — bound %llu MB)\n", per * 1.728e6 / 1048576.0,
                    (unsigned long long)(DigiLog::kDiskMaxBytes >> 20));
        std::set<long long> seen; long long before = 0; int pages = 0; bool contiguous = true; long long last = 10801;
        for (;;) {
            std::string p = l.json(now, qy(86400, 1500, 0, (unsigned long long)before));
            auto v = ids(p); ++pages;
            for (long long id : v) { if (id != last - 1) contiguous = false; last = id; seen.insert(id); }
            if (v.empty() || !flag(p, "more")) break;
            before = v.back();
            if (pages > 20) break;
        }
        ok(seen.size() == 10800 && contiguous && pages == 8, "before= pages back through every one: " + std::to_string(seen.size()) + " in " + std::to_string(pages) + " pages, contiguous");
        // station 7: it sends 1 in 400 of the CQs / reports / RR73s … and is sent to by its neighbours
        const std::string c7 = callOf(7);
        int want = 0;
        for (int i = 0; i < 3 * 3600; ++i) {
            const std::string c = callOf(i % 400);
            if (c == c7 || (callOf((i + 1) % 400) == c7 && i % 3 == 1) || (callOf((i + 7) % 400) == c7 && i % 3 == 2)) ++want;
        }
        std::string k = l.json(now, qy(86400, 1500, 0, 0, c7));
        ok(num(k, "total") == want && (long long)ids(k).size() == want && !flag(k, "more"), "key=" + c7 + ": all " + std::to_string(want) + " over 3 h (sent and sent to), RAM and disk");
        ok(num(l.json(now, qy(3600, 10, 0, 0, c7)), "total") < want && num(l.json(now, qy(3600, 10, 0, 0, c7)), "total") > 0, "key + 1 h window: fewer");
        ok(num(l.json(now, qy(5400, 10)), "total") == 5400, "1.5 h (the edge inside an hour file, counted line by line): 5 400");
    }
    std::printf("── a restart: nothing lost, the numbers carry on ──\n");
    {
        DigiLog l(noThread(2000));
        l.setDir(D);
        const double now = T0 + 3 * 3600 + 30;
        std::string j = l.json(now, qy(86400, 300));
        ok(num(j, "total") == 10800 && l.seq() == 10800 && l.ramSize() == 2000, "read back: 10 800 on disk, the newest 2 000 in RAM, seq 10 800");
        ft8(l, 99999, now); l.flush(now);
        ok(l.seq() == 10801 && ids(l.json(now, qy(60, 5))).front() == 10801, "the next decode is #10 801");
    }
    std::printf("── two radios (two processes) on one folder ──\n");
    {
        DigiLog a(noThread(500)), b(noThread(500));
        a.setDir(D); b.setDir(D);
        const double t = T0 + 3 * 3600 + 60;
        a.note("FT4", "SP9AAA", "KN09", "20m", -8, 14080500, t, 0.1f, "CQ SP9AAA KN09"); a.flush(t);
        b.note("FT8", "VK2BBB", "QF56", "15m", -20, 21074500, t + 1, 0.3f, "CQ VK2BBB QF56"); b.flush(t + 1);
        a.note("FT4", "SP9AAA", "KN09", "20m", -8, 14080500, t + 7.5, 0.1f, "CQ SP9AAA KN09"); a.flush(t + 8);
        std::string ja = a.json(t + 9, qy(30, 10)), jb = b.json(t + 9, qy(30, 10));   // (the restart's #10 801 is 30 s before)
        ok(count(ja, "\"id\":") == 3 && count(jb, "\"id\":") == 3, "each radio's answer has all three (the other's lines read back)");
        ok(ids(ja) == ids(jb) && ids(ja).front() == 10804, "one numbering for the server: 10 802 … 10 804");
    }
    std::printf("── the 24 h trim and the disk bound ──\n");
    {
        DigiLog l(noThread(500));
        l.setDir(D);
        const double later = T0 + 27 * 3600 + 120;
        ft8(l, 1, later); l.flush(later);
        std::string j = l.json(later, qy(86400, 10));
        ok(l.files() == 1 && num(j, "total") == 1 && l.seq() == 10805, "a day later: the old hours gone, the numbers still carry on (10 805)");
        rmTree(D);
        DigiLog s(noThread(500, 200 * 1024));
        s.setDir(D);
        for (int h = 0; h < 6; ++h) { for (int i = 0; i < 1200; ++i) ft8(s, i, T0 + h * 3600 + i * 3); s.flush(T0 + h * 3600 + 3599); }
        const double now = T0 + 6 * 3600;
        std::string js = s.json(now + 61, qy(86400, 10));
        ok(s.diskBytes() <= 200 * 1024 + 90 * 1200 && flag(js, "spaceTrim"), "the folder stays near its bound (whole hours go): " + std::to_string(s.diskBytes()) + " bytes, spaceTrim");
        rmTree(D);
    }
    std::printf("── the log's own thread writes (never the decoder's) ──\n");
    {
        const std::string D2 = tmpDir("t");
        rmTree(D2);
        {
            DigiLog l;   // its thread
            l.setDir(D2);
            const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            for (int i = 0; i < 20; ++i) ft8(l, i, now - 20 + i);
            ok(l.pending() == 20 && l.seq() == 0, "heard: pending (the decoder's call returns at once)");
            for (int i = 0; i < 80 && l.pending(); ++i) usleep(100000);
            ok(l.pending() == 0 && l.seq() == 20, "within ~5 s the log's thread numbered and wrote them");
        }
        rmTree(D2);
    }
    std::printf("── the 256 MB box on a busy day ──\n");
    {
        vibe::mapceil::setRamMbForTest(256);
        const std::string D3 = tmpDir("b");
        rmTree(D3);
        DigiLog l(noThread());
        l.setDir(D3);
        const auto w0 = std::chrono::steady_clock::now();
        // 6 h of an all-band skimmer: 20 decodes a second
        const int N = 6 * 3600 * 20;
        for (int i = 0; i < N; ++i) { ft8(l, i, T0 + i / 20.0, (i % 4) ? "20m" : "40m"); if (i % 100 == 99) l.flush(T0 + i / 20.0); }
        const double ws = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
        const double now = T0 + 6 * 3600;
        const auto q0 = std::chrono::steady_clock::now();
        std::string j = l.json(now, qy(86400, 300));
        std::string k = l.json(now, qy(86400, 1500, 0, 0, callOf(123)));
        std::string m = l.json(now, qy(86400, 300, 0, 200000));
        const double qs = std::chrono::duration<double>(std::chrono::steady_clock::now() - q0).count();
        ok(num(j, "total") == N, std::to_string(N) + " decodes in 6 h held and counted");
        ok(num(k, "total") > 0 && !ids(k).empty(), "one station's " + std::to_string(num(k, "total")) + " over the 6 h");
        ok(ids(m).size() == 300 && ids(m).front() == 199999, "a page from the middle (before=200 000)");
        const size_t ram = l.ramSize() * DigiLog::kBytesPerRow, idx = l.indexBytes();
        ok(ram + idx * 4 <= (256u << 20) / 64, "RAM " + std::to_string(ram / 1024) + " KB + index " + std::to_string(idx / 1024) + " KB (×4 for a whole day) within the 256 MB box's budget");
        std::printf("    (disk for 6 h: %llu KB → a day ≈ %.0f MB; writing %d: %.2f s; three questions: %.3f s)\n",
                    (unsigned long long)(l.diskBytes() / 1024), l.diskBytes() * 4 / 1048576.0, N, ws, qs);
        ok(qs < 2.0, "three questions over a busy 6 h answer in under 2 s on this machine");
        rmTree(D3);
        vibe::mapceil::setRamMbForTest(0);
    }
    std::printf("digital spots' message log: %d passed, %s\n", passes, fails ? (std::to_string(fails) + " FAILED").c_str() : "all passed");
    return fails ? 1 : 0;
}
