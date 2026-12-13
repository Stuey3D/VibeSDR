// test-hfdl-systable.cpp — the HFDL frequency list learnt from the air (vibe_hfdl_systable.h, Stuart 12-13).
//
// 1. THE SQUITTER ON REAL BYTES: eight frame-checked squitters our decoder took off the Air's RX888 capture of 2026-12-11
//    (5720 kHz Reykjavik ×7, 17967 kHz Al Muharraq ×1) — the system table version and every in-use mask must equal what
//    dumphfdl 1.7.0 decoded from the same IQ (a black-box reference, embedded below; Al Muharraq's had none). Over the whole two hours the same
//    comparison gave 202 of dumphfdl's 204 squitters matched, 0 different (12-13, the hfdl-systable branch note).
// 2. THE DECODER HANDS THEM OVER: a real squitter and a system table part, modulated (the test-hfdl modulator) and decoded
//    by a Demod and by HfdlRun (a listener's / USB path) — the bytes arrive unchanged in the store.
// 3. THE SYSTEM TABLE (⚠ the PDU layout is ASSUMED — none has been captured; these are CONSTRUCTED parts): parse, the
//    version gate, partial / garbled / disagreeing / too-small tables refused, the squitters' say-so, persistence (read
//    back, a damaged file refused, an older file ignored) and the background plan picking up a new frequency.
#include "vibe_bgdecode_ndb.h"
#include "vibe_bg_everything.h"
#include "vibe_avi_tx.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
namespace st = vibehfdl::systable;
using cf32 = std::complex<float>;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); c ? passes++ : fails++; }

