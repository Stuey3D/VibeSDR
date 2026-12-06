// test-dab-fic.cpp — FIB/FIG parsing into an ensemble and its station list.
#include "vibe_dab_fic.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace vibedab;
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("  FAIL: %s\n", msg); ++fails; } } while (0)

/** Build a 32-byte FIB from a list of FIGs (type, payload), stamping the CRC. */
static std::vector<uint8_t> makeFib(const std::vector<std::pair<int, std::vector<uint8_t>>>& figs) {
    std::vector<uint8_t> fib(32, 0xFF);
    size_t i = 0;
    for (auto& f : figs) {
        if (i + 1 + f.second.size() > 30) break;
        fib[i++] = uint8_t((f.first << 5) | (f.second.size() & 0x1F));
        memcpy(&fib[i], f.second.data(), f.second.size());
        i += f.second.size();
    }
    const uint16_t c = uint16_t(~crc16(fib.data(), 30));
    fib[30] = uint8_t(c >> 8); fib[31] = uint8_t(c & 0xFF);
    return fib;
}

static std::vector<uint8_t> label16(const char* s) {
    std::vector<uint8_t> v(16, ' ');
    for (size_t i = 0; i < 16 && s[i]; ++i) v[i] = uint8_t(s[i]);
    return v;
}

