// test-spot-report.cpp — V12 beta90 PSK REPORTER + WSPRnet upload (android/app/src/main/cpp/vibe_spot_report.h,
// docs/v12/PSK-REPORTER.md). ★ NOTHING HERE TOUCHES THE NETWORK: the datagrams go to a UDP socket on 127.0.0.1 and the
// WSPRnet upload to an HTTP sink on 127.0.0.1 — never to report.pskreporter.info or wsprnet.org.
//   · the IPFIX encoder, BYTE FOR BYTE against the complete example datagram on https://pskreporter.info/pskdev.html
//     (and its "later in the session" datagram without the descriptors), using the page's own descriptors
//   · our production descriptors, decoded back by an independent little IPFIX reader written here
//   · one record per callsign per batch (batches ≥ 5 min apart), the same call + band + mode again in the NEXT batch
//     (beta91: the page's five-minute limit, not its hourly ideal), never within kRepeatSec of its last report; a new band at once
//   · a batch every 5 minutes from the reporter's start (+ 0–60 s), never sooner; descriptors in the first three
//     datagrams, then once an hour; the sequence counts data records; a full batch splits under 1400 bytes
//   · off, or no callsign, or a mode with no ADIF name, or a non-callsign: nothing is sent
//   · WSPRnet: only WSPR spots, multipart call + grid + allmept, the ALL_MEPT line format; a failed upload is kept once
//   · the status line, the machine-wide aggregate, the ranking kept only for this callsign
#include "vibe_spot_report.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace vibe::spotreport;
static int g_pass = 0, g_fail = 0;
#define CHECK(c, what) do { if (c) { ++g_pass; std::printf("   ok   %s\n", what); } else { ++g_fail; std::printf("   FAIL %s\n", what); } } while (0)

static std::vector<uint8_t> hex(const char* s) {
    std::vector<uint8_t> o; int hi = -1;
    for (const char* p = s; *p; ++p) {
        int v = -1;
        if (*p >= '0' && *p <= '9') v = *p - '0'; else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10; else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { o.push_back(uint8_t(hi * 16 + v)); hi = -1; }
    }
    return o;
}
static std::string dump(const std::vector<uint8_t>& b) {
    std::string o; char t[4];
    for (size_t i = 0; i < b.size(); ++i) { std::snprintf(t, sizeof t, "%02X ", b[i]); o += t; if (i % 16 == 15) o += "\n"; }
    return o;
}

// ── An independent IPFIX reader (RFC 7011's layout, written for this test) ──────────────────────────────────────────
struct Decoded {
    bool ok = false; uint16_t version = 0, length = 0; uint32_t exportTime = 0, seq = 0, domain = 0;
    int templateSets = 0;
    std::vector<std::vector<std::string>> rx, tx;   // each record's fields as text ("N1DQ", "14070567", …)
};
static Decoded decode(const std::vector<uint8_t>& b, std::map<uint16_t, Template>& known) {
    Decoded d;
    auto u16 = [&](size_t i) { return uint16_t(b[i] << 8 | b[i + 1]); };
    auto u32 = [&](size_t i) { return uint32_t(u16(i)) << 16 | u16(i + 2); };
    if (b.size() < 16) return d;
    d.version = u16(0); d.length = u16(2); d.exportTime = u32(4); d.seq = u32(8); d.domain = u32(12);
    if (d.length != b.size()) return d;
    size_t i = 16;
    while (i + 4 <= b.size()) {
        const uint16_t sid = u16(i), slen = u16(i + 2);
        if (slen < 4 || i + slen > b.size()) return d;
        const size_t end = i + slen;
        if (sid == 2 || sid == 3) {
            ++d.templateSets;
            size_t j = i + 4;
            Template t; t.id = u16(j); const uint16_t n = u16(j + 2); j += 4;
            if (sid == 3) { t.options = true; j += 2; }
            for (uint16_t k = 0; k < n; ++k) {
                Field f; uint16_t id = u16(j); f.len = u16(j + 2); j += 4;
                f.ent = (id & 0x8000) != 0; f.id = id & 0x7FFF;
                if (f.ent) { if (u32(j) != kPen) return d; j += 4; }
                t.fields.push_back(f);
            }
            known[t.id] = t;
        } else {
            auto it = known.find(sid);
            if (it == known.end()) return d;
            size_t j = i + 4;
            while (j < end) {
                // the rest is padding when it is all zero and shorter than 4
                bool zeros = end - j < 4; for (size_t z = j; z < end && zeros; ++z) zeros = b[z] == 0;
                if (zeros) break;
                std::vector<std::string> rec;
                for (const auto& f : it->second.fields) {
                    if (f.len == kVar) { const uint8_t n = b[j]; rec.push_back(std::string((const char*)&b[j + 1], n)); j += 1 + n; }
                    else { uint64_t v = 0; for (int k = 0; k < f.len; ++k) v = v << 8 | b[j + k];
                           if (f.id == F_SNR) rec.push_back(std::to_string((int)(int8_t)v)); else rec.push_back(std::to_string(v)); j += f.len; }
                }
                (it->second.options ? d.rx : d.tx).push_back(rec);
            }
        }
        i = end;
    }
    d.ok = i == b.size();
    return d;
}

// ── A UDP sink on 127.0.0.1 ──
struct UdpSink {
    int fd = -1; int port = 0;
    UdpSink() {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
        ::bind(fd, (sockaddr*)&a, sizeof a);
        socklen_t l = sizeof a; ::getsockname(fd, (sockaddr*)&a, &l); port = ntohs(a.sin_port);
        timeval tv{0, 300000}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        int rb = 4 << 20; setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);   // ★ beta94 a full 8000-station batch at once
    }
    ~UdpSink() { if (fd >= 0) ::close(fd); }
    std::vector<std::vector<uint8_t>> drain(int* srcPort = nullptr) {
        std::vector<std::vector<uint8_t>> out;
        for (;;) {
            uint8_t buf[65536]; sockaddr_in from{}; socklen_t fl = sizeof from;
            const ssize_t n = ::recvfrom(fd, buf, sizeof buf, 0, (sockaddr*)&from, &fl);
            if (n <= 0) break;
            if (srcPort) *srcPort = ntohs(from.sin_port);
            out.emplace_back(buf, buf + n);
        }
        return out;
    }
};
// ── An HTTP sink on 127.0.0.1: answers each request with `code` and keeps the request ──
struct HttpSink {
    int fd = -1, port = 0, code = 200; std::vector<std::string> got; std::thread th; std::atomic<bool> stop{false};
    HttpSink() {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(fd, (sockaddr*)&a, sizeof a); ::listen(fd, 4);
        socklen_t l = sizeof a; ::getsockname(fd, (sockaddr*)&a, &l); port = ntohs(a.sin_port);
        th = std::thread([this] {
            while (!stop) {
                pollfd p{fd, POLLIN, 0}; if (::poll(&p, 1, 100) != 1) continue;
                const int c = ::accept(fd, nullptr, nullptr); if (c < 0) continue;
                timeval tv{2, 0}; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
                std::string req; char buf[4096];
                for (;;) {
                    const size_t he = req.find("\r\n\r\n");
                    if (he != std::string::npos) {
                        const size_t cl = req.find("Content-Length: ");
                        const size_t want = cl == std::string::npos ? 0 : (size_t)std::atol(req.c_str() + cl + 16);
                        if (req.size() >= he + 4 + want) break;
                    }
                    const ssize_t n = ::recv(c, buf, sizeof buf, 0); if (n <= 0) break; req.append(buf, (size_t)n);
                }
                got.push_back(req);
                const std::string r = "HTTP/1.1 " + std::to_string(code) + " X\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
                ::send(c, r.data(), r.size(), 0); ::close(c);
            }
        });
    }
    ~HttpSink() { stop = true; th.join(); ::close(fd); }
};

