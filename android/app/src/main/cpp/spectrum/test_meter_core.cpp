// Host test: the NATIVE signal meter (meter_core.cpp) against the JS meter, frame for frame.
// scripts/parity_meter_dump.ts runs the REAL TS modules through SDRScreen's meter block and writes every input + output;
// this replays the inputs through MeterCore (with the same stand-in auto-squelch hook) and compares every field.
// Floats: the JS's doubles against ours — max |diff| reported, must be ≤ 1e-9 (exact in practice). Strings: exact.
// Run: node --no-warnings scripts/parity_meter_dump.ts out.ndjson && test_meter_core out.ndjson
#include "meter_core.h"
#if defined(__clang__)
#pragma clang fp contract(off)   // the stand-in hook rounds as the JS does (see meter_core.cpp)
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>
using namespace vibespec;

// ── a flat-object JSON reader (numbers, strings, booleans, null, arrays of numbers) ──
struct JV { int k = 0; double n = NAN; std::string s; std::vector<double> a; };   // k: 0 null, 1 num, 2 str, 3 bool, 4 arr
using Obj = std::map<std::string, JV>;
static void ws(const char*& p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; }
static std::string str(const char*& p) {
    std::string o; p++;
    while (*p && *p != '"') {
        if (*p == '\\') { p++; char c = *p; o += c == 'n' ? '\n' : c == 't' ? '\t' : c; p++; continue; }
        o += *p++;
    }
    if (*p == '"') p++;
    return o;
}
static Obj parse(const std::string& line) {
    Obj o; const char* p = line.c_str(); ws(p); if (*p != '{') return o; p++;
    for (;;) {
        ws(p); if (*p == '}' || !*p) break;
        std::string k = str(p); ws(p); p++; ws(p);
        JV v;
        if (*p == '"') { v.k = 2; v.s = str(p); }
        else if (*p == 'n') { v.k = 0; p += 4; }
        else if (*p == 't') { v.k = 3; v.n = 1; p += 4; }
        else if (*p == 'f') { v.k = 3; v.n = 0; p += 5; }
        else if (*p == '[') { v.k = 4; p++; for (;;) { ws(p); if (*p == ']') { p++; break; } char* e; v.a.push_back(std::strtod(p, &e)); p = e; ws(p); if (*p == ',') p++; } }
        else { char* e; v.k = 1; v.n = std::strtod(p, &e); p = e; }
        o[k] = std::move(v);
        ws(p); if (*p == ',') p++;
    }
    return o;
}
static double num(const Obj& o, const char* k) { auto it = o.find(k); return it == o.end() || it->second.k == 0 ? NAN : it->second.n; }
static bool bl(const Obj& o, const char* k) { auto it = o.find(k); return it != o.end() && it->second.n != 0 && it->second.k != 0; }
static std::string st(const Obj& o, const char* k) { auto it = o.find(k); return it == o.end() ? std::string() : it->second.s; }

// the stand-in auto-squelch tracker — the same EMA + margin scripts/parity_meter_dump.ts runs
struct StandIn : AutoSqlHook {
    double base = NAN, bBase = NAN, bShown = NAN;
    double stepA(const AutoSqlIn& in) override {
        base = std::isfinite(base) ? base + (in.chan - base) * 0.05 : in.chan;
        return base + in.margin;
    }
    void stepB(const AutoSqlIn& in) override {
        bBase = std::isfinite(bBase) ? bBase + (in.chan - bBase) * 0.05 : in.chan;
        bShown = bBase + in.margin;
    }
    double shownB() const override { return bShown; }
};

