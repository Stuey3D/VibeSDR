// test-dab-cache-name.cpp — ★★ 12-16 the DAB carousel cache's file names (vibe_dab_cache_name.h). NNDAB (7D, E1:C1F6) names
// its logos "logos/c0a7_32x32.png"; the old rule refused the '/', so 21 of 21 files arrived and only "SI" was cached.
#include <cstdio>
#include <string>
#include "../android/app/src/main/cpp/vibe_dab_cache_name.h"
using namespace vibe::dabcache;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { c ? ++pass : ++fail; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
int main() {
    // what the multiplexes send — all kept
    for (const char* n : { "SI", "eE1CE15.EIB", "siC22100.png", "w20261213dC22Cc0.EHB", "logos/c0a7_32x32.png",
                           "logos/cf9f_320x240.png", "a/b/c-1_2.jpg" }) {
        const std::string s = n, d = diskName(s);
        ok(safeObjName(s) && d.find('/') == std::string::npos && objName(d) == s, n);
    }
    ok(diskName("logos/c0a7_32x32.png") == "logos~c0a7_32x32.png", "on disk: logos~c0a7_32x32.png (one flat folder)");
    // never outside the folder, never hidden, never odd
    for (const char* n : { "", "/etc/passwd", "../x.png", "logos/../../x", "logos/.hidden", ".SI", "logos//x.png", "logos/",
                           "a~b.png", "a b.png", "a\\b.png", "logos/x.png\n" }) {
        char what[96]; std::snprintf(what, sizeof what, "refused: \"%s\"", n);
        ok(!safeObjName(n), what);
    }
    ok(!safeObjName(std::string(121, 'a')) && safeObjName(std::string(120, 'a')), "120 characters at most");
    // a hostile file dropped in the folder: "..~..~x" reads back as "../../x" — refused
    ok(!safeObjName(objName("..~..~x")) && !safeObjName(objName("~etc~passwd")), "a planted ~ file cannot name a path out");
    std::printf("\ntest-dab-cache-name: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
