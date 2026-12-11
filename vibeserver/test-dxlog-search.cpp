// test-dxlog-search.cpp — the DX Log's SEARCH (vibe_dxscan.h dxMatch, ?q=), Stuart 12-11: "need a way to search frequency".
// The SAME table as scripts/test_dxlog_search.ts (the clients' dxMatches) — keep the two in step.
#include "vibe_dxscan.h"
#include <cstdio>

using namespace vibe::dx;
static int fails = 0;

int main() {
    std::map<std::string, Entry> E;
    { Entry e; e.khz = 97100; e.unid = true; E["lab"] = e; }                                  // Radio LaB: no RDS, unidentified
    { Entry e; e.khz = 107100; e.pi = 0xC363; e.psLast = "Heart"; e.psVariants = { "Heart", "Gold" }; E["heart"] = e; }
    { Entry e; e.khz = 65810; E["oirt"] = e; }                                                // OIRT, no RDS
    { Entry e; e.dab = true; e.khz = 225648; e.blockName = "12B"; e.ensLabel = "BBC National DAB"; e.eid = 0xCE15;
      e.services = { { 0xC224u, "BBC Radio 4" } }; E["dab"] = e; }
    { Entry e; e.khz = 104200; e.pi = 0xC201; e.psLast = "BBC NHAM"; E["nb"] = e; }
    struct C { const char* e; const char* q; bool want; };
    const C cases[] = {
    { "lab", "97.1", true },
    { "lab", "97.10", true },
    { "lab", "97.100", true },
    { "lab", "971", true },
    { "lab", "97", true },
    { "lab", "9710", true },
    { "lab", "97100", true },
    { "lab", "97.15", false },
    { "lab", "97.2", false },
    { "lab", "971000", false },
    { "lab", "unident", true },
    { "lab", "Unidentified", true },
    { "lab", "no rds", false },
    { "lab", "97.1 MHz", true },
    { "lab", "  97.1  ", true },
    { "lab", "107.1", false },
    { "lab", "1071", false },
    { "lab", "", true },
    { "lab", ".", false },
    { "lab", "97.", true },
    { "heart", "107.1", true },
    { "heart", "1071", true },
    { "heart", "97.1", false },
    { "heart", "971", false },
    { "heart", "heart", true },
    { "heart", "HEA", true },
    { "heart", "c363", true },
    { "heart", "PI C363", true },
    { "heart", "10", true },
    { "heart", "gold", true },
    { "heart", "0000", false },
    { "oirt", "65.81", true },
    { "oirt", "65.8", true },
    { "oirt", "6581", true },
    { "oirt", "65.810", true },
    { "oirt", "65.82", false },
    { "oirt", "no rds", true },
    { "oirt", "unidentified", false },
    { "dab", "12b", true },
    { "dab", "bbc", true },
    { "dab", "radio 4", true },
    { "dab", "ce15", true },
    { "dab", "EId CE15", true },
    { "dab", "12", true },
    { "dab", "97.1", false },
    { "dab", "heart", false },
    { "nb", "104.2", true },
    { "nb", "1042", true },
    { "nb", "104.20", true },
    { "nb", "104.2000", true },
    { "nb", "104.21", false },
    { "nb", "104.201", false },
    };
    int n = 0;
    for (const C& c : cases) {
        ++n;
        const bool got = dxMatch(E[c.e], c.q);
        if (got != c.want) { ++fails; std::printf("  FAIL %s ~ \"%s\": got %d, want %d\n", c.e, c.q, got, c.want); }
    }
    // the list: a search returns every class, and says it searched
    Log log;
    std::vector<FmHit> hits;
    { FmHit h; h.khz = 97100; h.cleared = true; h.levelDb = 7; hits.push_back(h); }
    { FmHit h; h.khz = 97200; h.pi = 0xC7A2; h.groups = 9; h.ps = "Smooth  "; h.psComplete = true; h.levelDb = 27; hits.push_back(h); }
    log.commitFm(96500, 97400, 96950, 100, hits, 1800000000);
    Log::Query q; q.q = "97.1"; q.showSuspect = false;
    const std::string j = log.listJson(q, 1800000000);
    const bool one = j.find("\"total\":1,") != std::string::npos && j.find("\"freqKhz\":97100") != std::string::npos && j.find("\"q\":\"97.1\"") != std::string::npos;
    if (!one) { ++fails; std::printf("  FAIL list ?q=97.1: %s\n", j.substr(0, 300).c_str()); }
    Log::Query all; all.q = "smooth";
    if (log.listJson(all, 1800000000).find("\"total\":1,") == std::string::npos) { ++fails; std::printf("  FAIL list ?q=smooth\n"); }
    std::printf("%d cases + 2 list checks: %s\n", n, fails ? "FAILED" : "ALL PASS");
    return fails ? 1 : 0;
}