static MeterConfig cfgOf(const Obj& o) {
    MeterConfig c;
    c.isLocal = bl(o, "isLocal"); c.isKiwi = bl(o, "isKiwi"); c.isOwrx = bl(o, "isOwrx"); c.icom = bl(o, "icom");
    const std::string m = st(o, "signalMode");
    c.signalMode = m == "smeter" ? kModeSmeter : m == "dbfs" ? kModeDbfs : kModeSnr;
    c.visualGain = num(o, "visualGain"); c.hwSquelch = num(o, "hwSquelch"); c.kiwiSq = num(o, "kiwiSq");
    c.owrxSq = num(o, "owrxSq"); c.snrSq = num(o, "snrSq");
    c.sqlDragging = bl(o, "sqlDragging"); c.sqlAuto = bl(o, "sqlAuto"); c.sqlBAuto = bl(o, "sqlBAuto"); c.autoMargin = num(o, "autoMargin");
    c.abOn = bl(o, "abOn"); c.abActiveB = bl(o, "abActiveB"); c.squelchB = num(o, "squelchB"); c.abOtherValid = bl(o, "abOtherValid");
    c.abOther.frequency = num(o, "abOtherFreq"); c.abOther.lo = num(o, "abOtherLo"); c.abOther.hi = num(o, "abOtherHi");
    std::snprintf(c.abOther.mode, sizeof c.abOther.mode, "%s", st(o, "abOtherMode").c_str());
    c.appActive = bl(o, "appActive"); c.hwNrLevel = num(o, "hwNrLevel"); c.hwNrAuto = bl(o, "hwNrAuto");
    c.serverNrOn = bl(o, "serverNrOn"); c.hwClientNr = bl(o, "hwClientNr"); c.nrRouteClient = bl(o, "nrRouteClient");
    c.noBar = bl(o, "noBar");
    c.chan.frequency = num(o, "chanFreq"); c.chan.lo = num(o, "chanLo"); c.chan.hi = num(o, "chanHi");
    std::snprintf(c.chan.mode, sizeof c.chan.mode, "%s", st(o, "chanMode").c_str());
    c.sinkId = (int)num(o, "sinkId");
    return c;
}