int main() {
    printf("test-dab-fic\n");
    Ensemble e;

    // ── FIG 1/0: ensemble label ─────────────────────────────────────────────
    {
        std::vector<uint8_t> p{ 0x00, 0xC1, 0x85 };            // ext 0, EId 0xC185
        auto l = label16("BBC National");
        p.insert(p.end(), l.begin(), l.end());
        auto fib = makeFib({{1, p}});
        CHECK(parseFib(fib.data(), e), "a well-formed FIB parses");
        CHECK(e.eid == 0xC185, "ensemble id");
        CHECK(e.label == "BBC National", "ensemble label, padding trimmed");
    }

    // ── FIG 0/2: two programme services ─────────────────────────────────────
    {
        // ext 2, P/D = 0 (16-bit SIds)
        std::vector<uint8_t> p{ 0x02 };
        // SId 0xC221, 1 component: TMid 0 (audio), ASCTy 0 (DAB/MP2), SubChId 3, primary
        p.insert(p.end(), { 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02) });
        // SId 0xC222, 1 component: ASCTy 63 (DAB+), SubChId 5
        p.insert(p.end(), { 0xC2, 0x22, 0x01, 0x3F, uint8_t((5 << 2) | 0x02) });
        auto fib = makeFib({{0, p}});
        CHECK(parseFib(fib.data(), e), "service organisation FIB parses");
        CHECK(e.services.size() == 2, "two services discovered");
        CHECK(e.services[0xC221].components.size() == 1, "service has one component");
        CHECK(e.services[0xC221].components[0].subChId == 3, "sub-channel id read");
        CHECK(e.services[0xC221].components[0].scType == 0, "ASCTy 0 = MPEG Layer II (the BBC)");
        CHECK(e.services[0xC222].components[0].scType == 63, "ASCTy 63 = DAB+");
        CHECK(e.services[0xC222].components[0].primary, "primary flag");
    }

    // ── FIG 1/1: service labels attach to the services already found ────────
    {
        std::vector<uint8_t> p{ 0x01, 0xC2, 0x21 };
        auto l = label16("BBC Radio 4");
        p.insert(p.end(), l.begin(), l.end());
        auto fib = makeFib({{1, p}});
        CHECK(parseFib(fib.data(), e), "label FIB parses");
        CHECK(e.services[0xC221].label == "BBC Radio 4", "label lands on the right service");
        CHECK(e.services.size() == 2, "labelling does not invent a service");
    }

    // ── FIG 0/1: sub-channel organisation, both forms ───────────────────────
    {
        std::vector<uint8_t> p{ 0x01 };
        // short form (UEP): SubChId 3, StartCU 0x010, table index 7
        p.insert(p.end(), { uint8_t((3 << 2) | 0x00), 0x10, 0x07 });
        // long form (EEP): SubChId 5, StartCU 0x020, option/level, size 84 CU
        p.insert(p.end(), { uint8_t((5 << 2) | 0x00), 0x20, uint8_t(0x80 | (2 << 2) | 0x00), 84 });
        auto fib = makeFib({{0, p}});
        CHECK(parseFib(fib.data(), e), "sub-channel FIB parses");
        CHECK(e.subChannels[3].startCu == 0x010 && !e.subChannels[3].eep, "short form = UEP");
        CHECK(e.subChannels[5].eep && e.subChannels[5].sizeCu == 84, "long form = EEP with a size");
        CHECK(e.subChannels[5].protLevel == 2, "EEP protection level");
    }

    // ── ★★★ A BAD CRC MUST CHANGE NOTHING ───────────────────────────────────
    {
        const size_t before = e.services.size();
        const std::string lbl = e.services[0xC221].label;
        std::vector<uint8_t> p{ 0x01, 0xC2, 0x21 };
        auto l = label16("CORRUPTED");
        p.insert(p.end(), l.begin(), l.end());
        auto fib = makeFib({{1, p}});
        fib[5] ^= 0x40;                                  // damage the payload, CRC now wrong
        CHECK(!parseFib(fib.data(), e), "a corrupt FIB is rejected");
        CHECK(e.services.size() == before, "and adds no service");
        CHECK(e.services[0xC221].label == lbl, "and does not overwrite a good label");
    }

    // ── repeats update rather than duplicate (the list must not flap) ───────
    {
        std::vector<uint8_t> p{ 0x01, 0xC2, 0x21 };
        auto l = label16("BBC Radio 4");
        p.insert(p.end(), l.begin(), l.end());
        auto fib = makeFib({{1, p}});
        parseFib(fib.data(), e); parseFib(fib.data(), e);
        CHECK(e.services.size() == 2, "the same label three times still yields two services");
    }

    // ── a truncated / garbage FIB must not run off the end ──────────────────
    {
        std::vector<uint8_t> fib(32, 0x00);
        fib[0] = 0x3F;                                   // type 1, length 31 — overruns
        const uint16_t c = uint16_t(~crc16(fib.data(), 30));
        fib[30] = uint8_t(c >> 8); fib[31] = uint8_t(c & 0xFF);
        Ensemble tmp;
        CHECK(parseFib(fib.data(), tmp), "CRC is valid so it is parsed");
        CHECK(tmp.empty(), "but an over-long FIG yields nothing rather than reading past the end");
    }

    // ── ★★★ P/D IS BIT 5, NOT BIT 7. A C/N=1 FIG 0/2 describes the NEXT configuration ──────
    {
        Ensemble t;
        // C/N = 1 (0x80), P/D = 0, ext 2: one 16-bit service. Must be IGNORED (not current).
        std::vector<uint8_t> p{ 0x82, 0xC3, 0x33, 0x01, 0x00, uint8_t((7 << 2) | 0x02) };
        auto fib = makeFib({{0, p}});
        CHECK(parseFib(fib.data(), t), "a next-configuration FIB parses");
        CHECK(t.services.empty(), "but C/N = 1 must not write into the CURRENT service map");
        // P/D = 1 (0x20), ext 2: one 32-bit data service SId 0xE1C33344 with a packet component.
        std::vector<uint8_t> d{ 0x22, 0xE1, 0xC3, 0x33, 0x44, 0x01, 0xC0 | 0x01, 0x23 | 0x02 };
        fib = makeFib({{0, d}});
        CHECK(parseFib(fib.data(), t), "a data-service FIB parses");
        CHECK(t.services.count(0xE1C33344) == 1, "P/D = 1 reads a 32-bit SId");
        CHECK(t.services[0xE1C33344].isData, "and marks it as a data service");
        CHECK(t.services[0xE1C33344].components.size() == 1
              && t.services[0xE1C33344].components[0].tmid == 3, "packet-mode component, TMId 3");
    }

    // ── FIG 0/0: EId, CIF count, change flags ───────────────────────────────
    {
        Ensemble t;
        // EId 0xCE15, change flags 0, Al 0, CIF count hi 7, lo 123 -> 7*250+123 = 1873
        std::vector<uint8_t> p{ 0x00, 0xCE, 0x15, 0x07, 123 };
        auto fib = makeFib({{0, p}});
        parseFib(fib.data(), t);
        CHECK(t.eid == 0xCE15, "FIG 0/0 EId");
        CHECK(t.cifCount == 1873, "FIG 0/0 CIF count = hi*250 + lo");
        CHECK(t.changeFlags == 0 && t.occurrenceChange == -1, "no change signalled");
        std::vector<uint8_t> q{ 0x00, 0xCE, 0x15, uint8_t(0xC0 | 0x20 | 0x02), 5, 200 };
        fib = makeFib({{0, q}});
        parseFib(fib.data(), t);
        CHECK(t.changeFlags == 3 && t.alarm && t.occurrenceChange == 200, "change flags, alarm, occurrence change");
    }

    // ── FIG 0/7: service count and the MCI-complete rule ────────────────────
    {
        Ensemble t;
        std::vector<uint8_t> p7{ 0x07, uint8_t((2 << 2) | 0x01), 0x2A };   // 2 services, count 0x12A
        parseFib(makeFib({{0, p7}}).data(), t);
        CHECK(t.serviceCount == 2 && t.configCount == 0x12A, "FIG 0/7 services and count");
        CHECK(!t.mciComplete(), "MCI incomplete before the services arrive");
        std::vector<uint8_t> p2{ 0x02, 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02),
                                       0xC2, 0x22, 0x01, 0x3F, uint8_t((5 << 2) | 0x02) };
        parseFib(makeFib({{0, p2}}).data(), t);
        std::vector<uint8_t> p1{ 0x01, uint8_t(3 << 2), 0x10, 0x05,      // subch 3, UEP index 5
                                       uint8_t(5 << 2), 0x60, uint8_t(0x80 | (0 << 4) | (1 << 2) | 0x00), 84 };
        parseFib(makeFib({{0, p1}}).data(), t);
        CHECK(!t.mciComplete(), "still incomplete without labels");
        std::vector<uint8_t> l1{ 0x01, 0xC2, 0x21 }; auto a = label16("BBC Radio 4"); l1.insert(l1.end(), a.begin(), a.end());
        std::vector<uint8_t> l2{ 0x01, 0xC2, 0x22 }; auto c = label16("Radio X");     l2.insert(l2.end(), c.begin(), c.end());
        parseFib(makeFib({{1, l1}}).data(), t);
        CHECK(!t.mciComplete(), "one of two labelled: incomplete");
        parseFib(makeFib({{1, l2}}).data(), t);
        CHECK(t.mciComplete(), "both labelled with sub-channels: complete");
        CHECK(t.services[0xC221].complete(t.subChannels) && t.services[0xC222].complete(t.subChannels), "per-service completeness");
    }
    // ── ★★★ b102 FIG 0/7 counts the DATA services too (7D NNDAB, 12-06: 7 = 6 stations + the "SPI" logo service) ──
    {
        Ensemble t;
        std::vector<uint8_t> p7{ 0x07, uint8_t((3 << 2) | 0x01), 0x2A };   // 3 services
        parseFib(makeFib({{0, p7}}).data(), t);
        std::vector<uint8_t> p2{ 0x02, 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02),
                                       0xC2, 0x22, 0x01, 0x3F, uint8_t((5 << 2) | 0x02) };
        parseFib(makeFib({{0, p2}}).data(), t);
        std::vector<uint8_t> p1{ 0x01, uint8_t(3 << 2), 0x10, 0x05, uint8_t(5 << 2), 0x60, uint8_t(0x80 | (0 << 4) | (1 << 2) | 0x00), 84 };
        parseFib(makeFib({{0, p1}}).data(), t);
        std::vector<uint8_t> l1{ 0x01, 0xC2, 0x21 }; auto a = label16("FLEX FM"); l1.insert(l1.end(), a.begin(), a.end());
        parseFib(makeFib({{1, l1}}).data(), t);
        Service& spi = t.services[0xE1C0FFEEu]; spi.sid = 0xE1C0FFEEu; spi.isData = true;   // the data service, unnamed yet
        CHECK(!t.mciComplete(), "data service: one of two stations labelled: incomplete");
        std::vector<uint8_t> l2{ 0x01, 0xC2, 0x22 }; auto c = label16("Embrace"); l2.insert(l2.end(), c.begin(), c.end());
        parseFib(makeFib({{1, l2}}).data(), t);
        CHECK(!t.mciComplete(), "both stations complete, the data service not yet named: incomplete");
        t.services[0xE1C0FFEEu].label = "SPI";
        CHECK(t.mciComplete(), "both stations + the named SPI data service = the FIG 0/7 count: COMPLETE");
        t.services[0xC222].label.clear();
        CHECK(!t.mciComplete(), "a named data service never stands in for an unlabelled station");
    }

    // ── FIG 0/8 + 0/13: SCIdS binds the slideshow to the component ──────────
    {
        Ensemble t;
        std::vector<uint8_t> p2{ 0x02, 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02) };
        parseFib(makeFib({{0, p2}}).data(), t);
        // 0/8: SId C221, ext flag 0, SCIdS 0, short form SubChId 3
        std::vector<uint8_t> p8{ 0x08, 0xC2, 0x21, 0x00, 0x03 };
        parseFib(makeFib({{0, p8}}).data(), t);
        CHECK(t.services[0xC221].components[0].scids == 0, "FIG 0/8 binds SCIdS 0 to sub-channel 3");
        // 0/13: SId C221, SCIdS 0, 1 app: type 0x002 (MOT SlideShow), len 2, X-PAD AppTy 12, DSCTy 60
        std::vector<uint8_t> p13{ 0x0D, 0xC2, 0x21, 0x01, uint8_t(0x002 >> 3), uint8_t(((0x002 & 7) << 5) | 2), 12, 60 };
        parseFib(makeFib({{0, p13}}).data(), t);
        CHECK(t.services[0xC221].hasSlideshow(), "FIG 0/13 user app 0x002 = slideshow");
        CHECK(t.services[0xC221].components[0].apps[0].xpadApp == 12, "X-PAD application type read");
        // 0/2 repeats every frame: the binding must survive it
        parseFib(makeFib({{0, p2}}).data(), t);
        CHECK(t.services[0xC221].hasSlideshow() && t.services[0xC221].components[0].scids == 0,
              "a repeated FIG 0/2 keeps SCIdS and user apps");
    }

    // ── FIG 0/9 ECC + LTO, FIG 0/17 PTy ────────────────────────────────────
    {
        Ensemble t;
        std::vector<uint8_t> p2{ 0x02, 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02) };
        parseFib(makeFib({{0, p2}}).data(), t);
        std::vector<uint8_t> p9{ 0x09, uint8_t(0x20 | 0x02), 0xE1, 0x01 };   // LTO -1.0 h, ECC E1
        parseFib(makeFib({{0, p9}}).data(), t);
        CHECK(t.ecc == 0xE1 && t.ltoHalfHours == -2, "FIG 0/9 ECC and signed LTO");
        std::vector<uint8_t> p17{ 0x11, 0xC2, 0x21, 0x00, 0x0A };            // PTy 10 (Pop)
        parseFib(makeFib({{0, p17}}).data(), t);
        CHECK(t.services[0xC221].pty == 10, "FIG 0/17 programme type");
    }

    // ── EBU Latin and the short label ───────────────────────────────────────
    {
        Ensemble t;
        std::vector<uint8_t> p{ 0x01, 0xC2, 0x21 };
        std::vector<uint8_t> l(16, 0x00);
        const char* base = "Radio Cymru";
        for (size_t i = 0; base[i]; ++i) l[i] = uint8_t(base[i]);
        l[11] = ' '; l[12] = 0xAA;                       // 0xAA = pound sign in EBU Latin
        p.insert(p.end(), l.begin(), l.end());
        p.push_back(0xF8); p.push_back(0x00);            // flags: first five characters
        parseFib(makeFib({{1, p}}).data(), t);
        CHECK(t.services[0xC221].label == "Radio Cymru \xC2\xA3", "EBU Latin 0xAA -> U+00A3 as UTF-8, 0x00 padding trimmed");
        CHECK(t.services[0xC221].shortLabel == "Radio", "short label from the character flag field");
        CHECK(dabTextToUtf8((const uint8_t*)"\xE1\x8F\xA9", 3) == "\xC3\x85\xC5\xB8\xE2\x82\xAC", "0xE1 is A-ring, not a-acute; 0xA9 is the euro");
    }

    /* ── ★★★ FIG 0/18 AND 0/19 — ANNOUNCEMENTS (8.1.6) ────────────────────────────────────
     *  The one DAB feature with a safety dimension: bit 0 of table 15 is ALARM, which a receiver
     *  is required to honour whatever else it is doing. Both records are VARIABLE length — 0/18
     *  by its cluster count, 0/19 by its region flag — and a fixed stride walks straight into the
     *  next record's identifier and invents services and announcements that were never sent. */
    {
        Ensemble e;
        /* Two services in one FIG. The first supports Alarm|Road traffic (0xC000) in clusters
         * {1,2}; the second supports News (bit 4 => 0x0800) in cluster {9}. If the cluster count
         * is ignored, the second record is read starting inside the first one's cluster list. */
        std::vector<uint8_t> p{ 18,
            0x10, 0x01, 0xC0, 0x00, 2, 1, 2,
            0x10, 0x02, 0x08, 0x00, 1, 9 };
        auto fib = makeFib({{0, p}});
        CHECK(parseFib(fib.data(), e), "the 0/18 FIB parses");
        CHECK(e.announceSupport.size() == 2, "★ two records, because the cluster count set the stride");
        CHECK(e.announceSupport[0x1001].asuFlags == 0xC000, "alarm + road traffic supported");
        CHECK(e.announceSupport[0x1001].clusters.size() == 2
              && e.announceSupport[0x1001].clusters[0] == 1
              && e.announceSupport[0x1001].clusters[1] == 2, "both clusters listed");
        CHECK(e.announceSupport[0x1002].asuFlags == 0x0800, "★ the SECOND record was found, not garbage");
        CHECK(e.announceSupport.count(0x0201) == 0, "no phantom service from a mis-strided read");

        /* 0/19: cluster 2, road traffic (bit 1 => 0x4000) on sub-channel 5, region flag SET so a
         * further byte follows; then cluster 9 with news on sub-channel 7 and no region byte. */
        Ensemble f;
        std::vector<uint8_t> q{ 19,
            2, 0x40, 0x00, uint8_t(0x80 | 0x40 | 5), 0x00,
            9, 0x08, 0x00, 7 };
        auto fib2 = makeFib({{0, q}});
        CHECK(parseFib(fib2.data(), f), "the 0/19 FIB parses");
        CHECK(f.announceActive.size() == 2, "★ the region byte was stepped over, so both were read");
        CHECK(f.announceActive[2].subChId == 5 && f.announceActive[2].regional
              && f.announceActive[2].newFlag, "cluster 2: regional road traffic on sub-channel 5");
        CHECK(f.announceActive[9].subChId == 7 && !f.announceActive[9].regional,
              "★ cluster 9 read correctly — the variable record did not shift it");
        CHECK(dabAnnouncementName(0) && std::string(dabAnnouncementName(0)) == "Alarm",
              "bit 0 of table 15 is the alarm");

        // ★ Flags of zero mean the announcement has ENDED, and cluster 0 is "not used".
        std::vector<uint8_t> z{ 19, 2, 0x00, 0x00, 5,  0, 0x40, 0x00, 6 };
        auto fib3 = makeFib({{0, z}});
        CHECK(parseFib(fib3.data(), f), "the clearing FIB parses");
        CHECK(f.announceActive.count(2) == 0, "★ zero flags end the announcement rather than latching it");
        CHECK(f.announceActive.count(0) == 0, "★ cluster 0 is 'not used' and raises nothing");

        /* ★ A truncated record must contribute NOTHING. The cluster count says 4 and one byte
         *  follows: reading it would publish three bytes of the next FIG as cluster ids. */
        Ensemble g;
        std::vector<uint8_t> tr{ 18, 0x10, 0x03, 0xC0, 0x00, 4, 1 };
        auto fib4 = makeFib({{0, tr}});
        parseFib(fib4.data(), g);
        CHECK(g.announceSupport.count(0x1003) == 0, "★ a truncated 0/18 record is dropped whole");
    }

    /* ── ★ FIG 0/17 — the S/D flag (EN 300 401 V2.2.1 clause 8.1.5, figure 41) ─────────────
     *  The V2 record is four bytes: SId(16), then S/D(1) Rfa1(1) Rfu1(2) Rfa2(6) Rfu2(1)
     *  Int.code(5). ★ welle.io parses the V1 layout here — a variable record with L_flag, CC_flag
     *  and a language byte — so the two decoders genuinely disagree, and a reader who checks the
     *  reference instead of the clause would "fix" ours into being wrong. This pins the version we
     *  implement. */
    {
        Ensemble e;
        { std::vector<uint8_t> p{ 0x02, 0xC2, 0x21, 0x01, 0x00, uint8_t((3 << 2) | 0x02) };
          auto fib = makeFib({{0, p}}); parseFib(fib.data(), e); }
        std::vector<uint8_t> p{ 0x11, 0xC2, 0x21, 0x80, 0x0A };   // ext 17; S/D = 1, code 10
        auto fib = makeFib({{0, p}});
        CHECK(parseFib(fib.data(), e), "the 0/17 FIB parses");
        auto it = e.services.find(0xC221);
        CHECK(it != e.services.end() && it->second.pty == 10, "the international code is the low 5 bits");
        CHECK(it != e.services.end() && it->second.ptyDynamic,
              "★ S/D = 1 is a DYNAMIC programme type — the top bit of the third byte");
    }

    if (fails == 0) printf("  all passed\n");
    else            printf("  %d FAILED\n", fails);
    return fails ? 1 : 0;
}
