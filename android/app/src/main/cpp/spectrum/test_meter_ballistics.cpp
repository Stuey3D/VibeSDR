// test_meter_ballistics.cpp — replays scripts/test_meter_ballistics.ts's log through meter_ballistics.h: the LED strip's
// brightnesses and lit set, the needle / peak needle / lamp dim, the bar's fixed-zone gradient and the printed scales
// must equal the TS's (src/constants/meters.ts, sigBar.ts, LedVu / EdgeMeter's callbacks, Reanimated's spring) to 1e-9.
// Plus self-checks of what has no TS twin here (RN's breathing easing, the reading's 10 Hz throttle).
#include "meter_ballistics.h"
#include "meter_text.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sstream>
#include <fstream>

using namespace vibemeter;

static int bad = 0, checks = 0;
static bool near(double a, double b, double tol = 1e-9) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    return std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b));
}
static void expect(bool ok, const char* what, int line, double got = 0, double want = 0) {
    checks++;
    if (!ok) { if (bad < 12) std::printf("  line %d %s: C++ %.15g TS %.15g\n", line, what, got, want); bad++; }
}
static double num(const std::string& s) { return s == "nan" ? NAN : std::strtod(s.c_str(), nullptr); }

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_meter_ballistics <log>\n"); return 2; }
    std::ifstream in(argv[1]);
    if (!in) { std::printf("cannot open %s\n", argv[1]); return 2; }
    std::string ln; int lineNo = 0;
    VuModel vu; EdgeModel ed;
    int vuFrames = 0, edFrames = 0, stopsN = 0, posN = 0, springN = 0, textN = 0;
    while (std::getline(in, ln)) {
        lineNo++;
        std::istringstream ss(ln); std::string tag; ss >> tag;
        std::vector<std::string> a; for (std::string w; ss >> w;) a.push_back(w);
        if (tag == "VSTEADY") vu.setSteady(a[0] == "1");
        else if (tag == "VS") vu.take(num(a[1]), num(a[2]), num(a[3]), std::atoi(a[4].c_str()), num(a[0]));
        else if (tag == "VF") vu.frame(num(a[0]), num(a[1]));
        else if (tag == "VE") {
            vuFrames++;
            for (int i = 0; i < VU_SEGMENTS; i++) expect(near(vu.bright[i], num(a[i])), "led brightness", lineNo, vu.bright[i], num(a[i]));
            std::string lit; for (int i = 0; i < VU_SEGMENTS; i++) lit += char('0' + vu.lit[i]);
            expect(lit == a[10], "lit set", lineNo);
            expect(vu.lastRing == num(a[11]) || (std::isnan(vu.lastRing) && a[11] == "NaN"), "ring", lineNo, vu.lastRing, num(a[11]));
            expect((vu.muting ? 1 : 0) == std::atoi(a[12].c_str()), "muting", lineNo);
        } else if (tag == "VEND") vu.reset();
        else if (tag == "ES") ed.take(num(a[2]), num(a[3]), num(a[4]), std::atoi(a[5].c_str()), num(a[0]), num(a[1]), a[6] == "1");
        else if (tag == "EF") ed.frame(num(a[0]), num(a[1]));
        else if (tag == "EE") {
            edFrames++;
            expect(near(ed.needle.value, num(a[0])), "needle", lineNo, ed.needle.value, num(a[0]));
            expect(near(ed.peak.pos, num(a[1])), "peak needle", lineNo, ed.peak.pos, num(a[1]));
            expect(near(ed.dim.value, num(a[2])), "lamp dim", lineNo, ed.dim.value, num(a[2]));
        } else if (tag == "EEND") ed.reset();
        else if (tag == "B" || tag == "BO") {
            Rgba col[5];
            for (int i = 0; i < 5; i++) col[i] = { num(a[i * 3]), num(a[i * 3 + 1]), num(a[i * 3 + 2]), 1 };
            size_t k = 15;
            BarStops s;
            if (tag == "B") { const int map = std::atoi(a[k].c_str()); const double edge = num(a[k + 1]); k += 2; s = appBarStops(map, col, edge); }
            else s = sigBarAdcOvlStops(col);
            const int n = std::atoi(a[k++].c_str());
            stopsN++;
            expect(s.n == n, "stop count", lineNo, s.n, n);
            if (s.n != n) continue;
            for (int i = 0; i < n; i++) {
                expect(s.c[i].r == num(a[k + i * 3]) && s.c[i].g == num(a[k + i * 3 + 1]) && s.c[i].b == num(a[k + i * 3 + 2]), "stop colour", lineNo, i, 0);
                expect(near(s.p[i], num(a[k + n * 3 + i])), "stop position", lineNo, s.p[i], num(a[k + n * 3 + i]));
            }
        } else if (tag == "P") {
            posN++;
            const double got = meterPos(std::atoi(a[0].c_str()), num(a[1]));
            expect(near(got, num(a[2])), "meterPos", lineNo, got, num(a[2]));
        } else if (tag == "N") {
            springN++;
            const double s = needleSettleS(num(a[0]));
            const SpringParams p = needleSpring(false, s), q = needleSpring(true, s);
            expect(near(s, num(a[1])) && near(p.stiffness, num(a[2])) && near(p.damping, num(a[3]))
                   && near(q.stiffness, num(a[4])) && near(q.damping, num(a[5])), "needle spring", lineNo);
        } else if (tag == "TS" || tag == "TD") {
            textN++;
            std::string t = a[1] == "<>" ? "" : a[1]; for (char& ch : t) if (ch == '_') ch = ' ';
            const int unit = std::atoi(a[0].c_str());
            std::vector<std::string> want; { std::string cur; for (char ch : a[2]) { if (ch == '|') { want.push_back(cur); cur.clear(); } else cur += ch; } want.push_back(cur); }
            std::string got;
            if (tag == "TS") {
                const SegReading r = segReadingCells(t.c_str(), unit);
                for (int i = 0; i < SEG_READ_CELLS; i++) got += std::string(i ? "|" : "") + r.cells[i].s;
                const std::string fl = std::string(r.dB ? "1" : "0") + (r.F ? "1" : "0") + (r.S ? "1" : "0");
                expect(fl == a[3], "seg legends", lineNo);
            } else {
                const DotReading r = dotReadingCells(t.c_str(), unit);
                for (int i = 0; i < DOT_READ_CELLS; i++) got += std::string(i ? "|" : "") + (r.cells[i] ? std::string(1, r.cells[i]) : std::string());
            }
            if (got != a[2] && bad < 12) std::printf("  line %d cells for '%s': C++ %s TS %s\n", lineNo, t.c_str(), got.c_str(), a[2].c_str());
            expect(got == a[2], "reading cells", lineNo);
        } else if (tag == "G") {
            const SegGeom g = segReadingGeometry(num(a[0]));
            const double w[8] = { g.fs, g.cellsW, g.lh, g.dBx, g.dBw, g.Fx, g.Sx, g.width };
            for (int i = 0; i < 8; i++) expect(near(w[i], num(a[1 + i])), "seg geometry", lineNo, w[i], num(a[1 + i]));
        } else if (tag == "NRG") {
            std::string t = a[0] == "<>" ? "" : a[0];
            char o[6]; nrGlassTag(t.c_str(), o); std::string got = o; for (char& ch : got) if (ch == ' ') ch = '_';
            expect(got == a[1], "nr glass tag", lineNo);
            if (got != a[1] && bad < 12) std::printf("  nr '%s': C++ %s TS %s\n", t.c_str(), got.c_str(), a[1].c_str());
        }
    }
    // ── self-checks ──
    // RN's Easing.inOut(Easing.ease): symmetric, 0.5 at the middle; bezier(.42,0,1,1) at 0.5 ≈ 0.3153 (cubic-bezier.com).
    expect(near(rnEaseInOut(0.5), 0.5, 1e-6), "easeInOut(0.5)", 0, rnEaseInOut(0.5), 0.5);
    expect(near(cubicBezier(0.42, 0, 1, 1, 0.5), 0.3153, 2e-3), "ease(0.5)", 0, cubicBezier(0.42, 0, 1, 1, 0.5), 0.3153);
    expect(near(rnEaseInOut(0.2) + rnEaseInOut(0.8), 1, 1e-6), "easeInOut symmetric", 0);
    expect(near(breatheOpacity(0), 1) && near(breatheOpacity(650), 0.3) && near(breatheOpacity(1300), 1), "breathe 1→0.3→1", 0);
    // the reading's text: ≤ 10 a second, the latest one after the wait, nothing lost
    ReadingModel rm;
    expect(rm.offer("S7", 0), "first text at once", 0);
    expect(!rm.offer("S8", 40), "second within 100 ms waits", 0);
    expect(!rm.tick(90), "not before 100 ms", 0);
    rm.offer("S9", 95);
    expect(rm.tick(101) && std::strcmp(rm.shown, "S9") == 0, "the latest after the wait", 0);
    // a spring that reaches its target stops (Reanimated's energy rule) and a re-target keeps its velocity's direction
    ReSpring sp; sp.start(5, needleSpring(false, 0.3), 1000);
    double t = 1000; int fr = 0; while (sp.running && fr < 400) { t += 16.67; sp.frame(t); fr++; }
    expect(!sp.running && sp.value == 5 && fr > 10 && fr < 60, "needle lands in ~300 ms", 0, fr, 18);

    std::printf("meter ballistics: %d LED frames, %d needle frames, %d gradients, %d scale points, %d springs, %d reading texts — %d checks, %d differ from the TS — %s\n",
                vuFrames, edFrames, stopsN, posN, springN, textN, checks, bad, bad || vuFrames < 20000 || edFrames < 20000 ? "FAIL" : "PASS");
    return bad || vuFrames < 20000 || edFrames < 20000 ? 1 : 0;
}
