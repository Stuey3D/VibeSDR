// Reads scenes (scripts/test-label-layout-native.mjs writes them) and prints label_layout.h's result for each — the script
// compares it with the JS labelLayout. Hex for every string, so any UTF-8 survives the round trip.
#include "label_layout.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
using namespace vibespec;
static std::string unhex(const std::string& h) {
    std::string o; if (h == "-") return o;
    for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)std::stoi(h.substr(i, 2), nullptr, 16);
    return o;
}
static std::string hex(const std::string& s) {
    if (s.empty()) return "-";
    static const char* d = "0123456789abcdef"; std::string o;
    for (unsigned char c : s) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}
int main() {
    std::string tag;
    while (std::cin >> tag) {
        if (tag != "SCENE") return 2;
        double lo, span, width, dial, gap, fs, px, k; int rows, max, nb, n; std::string ds;
        std::cin >> lo >> span >> width >> ds;
        dial = std::strtod(ds.c_str(), nullptr);
        std::cin >> rows >> gap >> max >> fs >> px >> k >> nb;
        std::vector<LabelBlocked> bl(nb);
        for (auto& b : bl) std::cin >> b.row >> b.x0 >> b.x1;
        std::cin >> n;
        std::vector<LabelSig> list(n);
        for (auto& s : list) {
            int ism, af, na; std::string lh;
            std::cin >> s.hz >> s.prio >> ism >> af >> na >> lh;
            s.ism = ism; s.altsField = af; s.label = unhex(lh);
            for (int i = 0; i < na; ++i) { std::string a; std::cin >> a; s.alts.push_back(unhex(a)); }
        }
        int ns; std::cin >> ns;
        std::vector<char> skip;
        if (ns) skip.assign(list.size(), 0);
        for (int i = 0; i < ns; ++i) { int j; std::cin >> j; skip[(size_t)j] = 1; }
        auto out = labelLayout(list, lo, span, width, LabelMeasure{fs, px, k}, dial, bl, rows, gap, max, skip);
        std::printf("%zu\n", out.size());
        for (auto& p : out) std::printf("%d %.17g %.17g %.17g %d %d %s\n", p.idx, p.x, p.lx, p.w, p.row, p.hasLines ? 1 : 0, p.hasLines ? hex(p.line).c_str() : "-");
    }
    return 0;
}