struct Diff { double max = 0; long n = 0; long bad = 0; };
static std::map<std::string, Diff> diffs;
static long strBad = 0, strN = 0, fails = 0;
static void cmpD(const char* name, double js, double na, long frame) {
    Diff& d = diffs[name]; d.n++;
    const bool jn = !std::isfinite(js), nn = !std::isfinite(na);
    if (jn || nn) {
        if (jn != nn) { d.bad++; if (fails++ < 20) std::printf("FAIL frame %ld %s: js %.17g native %.17g\n", frame, name, js, na); }
        return;
    }
    const double e = std::fabs(js - na);
    if (e > d.max) d.max = e;
    if (e > 1e-9) { d.bad++; if (fails++ < 20) std::printf("FAIL frame %ld %s: js %.17g native %.17g\n", frame, name, js, na); }
}
static void cmpS(const char* name, const std::string& js, const std::string& na, long frame) {
    strN++;
    if (js != na) { strBad++; if (fails++ < 20) std::printf("FAIL frame %ld %s: js '%s' native '%s'\n", frame, name, js.c_str(), na.c_str()); }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_meter_core <dump.ndjson>\n"); return 2; }
    std::ifstream in(argv[1]);
    if (!in) { std::printf("cannot open %s\n", argv[1]); return 2; }
    MeterCore core; StandIn hook; core.setAutoSqlHook(&hook);
    std::string ln; long frames = 0, emitted = 0, scenarios = 0, sigs = 0, sigBad = 0;
    std::vector<float> bins;
    MeterOut o;
    while (std::getline(in, ln)) {
        const Obj j = parse(ln);
        const std::string t = st(j, "t");
        if (t == "scenario") {
            core = MeterCore(); hook = StandIn(); core.setAutoSqlHook(&hook); scenarios++;
            std::printf("  · %s\n", st(j, "name").c_str());
        } else if (t == "cfg") {
            core.setConfig(cfgOf(j));
        } else if (t == "sig") {
            const std::string txt = st(j, "text");
            SigMsg m; sigs++;
            if (parseSigJson(txt.data(), txt.size(), m)) core.onSig(m, num(j, "at")); else { sigBad++; std::printf("FAIL sig parse: %s\n", txt.c_str()); fails++; }
        } else if (t == "ext") {
            const std::string k = st(j, "kind"); const double a = num(j, "a"), b = num(j, "b"), at = num(j, "at");
            MeterFeeds& F = core.feeds;
            if (k == "uber") { F.hasAudioSnr = true; F.audioSnr = a; if (std::isfinite(b)) { F.hasAudioDbfs = true; F.audioDbfs = b; } }
            else if (k == "smeter") { F.hasSmeter = true; F.smeterDbm = a; }
            else if (k == "icom") { F.hasIcomDbm = std::isfinite(a); F.icomDbm = std::isfinite(a) ? a : 0; }
            else if (k == "meterDb") core.onMeterDb(a, at);
            else if (k == "vfoBLvl") F.vfoBWatchLvl = a;
            else if (k == "clientNr") { F.clientNrLive = a; if (std::isfinite(a)) F.clientNrAt = at; }
            else if (k == "busEmit") core.emitAgain(at);
        } else if (t == "frame") {
            MeterFrameIn f;
            auto it = j.find("bins");
            bins.clear();
            if (it != j.end() && it->second.k == 4) for (double v : it->second.a) bins.push_back((float)v);
            f.bins = bins.empty() ? nullptr : bins.data(); f.n = (int)bins.size();
            f.binCount = (int)num(j, "binCount"); f.centerHz = num(j, "centerHz"); f.bwHz = num(j, "bwHz");
            f.trueCenterHz = num(j, "trueCenterHz"); f.trueBwHz = num(j, "trueBwHz"); f.nowMs = num(j, "now");
            core.step(f, o);
            frames++;
        } else if (t == "dbg") {
            cmpD("snrDb", num(j, "snrDb"), o.snrDb, frames); cmpD("snrShowDb", num(j, "snrShowDb"), o.snrShowDb, frames);
            cmpD("norm", num(j, "norm"), o.norm, frames); cmpD("levelDbm", num(j, "levelDbm"), o.levelDbm, frames);
        } else if (t == "out") {
            const MeterOut& c = core.last();
            if (bl(j, "emitted") != c.emitted) { fails++; std::printf("FAIL frame %ld emitted js %d native %d\n", frames, bl(j, "emitted"), c.emitted); }
            if (bl(j, "emitted")) emitted++;
            if (bl(j, "ever")) {
                cmpD("level", num(j, "level"), c.level, frames); cmpD("peak", num(j, "peak"), c.peak, frames);
                cmpD("snr", num(j, "snr"), c.snr, frames); cmpD("dbfs", num(j, "dbfs"), c.dbfs, frames);
                cmpD("raw", num(j, "raw"), c.raw, frames); cmpD("active", bl(j, "active"), c.active, frames);
                cmpD("barMap", num(j, "barMap"), c.barMap, frames); cmpD("sql", num(j, "sql"), c.sql, frames);
                cmpD("sqlVal", num(j, "sqlVal"), c.sqlVal, frames); cmpD("gate", num(j, "gate"), c.gate, frames);
                cmpD("ovlEdge", num(j, "ovlEdge"), c.ovlEdge, frames); cmpD("adcOvl", bl(j, "adcOvl"), c.adcOvl, frames);
                cmpD("abOn", bl(j, "abOn"), c.abOn, frames);
                cmpD("sLevel", num(j, "sLevel"), c.sLevel, frames); cmpD("sRaw", num(j, "sRaw"), c.sRaw, frames);
                cmpD("sPeak", num(j, "sPeak"), c.sPeak, frames); cmpD("sSql", num(j, "sSql"), c.sSql, frames);
                cmpS("text", st(j, "text"), c.text, frames); cmpS("reading", st(j, "reading"), c.reading, frames);
                cmpD("readingOver", bl(j, "readingOver"), c.readingOver, frames); cmpD("readingSql", bl(j, "readingSql"), c.readingSql, frames);
            }
            if (bl(j, "everAb")) {
                cmpD("aLevel", num(j, "aLevel"), c.aLevel, frames); cmpD("aRaw", num(j, "aRaw"), c.aRaw, frames);
                cmpD("aSql", num(j, "aSql"), c.aSql, frames); cmpD("aGate", bl(j, "aGate"), c.aGate, frames);
                cmpD("bLevel", num(j, "bLevel"), c.bLevel, frames); cmpD("bRaw", num(j, "bRaw"), c.bRaw, frames);
                cmpD("bSql", num(j, "bSql"), c.bSql, frames); cmpD("bGate", bl(j, "bGate"), c.bGate, frames);
            }
            cmpS("nrBadge", st(j, "nrBadge"), c.nrBadge, frames);
            cmpD("nrLive", num(j, "nrLive"), c.nrLive, frames); cmpD("sqlAutoOk", bl(j, "sqlAutoOk"), c.sqlAutoOk, frames);
            cmpD("cal", num(j, "cal"), c.cal, frames); cmpD("floorEma", num(j, "floorEma"), c.floorEma, frames);
            cmpD("sqlN", num(j, "sqlN"), c.sqlN, frames);
        }
    }
    // the parser on its own: what the server sends, and what JSON.parse refuses
    {
        SigMsg m;
        const char* a = "{\"type\":\"sig\",\"chan\":-71.5,\"floor\":-101.0,\"chanB\":-90.0,\"cal\":2.5,\"ovlDbfs\":-20,\"adcOvl\":1,\"snr\":22.4,\"snrPk\":30.1,\"nrLive\":0.725}";
        if (!parseSigJson(a, std::strlen(a), m) || m.chan != -71.5 || m.floor != -101 || !m.chanBNum || m.chanB != -90 || !m.calNum
            || m.cal != 2.5 || m.ovlDbfs != -20 || !m.adcOvl || m.snr != 22.4 || m.snrPk != 30.1 || m.nrLive != 0.725) { fails++; std::printf("FAIL sig: full message\n"); }
        const char* b = "{\"type\":\"sig\",\"chan\":nan,\"floor\":-101.0}";
        if (parseSigJson(b, std::strlen(b), m)) { fails++; std::printf("FAIL sig: a %%f NaN must drop the message (JSON.parse throws)\n"); }
        const char* c = "{\"type\":\"sigtags\",\"v\":1,\"tags\":[]}";
        if (parseSigJson(c, std::strlen(c), m)) { fails++; std::printf("FAIL sig: sigtags is not sig\n"); }
        const char* d = "{\"type\":\"sig\",\"chan\":-80.0,\"floor\":-100.0}";
        if (!parseSigJson(d, std::strlen(d), m) || m.snrNum || m.calNum || m.adcOvl || m.chanBNum) { fails++; std::printf("FAIL sig: minimal\n"); }
    }
    // the hub end to end: settings, a `sig` text, a frame → the board the GPU reads
    {
        MeterHub& h = meterHub();
        MeterConfig k; k.isLocal = true; k.signalMode = kModeSmeter; k.sinkId = 7;
        h.setConfig(k);
        const double t0 = meterNowMs();
        const char* sg = "{\"type\":\"sig\",\"chan\":-63.0,\"floor\":-100.0,\"snr\":30.0,\"adcOvl\":1}";
        h.onSigText(7, sg, std::strlen(sg), t0);
        std::vector<float> fb(64, -110.f);
        MeterFrameIn f; f.bins = fb.data(); f.n = 64; f.binCount = 64; f.centerHz = 7e6; f.bwHz = 48000; f.nowMs = t0 + 10;
        h.stepFrame(3, f);   // another socket: ignored
        MeterState st;
        if (meterBoard().read(st) && st.on) { fails++; std::printf("FAIL hub: a frame from another sink stepped the meter\n"); }
        h.stepFrame(7, f);
        h.external("rate", 42.5, 19, t0 + 20);
        if (!meterBoard().read(st) || !st.on || std::strcmp(st.reading, "S9+10") != 0 || !st.adcOvl || st.kbps != 42.5f || st.fps != 19.f)
            { fails++; std::printf("FAIL hub: board on %d reading '%s' adcOvl %d kbps %g\n", st.on, st.reading, st.adcOvl, st.kbps); }
        else std::printf("  hub → board: reading %s, adcOvl, kbps %g fps %g, seq %u\n", st.reading, st.kbps, st.fps, st.seq);
    }
    std::printf("meter parity: %ld scenarios, %ld frames (%ld emitted), %ld sig messages (%ld unparsed)\n", scenarios, frames, emitted, sigs, sigBad);
    for (auto& [k, d] : diffs) std::printf("  %-12s %7ld compared  max|diff| %.3g%s\n", k.c_str(), d.n, d.max, d.bad ? "  ← MISMATCH" : "");
    std::printf("  strings      %7ld compared  %ld differ\n", strN, strBad);
    if (fails) { std::printf("test_meter_core: %ld FAILURES\n", fails); return 1; }
    std::printf("test_meter_core: OK — every field equal\n");
    return 0;
}