static std::vector<uint8_t> hex(const char* h) { std::vector<uint8_t> b; for (size_t i = 0; h[i] && h[i + 1]; i += 2) b.push_back(uint8_t(std::strtoul(std::string(h + i, 2).c_str(), nullptr, 16))); return b; }
static std::string tmpDir() {
    char t[256]; std::snprintf(t, sizeof t, "%s/hfdlsys-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
    return mkdtemp(t) ? std::string(t) : std::string();
}

/** Real squitters (our decoder, the Air 12-11) and dumphfdl's decode of the same bursts: frame index, version, masks. */
struct RealSq { const char* hex; int frame; int ver; std::vector<std::pair<int, uint32_t>> st; };
static const std::vector<RealSq>& realSquitters() {
    static const std::vector<RealSq> v = {
        { "10837b73eb211f000000000000000000bf0100fff11fff010000401b0000000000007f611916f11ffeb4b4fe0000fefefefefefe00348002008f030000390200c64a", 891, 52, { { 3, 0x28 }, { 15, 0x03 }, { 16, 0x23 } } },
        { "10837e7315f11b00f01fff01000e03000f931b12711a00001eefd110000000000000078330a7a110fe0000fe0000fefe0000fefe003480020085050060480400949c", 894, 52, { { 3, 0x28 }, { 5, 0x05 }, { 6, 0x44 } } },
        { "10837f7300001eefd110000000000000078330a7a11009d719b7b11bff0100000000000000b4f11ffeb5c6fecfe1fefef900fefe0034800200878200809800005206", 895, 52, { { 3, 0x28 }, { 7, 0x82 }, { 8, 0x09 } } },
        { "1083807309d719b7b11bff0100000000000000b4f11f0000000df11017511bc6f11fcf111e00f01ffe00fefefefefefefefefefe0034800200890002a03800004c0e", 896, 52, { { 3, 0x28 }, { 9, 0x200 }, { 10, 0x03 } } },
        { "108381730000000df11017511bc6f11fcf111e00f01f000000b4f11f1201000000001b0100000000fe0000fe0210fefeaac9cde400348002008b1000d0c800008553", 897, 52, { { 3, 0x28 }, { 11, 0x10 }, { 13, 0x0C } } },
        { "108383731a010000000000000000f01f020111b4f11faa911ccd411e00000000501b00b01100d011fec0c1fed9e9fefef5f900fe0034800200902300108901003349", 899, 52, { { 3, 0x28 }, { 16, 0x23 }, { 17, 0x18 } } },
        { "10838473aa911ccd411e00000000501b00b01100d0111a010000f01f00001cc12111d90100000000fe00fefefefefefefefefefe0034800200812400204818002926", 900, 52, { { 3, 0x28 }, { 1, 0x24 }, { 2, 0x184 } } },
    };
    return v;
}

static void squitterChecks() {
    std::printf("── 1. the squitter, on real bytes ──\n");
    int good = 0, crc = 0;
    for (const auto& r : realSquitters()) {
        const auto b = hex(r.hex);
        crc += b.size() == 66 && vibehfdl::crcOk(b.data(), 64);
        st::Squitter q;
        bool same = st::parseSquitter(b.data(), b.size(), q) && q.frameIndex == r.frame && q.version == r.ver && q.status.size() == r.st.size() && q.gs == 3;
        for (size_t i = 0; same && i < r.st.size(); ++i) same = q.status[i].gs == r.st[i].first && q.status[i].mask == r.st[i].second && q.status[i].utcSync;
        good += same;
        if (!same) std::printf("    differs: frame %d\n", r.frame);
    }
    ok(crc == int(realSquitters().size()), "every recorded squitter passes the frame check (" + std::to_string(crc) + ")");
    ok(good == int(realSquitters().size()), "version 52 and every station's in-use mask as dumphfdl decoded them (" + std::to_string(good) + " of " + std::to_string(realSquitters().size()) + ")");
    // Al Muharraq on 17967 kHz (no reference: dumphfdl gave none on that channel) — its own mask must name the frequency it was heard on
    const auto b = hex("008fe793000000000000000000000000000000000000000000000000000000000000000000000000fefefefefefefefefefefefe00343000008e040000390200448b");
    st::Squitter q;
    const bool p = vibehfdl::crcOk(b.data(), 64) && st::parseSquitter(b.data(), b.size(), q);
    double heard = 0; for (const auto& s : st::baseline()->stations) if (s.id == 15) for (size_t i = 0; i < s.khz.size(); ++i) if (p && (q.status[0].mask >> i & 1) && s.khz[i] == 17967) heard = s.khz[i];
    ok(p && q.gs == 15 && q.version == 52 && heard == 17967, "a second station (15, Al Muharraq, heard on 17967): its in-use bits include 17967 in v52's order");
    const auto r0 = hex(realSquitters()[0].hex);
    std::vector<uint8_t> mpdu = r0; mpdu[0] |= 1;
    ok(!st::parseSquitter(mpdu.data(), mpdu.size(), q), "an MPDU (byte 0 bit 0 set) is not a squitter");
}

/** A real squitter re-stamped: another version and/or sender, the frame check redone. */
static std::vector<uint8_t> squitterAs(int version, int gs, size_t which = 0) {
    auto b = hex(realSquitters()[which].hex);
    b[53] = uint8_t(version & 0xFF); b[54] = uint8_t((b[54] & 0xF0) | ((version >> 8) & 0x0F));
    b[1] = uint8_t(0x80 | gs);
    const uint16_t c = vibehfdl::fcs16(b.data(), 64); b[64] = uint8_t(c); b[65] = uint8_t(c >> 8);
    return b;
}
/** v52 plus new frequencies: Shannon 6603 kHz (last, so v52's in-use bits keep their meaning), Reykjavik 4675 kHz. */
static st::Table table53(int version = 53) {
    st::Table t = *st::baseline(); t.version = version;
    for (auto& s : t.stations) { if (s.id == 7) s.khz.push_back(6603); if (s.id == 3) s.khz.push_back(4675); }
    return t;
}
/** The table in parts of three stations: each part's HFNPDU bytes. */
static std::vector<std::vector<uint8_t>> partsOf(const st::Table& t) {
    std::vector<std::vector<uint8_t>> o;
    const int n = int((t.stations.size() + 2) / 3);
    for (int p = 0; p < n; ++p) {
        std::vector<st::Station> s(t.stations.begin() + 3 * p, t.stations.begin() + std::min<size_t>(t.stations.size(), size_t(3 * p + 3)));
        o.push_back(st::encodePart(t.version, n, p + 1, s));
    }
    return o;
}
/** An uplink MPDU from ground station `gs`, one broadcast LPDU (unnumbered data) carrying `hfnpdu`. */
static std::vector<uint8_t> uplink(int gs, const std::vector<uint8_t>& hfnpdu) {
    std::vector<uint8_t> l = { 0x0D }; l.insert(l.end(), hfnpdu.begin(), hfnpdu.end());
    vibeavitx::hfdlPutCrc(l, 0);
    std::vector<uint8_t> m = { 0x01, uint8_t(0x80 | gs), 0xFF, 0x10, uint8_t(l.size() - 1) };   // A = 1: aircraft 0xFF (all), one LPDU
    vibeavitx::hfdlPutCrc(m, 0);
    m.insert(m.end(), l.begin(), l.end());
    return m;
}

static void decoderChecks() {
    std::printf("── 2. the decoder hands squitters and table parts over ──\n");
    std::mt19937 rng(5);
    auto burst = [&](int mode, const std::vector<uint8_t>& pdu, std::vector<cf32>& x) {
        std::vector<cf32> sym; vibeavitx::hfdlSymbols(mode, pdu, sym);
        std::vector<cf32> y; vibeavitx::hfdlModulate(sym, y, 0.0, 25.0, -99.0, 0, rng);
        x.insert(x.end(), y.begin(), y.end());
        x.insert(x.end(), size_t(vibehfdl::kWorkRate * 5), cf32(0, 0));
    };
    const auto sq = hex(realSquitters()[2].hex);
    const auto part = partsOf(table53())[0];
    const auto up = uplink(3, part);
    std::vector<cf32> x;
    burst(0, sq, x);          // a squitter goes at 300 bit/s, single slot
    burst(6, up, x);          // the table part: 1200 bit/s, double slot
    std::vector<uint8_t> gotSq; std::vector<uint8_t> gotRaw;
    vibehfdl::Demod d(vibehfdl::kWorkRate);
    d.spduSink = [&](const uint8_t* b, size_t n, int, double, double) { gotSq.assign(b, b + n); };
    for (size_t o = 0; o < x.size(); o += 4096) d.feed(x.data() + o, int(std::min<size_t>(4096, x.size() - o)), [&](const vibehfdl::Message& m) { if (!m.raw.empty()) gotRaw = m.raw; });
    ok(gotSq == sq, "a modulated real squitter: its 66 bytes reach spduSink unchanged");
    ok(gotRaw == part, "a modulated system table part in an uplink: its HFNPDU bytes arrive as Message::raw (" + std::to_string(gotRaw.size()) + " bytes)");
    // ★ the listener's / USB path: HfdlRun feeds the process's store by itself
    st::store().reset();
    vibeavi::Tracker tr(false);
    vibe::HfdlRun::Out out;
    vibe::HfdlRun run(tr, out, [] { return 5720000.0; }, 48000);
    std::vector<cf32> y; burst(0, squitterAs(53, 3), y); burst(0, squitterAs(53, 15), y);
    const auto a = vibeavitx::hfdlUsbAudio(y, 48000);
    for (size_t o = 0; o < a.size(); o += 4800) run.feedAudio(a.data() + o, int(std::min<size_t>(4800, a.size() - o)));
    ok(st::store().airVersion() == 53, "HfdlRun (USB audio) gives the store its squitters: two stations announce 53 (" + std::to_string(st::store().airVersion()) + ")");
    ok(st::store().version() == 52, "…and an announcement alone changes nothing: still 52");
    st::store().reset();
}

static void tableChecks() {
    std::printf("── 3. the system table (constructed parts: the layout is unproven on air) ──\n");
    std::vector<std::string> log;
    auto lg = [&](const std::string& s) { log.push_back(s); std::printf("    log: %s\n", s.c_str()); };
    const auto parts = partsOf(table53());
    {   st::Part p;
        ok(st::parsePart(parts[1].data(), parts[1].size(), p) && p.version == 53 && p.parts == int(parts.size()) && p.part == 2 && p.stations.size() == 3 && p.stations[0].id == 4,
           "a part parses: version, part 2 of " + std::to_string(parts.size()) + ", its three stations");
        auto cut = parts[1]; cut.resize(cut.size() - 3);
        auto longer = parts[1]; longer.push_back(0);
        auto badF = st::encodePart(53, 1, 1, { { 7, "", { 1500 } } });
        ok(!st::parsePart(cut.data(), cut.size(), p) && !st::parsePart(longer.data(), longer.size(), p) && !st::parsePart(badF.data(), badF.size(), p),
           "refused: a part cut short, a part with a byte too many, a frequency below 2 MHz");
    }
    st::Store s; s.setLog(lg);
    for (size_t i = 0; i + 1 < parts.size(); ++i) s.onPdu(parts[i].data(), parts[i].size(), 1000, 5720000);
    auto a = squitterAs(53, 3), b = squitterAs(53, 15);
    s.onSquitter(a.data(), a.size(), 1000); s.onSquitter(b.data(), b.size(), 1001);
    ok(s.version() == 52, "every part but one, the squitters agreeing: NOT used (still 52)");
    { st::Store g; g.setLog(lg); for (auto& p : parts) g.onPdu(p.data(), p.size(), 1000, 0);
      ok(g.version() == 52, "every part, but no squitter has named 53: NOT used (waits)");
      g.onSquitter(a.data(), a.size(), 1001);
      ok(g.version() == 52, "…one station's squitter: still NOT used");
      g.onSquitter(b.data(), b.size(), 1002);
      ok(g.version() == 53 && g.current()->learned, "…a second station's: table 53 taken up"); }
    s.onPdu(parts.back().data(), parts.back().size(), 1002, 5720000);
    ok(s.version() == 53, "the last part arrives: complete, newer, named by two stations — 53 in use");
    int n53 = 0; for (const auto& t : s.current()->stations) for (double k : t.khz) n53 += k == 6603;
    ok(n53 == 1, "…with Shannon's new 6603 kHz");
    // older and equal versions never go back or re-adopt
    for (auto& p : partsOf(table53(51))) s.onPdu(p.data(), p.size(), 1003, 0);
    ok(s.version() == 53, "a complete OLDER table (51) is ignored");
    // a table the squitters contradict: Reykjavik's squitter uses bit 5, the table gives it 4 frequencies
    { st::Table t = table53(54); for (auto& x : t.stations) if (x.id == 3) x.khz.resize(4);
      st::Store g; g.setLog(lg);
      auto a4 = squitterAs(54, 3), b4 = squitterAs(54, 15);
      g.onSquitter(a4.data(), a4.size(), 1); g.onSquitter(b4.data(), b4.size(), 2);
      for (auto& p : partsOf(t)) g.onPdu(p.data(), p.size(), 3, 0);
      ok(g.version() == 52 && !log.empty() && log.back().find("does not list") != std::string::npos, "a table the squitters contradict (a mis-parse would) is NOT used"); }
    // never shrinks to a stub: five stations, complete, named
    { st::Table t = table53(55); t.stations.resize(5);
      st::Store g; g.setLog(lg);
      auto a5 = squitterAs(55, 3), b5 = squitterAs(55, 1, 6);
      g.onSquitter(a5.data(), a5.size(), 1); g.onSquitter(b5.data(), b5.size(), 2);
      for (auto& p : partsOf(t)) g.onPdu(p.data(), p.size(), 3, 0);
      ok(g.version() == 52, "a complete table of only 5 stations is NOT used (never shrinks to a stub)"); }
    // disagreeing part counts: the parts so far are dropped, nothing used
    { st::Store g; g.setLog(lg);
      g.onSquitter(a.data(), a.size(), 1); g.onSquitter(b.data(), b.size(), 2);
      for (size_t i = 0; i + 1 < parts.size(); ++i) g.onPdu(parts[i].data(), parts[i].size(), 3, 0);
      const st::Table t53 = table53();
      std::vector<st::Station> last(t53.stations.end() - 1, t53.stations.end());
      auto odd = st::encodePart(53, int(parts.size()) + 1, int(parts.size()) + 1, last);
      g.onPdu(odd.data(), odd.size(), 4, 0);
      g.onPdu(parts.back().data(), parts.back().size(), 5, 0);
      ok(g.version() == 52, "a part with a different part count starts the version over: NOT used"); }
}

static void persistChecks() {
    std::printf("── 4. saved, read back, damaged, older ──\n");
    const std::string dir = tmpDir();
    const auto parts = partsOf(table53());
    auto a = squitterAs(53, 3), b = squitterAs(53, 15);
    { st::Store s; s.setDir(dir);
      s.onSquitter(a.data(), a.size(), 1); s.onSquitter(b.data(), b.size(), 2);
      for (auto& p : parts) s.onPdu(p.data(), p.size(), 3, 5720000);
      ok(s.version() == 53, "learnt with a data dir"); }
    const std::string path = dir + "/.hfdl/systable.txt";
    FILE* f = std::fopen(path.c_str(), "r"); std::string txt; char buf[8192]; size_t r;
    while (f && (r = std::fread(buf, 1, sizeof buf, f)) > 0) txt.append(buf, r);
    if (f) std::fclose(f);
    ok(txt.find("version 53") != std::string::npos && txt.find(" 6603.0") != std::string::npos && txt.find("check ") != std::string::npos, "saved: " + path);
    FILE* raw = std::fopen((dir + "/.hfdl/systable-raw.txt").c_str(), "r"); int lines = 0;
    while (raw && std::fgets(buf, sizeof buf, raw)) ++lines;
    if (raw) std::fclose(raw);
    ok(lines == int(parts.size()), "every part kept raw for the layout's confirmation (" + std::to_string(lines) + " lines)");
    { st::Store s; s.setDir(dir); ok(s.version() == 53 && s.current()->learned, "a restart reads 53 back"); }
    auto write = [&](const std::string& t) { FILE* w = std::fopen(path.c_str(), "w"); std::fwrite(t.data(), 1, t.size(), w); std::fclose(w); };
    std::string bad = txt; bad.replace(bad.find(" 6603.0"), 7, " 6604.0"); write(bad);
    { st::Store s; std::string said; s.setLog([&](const std::string& l) { said += l; }); s.setDir(dir);
      ok(s.version() == 52 && said.find("check fails") != std::string::npos, "a damaged file (one frequency changed) is refused: v52"); }
    write(st::toText(table53(52)));
    { st::Store s; s.setDir(dir); ok(s.version() == 52 && !s.current()->learned, "a saved table not newer than v52 is ignored"); }
    write(txt.substr(0, txt.size() / 2));
    { st::Store s; s.setDir(dir); ok(s.version() == 52, "a half-written file is refused"); }
}

static void planChecks() {
    std::printf("── 5. the background plan picks the new frequency up ──\n");
    namespace ev = bg::everything;
    st::store().reset();
    auto has = [](const ev::Plan& p, const std::string& key) -> const ev::Item* {
        for (const auto& c : p.cats) if (c.id == "hfdl") for (const auto& it : c.items) if (it.key == key) return &it; return nullptr; };
    auto inVfo = [](const ev::Plan& p, double hz) { for (const auto& v : p.profile.vfos) if (v.dec == "hfdl-stations") for (double f : v.fax) if (f == hz) return true; return false; };
    const auto before = ev::build(6.5e6, 2.4e6);
    ok(!has(before, "hfdl:6603") && has(before, "hfdl:6532"), "v52: 6603 kHz not in the plan (Shannon's 6532 is)");
    auto a = squitterAs(53, 3), b = squitterAs(53, 15);
    st::store().onSquitter(a.data(), a.size(), 1); st::store().onSquitter(b.data(), b.size(), 2);
    for (auto& p : partsOf(table53())) st::store().onPdu(p.data(), p.size(), 3, 0);
    const auto after = ev::build(6.5e6, 2.4e6);
    const auto* it = has(after, "hfdl:6603");
    ok(it && it->in && it->label.find("Shannon") != std::string::npos && !it->st.empty() && it->st[0] == "Shannon", "53: \"hfdl:6603\" listed, named Shannon: " + (it ? it->label : std::string("missing")));
    ok(inVfo(after, 6603000), "…and decoded: in an HFDL stations VFO");
    int nb = 0, na = 0; for (const auto& c : before.cats) if (c.id == "hfdl") nb = c.decoders; for (const auto& c : after.cats) if (c.id == "hfdl") na = c.decoders;
    ok(na == nb + 1, "one decoder more in this window (" + std::to_string(nb) + " → " + std::to_string(na) + ")");
    ev::Select sel; sel.skip = { "hfdl:6603" };
    const auto off = ev::build(6.5e6, 2.4e6, sel);
    ok(has(off, "hfdl:6603") && has(off, "hfdl:6603")->off && !inVfo(off, 6603000), "the Setup page's untick key \"hfdl:6603\" switches it off");
    ok(ev::planFromQuery("GET /vibeserver/bgplan?centre=6500000&rate=2400000 HTTP/1.1").find("\"hfdl:6603\"") != std::string::npos, "the Setup page's live plan (bgplan) lists it");
    st::store().reset();
    ok(!has(ev::build(6.5e6, 2.4e6), "hfdl:6603"), "back to v52 (reset): gone again");
}

int main() {
    squitterChecks();
    decoderChecks();
    tableChecks();
    persistChecks();
    planChecks();
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
