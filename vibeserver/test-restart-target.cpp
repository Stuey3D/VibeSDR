// test-restart-target.cpp — WHICH PROCESS A SAVE RESTARTS (restart_target.h, b101, 2026-12-03). No radio, no sockets,
// nothing played. The request files are exercised against a FAKE radio process (a forked child that does what a radio's
// main loop does: looks for its request once a tick and "restarts" — exits 0 — when it finds one).
//
// ★ The case that started it: on the RX888 Docker box a sample-rate change saved through the front door restarted the
//   door alone (vsd-unit has no systemd PartOf), so the radio kept running on its old rate.

#include "restart_target.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utime.h>

static int failures = 0;
static void ok(bool cond, const std::string& what) {
    std::printf("   %s %s\n", cond ? "ok  " : "FAIL", what.c_str());
    if (!cond) ++failures;
}
static std::string list(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& w : v) s += (s.empty() ? "" : ",") + w;
    return "[" + s + "]";
}
static bool exists(const std::string& p) { struct stat st{}; return ::stat(p.c_str(), &st) == 0; }

int main() {
    vsconfig::ServerConfig base;
    base.configured = true; base.fullMode = true; base.name = "Stuart RX888"; base.locator = "IO83qm";
    base.dirList = true; base.mdnsAdvertise = true;
    vsconfig::RadioConfig r;
    r.serial = "0009070201012B2F"; r.driver = "rx888"; r.label = "RX888 MkII"; r.enabled = r.configured = true;
    r.rate = 64'800'000; r.antenna = "Mini-Whip"; r.users = 8;
    base.radios.push_back(r);
    vsconfig::RadioConfig r2 = r; r2.serial = "00000001"; r2.driver = "rtlsdr"; r2.label = "V4"; r2.rate = 2'400'000;
    base.radios.push_back(r2);
    const std::string RX = r.serial, V4 = r2.serial;

    std::printf("the plan: what a save must restart\n");
    ok(!vsrestart::plan(base, base).any(), "an identical save restarts nothing");
    {
        auto n = base; n.radios[0].antenna = "Wellbrook loop";
        ok(!vsrestart::plan(base, n).any(), "a live field (the antenna) restarts nothing");
    }
    {
        auto n = base; n.radios[0].rate = 129'600'000;
        const auto p = vsrestart::plan(base, n);
        ok(!p.whole && p.radios.size() == 1 && p.radios[0] == RX, "the RX888's rate restarts the RX888 only: " + list(p.radios));
    }
    {
        auto n = base; n.radios[0].rate = 129'600'000; n.radios[1].users = 3; n.radios[1].antenna = "dipole";
        const auto p = vsrestart::plan(base, n);
        ok(!p.whole && p.radios.size() == 2, "a restart field on each radio restarts both radios, not the door: " + list(p.radios));
    }
    {
        auto n = base; n.radios[1].maxFps = 25;
        const auto p = vsrestart::plan(base, n);
        ok(!p.whole && p.radios == std::vector<std::string>{V4}, "the V4's frame rate restarts the V4 only");
    }
    {
        auto n = base; n.port = 8080;
        ok(vsrestart::plan(base, n).whole, "the server's port restarts the whole server");
    }
    {
        auto n = base; n.name = "Somewhere else entirely";   // the .local name changes
        ok(vsrestart::plan(base, n).whole, "a rename that moves the .local name restarts the whole server");
    }
    {
        auto n = base; n.radios[1].enabled = false;
        ok(vsrestart::plan(base, n).whole, "a radio switched off restarts the whole server (the served set changes)");
    }
    {
        auto n = base; n.radios[1].configured = false;
        ok(vsrestart::plan(base, n).whole, "a radio un-configured restarts the whole server");
    }
    {
        auto n = base; n.radios.pop_back();
        ok(vsrestart::plan(base, n).whole, "a radio removed restarts the whole server");
    }
    {
        auto n = base; n.radios[0].rate = 129'600'000; n.port = 8080;
        const auto p = vsrestart::plan(base, n);
        ok(p.whole && p.radios.empty(), "a radio field AND a machine field = the whole server");
    }

    std::printf("the .restart-pending marker\n");
    {
        vsrestart::Plan p; p.radios = {RX};
        const std::string t = vsrestart::encodePending(p, {"rate (RX888 MkII)"});
        vsrestart::Plan q; std::vector<std::string> why;
        vsrestart::decodePending(t, q, why);
        ok(!q.whole && q.radios == std::vector<std::string>{RX} && why == std::vector<std::string>{"rate (RX888 MkII)"},
           "a one-radio owed restart round-trips: " + list(q.radios) + " " + list(why));
    }
    {
        vsrestart::Plan q; std::vector<std::string> why;
        vsrestart::decodePending("rate (RX888 MkII)\n", q, why);
        ok(q.whole && why.size() == 1, "a marker from the version before (no target line) is a WHOLE restart, as it was");
    }
    {
        vsrestart::Plan q; std::vector<std::string> why;
        vsrestart::decodePending("", q, why);
        ok(q.whole && why == std::vector<std::string>{"an earlier save"}, "an empty marker is still a restart owed");
    }
    {
        vsrestart::Plan a; a.radios = {RX}; vsrestart::Plan b; b.radios = {V4, RX};
        vsrestart::merge(a, b);
        ok(!a.whole && a.radios.size() == 2, "owed + new merge without duplicates");
        vsrestart::Plan w; w.whole = true; vsrestart::merge(a, w);
        ok(a.whole, "anything merged with a whole restart is a whole restart");
    }

    std::printf("the steps: who restarts, from which process\n");
    vsrestart::Plan one; one.radios = {RX};
    vsrestart::Plan whole; whole.whole = true;
    {
        const auto s = vsrestart::steps(one, /*door*/true, false, "");
        ok(!s.restartSelf && s.radiosOnly && s.askRadios == std::vector<std::string>{RX},
           "THE RX888 CASE: the door saves the RX888's rate → asks the RX888, the door stays up");
    }
    {
        const auto s = vsrestart::steps(whole, true, false, "");
        ok(s.restartSelf && !s.radiosOnly && s.askRadios.empty() && !s.askDoor, "the door saves a machine field → the door restarts");
    }
    {
        const auto s = vsrestart::steps(one, false, /*behind door*/true, RX);
        ok(s.restartSelf && s.radiosOnly && s.askRadios.empty() && !s.askDoor, "the RX888's own page saves its rate → it restarts itself only");
    }
    {
        vsrestart::Plan p; p.radios = {RX, V4};
        const auto s = vsrestart::steps(p, false, true, RX);
        ok(s.restartSelf && s.askRadios == std::vector<std::string>{V4}, "the RX888's page changes both radios → itself + asks the V4");
    }
    {
        vsrestart::Plan p; p.radios = {V4};
        const auto s = vsrestart::steps(p, false, true, RX);
        ok(!s.restartSelf && s.askRadios == std::vector<std::string>{V4}, "the RX888's page changes only the V4 → the RX888 stays up");
    }
    {
        const auto s = vsrestart::steps(whole, false, true, RX);
        ok(s.askDoor && !s.restartSelf, "a radio's page saves a machine field → asks the door (which takes every radio with it)");
    }
    {
        const auto s = vsrestart::steps(one, false, /*one process*/false, RX);
        ok(s.restartSelf && !s.radiosOnly && !s.askDoor, "a one-process (Simple) server restarts its one process");
    }
    ok(!vsrestart::steps(vsrestart::Plan{}, true, false, "").restartSelf, "nothing to restart = nothing done");

    std::printf("the environments: does the door's exit ask the radios too?\n");
    ok(!vsrestart::doorExitAsksRadios(vsrestart::Supervisor::Systemd), "systemd: no (PartOf carries the restart to every radio)");
    ok(vsrestart::doorExitAsksRadios(vsrestart::Supervisor::Container), "our container: yes (an older vsd-unit restarts the door alone)");
    ok(!vsrestart::doorExitAsksRadios(vsrestart::Supervisor::None), "no service manager: no (the door reaps and re-forks its radios)");

    std::printf("request files\n");
    char tmpl[] = "/tmp/vs-restart-XXXXXX";
    const char* d = ::mkdtemp(tmpl);
    ok(d != nullptr, "a scratch runtime directory");
    if (!d) return 1;
    const std::string dir = d;
    ok(vsrestart::requestPath(dir, "").find("/.door.") != std::string::npos, "the door's request is a dot-file no serial can name");
    ok(vsrestart::requestPath(dir, "../etc/passwd").empty() && vsrestart::requestPath(dir, ".door").empty()
       && vsrestart::requestPath(dir, "a/b").empty(), "a serial unfit for a file name makes no request");
    ok(vsrestart::requestPath("", RX).empty(), "no runtime directory = no request");
    {
        std::string why;
        ok(vsrestart::takeRequest(dir, RX, std::time(nullptr), why) == vsrestart::Take::None, "nothing asked = nothing taken");
        ok(vsrestart::writeRequest(dir, RX, {"rate (RX888 MkII)", "users (RX888 MkII)"}), "the door writes the RX888's request");
        ok(!exists(vsrestart::requestPath(dir, RX) + ".tmp"), "…in one piece (no .tmp left)");
        ok(vsrestart::takeRequest(dir, V4, std::time(nullptr) - 5, why) == vsrestart::Take::None, "the V4 does not take the RX888's");
        ok(vsrestart::takeRequest(dir, RX, std::time(nullptr) - 5, why) == vsrestart::Take::Restart && why == "rate (RX888 MkII), users (RX888 MkII)",
           "the RX888 takes it, with its reasons: " + why);
        ok(!exists(vsrestart::requestPath(dir, RX)), "…and it is gone (one restart per request)");
    }
    {
        std::string why;
        ok(vsrestart::writeRequest(dir, RX, {"rate"}), "a request…");
        const std::string p = vsrestart::requestPath(dir, RX);
        struct utimbuf old{}; old.actime = old.modtime = std::time(nullptr) - 60;
        ::utime(p.c_str(), &old);
        ok(vsrestart::takeRequest(dir, RX, std::time(nullptr) - 5, why) == vsrestart::Take::Stale,
           "…written before this process started is STALE (it read the saved config at start): removed, not honoured");
        ok(!exists(p), "…and removed");
    }

    std::printf("a fake radio process (forked) restarts when — and only when — it is asked\n");
    {
        // ★ The child is the radio's main loop in miniature: once per 20 ms tick, takeRequest; Restart → exit 0 (the
        //   restart path: systemd/vsd-unit restart it, or it execv()s itself); nothing for 3 s → exit 7.
        const std::time_t started = std::time(nullptr);
        auto fakeRadio = [&](const std::string& serial) -> pid_t {
            const pid_t pid = ::fork();
            if (pid == 0) {
                for (int i = 0; i < 150; i++) {
                    std::string why;
                    if (vsrestart::takeRequest(dir, serial, started, why) == vsrestart::Take::Restart) std::_Exit(0);
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                std::_Exit(7);
            }
            return pid;
        };
        const pid_t rx = fakeRadio(RX), v4 = fakeRadio(V4);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        // ★ The door's step for the RX888 case, carried out as main.cpp does.
        const auto s = vsrestart::steps(one, true, false, "");
        for (const auto& serial : s.askRadios) vsrestart::writeRequest(dir, serial, {"rate (RX888 MkII)"});
        int st = 0;
        ::waitpid(rx, &st, 0);
        ok(WIFEXITED(st) && WEXITSTATUS(st) == 0, "the RX888's process restarted (exit 0 for its supervisor)");
        ::waitpid(v4, &st, 0);
        ok(WIFEXITED(st) && WEXITSTATUS(st) == 7, "the V4's process was left alone (ran its full time, untouched)");
        ok(!exists(vsrestart::requestPath(dir, RX)) && !exists(vsrestart::requestPath(dir, V4)), "no request left behind");
    }
    {
        // ★ The door's watch takes ITS request the same way (a radio's page saved a machine field).
        std::string why;
        vsrestart::writeRequest(dir, "", {"port"});
        ok(vsrestart::takeRequest(dir, "", std::time(nullptr) - 5, why) == vsrestart::Take::Restart && why == "port",
           "the door takes a radio's request for a whole-server restart");
    }
    ::rmdir(dir.c_str());

    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
