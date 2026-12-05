// ★★ b101 ON TOUR (Stuart 12-02) — the setup page's HOME location and "List it as On tour" switch round-trip through the
// config, and a server that never had them (every config.json written before b101) is at home with no home of its own.
// Checks: defaults (no home, switch off) and that they are written; an older file loads without them; the page's POST
// shape sets both and they survive save + load; a patch that does not mention them (a gain nudge, an older page) leaves
// them alone. (What the server SENDS — vibedir::tourJson — is checked end to end by scripts/test-dir-on-tour.mjs.)

#include "vibeserver_config.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

static int failures = 0, passes = 0;
static void ok(bool cond, const char* what) {
    std::printf("  %s %s\n", cond ? "\033[32mok\033[0m  " : "\033[31mFAIL\033[0m", what);
    if (cond) passes++; else failures++;
}

int main() {
    std::printf("config — homeLocator + onTour (On tour)\n");
    std::string err;

    vsconfig::ServerConfig d;
    ok(d.homeLocator.empty() && !d.onTour, "default: no home of its own, switch off");
    const std::string j = vsconfig::toJson(d);
    ok(j.find("\"homeLocator\": \"\"") != std::string::npos && j.find("\"onTour\": false") != std::string::npos, "and both are written");

    // ★ An older config.json, listed, with a locator and nothing about home.
    const std::string old = R"({"configured": true, "name": "Loft", "dirList": true, "locator": "IO92nh",
        "radios": [{"serial":"00000001","driver":"rtlsdr","configured":true}]})";
    vsconfig::ServerConfig o;
    ok(vsconfig::fromJson(old, o, err), "an older file loads");
    ok(o.homeLocator.empty() && !o.onTour && o.locator == "IO92nh", "★ without the keys: no home, not on tour, the locator as written");

    // ★ The page's POST: a home and the switch on — survives save + load.
    ok(vsconfig::fromJson(R"({"homeLocator": "IO92pj", "onTour": true})", o, err) && o.homeLocator == "IO92pj" && o.onTour,
       "a post with homeLocator + onTour sets both");
    char tmpl[] = "/tmp/vs-cfgtour-XXXXXX";
    const std::string dir = mkdtemp(tmpl);
    const std::string path = dir + "/config.json";
    ok(vsconfig::saveServer(path, o, err), "saved");
    vsconfig::ServerConfig back;
    ok(vsconfig::loadServer(path, back, err), "loaded");
    ok(back.homeLocator == "IO92pj" && back.onTour && back.locator == "IO92nh" && back.dirList, "★ home, switch, place and listing all as saved");
    { bool kept = false; for (const auto& kv : back.unknownKeys) kept = kept || kv.first == "homeLocator" || kv.first == "onTour";
      ok(!kept, "both are this version's own keys, not kept unknowns"); }

    // ★ A patch that says nothing about them must not have an opinion about them.
    ok(vsconfig::fromJson(R"({"name": "Attic"})", back, err) && back.homeLocator == "IO92pj" && back.onTour, "a patch without the keys keeps them");
    ok(vsconfig::fromJson(R"({"onTour": false, "homeLocator": ""})", back, err) && !back.onTour && back.homeLocator.empty(),
       "and a post can clear both (blank home = the location above is home)");

    unlink(path.c_str()); unlink((path + ".bak").c_str()); rmdir(dir.c_str());
    std::printf(failures ? "\n%d FAILED, %d passed\n" : "\nall %d passed\n", failures ? failures : passes, passes);
    return failures ? 1 : 0;
}
