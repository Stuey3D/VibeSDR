// test-dxscan.cpp — THE IDLE DX SCANNER's log, rules and schedule (vibe_dxscan.h), brief §13. V12, 2026-11-04.
//
// Pure: made-up detections and a made-up clock. The FM engine (several RDS stations from one wide capture) is
// test-dxscan-fm.cpp; the server end to end (idle → scan → a listener arrives → the radio back, the hop not logged; an
// old client) is scripts/test-dx-scan.mjs.
#include <cstdio>
#include <set>
#include <string>
#include "vibe_dxscan.h"

using namespace vibe::dx;
static int pass = 0, fail = 0;
static void ok(bool c, const std::string& what) { c ? ++pass : ++fail; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what.c_str()); }

static FmHit fm(int khz, uint16_t pi, const char* ps, int groups, bool psc = false, float lvl = -40, float snr = 30, bool pilot = false) {
    FmHit h; h.khz = khz; h.pi = pi; h.ps = ps; h.groups = groups; h.psComplete = psc; h.levelDb = lvl; h.snrDb = snr; h.pilot = pilot; return h;
}
static const int64_t T0 = 1'800'000'000;   // a fixed UTC

int main() {
    std::printf("── config ──\n");
    {
        Config c; std::string e;
        ok(parseConfig("", c, e) && !c.on && c.fm && c.dab && c.waitMin == 5 && c.rasterKhz == 100 && !c.viewAdmin && !c.proof,
           "absent = the defaults: OFF, both bands, 5 min, 100 kHz, open to view, no proof clips");
        ok(parseConfig("{\"on\":true,\"bands\":\"dab\",\"waitMin\":2,\"raster\":50,\"viewAdmin\":true}", c, e) && c.on && !c.fm && c.dab
           && c.waitMin == 2 && c.rasterKhz == 50 && c.viewAdmin, "every option parsed");
        Config back; parseConfig(toJson(c), back, e);
        ok(toJson(back) == toJson(c), "round trip byte for byte: " + toJson(c));
        ok(!parseConfig("[1]", c, e) && !e.empty(), "a blob that is not an object is refused in words");
    }

    std::printf("── the FM hops ──\n");
    {
        for (double rate : { 2.4e6, 2.048e6, 3.2e6, 10e6, 0.768e6 })
            for (int r : { 100, 50 }) {
                const auto p = planFm(rate, r);
                std::set<int> seen; bool once = true, inWin = true, offDc = true;
                for (const auto& h : p) {
                    for (double f = h.loHz; f <= h.hiHz + 1; f += r * 1000.0) {
                        const int k = (int)std::lround(f / 1e3);
                        if (!seen.insert(k).second) once = false;
                        if (std::fabs(f - h.centreHz) > fmHalfUse(rate) + 1) inWin = false;
                        if (std::fabs(f - h.centreHz) < r * 500.0 - 1) offDc = false;
                    }
                }
                const int want = (int)std::lround((108.0 - 87.5) * 1000 / r) + 1;
                char b[160]; std::snprintf(b, sizeof b, "%.3f MS/s, %d kHz raster: %zu hops cover all %d channels once each, inside the window, none on DC",
                                           rate / 1e6, r, p.size(), want);
                ok((int)seen.size() == want && once && inWin && offDc, b);
            }
        ok(planFm(2.4e6, 100).size() <= 13, "an RTL at 2.4 MS/s sweeps the band in about ten hops (" + std::to_string(planFm(2.4e6, 100).size()) + ")");
        ok(planFm(0.25e6, 100).empty(), "a capture too narrow for one channel plans nothing");
        {   // ★ behind a 1400 kHz IF filter (Stuart's FM balance): every hop inside what the filter passes, every channel once
            const auto q = planFm(2.4e6, 100, kFmBandLoHz, kFmBandHiHz, 1.4e6);
            bool inside = !q.empty(); long chans = 0;
            for (const auto& h : q) { inside = inside && h.hiHz - h.centreHz <= 600e3 + 1 && h.centreHz - h.loHz <= 600e3 + 1; chans += std::lround((h.hiHz - h.loHz) / 1e5) + 1; }
            for (size_t i = 1; i < q.size(); ++i) inside = inside && std::fabs(q[i].loHz - q[i - 1].hiHz - 1e5) < 1;
            ok(inside && chans == 206, "★ 1400 kHz IF: each hop within ±600 kHz of its centre, 87.5–108 covered once (" + std::to_string(q.size()) + " hops, " + std::to_string(chans) + " channels)");
        }
    }

    std::printf("── stations without RDS (Stuart: \"like a digital HiFi tuner doing a scan\") ──\n");
    {
        Log log(T0);
        log.commitFm(95900, 97200, 96550, 100, { fm(96100, 0, "", 0, false, -40, 14, true) }, T0 + 10);
        const Entry* e = log.findKey(fmKey(0, 96100));
        ok(e && e->pi == 0 && e->stereo, "★ a station with its pilot locked and no RDS is logged by frequency, as stereo");
        log.commitFm(95900, 97200, 96550, 100, { fm(96300, 0, "", 0, false, -40, 26) }, T0 + 20);
        ok(log.findKey(fmKey(0, 96300)) && !log.findKey(fmKey(0, 96300))->stereo, "a strong mono carrier is logged too (mono)");
        log.commitFm(95900, 97200, 96550, 100, { fm(96800, 0, "", 0, false, -40, 20) }, T0 + 30);
        ok(!log.findKey(fmKey(0, 96800)), "a moderate carrier with no pilot and no RDS is not (a hi-fi tuner's stop level)");
        // ★★ 2026-11-16 (the G35's 107.4–107.8): a locked pilot is the proof at ANY level — there is no SNR bar on it any more
        log.commitFm(95900, 97200, 96550, 100, { fm(96900, 0, "", 0, false, -62, 7, true) }, T0 + 35);
        ok(log.findKey(fmKey(0, 96900)) && log.findKey(fmKey(0, 96900))->stereo, "★ a WEAK station with its pilot locked (7 dB) is logged");
        // ★ RDS found later on the no-RDS frequency: ONE entry, the first heard carried
        log.commitFm(95900, 97200, 96550, 100, { fm(96100, 0xCF9F, "FLEX FM", 3, false, -40, 14, true) }, T0 + 40);
        const Entry* r = log.findKey(fmKey(0xCF9F, 96100));
        ok(r && !log.findKey(fmKey(0, 96100)) && r->firstHeard == T0 + 10 && r->stereo, "★ RDS decoded later: the no-RDS entry becomes the RDS one (first heard kept)");
        log.commitFm(95900, 97200, 96550, 100, { fm(96100, 0, "", 0, false, -40, 14, true) }, T0 + 50);
        ok(!log.findKey(fmKey(0, 96100)), "and a later visit without RDS is not filed again on that frequency");
        // ★ the image of a much stronger carrier, mirrored about the capture's DC, is a SUSPECT, not a station
        Log l2(T0 + 2 * 86400 * 30);   // past the bootstrap
        const int64_t t2 = T0 + 2 * 86400 * 30 + 3 * 86400;
        l2.commitFm(95900, 97200, 96550, 100, { fm(96600, 0xC363, "Heart", 30, true, -2, 49, true), fm(96500, 0, "", 0, false, -40, 26) }, t2);
        const Entry* im = l2.findKey(fmKey(0, 96500));
        ok(im && im->cls == Cls::Suspect, "★ a no-RDS carrier on a much stronger station's mirror is SUSPECT (" + (im ? im->suspectWhy : std::string("none")) + ")");
        // ★★ b103 A TEF HAS NO IQ IMAGE (Stuart 12-07: 96.3 hidden as "image of 96.6 MHz (50 dB weaker, no RDS)"): the same
        //    visit on a TEF files the weak carrier as a station, and setNoImages restores one already filed as an image
        Log tef(T0 + 2 * 86400 * 30);
        tef.setNoImages(t2);
        // the Beast's own record: 96.3 (14 dBf) heard in the hop whose centre was 96.45, Heart 96.6 at 64 dBf
        Log rtl(T0 + 2 * 86400 * 30);
        rtl.commitFm(95800, 97100, 96450, 100, { fm(96600, 0xC363, "Heart", 30, true, -2, 49, true), fm(96300, 0, "", 0, false, -40, 26) }, t2);
        ok(rtl.findKey(fmKey(0, 96300)) && rtl.findKey(fmKey(0, 96300))->cls == Cls::Suspect, "(an IQ radio still files 96.3 as 96.6's image)");
        tef.commitFm(95800, 97100, 96450, 100, { fm(96600, 0xC363, "Heart", 30, true, -2, 49, true), fm(96300, 0, "", 0, false, -40, 26) }, t2);
        const Entry* ti = tef.findKey(fmKey(0, 96300));
        ok(ti && ti->cls != Cls::Suspect, "★ b103 on a TEF the same carrier is a STATION, not an image (" + (ti ? ti->suspectWhy : std::string("none")) + ")");
        l2.setNoImages(t2 + 60);
        const Entry* back = l2.findKey(fmKey(0, 96500));
        ok(back && back->cls == Cls::Dx && back->suspectWhy.empty(), "★ b103 …and one already filed as an image is restored (DX, past the bootstrap)");
        // ★ saved and loaded with its stereo flag
        Log l3(T0); l3.fromFileJson(log.toFileJson());
        const Entry* st = l3.findKey(fmKey(0, 96300));
        ok(st && !st->stereo && l3.findKey(fmKey(0xCF9F, 96100)) && l3.findKey(fmKey(0xCF9F, 96100))->stereo, "saved and loaded (stereo kept)");
        ok(log.listJson(Log::Query{}, T0 + 60).find("\"rds\":false") != std::string::npos, "the API says rds:false for a station without RDS");
    }

    std::printf("── a listener's RDS names a station (Stuart, 2026-11-20: the Sony's 104.5 \"PI 0000\" was BBC 3CR) ──\n");
    {
        // two strong locals through the bootstrap (98.2 and 98.5, one hop with its DC at 98.95): 98.8 is their intermod,
        // 99.4 the image of 98.5
        Log log(T0);
        int64_t t = T0;
        for (; t < T0 + 26 * 3600; t += 600)
            log.commitFm(98000, 99800, 98950, 100, { fm(98200, 0xC201, "BBC R1", 8, true), fm(98500, 0xC204, "BBC R4", 8, true) }, t);
        ok(log.findKey(fmKey(0xC201, 98200))->cls == Cls::Local && log.findKey(fmKey(0xC204, 98500))->cls == Cls::Local, "(two locals established)");
        // a weak stereo station the sweeps never name
        log.commitFm(98000, 99800, 98950, 100, { fm(99300, 0, "", 0, false, -70, 7, true) }, t);
        const Entry* z = log.findKey(fmKey(0, 99300));
        const int zid = z ? z->id : -1, zHeard = z ? z->timesHeard : -1; const int64_t zFirst = z ? z->firstHeard : 0;
        ok(z && z->cls == Cls::Dx, "a weak pilot with no RDS: DX, PI 0000");
        ok(log.noteListenerFm(99300, 0xC717, "", t + 60) == 2, "★ the listener's held PI is news (2)");
        const Entry* n = log.findKey(fmKey(0xC717, 99300));
        ok(n && !log.findKey(fmKey(0, 99300)) && n->id == zid && n->firstHeard == zFirst && n->timesHeard == zHeard + 1 && n->cls == Cls::Dx && n->stereo,
           "★ the PI 0000 entry BECOMES PI C717 — same row, first heard, stereo and class kept; the listener's catch COUNTS (+1)");
        ok(log.noteListenerFm(99300, 0xC717, "BBC 3CR", t + 90) == 2 && log.findKey(fmKey(0xC717, 99300))->psLast == "BBC 3CR",
           "★ then its settled name: BBC 3CR");
        ok(log.noteListenerFm(99300, 0xC717, "BBC 3CR", t + 100) == 0, "the same again within the minute: nothing (no churn)");
        ok(log.noteListenerFm(99300, 0xC717, "BBC 3CR", t + 200) == 1 && log.findKey(fmKey(0xC717, 99300))->lastHeard == t + 200,
           "a minute on: only \"heard now\" moves (1)");
        ok(log.findKey(fmKey(0xC717, 99300))->timesHeard == zHeard + 1, "★ 12-08 a listener's catch counts ONCE per 10 min (still +1 at 2 min)");
        ok(log.findKey(fmKey(0xC717, 99300))->cls == Cls::Dx, "…and the class stays the sweeps' (DX)");
        log.noteListenerFm(99300, 0xC717, "BBC 3CR", t + 60 + 600);
        ok(log.findKey(fmKey(0xC717, 99300))->timesHeard == zHeard + 2, "★ 12-08 ten minutes on: a second hearing (+2)");
        for (int i = 0; i < 6 * 24; ++i) log.noteListenerFm(99300, 0xC717, "BBC 3CR", t + 700 + i * 600);
        ok(log.findKey(fmKey(0xC717, 99300))->cls == Cls::Dx,
           "★★ a day of a listener on it NEVER makes it Local — only the sweeps' presence does");
        // a station the log never had: filed and alerted like a sweep's new DX
        const uint32_t a0 = log.alertSeq();
        ok(log.noteListenerFm(97200, 0xC7A2, "Smooth", t + 300) == 2, "a station the log has never seen (97.2 Smooth) is news");
        const Entry* s = log.findKey(fmKey(0xC7A2, 97200));
        ok(s && s->cls == Cls::Dx && s->psLast == "Smooth" && s->timesHeard == 1 && log.alertSeq() == a0 + 1
           && log.alertsJson(a0).find("New DX: 97.2 MHz PI C7A2 Smooth") != std::string::npos,
           "★ filed as DX, named, one detection, and one \"New DX\" alert");
        // the rules still judge it: the intermod of the two locals stays Suspect with the listener's PI
        ok(log.noteListenerFm(98800, 0xC201, "BBC R1", t + 400) == 2 && log.findKey(fmKey(0xC201, 98800))
           && log.findKey(fmKey(0xC201, 98800))->cls == Cls::Suspect, "★ a listener on the locals' intermod (98.8): filed, but SUSPECT (" +
           (log.findKey(fmKey(0xC201, 98800)) ? log.findKey(fmKey(0xC201, 98800))->suspectWhy : std::string("none")) + ")");
        // ★ an image carries its parent's PI: a suspect no-RDS "image" whose own PI turns out different is a station
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC204, "BBC R4", 8, true, -5, 45, true), fm(99400, 0, "", 0, false, -60, 9, true) }, t + 500);
        const Entry* im = log.findKey(fmKey(0, 99400));
        ok(im && im->cls == Cls::Suspect, "a no-RDS pilot on 98.5's mirror (99.4) is SUSPECT (" + (im ? im->suspectWhy : std::string("none")) + ")");
        log.noteListenerFm(99400, 0xC9A1, "Classic", t + 560);
        const Entry* cl = log.findKey(fmKey(0xC9A1, 99400));
        ok(cl && cl->cls == Cls::Dx && cl->suspectWhy.empty(), "★ …and with the listener's PI C9A1 (not R4's C204) it is not an image: DX, Classic");
        ok(log.noteListenerFm(75000, 0xC201, "X", t) == 0 && log.noteListenerFm(99300, 0, "X", t) == 0, "only inside an FM range, only a PI");
        { Log o(T0); ok(o.noteListenerFm(70010, 0x5201, "OIRT", T0 + 90000) > 0 && o.findKey(fmKey(0x5201, 70010)), "★ 12-09 a listener on OIRT 70.01 is logged too"); }
        // saved and loaded: the named entry survives
        Log back(T0); back.fromFileJson(log.toFileJson());
        ok(back.findKey(fmKey(0xC717, 99300)) && back.findKey(fmKey(0xC717, 99300))->psLast == "BBC 3CR", "saved and loaded: PI C717 BBC 3CR");
    }

    std::printf("── spill of a strong local (the Sony's log, 2026-11-14) ──\n");
    {
        Log log(T0);
        // the hop holding 103.6 and 104.2 (BBC Northampton, CF11, really on both) and 104.3 — 104.2's skirt
        const std::vector<FmHit> h1 = { fm(103600, 0xCF11, "BBC Nhtn", 20, true, -13, 25, true), fm(104200, 0xCF11, "BBC Nhtn", 40, true, 3, 44, true),
                                        fm(104300, 0xCF11, "BBC Nhtn", 8, true, -6, 35, true) };
        log.commitFm(103100, 104300, 103700, 100, h1, T0 + 10);
        const Entry* sk = log.findKey(fmKey(0xCF11, 104300));
        ok(sk && sk->cls == Cls::Suspect, "★ the same PI 100 kHz off a far stronger hit is SUSPECT (" + (sk ? sk->suspectWhy : std::string("none")) + ")");
        const Entry* real = log.findKey(fmKey(0xCF11, 103600));
        ok(real && real->cls != Cls::Suspect, "★ BBC Northampton on 103.6 — the same PI 600 kHz away — is NOT spill");
        // the next hop: 104.8 carrying CF11 = 2·104.2 − 103.6, the front end's product
        log.commitFm(104400, 105500, 104950, 100, { fm(104800, 0xCF11, "", 4, false, -17, 26, false) }, T0 + 20, &h1);
        const Entry* im = log.findKey(fmKey(0xCF11, 104800));
        ok(im && im->cls == Cls::Suspect, "★ CF11 on 104.8 (2·104.2 − 103.6) is SUSPECT (" + (im ? im->suspectWhy : std::string("none")) + ")");
        // spill filed one hop BEFORE its strong station was heard: the next hop marks it
        const std::vector<FmHit> a = { fm(101800, 0xC2A1, "Classic", 5, true, -17, 25, true) };
        log.commitFm(100700, 101800, 101250, 100, a, T0 + 30);
        const std::vector<FmHit> b = { fm(101900, 0xC2A1, "Classic", 30, true, -7, 33, true) };
        const int n = log.markSpill(a, b);
        const Entry* c = log.findKey(fmKey(0xC2A1, 101800));
        ok(n == 1 && c && c->cls == Cls::Suspect, "★ the hop after marks 101.8 Classic as spill of 101.9 (" + (c ? c->suspectWhy : std::string("none")) + ")");
        const Entry* c2 = log.findKey(fmKey(0xC2A1, 101900));
        ok(!c2, "(101.9 itself is filed by its own hop's commit, not by the marking)");
        // a no-RDS pilot right beside a strong station is its skirt
        log.commitFm(96000, 97100, 96550, 100, { fm(96600, 0xC363, "Heart", 30, true, 3, 49, true), fm(96700, 0, "", 0, false, -20, 30, true) }, T0 + 40);
        const Entry* sk2 = log.findKey(fmKey(0, 96700));
        ok(sk2 && sk2->cls == Cls::Suspect, "★ a no-RDS pilot 100 kHz off Heart, 23 dB down, is SUSPECT (" + (sk2 ? sk2->suspectWhy : std::string("none")) + ")");
        // 97.2 — 600 kHz from Heart, real — is a station
        log.commitFm(96000, 97300, 96550, 100, { fm(96600, 0xC363, "Heart", 30, true, 3, 49, true), fm(97200, 0, "", 0, false, -43, 14, true) }, T0 + 50);
        const Entry* s97 = log.findKey(fmKey(0, 97200));
        ok(s97 && s97->cls != Cls::Suspect, "★ 97.2 (no RDS, stereo, 600 kHz from Heart) is a station");
    }

    std::printf("── confirmation (brief §6) ──\n");
    {
        ok(!fmConfirmed(1, false), "★ a single CRC-valid RDS group is never enough");
        ok(!fmConfirmed(2, false), "two groups are not enough either");
        ok(fmConfirmed(3, false), "the PI in 3 CRC-valid groups confirms");
        ok(fmConfirmed(1, true), "or the PS fully assembled");
        Log log(T0);
        // ★ (a weak mono carrier: a strong one, or one with a pilot, is now logged without RDS — see "stations without RDS")
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 1, false, -40, 10) }, T0 + 10);
        ok(log.size() == 0, "★ a visit hearing one group on a PI (weak, no pilot) creates no entry");
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "", 3) }, T0 + 20);
        ok(log.size() == 1, "three groups do");
        ok(!dabConfirmed(0x0000, 4) && !dabConfirmed(0xC1C0, 0) && dabConfirmed(0xC1C0, 1), "DAB: the first CRC-valid FIB carrying an EId");
    }

    std::printf("── scheduler and cursor ──\n");
    {
        Config c; c.on = true;
        const auto plan = planFm(2.4e6, 100);
        const int nDab = 38;
        Log log(T0);
        // ★ interrupted repeatedly over a "day": every second visit is cut short (never advanced); the rest complete
        std::set<int> fmDone, dabDone;
        int visits = 0;
        for (int k = 0; k < 400 && (fmDone.size() < plan.size() || dabDone.size() < (size_t)nDab); ++k) {
            const Job j = nextJob(log, c, plan, nDab);
            if (k % 2 == 1) continue;   // a listener arrived mid-hop: discarded, the cursor does not move
            (j.dab ? dabDone : fmDone).insert(j.index);
            advance(log, c, j, plan, nDab);
            ++visits;
        }
        ok(fmDone.size() == plan.size() && dabDone.size() == (size_t)nDab,
           "★ interrupted half the time, the cursor still covers every FM hop and every DAB block (" + std::to_string(visits) + " completed visits)");
        ok(log.sweeps(false) >= 1 && log.sweeps(true) >= 1, "a wrap completes a sweep of each band");
        Log l2(T0);
        Job a = nextJob(l2, c, plan, nDab); advance(l2, c, a, plan, nDab);
        Job b = nextJob(l2, c, plan, nDab);
        ok(!a.dab && !b.dab && b.index == a.index + 1, "the next idle period carries on from the NEXT hop, not the band's start");
        // FM only / DAB only
        Config fmOnly = c; fmOnly.dab = false; Config dabOnly = c; dabOnly.fm = false;
        bool allFm = true, allDab = true; Log l3(T0), l4(T0);
        for (int k = 0; k < 60; ++k) { Job j = nextJob(l3, fmOnly, plan, nDab); allFm &= !j.dab; advance(l3, fmOnly, j, plan, nDab);
                                       Job d = nextJob(l4, dabOnly, plan, nDab); allDab &= d.dab; advance(l4, dabOnly, d, plan, nDab); }
        ok(allFm && allDab, "bands FM only / DAB only are honoured");
        // a changed rate resumes from the same frequency
        Log l5(T0); for (int k = 0; k < 4; ++k) { Job j = nextJob(l5, fmOnly, plan, nDab); advance(l5, fmOnly, j, plan, nDab); }
        const int at = l5.fmCursorKhz;
        const auto wide = planFm(10e6, 100);
        const Job w = nextJob(l5, fmOnly, wide, nDab);
        ok(wide[(size_t)w.index].loHz / 1e3 <= at + 0.5 && wide[(size_t)w.index].hiHz / 1e3 >= at - 0.5,
           "the cursor is a frequency: a radio whose rate changed resumes at " + std::to_string(at) + " kHz");
    }

    std::printf("── bootstrap, locals, alerts (brief §7, §13) ──\n");
    {
        Log log(T0);
        int64_t t = T0;
        int alertsDuringBoot = 0;
        // 26 hours of sweeps every 10 minutes: two strong locals (one with a SCROLLING PS), heard every visit
        const char* scroll[] = { "RADIO", "TOP 40", "NOW:", "ARTIST", "SONG", "TITLE" };
        int k = 0;
        for (; t < T0 + 26 * 3600; t += 600, ++k) {
            const auto vr = log.commitFm(98000, 99800, 98950, 100,
                                         { fm(98500, 0xC201, "BBC R4", 8, true), fm(99100, 0xD3C1, scroll[k % 6], 9, true) }, t);   // ★ whole PSs (only a whole PS is kept as a name)
            if (t < T0 + kBootstrapSec) alertsDuringBoot += vr.alerts;
        }
        const Entry* r4 = log.findKey(fmKey(0xC201, 98500));
        const Entry* sc = log.findKey(fmKey(0xD3C1, 99100));
        ok(alertsDuringBoot == 0, "★ the bootstrap's first 24 h send no alerts");
        ok(r4 && r4->cls == Cls::Local, "★ a strong local is Local after the bootstrap");
        ok(sc && sc->cls == Cls::Local && sc->psVariants.size() >= 6,
           "★ a strong local with a SCROLLING PS is still Local (judged on PI, never PS; " + std::to_string(sc ? sc->psVariants.size() : 0) + " PS variants kept for display)");
        ok(log.size() == 2, "★ the locals appear exactly ONCE (two entries after 150 visits)");
        ok(log.alertSeq() == 0, "★ and the locals never alerted");
        // a week more of locals: still no alerts
        for (; t < T0 + 9 * 86400; t += 1800) log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8) }, t);
        ok(log.alertSeq() == 0 && log.findKey(fmKey(0xC201, 98500))->cls == Cls::Local, "a week later the local is still silent and Local");
        ok(log.findKey(fmKey(0xD3C1, 99100))->cls == Cls::Dx, "a Local unheard for over 7 days drops back (unclassified → DX)");

        std::printf("── openings ──\n");
        // ★ an Es station heard for 20 min: one entry, one opening; back 2 h later: a second opening, not a second entry
        const int64_t es = t;
        int alerts0 = (int)log.alertSeq();
        for (int64_t u = es; u <= es + 20 * 60; u += 120)
            log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8), fm(98800, 0x5201, "RAI R1", 5) }, u);
        const Entry* rai = log.findKey(fmKey(0x5201, 98800));
        ok(rai && rai->cls == Cls::Dx && rai->openings.size() == 1, "★ an Es station heard for 20 min: one DX entry, one opening");
        ok((int)log.alertSeq() == alerts0 + 1, "  and one alert (new DX)");
        for (int64_t u = es + 20 * 60 + 120; u < es + 140 * 60; u += 600) log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8) }, u);
        log.commitFm(98000, 99800, 98950, 100, { fm(98800, 0x5201, "RAI R1", 4) }, es + 140 * 60);
        rai = log.findKey(fmKey(0x5201, 98800));
        size_t n52 = 0; for (const auto& kv : log.entries()) if (kv.second.pi == 0x5201) ++n52;
        ok(rai && rai->openings.size() == 2 && n52 == 1, "★ back 2 h later: a SECOND OPENING, not a second entry");
        ok((int)log.alertSeq() == alerts0 + 2, "  and an alert for the new opening");
        log.commitFm(98000, 99800, 98950, 100, { fm(98800, 0x5201, "RAI R1", 4) }, es + 160 * 60);
        ok(log.findKey(fmKey(0x5201, 98800))->openings.size() == 2, "heard again 20 min later: the same opening (under the 30 min gap)");
        // the same PI on another frequency is a separate entry (networks reuse their PI)
        log.commitFm(98000, 99800, 98950, 100, { fm(99300, 0x5201, "RAI R1", 4) }, es + 161 * 60);
        ok(log.findKey(fmKey(0x5201, 99300)) && log.findKey(fmKey(0x5201, 99300))->id != rai->id, "the same PI on a different frequency is its own entry");

        std::printf("── image / intermod suspect (TRAP) ──\n");
        // DC of this hop at 98.950: the local 98.5 images to 99.4; a station there is SUSPECT
        const uint32_t s0 = log.alertSeq();
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8), fm(99400, 0xC201, "BBC R4", 3) }, es + 170 * 60);
        const Entry* img = log.findKey(fmKey(0xC201, 99400));
        ok(img && img->cls == Cls::Suspect && img->suspectWhy.find("image of 98.5") != std::string::npos,
           "★ a detection on a Local's image is Suspect (" + (img ? img->suspectWhy : std::string("none")) + ")");
        ok(log.alertSeq() == s0, "  and it does not alert");
        // two locals 98.5 and 98.7 (make 98.7 local by hand-free route: a fresh log through a bootstrap)
        Log l2(T0);
        for (int64_t u = T0; u < T0 + 25 * 3600; u += 900)
            l2.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "A", 8), fm(98700, 0xC202, "B", 8) }, u);
        l2.commitFm(98000, 99800, 98950, 100, { fm(98300, 0xE123, "X", 4) }, T0 + 25 * 3600 + 60);   // 2·98.5 − 98.7 = 98.3
        const Entry* imd = l2.findKey(fmKey(0xE123, 98300));
        ok(imd && imd->cls == Cls::Suspect && imd->suspectWhy.find("intermod") != std::string::npos, "★ a detection on 2·f1 − f2 of two Locals is Suspect");
        ok(l2.alertSeq() == 0, "  silent");
    }

    std::printf("── an image in the SAME visit (the bootstrap too) ──\n");
    {
        Log log(T0);   // ★ a new server: no Locals yet
        log.commitFm(89300, 91000, 90150, 100, { fm(89300, 0xC201, "BBC R4", 9, true, -20), fm(91000, 0xC201, "BBC R4", 4, true, -52) }, T0 + 60);
        const Entry* im = log.findKey(fmKey(0xC201, 91000));
        ok(log.findKey(fmKey(0xC201, 89300))->cls == Cls::Provisional && im && im->cls == Cls::Suspect,
           "★ the same PI mirrored about the DC, 32 dB down, is Suspect even in the bootstrap (" + (im ? im->suspectWhy : std::string("-")) + ")");
        log.commitFm(89300, 91000, 90150, 100, { fm(89500, 0xC333, "OTHER", 4, true, -50), fm(90800, 0xC444, "TWO", 4, true, -21) }, T0 + 120);
        ok(log.findKey(fmKey(0xC333, 89500))->cls == Cls::Provisional, "a different PI on the mirror is not judged an image here (the Locals' check does that)");
    }

    std::printf("── provisional during the bootstrap, then judged ──\n");
    {
        Log log(T0);
        log.commitFm(98000, 99800, 98950, 100, { fm(99900, 0x1234, "ES", 4) }, T0 + 3600);
        ok(log.findKey(fmKey(0x1234, 99900))->cls == Cls::Provisional, "★ a new server marks everything provisional");
        ok(log.alertSeq() == 0, "  and sends no alert");
        // ★ the empty sweeps cover ITS frequency (99.9): a sweep that looked and missed it — see Entry::missedVisits
        for (int64_t u = T0 + 3600 + 600; u < T0 + 25 * 3600; u += 600) log.commitFm(99000, 100800, 99900, 100, {}, u);
        log.evaluate(T0 + 25 * 3600);
        const Entry* e = log.findKey(fmKey(0x1234, 99900));
        ok(e && e->cls == Cls::Dx, "a provisional heard once in the bootstrap is DX at its end (" + std::string(e ? clsWord(e->cls) : "-") + ")");
        log.commitFm(98000, 99800, 98950, 100, { fm(99900, 0x1234, "ES", 4) }, T0 + 26 * 3600);
        ok(log.alertSeq() == 1, "  and its next opening alerts");
    }

    std::printf("── DAB entries ──\n");
    {
        Log log(T0 - kBootstrapSec - 10);
        DabHit h; h.block = 30; h.blockName = "12B"; h.eid = 0xC1CE; h.ecc = 0xE1; h.label = "Digital One"; h.fibOk = 3; h.snrDb = 12;
        h.services = { { 0xC7D8, "Classic FM" }, { 0xC0D8, "Absolute" } };
        log.commitDab(30, &h, T0);
        DabHit t1 = h; t1.tiiMain = 4; t1.tiiSub = 7;
        DabHit t2 = h; t2.tiiMain = 9; t2.tiiSub = 2;
        log.commitDab(30, &t1, T0 + 60); log.commitDab(30, &t2, T0 + 120);
        // ★★ Stuart, 2026-11-05: the BBC "found 29 times" beside everything else's 61 was ONE multiplex split by its TII
        ok(log.size() == 1, "★★ one multiplex = ONE entry, whatever transmitter (TII) each visit read");
        log.commitDab(30, &t1, T0 + 180);
        const Entry* e = log.findKey(dabKey(0xC1CE, "12B"));
        ok(log.size() == 1 && e && e->timesHeard == 4, "★ every visit counts on it: heard 4 times (no TII, 4/7, 9/2, 4/7)");
        ok(e && e->txs.size() == 2 && e->tiiMain == 4 && e->tiiSub == 7, "the transmitters are listed inside it (4/7 and 9/2; latest 4/7)");
        bool tx47 = false; for (const auto& t : e->txs) if (t.main == 4 && t.sub == 7 && t.times == 2) tx47 = true;
        ok(tx47, "  and 4/7 was heard twice");
        ok(log.entryJson(*e, false).find("\"transmitters\":[{\"main\":4,\"sub\":7,\"timesHeard\":2") != std::string::npos,
           "  … the API lists them, most-heard first");
        ok(e && e->services.size() == 2 && e->openings.size() == 1 && e->openings[0].services.size() == 2,
           "★ the opening records the services that decoded (§12 q3)");
        DabHit none; none.block = 31; none.blockName = "12C"; none.eid = 0; none.fibOk = 0;
        log.commitDab(31, &none, T0 + 200);
        ok(log.size() == 1, "a block with no EId logs nothing");
    }

    std::printf("── a log from before 2026-11-05 (one row per transmitter) is folded on load ──\n");
    {
        // ★ the Pi 2's own file, shape for shape: BBC 12B as "DAB:CE15:12B" (35) + "DAB:CE15:12B:23/2" (37), and an alert
        const std::string old = std::string("{\"v\":1,\"created\":") + std::to_string(T0 - 3 * 86400) + ",\"nextId\":4,\"sweepsDab\":72,\"entries\":["
            "{\"id\":1,\"band\":\"DAB\",\"key\":\"DAB:CE15:12B\",\"class\":\"provisional\",\"block\":\"12B\",\"blk\":32,\"eidN\":52757,"
              "\"ensemble\":\"BBC National DAB\",\"services\":[{\"sid\":1,\"label\":\"R1\"}],\"firstHeard\":100,\"lastHeard\":900,\"timesHeard\":35,"
              "\"peakSnrDb\":23.6,\"tm\":-1,\"ts\":-1,\"lastSweep\":68,\"buckets\":[[10,6,3]]},"
            "{\"id\":2,\"band\":\"DAB\",\"key\":\"DAB:CE15:12B:23/2\",\"class\":\"provisional\",\"block\":\"12B\",\"blk\":32,\"eidN\":52757,"
              "\"ensemble\":\"BBC National DAB\",\"services\":[{\"sid\":2,\"label\":\"R2\"}],\"firstHeard\":200,\"lastHeard\":1000,\"timesHeard\":37,"
              "\"peakSnrDb\":23.0,\"tm\":23,\"ts\":2,\"lastSweep\":71,\"buckets\":[[10,6,3]]},"
            "{\"id\":3,\"band\":\"DAB\",\"key\":\"DAB:C1CE:11A\",\"class\":\"provisional\",\"block\":\"11A\",\"blk\":28,\"eidN\":49614,"
              "\"ensemble\":\"SDL National\",\"firstHeard\":100,\"lastHeard\":1000,\"timesHeard\":72,\"tm\":-1,\"ts\":-1,\"lastSweep\":71}"
            "],\"alerts\":[{\"seq\":1,\"utc\":500,\"id\":2,\"kind\":\"opening\",\"text\":\"x\"}]}";
        Log back;
        ok(back.fromFileJson(old), "the old file loads");
        const Entry* b = back.findKey(dabKey(0xCE15, "12B"));
        ok(back.size() == 2 && b, "★★ the two BBC rows are ONE entry (" + std::to_string(back.size()) + " entries)");
        ok(b && b->timesHeard == 72, "★ heard 72 times — 35 + 37, the same as every other multiplex (" + std::to_string(b ? b->timesHeard : -1) + ")");
        ok(b && b->firstHeard == 100 && b->lastHeard == 1000 && b->lastSweep == 71 && b->services.size() == 2,
           "  first/last heard, the last sweep and the services are the union");
        ok(b && b->txs.size() == 1 && b->txs[0].main == 23 && b->txs[0].sub == 2 && b->txs[0].times == 37 && b->tiiMain == 23,
           "  the TII row's transmitter (23/2, 37 visits) is listed inside it");
        ok(b && b->bHits[10 % kBuckets] == 6 && b->bVisits[10 % kBuckets] == 6, "  presence: the visits stay 6, the hits add (3 + 3)");
        ok(back.alertsJson(0).find("\"id\":" + std::to_string(b ? b->id : -1)) != std::string::npos, "  the folded row's alert now points at it");
        ok(back.dirty(), "  and the folded log is written back at the next flush");
    }

    std::printf("── openings end only on a MISSED visit, never on time the scanner wasn't looking ──\n");
    {
        // ★ Stuart, 2026-11-05: a local "heard 117 times in 5 openings" — the scanner pauses while somebody listens, and
        //   a pause over 30 min used to split the run although the multiplex never went away.
        Log log(T0 - kBootstrapSec - 10);
        DabHit h; h.block = 30; h.blockName = "12B"; h.eid = 0xCE15; h.label = "BBC National DAB"; h.fibOk = 3;
        log.commitDab(30, &h, T0);
        log.commitDab(30, &h, T0 + 600);
        // a listener holds the radio for 3 hours: NO visits at all
        log.commitDab(30, &h, T0 + 600 + 3 * 3600);
        const Entry* e = log.findKey(dabKey(0xCE15, "12B"));
        ok(e && e->openings.size() == 1 && e->timesHeard == 3,
           "★★ 3 h with the scanner paused is NOT a new opening (" + std::to_string(e ? e->openings.size() : 0) + " opening)");
        // now it really goes: the block is swept and it is not there, for over 30 min
        for (int k = 1; k <= 5; ++k) log.commitDab(30, nullptr, T0 + 600 + 3 * 3600 + k * 600);
        log.commitDab(30, &h, T0 + 600 + 3 * 3600 + 6 * 600);
        e = log.findKey(dabKey(0xCE15, "12B"));
        ok(e && e->openings.size() == 2, "★ swept and missed for 50 min, then heard: a NEW opening (" + std::to_string(e ? e->openings.size() : 0) + ")");
        // missed once, but back within the gap: the same opening
        log.commitDab(30, nullptr, T0 + 600 + 3 * 3600 + 7 * 600);
        log.commitDab(30, &h, T0 + 600 + 3 * 3600 + 8 * 600);
        e = log.findKey(dabKey(0xCE15, "12B"));
        ok(e && e->openings.size() == 2, "  missed once but back within 30 min: still the same opening");
        Log back; ok(back.fromFileJson(log.toFileJson()), "the log round-trips");
        const Entry* b = back.findKey(dabKey(0xCE15, "12B"));
        ok(b && b->missedVisits == e->missedVisits && b->openings.size() == 2, "  …with its missed-visit count");
    }

    std::printf("── bounded, prune order, promoted kept ──\n");
    {
        Log log(T0 - kBootstrapSec - 10);   // past the bootstrap: new entries are DX
        log.commitFm(87500, 89000, 88250, 100, { fm(87600, 0x0001, "KEEP", 4) }, T0);
        const int keepId = log.findKey(fmKey(0x0001, 87600))->id;
        log.setPromoted(keepId, "bm:87600000");
        for (int i = 0; i < kMaxEntries + 200; ++i)
            log.commitFm(87500, 108000, 97750, 100, { fm(88000 + (i % 200) * 100, (uint16_t)(0x2000 + i), "X", 4) }, T0 + 10 + i);
        ok((int)log.size() <= kMaxEntries, "★ the log never exceeds " + std::to_string(kMaxEntries) + " entries (" + std::to_string(log.size()) + ")");
        ok(log.find(keepId) != nullptr, "★ a PROMOTED entry is never pruned, however old");
        const int n = log.clear();
        ok(log.size() == 1 && log.find(keepId) && n > 0, "clear keeps the promoted entry");
    }

    std::printf("── the extended FM ranges: OIRT, 76–87.5 (Japan / Dutch pirates), 87.5–108 (2026-11-16) ──\n");
    {
        Config c; std::string e;
        ok(parseConfig("{\"on\":true}", c, e) && c.oirt && c.ext, "★ both extra ranges default ON");
        ok(parseConfig("{\"on\":true,\"oirt\":false,\"ext\":false}", c, e) && !c.oirt && !c.ext, "each can be switched off");
        Config back; parseConfig(toJson(c), back, e);
        ok(!back.oirt && !back.ext && toJson(back) == toJson(c), "and round-trips");
        Config on; parseConfig("{\"on\":true}", on, e);
        for (int ri = 0; ri < kFmRangeCount; ++ri) {
            const auto& R = kFmRanges[ri];
            const int r = on.rasterFor(ri);
            const auto p = planFm(2.4e6, r, R.loHz, R.hiHz, 1.4e6);
            std::set<int> seen; bool once = true, onRaster = true, inside = true, offDc = true;
            for (const auto& h : p) {
                for (double f = h.loHz; f <= h.hiHz + 1; f += r * 1000.0) {
                    const int k = (int)std::lround(f / 1e3);
                    if (!seen.insert(k).second) once = false;
                    if (((k - (int)std::lround(R.loHz / 1e3)) % r) != 0) onRaster = false;
                    if (k < (int)std::lround(R.loHz / 1e3) || k > (int)std::lround(R.hiHz / 1e3)) inside = false;
                    if (std::fabs(f - h.centreHz) < r * 500.0 - 1) offDc = false;
                }
            }
            const int want = (int)std::floor((R.hiHz - R.loHz) / (r * 1e3) + 1e-6) + 1;
            char b[200];
            std::snprintf(b, sizeof b, "%s: %zu hops, all %d channels on its %d kHz raster once each, inside the range, none on DC", R.id, p.size(), want, r);
            ok((int)seen.size() == want && once && onRaster && inside && offDc && !p.empty(), b);
        }
        {   // ★ OIRT's real channels are on the 30 kHz raster from 65.81
            const auto p = planFm(2.4e6, 30, kFmRanges[0].loHz, kFmRanges[0].hiHz);
            std::set<int> ch;
            for (const auto& h : p) for (double f = h.loHz; f <= h.hiHz + 1; f += 30e3) ch.insert((int)std::lround(f / 1e3));
            ok(ch.count(66440) && ch.count(69800) && ch.count(70310) && ch.count(68840) && !ch.count(69850),
               "★ OIRT channels 66.44, 68.84, 69.80, 70.31 are on the raster (69.85 is not)");
        }
        {   // ★ a pirate on 86.65 is a channel of the 50 kHz extended range
            const auto p = planFm(2.4e6, 50, kFmRanges[1].loHz, kFmRanges[1].hiHz);
            bool has = false;
            for (const auto& h : p) for (double f = h.loHz; f <= h.hiHz + 1; f += 50e3) if ((int)std::lround(f / 1e3) == 86650) has = true;
            ok(has, "★ 86.65 MHz (a Dutch pirate just under 87) is a channel of the extended range");
        }
        const auto all = planFmRanges(2.4e6, on, 1.4e6);
        bool asc = true, rasters = true;
        for (size_t i = 1; i < all.size(); ++i) if (all[i].loHz <= all[i - 1].hiHz) asc = false;
        for (const auto& h : all) if (h.rasterKhz != on.rasterFor(h.range)) rasters = false;
        ok(!all.empty() && all.front().range == 0 && all.back().range == 2 && asc && rasters,
           "★ the whole plan runs low to high, OIRT → 76–87.5 → 87.5–108, each hop on its range's raster (" + std::to_string(all.size()) + " hops)");
        Config fmOnly = on; fmOnly.oirt = false; fmOnly.ext = false;
        ok(planFmRanges(2.4e6, fmOnly, 1.4e6).size() == planFm(2.4e6, 100, kFmBandLoHz, kFmBandHiHz, 1.4e6).size(), "with both off, the plan is the main band's");
        // ★ the radio's tuning range and the owner's permitted set
        const vibebands::Ranges g35{ { 60e6, 260e6 } }, from70{ { 70e6, 2e9 } };
        ok(keepTunable(all, g35, {}).size() == all.size(), "a radio tuning 60–260 MHz (the G35) sweeps every range");
        const auto t70 = keepTunable(all, from70, {});
        bool lo70 = !t70.empty(); for (const auto& h : t70) lo70 = lo70 && h.loHz >= 70e6;
        ok(lo70 && t70.size() < all.size(), "★ a radio from 70 MHz up: the OIRT hops it cannot tune whole are dropped");
        const vibebands::Ranges permFm{ { 87.5e6, 108e6 } };
        const auto pf = keepTunable(all, {}, permFm);
        bool onlyFm = !pf.empty(); for (const auto& h : pf) onlyFm = onlyFm && h.hiHz >= 87.5e6;
        ok(onlyFm, "★ an owner who permits only 87.5–108: no OIRT or extended-range hop");
        // ★ the cursor walks across the ranges and wraps to OIRT
        Log lc(T0);
        Config cf = on; cf.dab = false;
        Job j = nextJob(lc, cf, all, 0);
        ok(all[(size_t)j.index].range == 2, "a new log starts where it always did (87.5)");
        for (size_t k = 0; k < all.size(); ++k) { j = nextJob(lc, cf, all, 0); advance(lc, cf, j, all, 0); }
        ok(lc.fmCursorKhz >= 87500 && lc.sweeps(false) == 1, "one sweep later it has wrapped through OIRT and the extended range");
        // ★ entries outside 87.5–108: logged, ranged, saved and loaded
        Log lx(T0);
        lx.commitFm(69500, 70100, 69815, 30, { fm(69800, 0, "", 0, false, -30, 30) }, T0 + 10);       // OIRT, mono, strong
        lx.commitFm(86200, 87000, 86625, 50, { fm(86650, 0, "", 0, false, -60, 9, true) }, T0 + 20);  // a pirate, stereo
        lx.commitFm(76000, 76600, 76325, 50, { fm(76100, 0x1234, "JP FM", 5, true) }, T0 + 30);      // Japan, RDS
        Log ly; ly.fromFileJson(lx.toFileJson());
        ok(ly.findKey(fmKey(0, 69800)) && ly.findKey(fmKey(0, 86650)) && ly.findKey(fmKey(0x1234, 76100)) && ly.toFileJson() == lx.toFileJson(),
           "★ OIRT 69.80, a pirate on 86.65 and Japan's 76.1 are logged and survive save and load byte for byte");
        Log::Query q; q.showLocal = q.showSuspect = true;
        const std::string page = ly.listJson(q, T0 + 40);
        ok(page.find("\"freqKhz\":69800") != std::string::npos && page.find("\"range\":\"oirt\"") != std::string::npos
           && page.find("\"range\":\"ext\"") != std::string::npos, "the API carries each entry's range (oirt / ext / fm)");
    }

    std::printf("── locals into the discovered bookmarks (2026-11-16) ──\n");
    {
        Log log(T0);
        int64_t t = T0;
        DabHit d; d.block = 30; d.blockName = "12B"; d.eid = 0xC1CE; d.ecc = 0xE1; d.label = "Digital One"; d.fibOk = 3;
        d.services = { { 0xC0CE, "Classic FM" }, { 0xC0D2, "talkSPORT" } };
        // a day of sweeps: two FM locals (one with no RDS) and a DAB local, every visit
        for (; t < T0 + 26 * 3600; t += 1200) {
            log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true), fm(99400, 0, "", 0, false, -30, 30, true) }, t);
            log.commitDab(30, &d, t);
        }
        // ★ then a Sporadic-E catch, heard for twenty minutes — DX, never Local
        for (int64_t u = t; u <= t + 20 * 60; u += 120)
            log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true), fm(99400, 0, "", 0, false, -30, 30, true),
                                                     fm(98800, 0x5201, "RAI R1", 5, true) }, u);
        DabHit es = d; es.block = 31; es.blockName = "12C"; es.eid = 0xE0F1; es.label = "Far Away"; es.services = { { 0xF1, "Far Radio" } };
        log.commitDab(31, &es, t + 600);
        t += 30 * 60;
        auto locals = log.localsForBookmarks();
        bool fmR4 = false, fmNoRds = false, dab = false, dx = false;
        for (const auto& l : locals) {
            if (!l.dab && l.pi == 0xC201 && l.khz == 98500 && l.ps == "BBC R4" && l.fresh) fmR4 = true;
            if (!l.dab && l.pi == 0 && l.khz == 99400 && l.fresh) fmNoRds = true;
            if (l.dab && l.eid == 0xC1CE && l.block == 30 && l.ecc == 0xE1 && l.services.size() == 2 && l.services[0].second == "Classic FM") dab = true;
            if (l.pi == 0x5201 || l.eid == 0xE0F1) dx = true;
        }
        ok(locals.size() == 3, "★ the locals are offered — three of them (" + std::to_string(locals.size()) + ")");
        ok(fmR4, "an FM local with its PI and its whole PS");
        ok(fmNoRds, "an FM local with no RDS, by its frequency");
        ok(dab, "a DAB local: block, EId, ECC and every named service");
        ok(!dx && log.findKey(fmKey(0x5201, 98800))->cls == Cls::Dx, "★★ the Sporadic-E catch (DX) is NOT offered — only locals become bookmarks");
        ok(log.findKey(dabKey(0xE0F1, "12C"))->cls == Cls::Dx, "  nor the DX multiplex");
        for (const auto& l : locals) log.markLocalBookmarked(l.id);
        bool anyFresh = false;
        for (const auto& l : log.localsForBookmarks()) anyFresh = anyFresh || l.fresh;
        ok(!anyFresh && log.localsForBookmarks().size() == 3, "★ once handed over, no local is offered as NEW again (refresh only — a deleted bookmark stays deleted)");
        ok(!log.markLocalBookmarked(log.findKey(fmKey(0x5201, 98800))->id), "a DX entry cannot be marked as a bookmarked local");
        Log back; back.fromFileJson(log.toFileJson());
        anyFresh = false;
        for (const auto& l : back.localsForBookmarks()) anyFresh = anyFresh || l.fresh;
        ok(!anyFresh && back.localsForBookmarks().size() == 3, "the handed-over mark survives a restart");
        // ★ a local that goes away for over a week drops back to DX — and if it is established again, it is offered again
        for (int64_t u = t; u < t + 9 * 86400; u += 1800) log.commitDab(30, &d, u);
        log.evaluate(t + 9 * 86400);   // ★ the tick re-judges every entry once a minute
        bool r4Offered = false;
        for (const auto& l : log.localsForBookmarks()) if (l.pi == 0xC201) r4Offered = true;
        ok(log.findKey(fmKey(0xC201, 98500))->cls == Cls::Dx && !r4Offered, "a Local gone a week drops back to DX and is no longer offered");
        ok(!log.find(log.findKey(fmKey(0xC201, 98500))->id)->bmLocal, "  and its handed-over mark is cleared (a re-established local is offered afresh)");
    }

    std::printf("── persistence ──\n");
    {
        Log log(T0);
        for (int64_t u = T0; u < T0 + 25 * 3600; u += 1200) log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8) }, u);
        DabHit h; h.block = 30; h.blockName = "12B"; h.eid = 0xC1CE; h.label = "Digital One"; h.fibOk = 3; h.services = { { 1, "Svc" } };
        log.commitDab(30, &h, T0 + 25 * 3600);
        log.fmCursorKhz = 99900; log.dabCursor = 12; log.nextDab = true;
        const std::string a = log.toFileJson();
        Log back;
        ok(back.fromFileJson(a), "the file reads back");
        ok(back.toFileJson() == a, "and writes out byte for byte the same (" + std::to_string(a.size()) + " bytes)");
        ok(back.fmCursorKhz == 99900 && back.dabCursor == 12 && back.nextDab, "the cursor survives a restart");
        ok(back.findKey(fmKey(0xC201, 98500))->cls == Cls::Local, "and the classes");
        ok(!back.fromFileJson("{not json"), "an unreadable file is refused (a fresh log starts)");
        Log::Query q; q.limit = 500;
        const std::string page = log.listJson(q, T0 + 26 * 3600);
        ok(page.find("\"limit\":100") != std::string::npos, "a page is at most 100 entries");
        ok(page.find("C201") == std::string::npos && page.find("12B") != std::string::npos, "★ the default view hides Locals");
        q.showLocal = true;
        ok(log.listJson(q, T0 + 26 * 3600).find("C201") != std::string::npos, "the toggle shows them");
    }

    std::printf("── the dial's DX catches (?dial=1, 2026-11-16) ──\n");
    {
        Log log(T0);
        int64_t t = T0;
        DabHit d; d.block = 30; d.blockName = "12B"; d.eid = 0xC1CE; d.ecc = 0xE1; d.label = "Digital One"; d.fibOk = 3;
        d.services = { { 0xC0CE, "Classic FM" } };
        for (; t < T0 + 26 * 3600; t += 1200) {   // the bootstrap: a local on 98.5 and a DAB local on 12B
            log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true) }, t);
            log.commitDab(30, &d, t);
        }
        const auto has = [](const std::string& j, const std::string& k) { return j.find(k) != std::string::npos; };
        // an old catch, ten days before the look
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true), fm(99100, 0x6201, "OLD ES", 5, true) }, t);
        const int64_t old = t;
        t += 2 * 86400;
        // ★ Sporadic-E: two PIs on 98.8 (the later wins the channel), another PI on the local's 98.5, OIRT 69.80 without RDS
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true), fm(98800, 0x5201, "RAI R1", 5, true) }, t);
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC202, "OTHER", 5, true) }, t + 60);
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 8, true), fm(98800, 0x5202, "RNE 1", 5, true) }, t + 300);
        log.commitFm(69500, 70100, 69815, 30, { fm(69800, 0, "", 0, false, -30, 30) }, t + 400);
        // and its skirt: the same PI 100 kHz off a far stronger hit — a SUSPECT, never a label
        log.commitFm(98000, 99800, 98950, 100, { fm(98500, 0xC201, "BBC R4", 40, true, 3, 44, true), fm(98600, 0xC201, "BBC R4", 8, true, -6, 35, true) }, t + 500);
        DabHit es = d; es.block = 31; es.blockName = "12C"; es.eid = 0xE0F1; es.label = "Far Away"; es.services = { { 0xF1, "Far Radio" } };
        log.commitDab(31, &es, t + 600);
        DabHit on12b = d; on12b.eid = 0xE0F2; on12b.label = "Other 12B";
        log.commitDab(30, &on12b, t + 700);
        log.evaluate(t + 800);
        Log::Query q; q.dial = true;
        const std::string j = log.listJson(q, t + 800);
        std::printf("      %s\n", j.c_str());
        ok(log.findKey(fmKey(0xC201, 98500))->cls == Cls::Local && log.findKey(fmKey(0x5202, 98800))->cls == Cls::Dx,
           "(the set-up: 98.5 is a Local, 98.8 RNE 1 a DX catch)");
        ok(has(j, "\"dial\":true") && has(j, "\"pi\":\"5202\"") && has(j, "\"ps\":\"RNE 1\"") && has(j, "\"freqKhz\":98800"),
           "★ a DX catch is on the dial with what a label needs (PI, PS, frequency)");
        ok(!has(j, "\"pi\":\"5201\""), "★ one label a channel: of two PIs on 98.8, the most recently heard");
        ok(!has(j, "\"pi\":\"C202\"") && !has(j, "\"freqKhz\":98500"), "★ a LOCAL WINS ITS CHANNEL: no DX catch on the local's 98.5");
        ok(log.findKey(fmKey(0xC201, 98600)) && log.findKey(fmKey(0xC201, 98600))->cls == Cls::Suspect && !has(j, "\"freqKhz\":98600"),
           "★ a Suspect (the local's skirt) is never on the dial");
        ok(has(j, "\"freqKhz\":69800,\"range\":\"oirt\"") && has(j, "\"rds\":false"), "★ OIRT 69.80 without RDS, ranged");
        ok(has(j, "\"block\":\"12C\"") && has(j, "\"ensemble\":\"Far Away\"") && !has(j, "Other 12B"),
           "★ DAB: the 12C catch is; another ensemble on the local 12B is not");
        ok(has(j, "OLD ES"), "a catch heard 2 days ago is on the dial");
        ok(!has(j, "\"class\":\"local\"") && !has(j, "Classic") && !has(j, "\"services\"") && !has(j, "openingList"),
           "compact: no locals, no services, no openings");
        ok(!has(log.listJson(q, old + 7 * 86400 + 1), "OLD ES") && has(log.listJson(q, old + 7 * 86400), "OLD ES"),
           "★ the WEEK: on the dial up to 7 days after it was last heard, gone after");
        Log boot(T0);
        boot.commitFm(98000, 99800, 98950, 100, { fm(98800, 0x5201, "RAI R1", 5, true) }, T0 + 10);
        ok(!has(boot.listJson(q, T0 + 20), "5201") && has(boot.listJson(Log::Query{}, T0 + 20), "5201"),
           "★ a Provisional (the first day's baseline) is in the log but never on the dial");
        Log big(T0);
        for (int64_t u = T0; u < T0 + 25 * 3600; u += 3600) big.commitFm(87500, 88000, 87750, 100, {}, u);
        for (int k = 0; k < 150; ++k)
            big.commitFm(88000, 108000, 98000, 100, { fm(88000 + k * 100, (uint16_t)(0x1000 + k), "ES", 3, true) }, T0 + 25 * 3600 + k);
        const std::string bj = big.listJson(q, T0 + 26 * 3600);
        size_t n = 0; for (size_t p = 0; (p = bj.find("\"id\":", p)) != std::string::npos; ++p) ++n;
        ok(n == 100 && bj.size() < 16000, "bounded: at most 100 on the dial (" + std::to_string(n) + ", " + std::to_string(bj.size()) + " bytes)");
    }

    std::printf("── 12-10 the TEF's weak-signal path: CLEARED catches are logged UNIDENTIFIED; an uncleared one never ──\n");
    {
        Log log(T0);
        const int64_t t = T0 + 30 * 3600;   // past the learning day
        log.setNoImages(t);
        FmHit heart = fm(96600, 0xC363, "HEART   ", 8, true, 62, 60, true);
        // 96.7 heard beside Heart, cleared by the hop (tef_weak.h decide): logged, the skirt rule does not re-judge it
        FmHit lab = fm(96700, 0, "", 0, false, 9, 9 - 0.5f, false); lab.cleared = true;
        // 96.5: a weak no-RDS reading beside Heart that nothing cleared — never filed
        FmHit skirt = fm(96500, 0, "", 0, false, 9, 9 - 0.5f, false);
        log.commitFm(95500, 97400, 96450, 100, { heart, lab, skirt }, t);
        const Entry* e = log.findKey(fmKey(0, 96700));
        ok(e != nullptr && e->unid && e->cls != Cls::Suspect, "★ a CLEARED catch beside Heart is logged, unidentified, not a Suspect");
        ok(log.findKey(fmKey(0, 96500)) == nullptr, "★★★ an uncleared weak reading beside Heart is NOT logged (fail closed)");
        const std::string j = e ? log.entryJson(*e, false) : "";
        ok(j.find("\"unid\":true") != std::string::npos && j.find("\"rds\":false") != std::string::npos, "the API says unid, rds false");
        ok(log.dialJson(t).find("\"unid\":true") != std::string::npos, "…and so does the dial's list (its DX-colour tick)");
        Log back(T0);
        ok(back.fromFileJson(log.toFileJson()) && back.findKey(fmKey(0, 96700)) && back.findKey(fmKey(0, 96700))->unid, "unid survives a save and load");
        // the next hop's markSpill leaves a cleared catch alone
        std::vector<FmHit> older{ lab }, newer{ heart };
        ok(log.markSpill(older, newer) == 0 && log.findKey(fmKey(0, 96700))->cls != Cls::Suspect, "markSpill leaves a cleared catch alone");
        // an RDS name later folds it into the named station
        log.commitFm(95500, 97400, 96450, 100, { heart, fm(96700, 0xC5AB, "RADIOLAB", 8, true, 12, 11, false) }, t + 3600);
        ok(log.findKey(fmKey(0, 96700)) == nullptr && log.findKey(fmKey(0xC5AB, 96700)) != nullptr, "RDS heard later: it becomes the named station, one row");
    }
    std::printf("── 12-11 a \"beside X\" Suspect the weak path has HEARD is promoted (Radio LaB 97.1 beside Smooth 97.2) ──\n");
    {
        Log log(T0);
        const int64_t t = T0 + 30 * 3600;
        log.setNoImages(t);
        FmHit smooth = fm(97200, 0xC7A2, "SMOOTH  ", 8, true, 28, 13, false);
        FmHit lab = fm(97100, 0, "", 0, false, 10, 10 - 15, false); lab.quiet = true;   // 12-08: the quiet path, no audio
        log.commitFm(95500, 97400, 96450, 100, { smooth, lab }, t);
        const Entry* e = log.findKey(fmKey(0, 97100));
        ok(e && e->cls == Cls::Suspect && e->suspectWhy.rfind("beside 97.2", 0) == 0, "first sighting (no audio): Suspect, beside 97.2");
        FmHit quiet2 = lab;
        log.commitFm(95500, 97400, 96450, 100, { smooth, quiet2 }, t + 1800);
        ok(log.findKey(fmKey(0, 97100))->cls == Cls::Suspect, "another sighting WITHOUT the audio check: still Suspect");
        FmHit heard = fm(97100, 0, "", 0, false, 7, 7 - 15, false); heard.cleared = true;   // the weak path heard programme…
        log.commitFm(95500, 97400, 96450, 100, { smooth, heard }, t + 2700);
        ok(log.findKey(fmKey(0, 97100))->cls == Cls::Suspect, "programme heard but the hop not sure (97.0 / 97.3-type): still Suspect");
        heard.ownProgramme = true;   // …and the hop: a different station from every RDS neighbour
        log.commitFm(95500, 97400, 96450, 100, { smooth, heard }, t + 3600);
        e = log.findKey(fmKey(0, 97100));
        ok(e && e->cls == Cls::Dx && e->suspectWhy.empty() && e->unid, "★★★ heard by the weak path: promoted to DX, unidentified");
        // a spill of the SAME PI is never lifted by a cleared reading of another hit
        Log l2(T0);
        l2.setNoImages(t);
        FmHit heart = fm(96600, 0xC363, "HEART   ", 8, true, 62, 60, true);
        FmHit spill = fm(96900, 0xC363, "HEART   ", 8, true, 24, 9, false);
        l2.commitFm(95500, 97400, 96450, 100, { heart, spill }, t);
        ok(l2.findKey(fmKey(0xC363, 96900)) && l2.findKey(fmKey(0xC363, 96900))->cls == Cls::Suspect, "a same-PI spill is Suspect");
        FmHit c = fm(96900, 0, "", 0, false, 9, -6, false); c.cleared = true; c.ownProgramme = true;
        l2.commitFm(95500, 97400, 96450, 100, { heart, c }, t + 3600);
        ok(l2.findKey(fmKey(0xC363, 96900))->cls == Cls::Suspect, "…and stays one (only the no-RDS skirt verdict is lifted)");
    }
    std::printf("── 103-2 a figure that is not a number never costs the log (the TEF's, Beast 12-07) ──\n");
    {
        Log log(T0);
        const int64_t t = T0 + 100;
        // a TEF hit whose level was not a number: its SNR (level − floor) is NaN too
        log.commitFm(87500, 89400, 88450, 100, { fm(88600, 0xC0DE, "NANTEST", 8, true, std::nan(""), std::nan(""), true),
                                                 fm(89100, 0xC1AB, "GOOD FM", 8, true, -40, 30, true) }, t);
        const std::string file = log.toFileJson();
        ok(file.find("nan") == std::string::npos && file.find("inf") == std::string::npos, "the file holds no nan / inf");
        Log back(T0);
        ok(back.fromFileJson(file), "★ and loads back");
        ok(back.findKey(fmKey(0xC1AB, 89100)) != nullptr, "…with its stations (GOOD FM)");
        // a file already written with them (b103's) is read, not refused whole
        std::string old = file;
        const size_t at = old.find("\"peakSnrDb\":");
        if (at != std::string::npos) { const size_t e = old.find_first_of(",}", at); old.replace(at, e - at, "\"peakSnrDb\":nan"); }
        ok(at != std::string::npos && Log(T0).fromFileJson(old), "★ a file holding `nan` is still read");
        std::string old2 = file;
        const size_t at2 = old2.find("\"presence\":");
        if (at2 != std::string::npos) { const size_t e = old2.find_first_of(",}", at2); old2.replace(at2, e - at2, "\"presence\":-inf"); }
        ok(at2 != std::string::npos && Log(T0).fromFileJson(old2), "…and one holding `-inf`");
        ok(!Log(T0).fromFileJson("{\"v\":1,\"entries\":[{\"ps\":\"\\uzzzz\"}]}"), "a bad \\u escape is refused, not thrown");
    }
    std::printf("── 103-2 A LOG OVER 64 KB LOADS (the root cause: the shared parser's request cap refused the TEF's 94 KB log) ──\n");
    {
        Log log(T0);
        int64_t t = T0;
        for (int sweep = 0; sweep < 6; ++sweep) {
            for (int lo = 87500; lo < 108000; lo += 2000) {
                std::vector<FmHit> hits;
                for (int k = lo; k < lo + 2000; k += 100) {
                    char ps[16]; std::snprintf(ps, sizeof ps, "ST%05d", k);
                    hits.push_back(fm(k, (uint16_t)(0xC000 + k / 100), ps, 8, true, -40, 30, true));
                }
                log.commitFm(lo, lo + 1900, lo + 950, 100, hits, t);
                t += 120;
            }
            t += 3600;
        }
        const std::string file = log.toFileJson();
        ok(file.size() > 65536, "the log is over 64 KB (" + std::to_string(file.size()) + " bytes, " + std::to_string(log.size()) + " stations)");
        Log back(T0);
        ok(back.fromFileJson(file) && back.size() == log.size(), "★★★ and loads back whole (" + std::to_string(back.size()) + " stations)");
    }

    std::printf("── 12-09 RDS coverage-area variants are ONE station (96.6 Heart C363 / C663, Classic C2A1 / C7A1) ──\n");
    {
        ok(piSameFamily(0xC363, 0xC663) && piSameFamily(0xC2A1, 0xC7A1) && piSameFamily(0xC2A1, 0xC9A1), "C363~C663, C2A1~C7A1, C2A1~C9A1");
        ok(!piSameFamily(0xC363, 0xC364) && !piSameFamily(0xC263, 0xC363) && !piSameFamily(0xC363, 0xC363) && !piSameFamily(0, 0xC663),
           "not: another programme (C364), two non-regional areas (C263/C363), itself, or no PI");
        Log log(T0);
        int64_t t = T0;
        for (int i = 0; i < 20; ++i, t += 600)
            log.commitFm(96000, 97800, 96950, 100, { fm(96600, i % 5 == 4 ? 0xC663 : 0xC363, "Heart", 8, true) }, t);
        const Entry* h = log.findKey(fmKey(0xC363, 96600));
        ok(h && !log.findKey(fmKey(0xC663, 96600)) && h->timesHeard == 20,
           "★★ 20 sweeps, 4 of them on the regional C663: ONE entry, heard 20 (" + std::to_string(h ? h->timesHeard : -1) + ")");
        log.noteListenerFm(96600, 0xC763, "Heart", t + 60);
        ok(!log.findKey(fmKey(0xC763, 96600)) && log.findKey(fmKey(0xC363, 96600))->timesHeard == 21, "★ a listener on C763: the same entry (+1)");
        log.commitFm(96000, 97800, 96950, 100, { fm(96600, 0xC364, "Other", 8, true) }, t + 700);
        ok(log.findKey(fmKey(0xC364, 96600)) != nullptr, "a different programme on the channel (C364) stays its own entry");
    }
    {
        // ★ the fold on load: a file with the twins filed apart (before this build) — made by moving one onto the other's channel
        Log a(T0);
        int64_t t = T0;
        for (int i = 0; i < 12; ++i, t += 600) {
            std::vector<FmHit> hs = { fm(96600, 0xC363, "Heart", 8, true) };
            if (i % 3 == 0) hs.push_back(fm(96700, 0xC663, "Heart", 8, true));
            a.commitFm(96000, 97800, 96950, 100, hs, t);
        }
        std::string f = a.toFileJson();
        auto swap = [&](const std::string& x, const std::string& y) { for (size_t q; (q = f.find(x)) != std::string::npos;) f.replace(q, x.size(), y); };
        swap("FM:C663:96700", "FM:C663:96600"); swap("\"khz\":96700", "\"khz\":96600");
        Log b(T0);
        ok(b.fromFileJson(f), "the file with twins loads");
        const Entry* m = b.findKey(fmKey(0xC363, 96600));
        ok(m && !b.findKey(fmKey(0xC663, 96600)) && m->timesHeard == 16,
           "★★ the twins FOLD on load: one entry, 12 + 4 = 16 (" + std::to_string(m ? m->timesHeard : -1) + ")");
        ok(b.dirty(), "…and the fold is written back at the next flush");
    }

    std::printf("── 12-09 the baseline re-judged: a learning-day DX that is there 3 scans in 4 is a Local in its first week ──\n");
    {
        Log log(T0);
        int64_t t = T0;
        int n = 0;
        for (; t < T0 + 25 * 3600; t += 600, ++n)   // the bootstrap: 99.7 heard 7 visits in 10 (70 %)
            log.commitFm(98800, 100600, 99700, 100, n % 10 < 7 ? std::vector<FmHit>{ fm(99700, 0xC201, "BBC R1", 8, true) } : std::vector<FmHit>{}, t);
        const Entry* e = log.findKey(fmKey(0xC201, 99700));
        ok(e && e->cls == Cls::Dx, "70 % on the learning day: DX at its end (" + std::to_string(e ? e->presence : -1.0f) + ")");
        for (int i = 0; i < 6 * 24 && log.findKey(fmKey(0xC201, 99700))->cls != Cls::Local; ++i, t += 600)
            log.commitFm(98800, 100600, 99700, 100, { fm(99700, 0xC201, "BBC R1", 8, true) }, t);
        e = log.findKey(fmKey(0xC201, 99700));
        ok(e && e->cls == Cls::Local && t - T0 < 3 * 86400,
           "★★ heard every scan after: LOCAL within " + std::to_string((t - T0) / 3600) + " h — not a week more");
        Log d(T0);
        int64_t u = T0;
        for (; u < T0 + 25 * 3600; u += 600) d.commitFm(98800, 100600, 99700, 100, {}, u);   // nothing there all day
        for (int i = 0; i < 12; ++i, u += 600) d.commitFm(98800, 100600, 99700, 100, { fm(99300, 0xF201, "DX", 8, true) }, u);
        const Entry* x = d.findKey(fmKey(0xF201, 99300));
        ok(x && x->cls == Cls::Dx, "a catch first heard AFTER the learning day stays DX (the week's rule decides it)");
    }

    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