int main() {
    std::printf("── PSK Reporter IPFIX encoder vs pskdev.html ──\n");
    // The page's own descriptors: 99 92 (receiverCallsign, receiverLocator, decodingSoftware) and 99 93 (senderCallsign,
    // frequency, mode, informationSource (1 byte), flowStartSeconds).
    Template prx = receiverTemplate(0x9992, false);
    Template ptx; ptx.id = 0x9993;
    ptx.fields = { {F_SENDER_CALL, kVar, true}, {F_FREQ, 4, true}, {F_MODE, kVar, true}, {F_INFO_SOURCE, 1, true}, {F_FLOW_START, 4, false} };
    Receiver rx{"N1DQ", "FN42hn", "Homebrew v5.6", ""};
    std::vector<Report> two(2);
    two[0].call = "N1DQ"; two[0].hz = 14070567; two[0].mode = "PSK"; two[0].t = 1200960084;
    two[1].call = "KB1MBX"; two[1].hz = 14070987; two[1].mode = "PSK"; two[1].t = 1200960104;
    // "An example of a complete datagram (using the sample data above), sent at 1200960114, with sequence number 1."
    const auto golden = hex(
        "00 0A 00 AC 47 95 32 72 00 00 00 01 00 00 00 00"
        "00 03 00 24  99 92 00 03 00 01  80 02 FF FF 00 00 76 8F  80 04 FF FF 00 00 76 8F  80 08 FF FF 00 00 76 8F  00 00"
        "00 02 00 2C  99 93 00 05  80 01 FF FF 00 00 76 8F  80 05 00 04 00 00 76 8F  80 0A FF FF 00 00 76 8F  80 0B 00 01 00 00 76 8F  00 96 00 04"
        "99 92 00 20  04 4E 31 44 51  06 46 4E 34 32 68 6E  0D 48 6F 6D 65 62 72 65 77 20 76 35 2E 36  00 00"
        "99 93 00 2C  04 4E 31 44 51  00 D6 B3 27  03 50 53 4B  01  47 95 32 54"
        "             06 4B 42 31 4D 42 58  00 D6 B4 CB  03 50 53 4B  01  47 95 32 68"
        "             00 00");
    const auto mine = encodeDatagram(prx, rx, ptx, two, 1200960114, 1, 0, true);
    CHECK(golden.size() == 172, "the page's complete datagram is 172 bytes (00 AC)");
    CHECK(mine == golden, "our datagram == the page's complete example, byte for byte");
    if (mine != golden) std::printf("ours:\n%s\npage:\n%s\n", dump(mine).c_str(), dump(golden).c_str());
    // "…later in the session (say with sequence number 4) after the record format descriptors had already been transmitted"
    // ★ the page prints that one's mode as "PSL" (03 50 53 4C) — its own example data, reproduced as printed.
    std::vector<Report> twoL = two; twoL[0].mode = twoL[1].mode = "PSL";
    const auto golden2 = hex(
        "00 0A 00 5C 47 95 32 72 00 00 00 04 00 00 00 00"
        "99 92 00 20  04 4E 31 44 51  06 46 4E 34 32 68 6E  0D 48 6F 6D 65 62 72 65 77 20 76 35 2E 36  00 00"
        "99 93 00 2C  04 4E 31 44 51  00 D6 B3 27  03 50 53 4C  01  47 95 32 54"
        "             06 4B 42 31 4D 42 58  00 D6 B4 CB  03 50 53 4C  01  47 95 32 68  00 00");
    CHECK(encodeDatagram(prx, rx, ptx, twoL, 1200960114, 4, 0, false) == golden2, "…and the page's datagram without the descriptors (seq 4, 00 5C)");
    {   // the page's second receiver descriptor (with antennaInformation)
        std::vector<uint8_t> o; putTemplateSet(o, receiverTemplate(0x9992, true));
        CHECK(o == hex("00 03 00 2C 99 92 00 04 00 01 80 02 FF FF 00 00 76 8F 80 04 FF FF 00 00 76 8F 80 08 FF FF 00 00 76 8F 80 09 FF FF 00 00 76 8F 00 00"),
              "the page's receiver descriptor with antennaInformation, byte for byte");
        std::vector<uint8_t> s; Template t4; t4.id = 0x9993;
        t4.fields = { {F_SENDER_CALL, kVar, true}, {F_FREQ, 4, true}, {F_SNR, 1, true}, {F_IMD, 1, true}, {F_MODE, kVar, true}, {F_INFO_SOURCE, 1, true}, {F_SENDER_LOC, kVar, true}, {F_FLOW_START, 4, false} };
        putTemplateSet(s, t4);
        CHECK(s == hex("00 02 00 44 99 93 00 08 80 01 FF FF 00 00 76 8F 80 05 00 04 00 00 76 8F 80 06 00 01 00 00 76 8F 80 07 00 01 00 00 76 8F 80 0A FF FF 00 00 76 8F 80 0B 00 01 00 00 76 8F 80 03 FF FF 00 00 76 8F 00 96 00 04"),
              "the page's fourth sender descriptor (sNR, iMD, locator), byte for byte");
    }

    std::printf("── our descriptors, read back ──\n");
    {
        Receiver r2{"G4ABC", "IO91wm", "VibeServer 12.0.0-beta90", "Wideband loop"};
        std::vector<Report> rs(1);
        rs[0].call = "DL1XYZ"; rs[0].locator = "JO62"; rs[0].mode = "FT8"; rs[0].hz = 14075612; rs[0].snr = -17; rs[0].t = 1700000000;
        uint32_t seq = 0; int tpl = 1;
        const auto g = buildDatagrams(r2, rs, 1700000100, seq, 0x11223344, tpl);
        std::map<uint16_t, Template> known;
        const Decoded d = g.size() == 1 ? decode(g[0], known) : Decoded{};
        CHECK(d.ok && d.version == 10 && d.length == g[0].size() && d.domain == 0x11223344 && d.templateSets == 2, "a valid IPFIX message: version 10, its length, our domain id, two descriptor sets");
        CHECK(d.rx.size() == 1 && d.rx[0] == std::vector<std::string>({"G4ABC", "IO91wm", "VibeServer 12.0.0-beta90", "Wideband loop"}), "the receiver record: callsign, locator, software, antenna");
        CHECK(d.tx.size() == 1 && d.tx[0] == std::vector<std::string>({"DL1XYZ", "14075612", "-17", "FT8", "1", "JO62", "1700000000"}), "the sender record: call, Hz, SNR (signed byte), mode, informationSource 1, locator, flowStartSeconds");
        CHECK(seq == 2, "the sequence advanced by the data records (receiver + 1 sender)");
        CHECK(g[0].size() % 4 == 0, "every set padded to four bytes");
        // a later datagram without the descriptors decodes with the cached ones
        int tpl0 = 0; const auto g2 = buildDatagrams(r2, rs, 1700000400, seq, 0x11223344, tpl0);
        const Decoded d2 = decode(g2[0], known);
        CHECK(d2.ok && d2.templateSets == 0 && d2.tx.size() == 1 && d2.seq == 2, "without descriptors it decodes from the cached ones, seq carried on");
    }

    std::printf("── batching, dedupe, timing (a local UDP sink) ──\n");
    {
        UdpSink sink;
        long now = 1'800'000'000;
        Reporter rp;
        rp.setClock([&] { return now; });
        rp.setRandomSeed(7);
        Config c; c.on = true; c.call = " Stuey3D-VibeSDR "; c.grid = "io91WM"; c.antenna = "Wideband loop"; c.software = "VibeServer 12.0.0-test";
        c.pskHost = "127.0.0.1"; c.pskPort = sink.port;
        rp.configure(c);
        CHECK(rp.config().call == "Stuey3D-VibeSDR" && rp.config().grid == "IO91wm", "the receiver's name kept as typed (trimmed), the grid cleaned (AA00aa)");
        Spot s; s.mode = "FT8"; s.call = "DL1XYZ"; s.grid = ""; s.snr = -12; s.rfHz = 14075612; s.slotUtc = now;
        rp.note(s);
        s.snr = -9; s.grid = "JO62"; rp.note(s);              // the same station again in the batch
        s.call = "EA1AA"; s.grid = "IN53"; s.rfHz = 14074900; rp.note(s);
        Spot ft2 = s; ft2.mode = "MFSK8"; ft2.call = "F4XYZ"; rp.note(ft2);                // ★ b100 a mode we never send (FT2 is sent now)
        Spot junk = s; junk.call = "CQ"; rp.note(junk); junk.call = "12345"; rp.note(junk); // not callsigns
        junk.call = "132XQA"; junk.grid = "PC46"; rp.note(junk); junk.call = "1H7IJH"; rp.note(junk);   // ★ beta92: no administration
        Spot hfar = s; hfar.call = "W1AW"; hfar.rfHz = 0; rp.note(hfar);
        CHECK(rp.pendingCount() == 2, "one record per call + band + mode per batch; a mode we never send, non-callsigns, false decodes (132XQA) and no frequency dropped");
        const long first = rp.nextFlushAt();
        CHECK(first - now >= kBatchSec && first - now <= kBatchSec + kStartJitterSec, "the first batch 5 minutes from start, + 0–60 s");
        now += 299; rp.tick();
        CHECK(sink.drain().empty(), "nothing sent before five minutes");
        now = first; rp.tick();
        int src1 = 0; auto got = sink.drain(&src1);
        std::map<uint16_t, Template> known;
        Decoded d = got.size() == 1 ? decode(got[0], known) : Decoded{};
        CHECK(got.size() == 1 && d.ok && d.templateSets == 2, "one datagram, with the descriptors");
        CHECK(d.tx.size() == 2, "two stations in it");
        bool dlGrid = false; for (auto& r : d.tx) if (r[0] == "DL1XYZ" && r[5] == "JO62") dlGrid = true;
        CHECK(dlGrid, "the locator a later decode carried is kept");
        CHECK(d.rx.size() == 1 && d.rx[0][0] == "Stuey3D-VibeSDR" && d.rx[0][1] == "IO91wm" && d.rx[0][3] == "Wideband loop", "the receiver record names the owner's call, the grid and the antenna");
        // the same station on the same band two minutes later: not again; on another band: at once
        now += 120; s.call = "DL1XYZ"; s.rfHz = 14075700; rp.note(s);
        CHECK(rp.pendingCount() == 0, "the same call + band + mode within kRepeatSec of its report is not reported again");
        s.rfHz = 7075600; rp.note(s);
        CHECK(rp.pendingCount() == 1, "the same call on a NEW band is reported (the page's 'change')");
        const long second = rp.nextFlushAt();
        CHECK(second - first >= kBatchSec, "the next batch at least five minutes after the last");
        now = second; rp.tick();
        int src2 = 0; got = sink.drain(&src2);
        d = got.size() == 1 ? decode(got[0], known) : Decoded{};
        CHECK(d.ok && d.templateSets == 2 && d.tx.size() == 1 && d.tx[0][1] == "7075600", "the second datagram (still within the first three: descriptors again)");
        CHECK(src1 == src2 && src1 != 0, "the same UDP source port for every datagram");
        CHECK(d.seq == 3, "the sequence counts data records (1 receiver + 2 senders before this one)");
        // ★★ beta91 the five-minute rule: still heard on 20 m in the next batch period → reported again (it was an hour)
        s.call = "DL1XYZ"; s.rfHz = 14075700; rp.note(s);
        CHECK(rp.pendingCount() == 1, "the same station still heard ≥ 5 min after its report is reported again in the next batch");
        CHECK(kRepeatSec < kBatchSec, "the repeat window is shorter than the batch spacing, so a steady station is in every batch");
        // the third and the fourth
        for (int k = 0; k < 2; ++k) {
            now = rp.nextFlushAt(); s.call = k ? "K1ABC" : "N1DQ"; rp.note(s); rp.tick();
            got = sink.drain(); d = got.size() == 1 ? decode(got[0], known) : Decoded{};
            if (k == 0) CHECK(d.ok && d.templateSets == 2, "the third datagram carries the descriptors");
            else CHECK(d.ok && d.templateSets == 0 && d.tx.size() == 1, "the fourth does not (cached by the collector)");
        }
        // an hour after the descriptors were last sent: again; and DL1XYZ on 20 m may be reported again
        now += 3600; rp.tick(); sink.drain();
        s.call = "DL1XYZ"; s.rfHz = 14075612; rp.note(s);
        CHECK(rp.pendingCount() == 1, "after an hour the same station on the same band is reported again");
        now = rp.nextFlushAt(); rp.tick();
        got = sink.drain(); d = got.size() == 1 ? decode(got[0], known) : Decoded{};
        CHECK(d.ok && d.templateSets == 2, "the descriptors again once an hour");
        // an empty batch sends nothing
        now = rp.nextFlushAt(); rp.tick();
        CHECK(sink.drain().empty(), "an empty batch sends no datagram");
        // a big batch splits
        for (int k = 0; k < 300; ++k) { Spot b = s; b.call = "M" + std::to_string(k % 10) + "A" + std::string(1, char('A' + k / 26 % 26)) + std::string(1, char('A' + k % 26)); b.rfHz = 21074000 + k; rp.note(b); }
        const size_t want = rp.pendingCount();
        now = rp.nextFlushAt(); rp.tick();
        got = sink.drain();
        size_t recs = 0; bool small = true, eachRx = true;
        for (auto& gm : got) { small = small && gm.size() <= kDatagramBytes; Decoded dd = decode(gm, known); recs += dd.tx.size(); eachRx = eachRx && dd.rx.size() == 1; }
        CHECK(got.size() >= 3 && small && recs == want && eachRx, "a full batch splits into datagrams ≤ 1400 bytes, every one with the receiver record");
        const std::string st = rp.statusJson();
        CHECK(st.find("\"on\":true") != std::string::npos && st.find("\"sentHour\":") != std::string::npos && st.find("\"call\":\"Stuey3D-VibeSDR\"") != std::string::npos, "the status line: on, call, spots sent in the hour");
        // switched off: nothing waits, nothing goes
        c.on = false; rp.configure(c); rp.note(s); now = rp.nextFlushAt() + 1000; rp.tick();
        CHECK(rp.pendingCount() == 0 && sink.drain().empty(), "off: nothing is kept or sent");
        c.on = true; c.call = ""; rp.configure(c); rp.note(s); rp.flushNow();
        CHECK(rp.pendingCount() == 0 && sink.drain().empty(), "no callsign: nothing is kept or sent");
        // ★★★ beta96 (Stuart 11-26) no spots until a VALID name (the Setup page's rule): too short, no letter, nothing sent
        for (const char* bad : { "X", "G4", "12345", "---" }) {
            c.on = true; c.call = bad; rp.configure(c); rp.note(s); rp.flushNow();
            CHECK(!rp.active() && rp.pendingCount() == 0 && sink.drain().empty(), (std::string("an invalid receiver name (\"") + bad + "\"): nothing kept or sent").c_str());
        }
        CHECK(receiverNameOk("G4ABC") && receiverNameOk("Stuey3D-VibeSDR") && receiverNameOk("PI4NOS/LPK") && !receiverNameOk("ab") && !receiverNameOk("2024"),
              "receiverNameOk = the page's pskrWhy rule (3–20, a letter)");
        // ★ V12 beta90: an RTTY skimmer spot (the shape vibe_decoder_host.h noteReporter_ sends) — kept on, dropped off
        c.call = "G4ABC"; c.on = true; rp.configure(c);
        // ★★★ 12-11 digital only (ec581faf8): the RTTY skimmer's spot is never queued; a QPSK31 one (FEC) is
        Spot rt; rt.mode = "RTTY"; rt.call = "DL1XYZ"; rt.snr = 14; rt.rfHz = 7043000; rt.slotUtc = now; rp.note(rt);
        CHECK(rp.pendingCount() == 0, "12-11: an RTTY skimmer spot is NOT queued (no error correction), even with reporting on");
        rt.mode = "QPSK31"; rp.note(rt);
        CHECK(rp.pendingCount() == 1, "…a QPSK31 spot (error-corrected) reaches the reporter when it is on");
        c.on = false; rp.configure(c); Spot rt2 = rt; rt2.call = "G4XYZ"; rp.note(rt2);
        CHECK(rp.pendingCount() == 0, "…and not when it is off");
    }

    std::printf("── WSPRnet (a local HTTP sink) ──\n");
    {
        UdpSink sink; HttpSink http;
        long now = 1'800'000'000;
        Reporter rp; rp.setClock([&] { return now; });
        Config c; c.on = true; c.wsprnet = true; c.call = "G4ABC"; c.grid = "IO91wm"; c.software = "VibeServer 12.0.0-test";
        c.pskHost = "127.0.0.1"; c.pskPort = sink.port; c.wsprHost = "127.0.0.1"; c.wsprPort = http.port;
        rp.configure(c);
        Spot w; w.mode = "WSPR"; w.call = "K1JT"; w.grid = "FN20"; w.snr = -21; w.dt = 0.3f; w.drift = 0; w.dbm = 30;
        w.rfHz = 10140211; w.slotUtc = 1293843720;   // 2011-01-01 01:02 UTC
        rp.note(w); rp.note(w);                       // the same transmission twice
        Spot w2 = w; w2.slotUtc += 120; w2.snr = -24; rp.note(w2);   // the next slot: its own line
        Spot f8; f8.mode = "FT8"; f8.call = "DL1XYZ"; f8.rfHz = 14075612; f8.slotUtc = now; rp.note(f8);
        CHECK(rp.wsprPendingCount() == 2, "each WSPR transmission once (two slots); FT8 is not a WSPRnet spot");
        rp.flushNow();
        CHECK(http.got.size() == 1, "one upload");
        const std::string& rq = http.got.empty() ? std::string() : http.got[0];
        CHECK(rq.rfind("POST /meptspots.php HTTP/1.1\r\n", 0) == 0, "POST /meptspots.php");
        CHECK(rq.find("User-Agent: VibeServer 12.0.0-test\r\n") != std::string::npos, "a clear User-Agent naming the software");
        CHECK(rq.find("name=\"call\"\r\n\r\nG4ABC\r\n") != std::string::npos && rq.find("name=\"grid\"\r\n\r\nIO91wm\r\n") != std::string::npos, "call and grid as form fields");
        CHECK(rq.find("name=\"allmept\"; filename=\"ALL_MEPT.TXT\"") != std::string::npos, "the spots as the allmept file");
        CHECK(rq.find("110101 0102   5 -21  0.3   10.140211  K1JT FN20 30 0\r\n") != std::string::npos, "the ALL_MEPT line: date time sync snr dt MHz call grid dBm drift");
        CHECK(rq.find("110101 0104") != std::string::npos && rq.find("DL1XYZ") == std::string::npos, "the next slot's line; no FT8 in the file");
        CHECK(rp.statusJson().find("\"wsprHour\":2") != std::string::npos, "the status counts the WSPR spots sent");
        // a failed upload is kept once for the next batch
        http.code = 503; Spot w3 = w; w3.slotUtc += 600; rp.note(w3); rp.flushNow();
        CHECK(rp.wsprPendingCount() == 1 && rp.statusJson().find("WSPRnet answered 503") != std::string::npos, "a failed upload: said in words, its spots kept for the next batch");
        http.code = 200; rp.flushNow();
        CHECK(rp.wsprPendingCount() == 0 && http.got.size() == 3, "…and sent then");
        // the switch off: nothing goes to WSPRnet
        c.wsprnet = false; rp.configure(c); rp.note(w3); rp.flushNow();
        CHECK(http.got.size() == 3 && rp.wsprPendingCount() == 0, "WSPRnet switch off: no upload");
        // ★★ WSPRnet's OWN callsign (Stuart 2026-11-21): the PSK Reporter name may be a name of his own
        c.wsprnet = true; c.call = "Stuey3D-VibeSDR"; c.wsprCall = ""; rp.configure(c);
        Spot w4 = w; w4.slotUtc += 1200; rp.note(w4);
        CHECK(rp.wsprPendingCount() == 0 && rp.statusJson().find("No callsign for WSPRnet") != std::string::npos,
              "a PSK Reporter name that is not a callsign and no WSPRnet callsign: nothing queued, said in the status");
        c.wsprCall = "g4abc"; rp.configure(c); rp.note(w4); rp.flushNow();
        CHECK(http.got.size() == 4 && http.got[3].find("name=\"call\"\r\n\r\nG4ABC\r\n") != std::string::npos
              && http.got[3].find("Stuey3D") == std::string::npos, "WSPRnet goes under its own callsign (upper case), never the PSK Reporter name");
        CHECK(rp.statusJson().find("\"wsprCall\":\"G4ABC\"") != std::string::npos && rp.statusJson().find("\"call\":\"Stuey3D-VibeSDR\"") != std::string::npos,
              "the status names both: PSK Reporter's name and WSPRnet's callsign");
        sink.drain();
    }

    std::printf("── the machine-wide status, the ranking ──\n");
    {
        char tmpl[] = "/tmp/spotreport-test-XXXXXX";
        const std::string dir = mkdtemp(tmpl) ? tmpl : "";
        long now = 1'800'000'000;
        Reporter rp; rp.setClock([&] { return now; }); rp.setStatusDir(dir); rp.setRadioLabel("HF loop");
        Config c; c.on = true; c.call = "G4ABC"; c.grid = "IO91"; c.pskHost = "127.0.0.1"; c.pskPort = 9;
        int asked = 0; std::string url;
        rp.setUdp([](const std::string&, int, const std::vector<uint8_t>&, std::string&) { return true; });
        rp.setHttpGet([&](const std::string& u) { ++asked; url = u; return std::string("{\"call\":\"G4ABC\",\"psk\":{\"fetched\":1800000000,\"bands\":{\"40m\":{\"reports\":5}}}}"); });
        rp.configure(c);
        // ★ beta92 the map's SPOTS: the sent hook hears each delivered batch's report count, after the lock is let go
        long hookUtc = 0; size_t hookN = 0;
        rp.setSentHook([&](long u, size_t n) { hookUtc = u; hookN += n; (void)rp.pendingCount(); /* would deadlock if still held */ });
        Spot s; s.mode = "FT8"; s.call = "DL1XYZ"; s.rfHz = 7074500; s.slotUtc = now; rp.note(s); rp.flushNow();
        CHECK(hookN == 1 && hookUtc == now, "the sent hook: 1 report at the batch's time");
        rp.note(s); rp.flushNow();
        CHECK(hookN == 1, "a repeat within 4 minutes is not a report, and not a spot");
        const std::string agg = aggregateStatus(dir, (long)std::time(nullptr));
        CHECK(agg.find("\"on\":true") != std::string::npos && agg.find("\"sentHour\":1") != std::string::npos && agg.find("\"label\":\"HF loop\"") != std::string::npos,
              "the setup page's line from this process's status file (1 spot in the hour, the radio named)");
        CHECK(rp.ranksJson().rfind("{\"on\":true,\"sent\":", 0) == 0 && rp.ranksJson().find("\"ranks\"") == std::string::npos, "no ranking until it has been fetched (12-10: the sent counts still are)");
        rp.forceRanksDue(); rp.tick();
        CHECK(asked == 1 && url == "https://vibeserver.vibesdr.net/api/ranks?call=G4ABC", "the ranking asked of the DIRECTORY, for this callsign only");
        CHECK(rp.ranksJson().find("\"ranks\":{\"call\":\"G4ABC\"") != std::string::npos, "the gallery's ranking carries the directory's answer");
        rp.tick();
        CHECK(asked == 1, "not asked again within the hour");
        c.call = "M0XYZ"; rp.configure(c);
        CHECK(rp.ranksJson().find("\"ranks\"") == std::string::npos && rp.ranksJson().rfind("{\"on\":true", 0) == 0, "another callsign: the old ranking is not shown");
        c.on = false; rp.configure(c);
        CHECK(rp.ranksJson() == "{\"on\":false}", "reporting off: no ranking shown");
        rp.setHttpGet([&](const std::string&) { return std::string("<html>error</html>"); });
        c.on = true; c.call = "G4ABC"; rp.configure(c); rp.forceRanksDue(); rp.tick();
        CHECK(rp.ranksJson().find("\"40m\":{\"reports\":5}") != std::string::npos && rp.ranksJson().find("<html>") == std::string::npos,
              "an answer that is not the directory's JSON never replaces the last good one");
        std::string rm = "rm -rf '" + dir + "'"; if (!dir.empty()) (void)!std::system(rm.c_str());
    }

    std::printf("── beta94 once per batch per CALL + BAND + MODE (PSK Reporter's limit, not per call) ──\n");
    {
        UdpSink sink;
        long now = 1'800'000'000;
        Reporter rp; rp.setClock([&] { return now; }); rp.setRandomSeed(5);
        Config c; c.on = true; c.call = "G4ABC"; c.grid = "IO91wm"; c.pskHost = "127.0.0.1"; c.pskPort = sink.port;
        rp.configure(c);
        auto reportsIn = [&] { std::map<uint16_t, Template> k; std::vector<std::vector<std::string>> tx;
                               for (auto& g : sink.drain()) { Decoded d = decode(g, k); tx.insert(tx.end(), d.tx.begin(), d.tx.end()); } return tx; };
        Spot s; s.mode = "FT8"; s.call = "DL1XYZ"; s.snr = -10; s.slotUtc = now; s.rfHz = 7074500; rp.note(s);   // 40 m FT8
        s.rfHz = 10136500; rp.note(s);                                                                      // 30 m FT8
        rp.flushNow();
        auto tx = reportsIn();
        CHECK(tx.size() == 2 && tx[0][0] == "DL1XYZ" && tx[1][0] == "DL1XYZ" && tx[0][1] != tx[1][1], "the same call on 40 m FT8 and 30 m FT8 in one batch: 2 reports");
        now += kBatchSec;
        s.rfHz = 7074500; rp.note(s); s.rfHz = 7075100; s.grid = "JO62"; rp.note(s);                         // twice on 40 m FT8
        rp.flushNow(); tx = reportsIn();
        CHECK(tx.size() == 1 && tx[0][5] == "JO62", "the same call twice on 40 m FT8 in one batch: 1 report, the later locator kept");
        now += 60;
        rp.note(s); s.rfHz = 10136500; rp.note(s);
        CHECK(rp.pendingCount() == 1, "40 m again within kRepeatSec of its report: none; 30 m (last reported a batch ago) is due");
        Spot f4 = s; f4.mode = "FT4"; f4.rfHz = 7047500; rp.note(f4);
        CHECK(rp.pendingCount() == 2, "the same call in another MODE on the same band is its own report");
        rp.flushNow(); (void)reportsIn();
        now += 30; s.rfHz = 7074500; rp.note(s); s.rfHz = 10136500; rp.note(s); rp.note(f4);
        CHECK(rp.pendingCount() == 0, "a repeat within kRepeatSec still gives none, on every band and mode");
    }

    std::printf("── beta94 the queue's bound and the DROPPED count (an all-band contest batch) ──\n");
    {
        UdpSink sink;
        long now = 1'800'000'000;
        char tmpl[] = "/tmp/vibe-spotdrop-XXXXXX";
        const std::string dir = mkdtemp(tmpl) ? tmpl : "";
        Reporter rp; rp.setClock([&] { return now; }); rp.setRandomSeed(3);
        rp.setStatusDir(dir); rp.setRadioLabel("All-band");
        Config c; c.on = true; c.call = "G4ABC"; c.grid = "IO91wm"; c.software = "VibeServer 12.0.0-test";
        c.pskHost = "127.0.0.1"; c.pskPort = sink.port;
        rp.configure(c);
        CHECK(kMaxPending == 8000, "the queue holds 8000 stations (was 2000)");
        // ★ the memory bound: a waiting spot's node, estimated from the types (key + Spot + mode + band + the tree's node)
        const size_t perSpot = sizeof(std::string) * 3 + sizeof(Spot) + 4 * sizeof(void*) + 16;
        std::printf("        ~%zu bytes a waiting spot here; full queue ~%.2f MB\n", perSpot, perSpot * kMaxPending / 1048576.0);
        CHECK(perSpot <= 320 && perSpot * kMaxPending <= 3u * 1024 * 1024, "a full queue stays under 3 MB (the 256 MB floor: bounded, small)");
        CHECK(kMaxRecent >= kMaxPending && kMaxDroppedTracked <= kMaxPending, "the repeat memory holds a full batch; the dropped set is bounded too");
        auto callOf = [](int k) {   // DL0AAA… — distinct, plausible, Germany's prefix
            return std::string("DL") + char('0' + k % 10) + char('A' + (k / 10) % 26) + char('A' + (k / 260) % 26) + char('A' + (k / 6760) % 26);
        };
        const int over = 1234;
        Spot s; s.mode = "FT8"; s.snr = -10; s.slotUtc = now;
        for (int k = 0; k < (int)kMaxPending + over; ++k) { s.call = callOf(k); s.rfHz = 14074000 + (k % 3000); rp.note(s); }
        CHECK(rp.pendingCount() == kMaxPending, "overfilled by 1234: the queue stops at its cap");
        CHECK(rp.droppedThisBatch() == (size_t)over, "…and the 1234 turned away are counted");
        for (int k = (int)kMaxPending; k < (int)kMaxPending + over; ++k) { s.call = callOf(k); rp.note(s); }   // heard again
        CHECK(rp.droppedThisBatch() == (size_t)over, "a dropped station heard again in the batch is counted once, not per decode");
        CHECK(rp.statusJson().find("\"droppedHour\":1234") != std::string::npos, "the status line says dropped: 1234 before the batch goes");
        auto aggDropped = [&] { const std::string a = aggregateStatus(dir, (long)std::time(nullptr)); const size_t p = a.find("\"droppedHour\":");
                                return p == std::string::npos ? -1L : std::atol(a.c_str() + p + 14); };
        CHECK(!dir.empty() && aggDropped() > 0, "the setup page's line shows the drop at once (written at the first drop, not only at the batch)");
        now += 10; s.call = callOf(kMaxPending + over); rp.note(s); now -= 10;
        CHECK(aggregateStatus(dir, (long)std::time(nullptr)).find("\"droppedHour\":1235") != std::string::npos,
              "…and kept current while drops go on (rewritten at most every 10 s)");
        now = rp.nextFlushAt(); rp.tick();
        size_t recs = 0; std::map<uint16_t, Template> k2; for (auto& g : sink.drain()) recs += decode(g, k2).tx.size();
        CHECK(recs == kMaxPending, "the batch carries the full 8000");
        const std::string st = rp.statusJson();
        CHECK(st.find("\"sentHour\":8000") != std::string::npos && st.find("\"droppedHour\":1235") != std::string::npos && rp.droppedThisBatch() == 0,
              "after the batch: 8000 sent, 1235 dropped in the hour, the batch's set emptied");
        CHECK(aggDropped() == 1235, "the setup page's line after the batch: dropped 1235");
        // the next batch: room again — the dropped ones are reported now (they were not reported, so no repeat window)
        for (int k = (int)kMaxPending; k < (int)kMaxPending + over; ++k) { s.call = callOf(k); rp.note(s); }
        CHECK(rp.pendingCount() == (size_t)over && rp.droppedThisBatch() == 0, "the next batch takes the stations dropped before");
        now += 3601; rp.flushNow(); (void)sink.drain();
        CHECK(rp.statusJson().find("\"droppedHour\":0") != std::string::npos && rp.statusJson().find("\"droppedTotal\":1235") != std::string::npos,
              "an hour on: dropped in the hour back to 0; the total since start kept");
        c.on = false; rp.configure(c);
        CHECK(rp.droppedThisBatch() == 0, "switched off: nothing kept");
        std::string rm = "rm -rf '" + dir + "'"; if (!dir.empty()) (void)!std::system(rm.c_str());
    }

    std::printf("── helpers ──\n");
    // ★★ The RECEIVER's name is what the owner typed (Stuart 2026-11-21: "Stuey3D-VibeSDR"); a HEARD call stays strict.
    CHECK(cleanCall("Stuey3D-VibeSDR") == "Stuey3D-VibeSDR", "the receiver's name keeps its case and '-'");
    CHECK(cleanCall(" G4ABC/P ") == "G4ABC/P" && cleanCall("WESSEX") == "WESSEX", "a callsign or a plain name (no digit) as typed");
    CHECK(cleanCall("ABCDEFGHIJKLMNOPQRSTUVWXYZ").size() == 20 && cleanCall("a b<c>") == "abc", "≤ 20, nothing outside letters, digits, / and -");
    CHECK(wsprCallOf("", "G4ABC") == "G4ABC" && wsprCallOf("", "stuey3d") == "STUEY3D", "WSPRnet: empty = the PSK Reporter name when it is a callsign");
    CHECK(wsprCallOf("", "Stuey3D-VibeSDR").empty() && wsprCallOf("", "WESSEX").empty(), "…never a name with '-' or no digit");
    CHECK(wsprCallOf("m0xyz", "Stuey3D-VibeSDR") == "M0XYZ" && wsprCallOf("NOTACALL", "G4ABC").empty(), "its own callsign wins; a bad one sends nothing");
    CHECK(cleanHeardCall("g4abc") == "G4ABC" && cleanHeardCall("G4ABC-") == "G4ABC" && plausibleCall(cleanHeardCall("g4abc")), "a heard call is upper-cased and cut to A–Z 0–9 /");
    CHECK(adifMode("ft8") == "FT8" && adifMode("Q65-60A") == "Q65" && adifMode("FST4W-120") == "FST4W" && adifMode("MFSK8").empty(), "ADIF mode names; a name we never send is empty");
    CHECK(adifMode("FT2") == "FT2" && adifMode("ft2") == "FT2", "b100: FT2 is sent under the name PSK Reporter already files it under");
    // ★★★ 12-11 DIGITAL ONLY (PSK Reporter flagged b103; 5d33fe283, ec581faf8, 4f67a8bf1): no mode without error correction
    CHECK(adifMode("JTTY").empty() && adifMode("jtty").empty(), "12-11: JTTY is never sent (MadPsy)");
    CHECK(adifMode("CW").empty() && adifMode("cw").empty(), "12-11: CW is never sent (the skimmer's busts repeated)");
    CHECK(adifMode("RTTY").empty() && adifMode("rtty").empty(), "12-11: RTTY is never sent (no error correction)");
    CHECK(adifMode("PSK31").empty() && adifMode("PSK63").empty(), "12-11: plain PSK31/PSK63 (BPSK) is never sent either");
    CHECK(adifMode("BPSK31").empty() && adifMode("BPSK63").empty() && adifMode("BPSK125").empty(), "12-11: the PSK skimmer's BPSK is never sent (no error correction)");
    CHECK(adifMode("QPSK31") == "QPSK31" && adifMode("QPSK63") == "QPSK63", "…QPSK (convolutional code) still is");
    CHECK(cleanGrid("io91wm") == "IO91wm" && cleanGrid("RR73").empty() && cleanGrid("-12").empty() && cleanGrid("ZZ99").empty(), "grids: AA00aa only, never a report");
    CHECK(gridOf(51.5, -0.12) == "IO91wm", "grid from a position (London)");
    CHECK(plausibleCall("G4ABC") && plausibleCall("EA8/DF4UE") && !plausibleCall("CQ") && !plausibleCall("12345") && !plausibleCall("/G4ABC"), "callsign shape");
    CHECK(std::string(bandOf(7074000)) == "40m" && std::string(bandOf(14074000)) == "20m" && std::string(bandOf(9000000)).empty(), "band names");

    std::printf("── 12-10 the ranking's HISTORY + this server's SENT-BY-BAND counts (the gallery's PSK REPORTER tab) ──\n");
    {
        char tmpl[] = "/tmp/spotreport-hist-XXXXXX";
        const std::string dir = mkdtemp(tmpl) ? tmpl : "";
        long now = 1'800'000'000;
        int round = 0;
        auto body = [&](int r) { return "{\"call\":\"G4ABC\",\"psk\":{\"fetched\":" + std::to_string(1'800'000'000 + r * 3600) + ",\"bands\":{\"40m\":{\"reports\":" + std::to_string(10 + r) + "}}}}"; };
        Config c; c.on = true; c.call = "G4ABC"; c.grid = "IO91"; c.pskHost = "127.0.0.1"; c.pskPort = 9;
        {
            Reporter rp; rp.setClock([&] { return now; }); rp.setDataDir(dir);
            rp.setUdp([](const std::string&, int, const std::vector<uint8_t>&, std::string&) { return true; });
            rp.setHttpGet([&](const std::string&) { return body(round); });
            rp.configure(c);
            CHECK(rp.ranksHistoryJson() == "{\"on\":true,\"call\":\"G4ABC\",\"snaps\":[]}", "no history before the first fetch");
            for (round = 0; round < 3; ++round) { rp.forceRanksDue(); rp.tick(); now += 3600; }
            CHECK(rp.historyCount() == 3, "a snapshot per hourly fetch");
            rp.forceRanksDue(); round = 2; rp.tick();
            CHECK(rp.historyCount() == 3, "the same directory answer again (another process, a held round): not kept twice");
            const std::string h = rp.ranksHistoryJson();
            CHECK(h.find("{\"t\":1800000000,\"r\":{\"call\":\"G4ABC\"") != std::string::npos && h.find("\"reports\":12") != std::string::npos,
                  "served oldest first, our fetch time + the directory's answer");
            // ★ the sent counts: two stations on 40 m (two countries), one on 20 m; a repeat in the same batch is one report
            Spot a; a.mode = "FT8"; a.call = "DL1XYZ"; a.rfHz = 7074500; a.slotUtc = now; rp.note(a); rp.note(a);
            Spot b = a; b.call = "F5ABC"; rp.note(b);
            Spot d = a; d.call = "DL2QQ"; d.rfHz = 14074500; rp.note(d);
            rp.flushNow();
            const std::string r = rp.ranksJson();
            CHECK(r.find("\"40m\":{\"reports\":2,\"countries\":2}") != std::string::npos && r.find("\"20m\":{\"reports\":1,\"countries\":1}") != std::string::npos,
                  "sent in 24 h by band: reports + distinct countries");
            CHECK(r.find("\"all\":{\"reports\":3,\"countries\":2}") != std::string::npos, "…and over all bands (countries counted once)");
        }
        {   // ★ a restart (a new reporter, the same data dir): the day is still there
            Reporter rp; rp.setClock([&] { return now + 60; }); rp.setDataDir(dir);
            rp.setHttpGet([&](const std::string&) { return std::string(); });
            rp.configure(c);
            CHECK(rp.historyCount() == 3, "a restart keeps the history (read from the data dir)");
            CHECK(rp.ranksJson().find("\"ranks\":{\"call\":\"G4ABC\"") != std::string::npos, "…and its newest snapshot stands in for ranks.json until the first fetch");
            CHECK(rp.ranksJson().find("\"40m\":{\"reports\":2,\"countries\":2}") != std::string::npos, "…and the sent counts (another process reads the same file)");
            now += 25 * 3600;
            CHECK(rp.ranksJson().find("\"bands\":{}") != std::string::npos, "sent counts older than 24 hours are let go");
            c.on = false; rp.configure(c);
            CHECK(rp.ranksHistoryJson() == "{\"on\":false}", "reporting off: no history shown");
        }
        {   // ★★ 12-10 the bands background decoding reports: in ranks.json, low → high; joined across processes by status line
            Reporter rp; rp.setClock([&] { return now; }); rp.setStatusDir(dir);
            c.on = true; rp.configure(c);
            CHECK(rp.ranksJson().find("reportBands") == std::string::npos, "nobody has said which bands: no reportBands (an older server's answer)");
            rp.setReportBands({"40m", "2200m", "80m", "40m", "nonsense"});
            CHECK(rp.ranksJson().find("\"reportBands\":[\"2200m\",\"80m\",\"40m\"]") != std::string::npos, "the reported bands, low to high, once each");
            CHECK(bgDecoderReports("spots-band") && bgDecoderReports("cw-skim-48") && bgDecoderReports("ft8") && !bgDecoderReports("navtex") && !bgDecoderReports("wefax"),
                  "only the decoders that feed PSK Reporter count");
            {   // another radio process's status line (the RSP on the same box) adds its bands
                FILE* f = std::fopen((dir + "/spotreport-999999.json").c_str(), "w");
                std::fputs("{\"on\":true,\"reportBands\":[\"630m\",\"30m\"]}", f); std::fclose(f);
            }
            CHECK(rp.ranksJson().find("\"reportBands\":[\"2200m\",\"630m\",\"80m\",\"40m\",\"30m\"]") != std::string::npos, "…joined with every radio process's");
            Reporter door; door.setClock([&] { return now; }); door.setPeerDir(dir); door.configure(c);
            CHECK(door.ranksJson().find("\"reportBands\":[\"2200m\",\"630m\",\"80m\",\"40m\",\"30m\"]") != std::string::npos, "the front door (sends nothing) reads the radios'");
            rp.setReportBands({});
            CHECK(rp.ranksJson().find("\"reportBands\":[\"630m\",\"30m\"]") != std::string::npos, "a radio whose background decoding reports nothing adds none");
            std::remove((dir + "/spotreport-999999.json").c_str());
        }
        {   // ★★ 12-10 "currently sending": reports a minute by mode over the whole batches of the last 20 minutes
            Reporter rp; long t = 1'950'000'000; rp.setClock([&] { return t; });
            rp.setUdp([](const std::string&, int, const std::vector<uint8_t>&, std::string&) { return true; });
            c.on = true; rp.configure(c);
            int seq = 0;
            auto spots = [&](const char* mode, int n, double hz) {
                for (int i = 0; i < n; ++i, ++seq) {
                    Spot x; x.mode = mode; x.rfHz = hz; x.slotUtc = t;
                    x.call = std::string("G4") + char('A' + seq / 676 % 26) + char('A' + seq / 26 % 26) + char('A' + seq % 26);
                    rp.note(x);
                }
            };
            CHECK(rp.rateJson() == "{\"on\":true,\"total\":0.0,\"modes\":{},\"windowMin\":20}", "nothing sent yet: 0, no modes");
            spots("FT8", 10, 7074500); rp.flushNow();
            CHECK(rp.rateJson().find("\"total\":2.0,\"modes\":{\"FT8\":2.0}") != std::string::npos, "one batch: its reports over five minutes (10 → 2.0/min)");
            t += 300; spots("FT8", 20, 7074500); rp.flushNow();
            t += 300; spots("FT8", 10, 14074500); spots("JS8", 5, 7078000); rp.flushNow();   // ★ 12-11 JS8, not CW (CW is never sent)
            CHECK(rp.rateJson().find("\"total\":3.5,\"modes\":{\"FT8\":3.0,\"JS8\":0.5}") != std::string::npos,
                  "three batches: the reports after the first over the ten minutes they span (FT8 30 → 3.0/min, JS8 5 → 0.5)");
            t += 300; rp.flushNow();
            CHECK(rp.rateJson().find("\"FT8\":2.0") != std::string::npos && rp.rateJson().find("\"JS8\":0.3") != std::string::npos, "an empty batch counts as 0 sent (the rate falls)");
            t += 30 * 60;
            CHECK(rp.rateJson().find("\"total\":0.0") != std::string::npos, "nothing in the last 20 minutes: 0");
            c.on = false; rp.configure(c);
            CHECK(rp.rateJson() == "{\"on\":false}", "reporting off: no rate");
        }
        {   // ★ bounded: 49 hours, kRankHistMax entries
            Reporter rp; long t = 1'900'000'000; rp.setClock([&] { return t; });
            int n = 0; rp.setHttpGet([&](const std::string&) { return "{\"call\":\"G4ABC\",\"n\":" + std::to_string(n++) + "}"; });
            c.on = true; rp.configure(c);
            for (int i = 0; i < 80; ++i) { rp.forceRanksDue(); rp.tick(); t += 3600; }
            CHECK(rp.historyCount() <= 50, "the history is bounded (49 hours of hourly snapshots)");
        }
        std::string rm = "rm -rf '" + dir + "'"; if (!dir.empty()) (void)!std::system(rm.c_str());
    }

    // ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (opt-in) — the scanner, the schedule, the shared file, 24 h keep, stale/failed
    std::printf("── PSK Reporter's own totals ──\n");
    {
        // the answer's shape (2026-12-10 23:03 UTC, trimmed): a big activeReceiver list BEFORE the figures, as in the real one
        std::string big = "doNothing({ \"currentSeconds\":1796943516.85\n,\"badQrg\":{\"JQ7GAD\":{\"80m\":1}}\n,\"activeReceiver\":[";
        while (big.size() < 1'700'000) big += "{\"callsign\":\"G4ABC\",\"locator\":\"IO92\",\"frequency\":14074000,\"region\":\"rawReports countriesSeen\"},";
        big += "{}]\n,\"receptionReport\":[{\"receiverCallsign\":\"STUEY3D-VIBESDR\"}]\n,\"rawReports\":[{\"last24hours\":57953,\"lastweek\":334901}]\n"
               ",\"countriesSeenDetail\":[{\"last24hours\":3,\"lastweek\":9}]\n,\"countriesSeen\":[{\"lastweek\":176,\"last24hours\":160}]\n"
               ",\"receiverInfo\":[{\"flowStartSeconds\":1796943789, \"callsign\":\"STUEY3D-VibeSDR\"}]\n});";
        for (size_t step : {size_t(1), size_t(7), size_t(4096), size_t(16384), big.size()}) {
            StatsScanner sc; size_t at = 0;
            while (at < big.size() && sc.feed(big.data() + at, std::min(step, big.size() - at))) at += std::min(step, big.size() - at);
            const OwnStats r = sc.result();
            if (step == 1 || step == big.size()) {
                CHECK(r.reports24 == 57953 && r.reportsWeek == 334901 && r.countries24 == 160 && r.countriesWeek == 176,
                      step == 1 ? "scanner: the figures, fed one byte at a time (keys split across chunks)" : "scanner: the figures, in one piece");
            } else CHECK(r.reports24 == 57953 && r.countries24 == 160, "scanner: the figures, any chunk size");
        }
        { StatsScanner sc; std::string t = "\"countriesSeenDetail\":[{\"last24hours\":3}]"; sc.feed(t.data(), t.size());
          CHECK(sc.result().countries24 == -1, "\"countriesSeenDetail\" is not \"countriesSeen\""); }
        { StatsScanner sc; std::string chunk(1 << 20, 'x'); bool go = true; for (int i = 0; i < 8 && go; ++i) go = sc.feed(chunk.data(), chunk.size());
          CHECK(!go && sc.tooBig() && !sc.done(), "past the size cap: reading stops, nothing taken"); }
        { StatsScanner sc; std::string t = "\"rawReports\":[{\"last24hours\":99999999999}],\"countriesSeen\":[{\"last24hours\":x}]"; sc.feed(t.data(), t.size());
          CHECK(!sc.done() && sc.result().reports24 == -1, "nonsense numbers are not figures"); }
        CHECK(statsUrl("STUEY3D-VibeSDR") == "https://retrieve.pskreporter.info/query?callback=doNothing&statistics=1&noactive=1&nolocator=1"
                                               "&flowStartSeconds=-300&rptlimit=1&receiverCallsign=STUEY3D-VibeSDR&appcontact=VibeSDR",
              "the map page's own query; appcontact is a generic name, never an address");
        CHECK(statsUrl("G4ABC/P").find("G4ABC%2FP") != std::string::npos, "the name is URL-encoded");

        char tmpl[] = "/tmp/vs-pskr-own-XXXXXX";
        const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string();
        Config c; c.call = "G4ABC"; c.grid = "IO92"; c.software = "VibeServer test";
        int asked = 0; bool fail = false; std::string lastUrl;
        StreamGet fake = [&](const std::string& u, const std::function<bool(const char*, size_t)>& sink, std::string& err) {
            ++asked; lastUrl = u;
            if (fail) { err = "PSK Reporter did not answer within 60 s"; return false; }
            for (size_t at = 0; at < big.size(); at += 16384) if (!sink(big.data() + at, std::min<size_t>(16384, big.size() - at))) break;
            return true;
        };
        {   // ★ off by default: never asked, nothing in ranks.json
            Reporter rp; long t = 1'900'000'000; rp.setClock([&] { return t; }); rp.setStatsGet(fake);
            CHECK(!Config().stats, "the switch is OFF by default");
            c.on = true; c.stats = false; rp.configure(c);
            for (int i = 0; i < 3; ++i) { rp.forceStatsDue(); rp.tick(); t += 3600; }
            CHECK(asked == 0 && rp.ranksJson().find("\"own\"") == std::string::npos, "off: PSK Reporter is never asked, ranks.json has no \"own\"");
        }
        {   // ★★ 12-12 the ranks fetch follows the directory's :30 round — at :33 + 0–5 min, one an hour
            const long h0 = 1'800'000'000 - (1'800'000'000 % 3600);
            CHECK(nextRankSlot(h0 + 10 * 60, 0) == h0 + 33 * 60, ":10 → this hour's :33");
            CHECK(nextRankSlot(h0 + 33 * 60, 120) == h0 + 3600 + 35 * 60, "fetched at :33 → next hour's :35 (its spread), never again this hour");
            CHECK(nextRankSlot(h0 + 36 * 60, 299) == h0 + 3600 + 33 * 60 + 299, "fetched at :36 (a late spread) → next hour's");
            CHECK(nextRankSlot(h0 + 32 * 60, 240) == h0 + 37 * 60, ":32 → this hour's :37");
        }
        {   // ★ on: a few minutes in, then hourly with jitter; the figures; persisted; restart does not refetch; 24 h keep
            Reporter rp; long t = 1'900'000'000; rp.setClock([&] { return t; }); rp.setStatsGet(fake); rp.setDataDir(dir);
            c.on = true; c.stats = true; rp.configure(c);
            const long due = rp.statsDueAt();
            CHECK(due >= t + 120 && due <= t + 120 + kStatsJitterSec, "switched on: the first ask 2–12 min later, never at once");
            rp.tick(); CHECK(asked == 0, "not before it is due");
            t = due; rp.tick();
            CHECK(asked == 1 && lastUrl == statsUrl("G4ABC"), "due: asked once, for this receiver name");
            const long next = rp.statsDueAt();
            CHECK(next >= t + 3600 && next <= t + 3600 + kStatsJitterSec, "then hourly + 0–10 min");
            const std::string j = rp.ranksJson();
            CHECK(j.find("\"own\":{\"attemptAt\":" + std::to_string(t) + ",\"fetched\":" + std::to_string(t) + ",\"reports24\":57953,\"countries24\":160,\"reportsWeek\":334901,\"countriesWeek\":176}") != std::string::npos,
                  "ranks.json carries PSK Reporter's own totals and when they were fetched");
            FILE* f = std::fopen((dir + "/pskr-own-24h.txt").c_str(), "r"); char buf[512] = {0}; if (f) { (void)!std::fread(buf, 1, 511, f); std::fclose(f); }
            CHECK(std::string(buf).find("57953") != std::string::npos && std::string(buf).size() < 200 && std::string(buf).find("activeReceiver") == std::string::npos,
                  "only the totals are kept on disk (one short line), never the answer");
            // a restart 10 min later: the figure is back at once, and the machine does not ask again within the hour
            Reporter r2; long t2 = t + 600; r2.setClock([&] { return t2; }); r2.setStatsGet(fake); r2.setDataDir(dir);
            r2.configure(c); r2.forceStatsDue(); r2.tick();
            CHECK(asked == 1 && r2.ranksJson().find("\"reports24\":57953") != std::string::npos, "after a restart: the last answer stands, no new ask within the hour (one fetch a machine)");
            // stale: 2 h on, nothing new → no figure (staleSince instead)
            t2 = t + 2 * 3600 + 60;
            const std::string js = r2.ranksJson();
            CHECK(js.find("\"reports24\"") == std::string::npos && js.find("\"staleSince\":" + std::to_string(t)) != std::string::npos, "older than 2 h: the figure is not served (staleSince says why)");
            // failed: the next ask fails → error, no figures
            fail = true; r2.forceStatsDue(); r2.tick();
            const std::string jf = r2.ranksJson();
            CHECK(asked == 2 && jf.find("\"error\":\"PSK Reporter did not answer within 60 s\"") != std::string::npos && jf.find("\"reports24\"") == std::string::npos,
                  "a failed fetch: the error in words, no figure");
            // 24 h: past a day the figures are deleted from the file (the fetch due then fails too, so nothing new replaces them)
            t2 = t + kStatsKeepSec + 60; r2.tick();
            fail = false;
            FILE* g = std::fopen((dir + "/pskr-own-24h.txt").c_str(), "r"); char b2[512] = {0}; if (g) { (void)!std::fread(b2, 1, 511, g); std::fclose(g); }
            CHECK(std::string(b2).find("57953") == std::string::npos && r2.ownStats().reports24 == -1, "older than 24 h: the figures are DELETED, never shown");
            // switched off: nothing kept
            c.stats = false; r2.configure(c);
            CHECK(::access((dir + "/pskr-own-24h.txt").c_str(), F_OK) != 0 && r2.ranksJson().find("\"own\"") == std::string::npos, "switched off: the file is removed");
        }
        {   // ★ another receiver name's figures are never ours
            Reporter rp; long t = 1'900'000'000; rp.setClock([&] { return t; }); rp.setStatsGet(fake); rp.setDataDir(dir);
            c.on = true; c.stats = true; c.call = "G4ABC"; rp.configure(c); rp.forceStatsDue(); rp.tick();
            c.call = "M0XYZ"; rp.configure(c);
            CHECK(rp.ranksJson().find("\"reports24\"") == std::string::npos, "a new receiver name: the old name's figures are not shown");
        }
        {   // ★ an answer without the figures: said, not invented
            Reporter rp; long t = 1'900'000'000; rp.setClock([&] { return t; });
            rp.setStatsGet([](const std::string&, const std::function<bool(const char*, size_t)>& sink, std::string&) { std::string x = "doNothing({\"x\":1});"; sink(x.data(), x.size()); return true; });
            c.on = true; c.stats = true; c.call = "G4ABC"; rp.configure(c); rp.forceStatsDue(); rp.tick();
            CHECK(rp.ranksJson().find("had no 24-hour totals") != std::string::npos && rp.ranksJson().find("\"reports24\"") == std::string::npos, "an answer without the totals: said in words, no figure");
        }
        if (!dir.empty()) { std::string rm = "rm -rf '" + dir + "'"; (void)!std::system(rm.c_str()); }
    }

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
