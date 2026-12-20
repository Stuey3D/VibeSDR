#include "directory.h"
#include "solar.h"   // ★ gridToLatLon — the locator is validated HERE, see worker()
#include "vibe_hwinfo.h"   // ★ the machine, for the listing
#include "vibe_other_servers.h"    // ★★★ "Other servers I host" (the rule)
#include "tunnel_url.h"    // ★ which cloudflared line is the address (never its error lines)

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iterator>   // ★ istreambuf_iterator — saveState compares before it writes
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#if !defined(_WIN32)
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <pthread/qos.h>
#include <pthread/spawn.h>   // ★ posix_spawnattr_set_qos_class_np
#include <TargetConditionals.h>
extern char** environ;
#endif
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#include "local_sdr_shim.h"

namespace vibedir {
namespace {

const char* kBase = "https://vibeserver.vibesdr.net";
/** ★ The directory to talk to. VIBESERVER_DIRECTORY_URL redirects it for scripts/test-tunnel-selfcheck.mjs ONLY, and
 *  only to a loopback address — so a stray environment variable can never send a listing (and its key) elsewhere. */
std::string dirBase() {
    static const std::string v = [] {
        const char* e = std::getenv("VIBESERVER_DIRECTORY_URL");
        const std::string u = e ? e : "";
        return u.rfind("http://127.0.0.1:", 0) == 0 ? u : std::string(kBase);
    }();
    return v;
}
/** ★ The self-check interval (120 s); VIBESERVER_PROBE_SEC shortens it for the same test only. Read once. */
long long probeSecSetting() {
    static const long long v = [] { const char* e = std::getenv("VIBESERVER_PROBE_SEC"); const long long d = e ? std::atoll(e) : 0;
                                    return d > 0 && d < 3600 ? d : 120LL; }();
    return v;
}

/** ★ b101 how long a NEW tunnel may take to answer before an existing listing is told its address anyway (90 s — a new
 *  quick tunnel is commonly reachable in 10–30 s); VIBESERVER_TUNNEL_HOLD_SEC sets it for the tests only. Read once. */
long long tunnelHoldSecSetting() {
    static const long long v = [] { const char* e = std::getenv("VIBESERVER_TUNNEL_HOLD_SEC"); const long long d = e ? std::atoll(e) : 0;
                                    return d > 0 && d < 600 ? d : 90LL; }();
    return v;
}

std::mutex          g_mtx;
std::string         g_stateDir = "/var/lib/vibeserver";
Settings            g_want;
std::atomic<bool>   g_running{false};
std::atomic<bool>   g_thread{false};
std::string         g_address, g_error, g_tunnelUrl;
bool                g_listed = false;
long long           g_pingSec = 900;
/** ★★ b101 ON TOUR as the directory last answered: -1 not said (an older directory), 0 at home, 1 on tour. */
int                 g_onTour = -1;
/** ★★ b101 a setting the listing shows changed (On tour, home, name, place): publish now rather than at the next ping. */
std::atomic<bool>   g_kick{false};

/** ★★★ IS THE TUNNEL STILL THERE? A HOSTNAME IS NOT AN ANSWER TO THAT.
 *
 *  `g_tunnelUrl` was the only thing the worker consulted, and a std::string does not stop being
 *  non-empty when the process behind it exits. After Stuart's internet dropped (2026-08-25) the
 *  Pi kept re-publishing a *.trycloudflare.com name with nothing behind it — worse than being
 *  absent, because the directory went on advertising it as reachable.
 *
 *  ★★ `g_tunnelAlive` is owned by the drain thread and is the honest answer. The generation
 *     counter lets a stale drain thread know it has been superseded, so a tunnel replaced while
 *     its predecessor is still winding down cannot have its liveness cleared by the old one.
 */
std::atomic<bool>     g_tunnelAlive{false};
std::atomic<unsigned> g_tunnelGen{0};
/** ★★ The port is remembered ONLY so the kill can name it. `pkill -f` on the bare
 *     `--url http://127.0.0.1` pattern matched EVERY quick tunnel on the machine, so one radio
 *     process shutting its tunnel down would have taken every other radio's tunnel with it. */
std::atomic<int>      g_tunnelPort{0};
/** ★★★ b101 RE-PUBLISH NOW. apply() on a running worker only swapped g_want, which the worker read at its NEXT lap — up
 *  to a ping interval (15 min) later. A live save (a new antenna, a new listing name) must reach the directory at once,
 *  on the address it already has: this ends the worker's wait, and the next lap publishes with the same tunnel. */
std::atomic<bool>     g_wakeNow{false};
/** ★ See setInternet() in directory.h. True everywhere but a pocket box without an upstream. */
std::atomic<bool>     g_netUp{true};

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0; while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) { if (c == '\'') out += "'\\''"; else out += c; }
    return out + "'";
}

std::string run(const std::string& cmd) {
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return {};
    std::string out; char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    pclose(p);
    return out;
}

/** ★ curl, for the same reason eibi.cpp and geoip.cpp use it: the daemon has no TLS stack of its
 *  own, and the one certainty on both a Pi and a Mac is that curl is there. */
/** ★★★ THE STATUS MATTERS, NOT JUST THE BODY — AND CONFLATING THE TWO COST US THE LISTING.
 *
 *  This ran `curl -f` and returned stdout alone, so "the network is down" and "your row is gone"
 *  were the SAME empty string. publishOnce read that empty string as a dead row, called
 *  clearState() — and the key is sent exactly ONCE and cannot be recovered — then registered
 *  afresh and was refused by the server's own ghost entry: "that address is taken". A thirty
 *  second blip on a 5G or Starlink link therefore destroyed the friendly name permanently.
 *
 *  ★★ So `-f` is gone (an error BODY names its reason, and we want it) and curl appends the status
 *     for us. **0 means we never reached the directory at all** — the one case that must change
 *     nothing, because on a flaky link it is a weather report rather than a verdict.
 */
/** ★★★ THE BODY NEVER GOES ON curl'S COMMAND LINE (2026-10-03 security pass). It carries the
 *  directory KEY — the one secret that proves this listing is ours and that is sent exactly once —
 *  and a command line is readable by every local user in /proc/<pid>/cmdline and `ps aux` for as
 *  long as curl runs (up to twenty seconds on a bad link). It goes in a 0600 temp file instead,
 *  created by mkstemp (O_EXCL, owner-only) in our own state directory, handed over as
 *  `--data-binary @file` (exact bytes; `-d @` would strip newlines), and unlinked straight after.
 *  ★ Only the temp file's PATH is on the command line, and it is still shellQuote()d. */

/** The offset of `key` (e.g. "\"modes\":") at the TOP level of the JSON object `j` — depth 1, outside strings — or
 *  npos. A plain find() matches the same key inside a nested object or array first. */
static size_t topLevelKey(const std::string& j, const std::string& key) {
    int depth = 0; bool str = false, esc = false;
    for (size_t i = 0; i < j.size(); ++i) {
        const char c = j[i];
        if (str) { if (esc) esc = false; else if (c == '\\') esc = true; else if (c == '"') str = false; continue; }
        if (c == '"') { if (depth == 1 && j.compare(i, key.size(), key) == 0) return i; str = true; continue; }
        if (c == '{' || c == '[') ++depth; else if (c == '}' || c == ']') --depth;
    }
    return std::string::npos;
}

static std::string writeBodyFile(const std::string& json) {
    // ★ In RAM where there is one: /run/vibeserver (tmpfs, the service's own RuntimeDirectory) — a POST
    //   body that lives for one curl call has no business on an SD card (2026-10-10 write audit).
    std::string tmpl = (::access("/run/vibeserver", W_OK) == 0 ? std::string("/run/vibeserver")
                                                               : g_stateDir) + "/.dirpost.XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end()); buf.push_back('\0');
    int fd = ::mkstemp(buf.data());
    if (fd < 0) {
        // ★ The state directory should always be writable; if it is not, a private temp dir is the
        //   next best place (PrivateTmp=yes under systemd, per-user on macOS) — never the argv.
        const char* t = getenv("TMPDIR");
        tmpl = std::string(t && *t ? t : "/tmp") + "/vibeserver-dirpost.XXXXXX";
        buf.assign(tmpl.begin(), tmpl.end()); buf.push_back('\0');
        fd = ::mkstemp(buf.data());
        if (fd < 0) return {};
    }
    ::fchmod(fd, 0600);                     // mkstemp already does; said explicitly for the reader
    size_t off = 0;
    while (off < json.size()) {
        const ssize_t w = ::write(fd, json.data() + off, json.size() - off);
        if (w <= 0) { ::close(fd); ::unlink(buf.data()); return {}; }
        off += (size_t)w;
    }
    ::close(fd);
    return std::string(buf.data());
}

std::string httpPost(const std::string& path, const std::string& json, int* outStatus = nullptr) {
    if (outStatus) *outStatus = 0;
    const std::string bodyFile = writeBodyFile(json);
    if (bodyFile.empty()) return {};      // ★ a transport failure: status stays 0, nothing changes
    const std::string cmd =
        "curl -sS --max-time 20 -X POST -H 'Content-Type: application/json' --data-binary "
        + shellQuote("@" + bodyFile) + " -w '\\n%{http_code}' "
        + shellQuote(dirBase() + path) + " 2>/dev/null";
    const std::string out = run(cmd);
    ::unlink(bodyFile.c_str());
    // ★ curl writes the -w line even when the transfer failed (as 000), so a missing one means
    //   curl itself never ran. Both are a transport failure; both leave the status at 0.
    const size_t nl = out.find_last_of('\n');
    if (nl == std::string::npos) return {};
    const std::string code = trim(out.substr(nl + 1));
    if (code.size() != 3) return {};
    if (outStatus) *outStatus = atoi(code.c_str());
    return out.substr(0, nl);
}

std::string httpGetLocal(int port, const std::string& path) {
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s", port, path.c_str());
    // ★★ NAME OURSELVES. /vibeserver/radios counts a landing-page visitor, so an unlabelled poll
    //    would show up on the owner's own admin screen as somebody choosing a radio.
    return run("curl -fsS --max-time 10 -A 'VibeServer-directory' " + shellQuote(url)
               + " 2>/dev/null");
}

/** ★★★ OUR OWN PUBLIC ADDRESS, USED THE WAY A VISITOR USES IT — see the self-check in worker(). Returns the
 *  HTTP status, 0 for no answer at all (no such host, refused, timed out). The Sony (2026-10-09) sat for 19 h on a
 *  quick-tunnel hostname that was NXDOMAIN while its cloudflared lived and the directory, which re-proves an address
 *  only when it CHANGES, kept calling it verified. Same rule as VibeTunnel.kt probeOwnAddress (one rule, two readers). */
int httpStatusPublic(const std::string& url) {
    const std::string code = trim(run("curl -sS -o /dev/null --max-time 10 -A 'VibeServer-selfcheck' -w '%{http_code}' "
                                      + shellQuote(url) + " 2>/dev/null"));
    return atoi(code.c_str());
}
/** Cloudflare's answers for a tunnel with nothing behind it (502/504, 52x incl. 530 / error 1033), or no answer. */
bool tunnelAnswerIsDead(int status) {
    return status == 0 || status == 502 || status == 504 || (status >= 520 && status <= 530);
}

// ── the smallest JSON reading that will do ───────────────────────────────────────────────────
// ★ Deliberately not a parser. We read a handful of scalars out of answers WE generate, and the
//   one field that must not be got wrong — the key — is copied whole and never interpreted.
/** A string field's JSON literal EXACTLY as written — escapes intact — for passing a free-text field
 *  (the owner's landing message) from vibeserver.json into the directory payload. jsonStr() below
 *  unescapes naively ("\\n" -> "n"), which is fine for versions and names, not for prose.
 *  Returns "" when absent; the result is safe to embed between quotes because it came from valid JSON. */
static std::string jsonRawStr(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\":\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return {};
    p += k.size();
    for (size_t i = p; i < j.size(); i++) {
        if (j[i] == '\\') { i++; continue; }
        if (j[i] == '"') return j.substr(p, i - p);
    }
    return {};
}

std::string jsonStr(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\":\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return {};
    p += k.size();
    std::string out;
    for (size_t i = p; i < j.size(); i++) {
        if (j[i] == '\\' && i + 1 < j.size()) { out += j[i + 1]; i++; continue; }
        if (j[i] == '"') break;
        out += j[i];
    }
    return out;
}

long long jsonNum(const std::string& j, const std::string& key, long long dflt = 0) {
    const std::string k = "\"" + key + "\":";
    size_t p = j.find(k);
    if (p == std::string::npos) return dflt;
    return atoll(j.c_str() + p + k.size());
}

bool jsonBool(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\":";
    size_t p = j.find(k);
    return p != std::string::npos && j.compare(p + k.size(), 4, "true") == 0;
}

std::string statePath() { return g_stateDir + "/directory.json"; }

/** ★★★ 0600, FROM THE FIRST BYTE (2026-10-03 security pass). This file holds the directory KEY,
 *  and std::ofstream created it 0644 — readable by every local account. Now: written to a temp
 *  file created O_EXCL|O_NOFOLLOW with mode 0600 (fchmod'd too, in case an odd umask widened
 *  nothing but narrowed the create), then renamed over the old one, which also corrects the mode
 *  of a directory.json an earlier build left world-readable. Rename is atomic, so a crash
 *  mid-write can no longer leave a truncated key — the key is unrecoverable if lost. */
void saveState(const std::string& id, const std::string& key, const std::string& slug,
               long long until) {
    const std::string path = statePath();
    const std::string tmp  = path + ".tmp";
    const std::string body = "{\"id\":\"" + id + "\",\"key\":\"" + key + "\",\"slug\":\"" + slug
                           + "\",\"until\":" + std::to_string(until) + "}\n";
    /* ★★ ONLY ON A REAL CHANGE (2026-10-10, the pocket box's write audit). Every successful ping
     *  rewrote this file with the same bytes — a card write every quarter of an hour for nothing. The
     *  identity (id, key, slug) changes on registration and delist; `until` only on a share change. */
    {
        std::ifstream cur(path, std::ios::binary);
        if (cur) {
            std::string old((std::istreambuf_iterator<char>(cur)), std::istreambuf_iterator<char>());
            if (old == body) return;
        }
    }
    ::unlink(tmp.c_str());
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    ::fchmod(fd, 0600);
    size_t off = 0;
    bool ok = true;
    while (off < body.size()) {
        const ssize_t w = ::write(fd, body.data() + off, body.size() - off);
        if (w <= 0) { ok = false; break; }
        off += (size_t)w;
    }
    // ★★★ DURABLE, NOT JUST ATOMIC: "the key is unrecoverable if lost", so the bytes are synced before
    //     the rename and the directory after it — a power cut leaves the old key or the new one.
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return; }
    const int dfd = ::open(g_stateDir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
}

std::string loadState() {
    std::ifstream f(statePath());
    if (!f) return {};
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

void clearState() { ::remove(statePath().c_str()); }

}  // namespace

// ── what this machine is ─────────────────────────────────────────────────────────────────────

/**
 * ★★★ NEVER INVENTED. Stuart's rule, and it is in AGENTS.md: if the machine cannot tell us, show
 *     nothing. A wrong "Debian 12" on a listing is worse than a blank, because somebody will
 *     believe it.
 */
std::string platformName() {
#if defined(__APPLE__)
    const std::string v = trim(run("sw_vers -productVersion 2>/dev/null"));
    return v.empty() ? "macOS" : "macOS " + v;
#else
    std::ifstream f("/etc/os-release");
    std::string line, name, version, pretty;
    while (std::getline(f, line)) {
        auto val = [&](const char* k) -> std::string {
            const size_t n = strlen(k);
            if (line.compare(0, n, k) != 0) return {};
            std::string v = line.substr(n);
            if (!v.empty() && v.front() == '"') v = v.substr(1, v.find_last_of('"') - 1);
            return v;
        };
        if (auto v = val("PRETTY_NAME=");  !v.empty()) pretty  = v;
        if (auto v = val("NAME=");         !v.empty()) name    = v;
        if (auto v = val("VERSION_ID=");   !v.empty()) version = v;
    }
    // ★ NAME + VERSION_ID ("Debian GNU/Linux" + "13") beats PRETTY_NAME, which carries a codename
    //   nobody outside the distribution recognises — "Debian GNU/Linux 13 (trixie)".
    if (!name.empty() && !version.empty()) {
        std::string n = name;
        const size_t sp = n.find(" GNU/Linux");
        if (sp != std::string::npos) n = n.substr(0, sp);
        return n + " " + version;
    }
    if (!pretty.empty()) return pretty;
    return {};
#endif
}

std::string hostModel() {
#if defined(__APPLE__)
    return trim(run("sysctl -n hw.model 2>/dev/null"));
#else
    // ★ A Pi states its own model here, which is far better than anything we could infer from the
    //   CPU: "Raspberry Pi 500 Rev 1.0".
    std::ifstream f("/proc/device-tree/model", std::ios::binary);
    if (f) {
        std::stringstream ss; ss << f.rdbuf();
        std::string m = ss.str();
        while (!m.empty() && (m.back() == '\0' || m.back() == '\n')) m.pop_back();
        if (!m.empty()) return m;
    }
    /* ★★★ A PC'S product_name IS OFTEN A FACTORY CODE, NOT A NAME. The Lenovo in this house
     *     reports "82K1", which tells a listener in the directory precisely nothing — Stuart,
     *     2026-09-11: "it just shows a model name like 82k something". Its product_version says
     *     "IdeaPad Gaming 3 15IHU6", which is the name a human would use, so prefer that whenever
     *     product_name looks like a bare code (short, and no lower-case letters in it).
     * ★★ AND NAME THE PROCESSOR, which is what actually tells somebody what the receiver can do.
     *    A Pi states its board and that is enough; an x86 box is defined by its CPU, and "82K1"
     *    hides an i5-11300H. Result: "IdeaPad Gaming 3 15IHU6 · Intel Core i5-11300H".
     * ★ Either half may be missing, and the other still stands on its own. */
    std::string dmi  = trim(run("cat /sys/devices/virtual/dmi/id/product_name 2>/dev/null"));
    const bool codeLike = dmi.size() <= 8 &&
        dmi.find_first_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos;
    if (codeLike) {
        std::string alt = trim(run("cat /sys/devices/virtual/dmi/id/product_version 2>/dev/null"));
        if (alt.empty()) alt = trim(run("cat /sys/devices/virtual/dmi/id/product_family 2>/dev/null"));
        /* ★ Only if it is a real name: these fields are frequently "To Be Filled By O.E.M.",
         *   "Default string" or "System Version", which are worse than the code they replace. */
        const std::string lower = [&]{ std::string t = alt; for (char& c : t) c = char(::tolower((unsigned char)c)); return t; }();
        if (!alt.empty() && lower.find("be filled") == std::string::npos
            && lower.find("default string") == std::string::npos
            && lower.find("system version") == std::string::npos
            && lower.find("not specified") == std::string::npos
            && lower.find("none") != 0)
            dmi = alt;
    }
    /* ★ The CPU, tidied: "11th Gen Intel(R) Core(TM) i5-11300H @ 3.10GHz" is mostly punctuation.
     *  Drop the registered marks, the clock (it is boost-dependent and reads as precision we do
     *  not have) and the "CPU" filler, and keep the part that identifies the chip. */
    std::string cpu = trim(run("sed -n 's/^model name[ \t]*: //p' /proc/cpuinfo 2>/dev/null | head -1"));
    for (const char* junk : { "(R)", "(TM)", "(r)", "(tm)" }) {
        for (size_t i; (i = cpu.find(junk)) != std::string::npos; ) cpu.erase(i, std::strlen(junk));
    }
    if (const size_t at = cpu.find(" @ "); at != std::string::npos) cpu.erase(at);
    if (const size_t c = cpu.find(" CPU"); c != std::string::npos) cpu.erase(c, 4);
    cpu = trim(cpu);
    { std::string sq; bool sp = false;              // ★ collapse the gaps the deletions leave
      for (char c : cpu) { if (c == ' ') { if (!sp) sq += c; sp = true; } else { sq += c; sp = false; } }
      cpu = trim(sq); }

    if (!dmi.empty() && !cpu.empty()) return dmi + " \xc2\xb7 " + cpu;
    if (!dmi.empty()) return dmi;
    return cpu;
#endif
}


namespace {

/**
 * The listing's status blob, read from our OWN endpoints over loopback.
 *
 * ★★★ NOT ASSEMBLED FROM CONFIG. /vibeserver.json and /vibeserver/radios are what a listener
 *     actually meets, so a listing built from them cannot describe a server that is not there —
 *     and on a front door the radio list covers receivers owned by OTHER PROCESSES, which no
 *     amount of reading our own config could ever produce.
 * ★★ Two vocabularies meet here and must not be confused: the front door's per-radio `coverage`
 *    is NUMBERS and its `allowedNames` is WORDS, while the directory's `coverage` is words and its
 *    `ranges` is numbers. Getting this backwards printed "500,31000000" on the Android side.
 */
static bool g_radioUnanswered = false;   // set by buildStatus(); read by the ping loop
/* ★★ A RADIO KNOWN TO BE IN ANOTHER PROGRAM'S HANDS (2026-10-18). Published as inUseElsewhere, and
 *  re-pinged every two minutes rather than fifteen, so the listing stops saying "in use by another
 *  app" soon after that program lets go — a stale IN USE turns listeners away from a free radio. */
static bool g_radioInUseElsewhere = false;

std::string buildStatus(int port) {
    g_radioUnanswered = false;
    g_radioInUseElsewhere = false;
    const std::string ident  = httpGetLocal(port, "/vibeserver.json");
    const std::string radios = httpGetLocal(port, "/vibeserver/radios");

    std::string j = "{\"radios\":[";
    // ★ Walk the radio objects by brace depth rather than by regex: the values contain braces.
    size_t i = radios.find("\"radios\":[");
    bool first = true;
    if (i != std::string::npos) {
        int depth = 0; size_t start = 0;
        for (size_t k = radios.find('[', i); k < radios.size(); k++) {
            if (radios[k] == '{') { if (depth++ == 0) start = k; }
            else if (radios[k] == '}') {
                if (--depth == 0) {
                    const std::string r = radios.substr(start, k - start + 1);
                    if (!first) j += ',';
                    first = false;
                    // ★★ THE RADIO'S OWN ID, so a listener's page can ask THIS receiver how
                    //    busy it is rather than waiting on our next ping. The listing's counts are
                    //    up to fifteen minutes old, and a stale FULL turns people away from a
                    //    radio that is free. Already public — it is the /r/<id>/ route the
                    //    landing page links to — so nothing new is disclosed.
                    j += "{\"id\":\"" + jsonStr(r, "id") + "\"";
                    j += ",\"name\":\"" + jsonStr(r, "label") + "\"";
                    j += ",\"driver\":\"" + jsonStr(r, "driver") + "\"";
                    j += ",\"mode\":\"" + jsonStr(r, "mode") + "\"";
                    // ★★ AUDIO ONLY — no spectrum (a TEF6686): the directory card says so, so nobody thinks it broken
                    if (jsonBool(r, "audioOnly")) j += ",\"audioOnly\":true";
                    j += std::string(",\"locked\":") + (jsonBool(r, "locked") ? "true" : "false");
                    /* ★★★ SHARED IS NOT LOCKED — this was the line above it, copied, so `shared`
                     *   could never differ from `locked`. An UNLOCKED radio with room for several
                     *   is exactly the one-dial-everybody-shares case, and it was published as the
                     *   opposite. Same bug lived in Android's publisher (VibeTunnel.kt).
                     * ★ Same rule as the app's isSharedDial(): not locked, and a cap above one.
                     *   `users` is read just below; compute it there and emit in order. */
                    j += std::string(",\"shared\":")
                       + ((!jsonBool(r, "locked") && jsonNum(r, "users", 0) > 1) ? "true" : "false");
                    j += std::string(",\"restricted\":")
                       + (jsonBool(r, "restricted") ? "true" : "false");
                    // ★★★ THE FIELDS THE LANDING PAGE ITSELF READS, UNDER THE SAME NAMES. The
                    //     directory row and the receiver's own landing screen were describing the
                    //     same radio in different words — "wfm · one listener at a time" against
                    //     "500 kHz – 1766 MHz · UNRESTRICTED · one listener at a time" (Stuart,
                    //     2026-08-23: "the directory needs to mirror the landing screen"). Passing
                    //     the SAME fields through lets the directory run the SAME logic instead of
                    //     a second approximation of it, which is the only way two pages stay in
                    //     step about what a receiver is.
                    //  ★ The aerial is per RADIO here — one machine can hold three, on three
                    //    different antennas, and the machine-level one cannot say that.
                    j += ",\"antenna\":\"" + jsonStr(r, "antenna") + "\"";
                    /* ★★ AND WHAT THAT AERIAL COVERS AND WHAT IS FILTERED OUT (2026-10-06) — the owner's
                     *  antennaRanges / antennaFilters, so the card can say "FM band-stop filter fitted"
                     *  before anybody connects. Owner text, so copied as its JSON literal (jsonRawStr,
                     *  escapes intact) rather than through jsonStr's naive unescape; omitted when unset,
                     *  exactly as /vibeserver/radios omits them. The directory cleans them again. */
                    for (const char* k : { "antennaRanges", "antennaFilters" }) {
                        const std::string v = jsonRawStr(r, k);
                        if (!v.empty()) j += std::string(",\"") + k + "\":\"" + v + "\"";
                    }
                    j += ",\"centreHz\":" + std::to_string(jsonNum(r, "centreHz", 0));
                    j += ",\"spanHz\":" + std::to_string(jsonNum(r, "spanHz", 0));
                    // ★★★ AND THE CAP THIS RADIO ACTUALLY HAS. The listing carried the SERVER's
                    //     maxUsers for every radio, which on a front door is meaningless: the Pi
                    //     showed "0 OF 1 LISTENING" against receivers configured for ten, so the
                    //     directory advertised three full-looking radios on a machine with room
                    //     for twenty. `users` on the front door is the configured cap, per radio.
                    //  ★★ It is the CAP, not live occupancy — nobody counts listeners per radio in
                    //     the process that publishes this list, because each radio is a separate
                    //     process. Publishing the cap is honest; inventing an occupancy would not
                    //     be. See briefs/BRIEF-directory-network-dial.md, step 1.
                    // ★★★ AND WHO IS ACTUALLY ON IT — ASKED, NOT GUESSED. The cap alone made the
                    //     directory say FREE about a receiver its own landing page was calling
                    //     "FULL · FREE IN 25:46" (Stuart, 2026-08-23: "the website lies about
                    //     occupancy"). That is worse than saying nothing: it sends somebody to a
                    //     radio that will refuse them, and it is exactly the mistake this project
                    //     already wrote up as "a client must not decide what only the server
                    //     knows".
                    //  ★★ EACH RADIO IS A SEPARATE PROCESS ON ITS OWN PORT, which is why the front
                    //     door cannot count listeners for them — but it can ASK, over loopback,
                    //     the same way this function already asks for the machine's own figures.
                    //     The landing page does exactly this from the browser; doing it here gets
                    //     the same truth to people who have not clicked yet.
                    //  ★ Once per ping — every fifteen minutes — so the cost is nothing, and a
                    //    radio that does not answer publishes NO occupancy rather than a zero.
                    // ★★★ THROUGH THE FRONT DOOR'S OWN PROXY, NOT THE RADIO'S PORT. `port` in the
                    //     radio list is the LOGICAL port a client is told to use — the radios do
                    //     not listen on it. The door reaches them over unix sockets with
                    //     file-descriptor passing (see fd_passing.h), so probing
                    //     127.0.0.1:<port> connected to nothing and every radio published NO
                    //     occupancy at all: the directory went quiet about counts it could have
                    //     had, on a server that was answering them perfectly well through /r/<id>.
                    //  ★★ /r/<id>/vibeserver.json is exactly what the landing page asks in a
                    //     browser, so it is a route that is PROVEN to work rather than one that
                    //     looks like it should. Over loopback to ourselves it costs nothing.
                    const std::string rid = jsonStr(r, "id");
                    long long rmax = jsonNum(r, "users", 0);
                    /* ★★★ IN USE BY ANOTHER APP ON THAT MACHINE — only when the server KNOWS (the
                     *  front door's list, or the radio's own answer). The directory then shows the
                     *  radio as unavailable rather than FREE or NOT RESPONDING. Absent = unknown. */
                    bool inUse = jsonBool(r, "inUseElsewhere");
                    if (!rid.empty()) {
                        const std::string ri = httpGetLocal(port, "/r/" + rid + "/vibeserver.json");
                        // ★★ A RADIO THAT DID NOT ANSWER IS A RADIO STILL STARTING. After a reboot the
                        //    door pings before its radio units are up, so `dab` and the counts were
                        //    simply absent — and stayed absent for the full 15 minutes: the DAB+ badge
                        //    vanished from the directory every time the Pi restarted. Say so, and the
                        //    loop below pings again in 30 s instead of waiting the interval out.
                        if (ri.empty()) g_radioUnanswered = true;
                        if (!ri.empty()) {
                            j += ",\"listeners\":" + std::to_string(jsonNum(ri, "listeners", 0));
                            const long long rm = jsonNum(ri, "maxUsers", 0);
                            if (rm > 0) rmax = rm;
                            /* ★★ 12-19 THE TIME LIMIT IS THE RADIO'S TOO (Stuart: 60 minutes set on the B210, "the directory
                             *  says 30"): each radio has its own in Setup, and only the machine's was sent. 0 = no limit,
                             *  said, so the page does not fall back to the machine's. */
                            { const long long lm = jsonNum(ri, "limitMin", -1);
                              if (lm >= 0) j += ",\"limitMin\":" + std::to_string(lm); }
                            // ★ Whether this RADIO can decode DAB — its own answer, which is the only one
                            //   that knows its rate lock and band lists. Drives the DAB+ badge on the card.
                            j += std::string(",\"dab\":") + (jsonBool(ri, "dab") ? "true" : "false");
                            if (jsonBool(ri, "inUseElsewhere")) inUse = true;
                            const long long fi = jsonNum(ri, "freeInSec", -1);
                            if (fi >= 0) j += ",\"freeInSec\":" + std::to_string(fi);
                            // ★ WHAT IT OFFERS — the directory's badges (raw IQ through the tunnel,
                            //   Advanced RDS) and its modes/decoders filter read these. Copied
                            //   straight from the radio's own answer; absent on an older radio.
                            const std::string iq = jsonStr(ri, "rawIq");
                            if (!iq.empty()) j += ",\"rawIq\":\"" + iq + "\"";
                            if (ri.find("\"rdsx\":") != std::string::npos)
                                j += std::string(",\"rdsx\":") + (jsonBool(ri, "rdsx") ? "true" : "false");
                            /* ★★ HOW THIS RECEIVER REACHES HF (Stuart, 2026-09-20). A card can advertise
                             *  "500 kHz - 1766 MHz" while an RTL hears nothing below the crossover unless the
                             *  Q branch is switched in — so the listing must say whether the radio does that
                             *  BY ITSELF (autoDs), or is on an upconverter (convOffsetHz), or neither. Without
                             *  it the range is a promise a visitor cannot collect. */
                            if (ri.find("\"autoDs\":") != std::string::npos)
                                j += std::string(",\"autoDs\":") + (jsonBool(ri, "autoDs") ? "true" : "false");
                            { const long long co = jsonNum(ri, "convOffsetHz", 0);
                              if (co != 0) j += ",\"convOffsetHz\":" + std::to_string(co); }
                            /* ★★ THE RADIO'S OWN `modes`, at the TOP of its object — never a nested one (2026-10-28: beta32's
                             *  spotBands list put each band's own "modes" first, and a plain find() took the first
                             *  band's FT8/FT2/JS8/WSPR: the directory showed "1 MODES" for every V12 radio). */
                            { const std::string k2 = "\"modes\":";
                              size_t a = topLevelKey(ri, k2);
                              if (a != std::string::npos) {
                                  a = ri.find('[', a);
                                  const size_t b = a == std::string::npos ? a : ri.find(']', a);
                                  if (a != std::string::npos && b != std::string::npos)
                                      j += ",\"modes\":" + ri.substr(a, b - a + 1);
                              } }
                        }
                    }
                    j += ",\"maxListeners\":" + std::to_string(rmax);
                    if (inUse) { j += ",\"inUseElsewhere\":true"; g_radioInUseElsewhere = true; }
                    /* ★★ AN ICOM'S POWER AS LAST CHECKED (2026-11-05) — the front door's own word, with the time it was
                     *  read (the directory cannot be live). `switchedOff` only when nothing would switch it on ("Power on
                     *  the radio over CI-V" unticked): with it ticked the radio is AVAILABLE, joining wakes it. */
                    { const std::string pw = jsonStr(r, "power");
                      if (!pw.empty()) j += ",\"power\":\"" + pw + "\",\"powerAt\":" + std::to_string((long long)std::time(nullptr));
                      if (jsonBool(r, "switchedOff")) j += ",\"switchedOff\":true"; }
                    // ★★ WORDS in coverage, NUMBERS in ranges — see the note above.
                    auto arr = [&](const std::string& key) -> std::string {
                        const std::string k2 = "\"" + key + "\":";
                        size_t a = r.find(k2);
                        if (a == std::string::npos) return {};
                        a = r.find('[', a);
                        if (a == std::string::npos) return {};
                        int d = 0;
                        for (size_t b = a; b < r.size(); b++) {
                            if (r[b] == '[') d++;
                            else if (r[b] == ']' && --d == 0) return r.substr(a, b - a + 1);
                        }
                        return {};
                    };
                    const std::string names   = arr("allowedNames");
                    const std::string allowed = arr("allowed");
                    const std::string hw      = arr("coverage");
                    /* ★★★ A RADIO BEHIND ITS OWN PIN ADVERTISES NO COVERAGE.
                     *
                     *  Stuart, 2026-09-23: "PIN protected radios do not contribute to the
                     *  Directory total coverage, and the server's card should only show the range
                     *  that is available to all. So I have a radio that has wideband 500Hz - 2GHz
                     *  coverage and its pin protected and another limited to MW/FM and its free to
                     *  use, that server's total coverage should only show MW/FM."
                     *  ★★ IT IS AN HONESTY RULE, NOT A SECRECY ONE. The radio is still listed and
                     *     still says it is PIN protected — what it stops is a range nobody can
                     *     reach pulling people to the listing, and a frequency search offering a
                     *     receiver that will refuse them. Advertising reach you cannot give is the
                     *     same fault as the occupancy that "lied about FREE".
                     *  ★ The radio's own row keeps everything else (name, driver, mode), so a
                     *    member who holds the PIN still sees what it is and can go and unlock it. */
                    /* ★ A MASTER PIN PROTECTS EVERY RADIO, so it suppresses every radio's
                     *  coverage as well — a fully locked server advertises the padlock and nothing
                     *  else. Otherwise a machine nobody can enter would still be pulling people in
                     *  on a frequency search, which is the same dishonesty one radio at a time. */
                    const bool pinLocked = jsonBool(r, "pinLocked") || jsonBool(ident, "pin");
                    // ★★ THREE FIELDS, THREE MEANINGS, THE SAME AS THE FRONT DOOR'S. `coverage` is
                    //    the hardware's reach in Hz, `allowed` is what the owner permits within
                    //    it, `allowedNames` is that in words where the band plan has words. The
                    //    directory used to squash all of it into one word-list called `coverage`,
                    //    which is why it could say less than the landing page no matter how the
                    //    page was written.
                    j += std::string(",\"pinLocked\":") + (pinLocked ? "true" : "false");
                    if (!pinLocked) {
                        if (!hw.empty())      j += ",\"coverage\":" + hw;
                        if (!names.empty())   j += ",\"allowedNames\":" + names;
                        if (!allowed.empty()) j += ",\"allowed\":" + allowed;
                    }
                    // ★ What the owner PERMITS, falling back to the hardware where no list is set:
                    //   a search must never offer a band the operator has blocked.
                    const std::string ranges = pinLocked ? std::string()
                                             : (!allowed.empty() ? allowed : hw);
                    if (!ranges.empty()) j += ",\"ranges\":" + ranges;
                    j += "}";
                    if (k + 1 < radios.size() && radios.find('{', k + 1) == std::string::npos) break;
                }
            } else if (radios[k] == ']' && depth == 0) break;
        }
    }
    j += "]";

    j += ",\"listeners\":"    + std::to_string(jsonNum(ident, "listeners", 0));
    j += ",\"maxListeners\":" + std::to_string(jsonNum(ident, "maxUsers", 1));
    j += ",\"limitMin\":"     + std::to_string(jsonNum(ident, "limitMin", 0));
    j += std::string(",\"pin\":") + (jsonBool(ident, "pin") ? "true" : "false");
    // ★ Said, never inferred from a timing value — the directory learnt that the hard way.
    j += ",\"temporary\":false";
    const std::string host = hostModel(), plat = platformName();
    if (!host.empty()) j += ",\"host\":\"" + host + "\"";
    if (!plat.empty()) j += ",\"platform\":\"" + plat + "\"";
    // ★ CPU, cores, clock, RAM and the instruction set this build runs — see vibe_hwinfo.h.
    j += ",\"hw\":" + vibe::hardwareJson();
    /* ★★★ WHICH VibeServer, AND WHICH VERSION (Stuart, 2026-09-21: "i think in the directory we
     *  should list Server version so I can keep track of it").
     *  ★★★ THIS PAYLOAD IS A CURATED SUBSET, NOT vibeserver.json. Both fields have been in
     *      vibeserver.json for ages, and I wrote the directory's whitelist and its page believing
     *      that meant they were "already on the wire". They were not — this function decides what
     *      the directory ever sees, and it had never been told. The listing came back with empty
     *      flavour AND empty version, which is how it was caught.
     *  ★ Taken from `ident` (the server's own vibeserver.json) rather than recomputed, so there is
     *    one source for the number and the build name and they cannot drift apart. */
    { const std::string ver = jsonStr(ident, "version");
      if (!ver.empty()) j += ",\"version\":\"" + ver + "\""; }
    { const std::string fl = jsonStr(ident, "flavour");
      if (!fl.empty()) j += ",\"flavour\":\"" + fl + "\""; }
    // ★ A fork's own name, version and link (vibe_fork.h) — absent on official builds. Raw (still escaped)
    //   from vibeserver.json, like the landing fields below; the Worker checks and caps them.
    for (const char* k : { "forkName", "forkVersion", "forkUrl" }) {
        const std::string raw = jsonRawStr(ident, k);
        if (!raw.empty()) j += std::string(",\"") + k + "\":\"" + raw + "\"";
    }
    /* ★★ THE OWNER'S MESSAGE TRAVELS TO THE DIRECTORY (Stuart, 2026-09-28): a listener who clicks a
     *  radio straight from the directory skips the landing page, and with it the message the owner
     *  wrote there ("join the Discord", "donate"). Copied verbatim from vibeserver.json; the
     *  directory Worker caps and checks each field (index.js). */
    for (const char* k : { "landingMessage", "landingLinkUrl", "landingLinkLabel" }) {
        const std::string raw = jsonRawStr(ident, k);
        if (!raw.empty()) j += std::string(",\"") + k + "\":\"" + raw + "\"";
    }
    j += vibe::otherservers::fieldFromIdent(ident);   // ★★★ "Other servers I host" (the Worker checks each row again)
    /* ★★ V12 beta94 THE COMMUNITY MAP (docs/v12/COMMUNITY-MAP.md): a server whose owner shares says so, with the layers it
     *  carries, so the directory can list it as a contributor. Absent when it does not share — copied only when true, and
     *  only the known layer words (the Worker checks them again). */
    if (jsonBool(ident, "communityMap")) {
        std::string layers;
        const size_t a = ident.find("\"communityLayers\":[");
        const size_t b = a == std::string::npos ? a : ident.find(']', a);
        if (b != std::string::npos) {
            const std::string list = ident.substr(a, b - a);
            for (const char* w : { "adsb", "acars", "vdl2", "hfdl", "ais", "dsc", "navtex", "ndb" })
                if (list.find(std::string("\"") + w + "\"") != std::string::npos) layers += std::string(layers.empty() ? "\"" : ",\"") + w + "\"";
        }
        j += ",\"communityMap\":true,\"communityLayers\":[" + layers + "]";
    }
    /* ★★ V12 beta98 THE DIRECTORY'S MAPS / GALLERY LINKS (vibe_landing_viewers.h): the server's resolved answer — true only
     *  when the owner chose "Landing screen and VibeSDR.net directory", the gallery is public (for GALLERY) and there is
     *  something to show. Always both, so the Worker can tell an older server (neither: no links). The links go straight
     *  to this server's own page (?open=map / ?open=gallery); the directory makes no request for them. */
    if (ident.find("\"dirMaps\":") != std::string::npos)
        j += std::string(",\"dirMaps\":") + (jsonBool(ident, "dirMaps") ? "true" : "false")
           + ",\"dirGallery\":" + (jsonBool(ident, "dirGallery") ? "true" : "false");
    /* ★★ b100 AN APP-ONLY SERVER (Stuart 11-30): the owner switched the web client off (--no-web / webServer:false) but
     *  still advertises on vibesdr.net. The directory's WEB page leaves it out — its address answers 403 "connect with the
     *  VibeSDR app" — while the app's list keeps it. Copied from vibeserver.json only when it says, so an older server
     *  (which sends nothing) is listed as before. */
    if (ident.find("\"web\":") != std::string::npos)
        j += std::string(",\"web\":") + (jsonBool(ident, "web") ? "true" : "false");
    // ★ The contract this server speaks (docs/PROTOCOL.md) — a client greys a server out by these.
    if (jsonNum(ident, "proto", -1) >= 0)
        j += ",\"proto\":" + std::to_string((int)jsonNum(ident, "proto", 0))
           + ",\"minProto\":" + std::to_string((int)jsonNum(ident, "minProto", 0));
    // ★ The host's battery, where it has one (a laptop, a phone) — a badge beside the entry.
    if (jsonNum(ident, "batteryLevel", -1) >= 0)
        j += ",\"battery\":{\"level\":" + std::to_string((int)jsonNum(ident, "batteryLevel", 0))
           + std::string(",\"charging\":") + (jsonBool(ident, "batteryCharging") ? "true" : "false")
           + std::string(",\"paused\":") + (jsonBool(ident, "batteryPaused") ? "true" : "false") + "}";
    j += "}";
    return j;
}

/** ★ True for an interface that is not a LAN a listener could be on: container bridges, VPNs, VM host-only nets.
 *  Their 172.17.x / 10.x addresses are private too, and a listener would only be sent probing at them. */
bool notALan(const char* name) {
    static const char* const skip[] = { "docker", "br-", "veth", "virbr", "lxc", "lxd", "cni", "flannel", "podman",
                                        "tun", "tap", "wg", "zt", "tailscale", "vmnet", "vboxnet", "utun", "awdl",
                                        "llw", "bridge", "anpi", "gif", "stf", "ppp" };
    for (const char* s : skip) if (std::strncmp(name, s, std::strlen(s)) == 0) return true;
    return false;
}
}  // namespace

/** ★★★ SAME NETWORK → GO DIRECT (V12; Stuart, 2026-10-30): `,"lan":["192.168.86.13:48001",…]` for the directory
 *  ping — this machine's private IPv4 address(es) with the port the tunnel serves (the front door, which routes
 *  /r/<id> to every radio, so one address reaches them all). The directory hands it ONLY to a listener on this
 *  network and the client proves us (the dirProof challenge) before using it — see lanColumnsFor in
 *  directory/src/index.js. RFC 1918 only, at most four, container/VPN interfaces skipped. "" when there is none.
 *  ★ A top-level field of the PING, never inside `status`: status is public, and an older directory simply
 *    ignores a field it does not know. */
std::string lanAddressesJson(int port) {
#if defined(_WIN32)
    (void)port;
    return {};
#else
    if (port <= 0 || port > 65535) return {};
    struct ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) != 0) return {};
    std::vector<std::string> out;
    for (auto* p = ifa; p && out.size() < 4; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !p->ifa_name) continue;
        if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK) || notALan(p->ifa_name)) continue;
        const uint32_t a = ntohl(reinterpret_cast<const sockaddr_in*>(p->ifa_addr)->sin_addr.s_addr);
        const bool lan = (a >> 24) == 10 || (a >> 16) == 0xC0A8 || (a >> 20) == 0xAC1;   // 10/8, 192.168/16, 172.16/12
        if (!lan) continue;
        char buf[INET_ADDRSTRLEN] = {0};
        if (!inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(p->ifa_addr)->sin_addr, buf, sizeof buf)) continue;
        const std::string hp = std::string(buf) + ":" + std::to_string(port);
        bool dup = false;
        for (const auto& x : out) dup = dup || x == hp;
        if (!dup) out.push_back(hp);
    }
    freeifaddrs(ifa);
    if (out.empty()) return {};
    std::string j = ",\"lan\":[";
    for (size_t i = 0; i < out.size(); i++) j += (i ? ",\"" : "\"") + out[i] + "\"";
    return j + "]";
#endif
}

namespace {
/** ★ Escapes only what a JSON string may not contain — names come from the owner's own box. */
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) continue;
        else o += c;
    }
    return o;
}

}  // namespace

/** ★★ b101 ON TOUR — `,"homeGrid":"IO92","onTour":false` for the register and ping bodies (see Settings). The home grid
 *  goes ONLY to the directory, which compares it and drops it (directory/src/tour.js) — it is not in vibeserver.json, the
 *  landing page or anything else a listener can read. Omitted when there is no valid home; onTour is always said, so
 *  the directory can tell "switched off" from an older server that says nothing (both read as not on tour). */
std::string tourJson(const Settings& want) {
    std::string h;
    for (char c : want.homeLocator) if (std::isalnum((unsigned char)c)) h += c;
    if (h.size() == 8) h.resize(6);   // ★ an extended square: the directory reads six at most
    double la = 0, lo = 0;
    const bool homeOk = (h.size() == 4 || h.size() == 6) && vssolar::gridToLatLon(h, la, lo);
    return (homeOk ? std::string(",\"homeGrid\":\"") + h + "\"" : std::string())
         + ",\"onTour\":" + (want.onTour ? "true" : "false");
}

namespace {
bool publishOnce(const Settings& want, const std::string& url) {
    const std::string status = buildStatus(want.port);
    const std::string state  = loadState();
    const std::string id  = jsonStr(state, "id");
    const std::string key = jsonStr(state, "key");

    // ★★ Re-supplied on every publish: the shim keeps it in memory only, so a radio process that
    //    restarted under us must be given it again before the directory next challenges us.
    if (!key.empty()) vibe::LocalSdrShim::setDirectoryKey(key);

    /* ★★ HOW IT IS REACHED, ON THE PING TOO. `kind` lets the directory follow an owner who moves a listed server between
     *  the tunnel and their own address without re-registering; `alias` (direct only) is the owner's "also give it a
     *  vibesdr.net address". An older directory ignores both; a directory that never hears `alias` keeps the alias. */
    const bool direct = !want.publicUrl.empty();
    const std::string reach = std::string(",\"kind\":\"") + (direct ? "direct" : "tunnel") + "\""
                            + (direct ? std::string(",\"alias\":") + (want.alias ? "true" : "false") : std::string())
                            + tourJson(want);
    std::string body;
    if (!id.empty() && !key.empty()) {
        body = "{\"id\":\"" + esc(id) + "\",\"key\":\"" + esc(key) + "\""
             + ",\"url\":\"" + esc(url) + "\",\"grid\":\"" + esc(want.locator) + "\""
             + ",\"name\":\"" + esc(want.name) + "\",\"status\":" + status + reach
             + lanAddressesJson(want.port);   // ★ SAME NETWORK → GO DIRECT — see lanAddressesJson
        // ★★★ THREE STATES. -1 omits (a renewal must leave the window alone), 0 is explicitly
        //     permanent, >0 sets one. Two states were not enough on Android: with 0 doing double
        //     duty, turning a temporary share off could not make it permanent.
        if (want.shareForSec >= 0)
            body += ",\"shareForSec\":" + std::to_string(want.shareForSec);
        body += "}";
        int st = 0;
        const std::string r = httpPost("/api/directory/ping", body, &st);
        if (st == 200 && !r.empty()) {
            std::lock_guard<std::mutex> lk(g_mtx);
            const long long ps = jsonNum(r, "pingSec", 0);
            if (ps > 0) g_pingSec = ps;
            g_address = jsonStr(r, "address");
            g_listed  = jsonBool(r, "verified");
            // ★★ b101 what the directory decided (absent from a directory before On tour: not said)
            g_onTour  = r.find("\"onTour\":") == std::string::npos ? -1 : (jsonBool(r, "onTour") ? 1 : 0);
            g_error.clear();
            if (!g_listed) g_error = "the directory could not reach this address yet";
            saveState(id, key, jsonStr(state, "slug"), jsonNum(r, "until", 0));
            return true;
        }
        /** ★★★ ONLY A DIRECTORY THAT ACTUALLY ANSWERED MAY COST US OUR IDENTITY.
         *
         *  This cleared the state on ANY empty reply, and an empty reply was also what an
         *  unreachable network produced — so a blip threw away an id and a key that are issued
         *  once and cannot be recovered, and the re-registration that followed was refused by the
         *  server's own ghost entry. That is the friendly name lost to a dropped connection, which
         *  is exactly what a receiver on 5G or Starlink lives with.
         *
         *  ★★ 404 (unknown server) and 403 (bad key) are the only two answers that mean this id
         *     will never work again. A transport failure (0), a rate limit, a 5xx — none of those
         *     are a verdict on our row, so we keep the identity and try again shortly.
         */
        if (st != 404 && st != 403) {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_error = st == 0 ? "could not reach the directory"
                              : "the directory could not be updated just now";
            g_listed = false;
            return false;
        }
        // ★ Same as stop(): the row is gone, the address the owner gave out is not.
        const std::string keep = jsonStr(state, "slug");
        // ★ One atomic replace, not remove-then-write: a cut between the two lost the friendly name.
        if (!keep.empty()) saveState("", "", keep, 0); else clearState();
    }

    /* ★ Offer the remembered address back (see stop()). A name the directory now refuses as
     *   taken falls back to the derived one below, so a lost name never blocks the listing. */
    const std::string remembered = jsonStr(loadState(), "slug");
    body = "{\"name\":\"" + esc(want.name) + "\",\"grid\":\"" + esc(want.locator) + "\""
         + ",\"url\":\"" + esc(url) + "\"" + reach
         + ",\"locator\":\"" + esc(want.locator) + "\",\"status\":" + status;
    // ★★★ THE SHARE LENGTH TRAVELS ON THE REGISTRATION TOO. It was on the ping only, and a
    //     temporary share set up from scratch was recorded as PERMANENT — the path every new user
    //     takes first was the one path that could not work.
    if (want.shareForSec >= 0) body += ",\"shareForSec\":" + std::to_string(want.shareForSec);
    std::string r;
    if (!remembered.empty()) {
        r = httpPost("/api/directory/register", body + ",\"slug\":\"" + esc(remembered) + "\"}");
        if (jsonStr(r, "key").empty() && !jsonStr(r, "error").empty()) {
            std::fprintf(stderr, "[directory] remembered address '%s' refused (%s) — registering under the derived one\n",
                         remembered.c_str(), jsonStr(r, "error").c_str());
            r.clear();
        }
    }
    if (r.empty()) r = httpPost("/api/directory/register", body + "}");
    std::unique_lock<std::mutex> lk(g_mtx);
    if (r.empty()) { g_error = "could not reach the directory"; g_listed = false; return false; }
    const std::string newKey = jsonStr(r, "key");
    if (newKey.empty()) {
        // ★ 409 and friends come back as a body with a reason; show it rather than a shrug.
        const std::string why = jsonStr(r, "error");
        g_error = why.empty() ? "the directory refused this listing" : why;
        g_listed = false;
        return false;
    }
    saveState(jsonStr(r, "id"), newKey, jsonStr(r, "slug"), 0);
    vibe::LocalSdrShim::setDirectoryKey(newKey);
    g_address = jsonStr(r, "address");
    const long long ps = jsonNum(r, "pingSec", 0);
    if (ps > 0) g_pingSec = ps;
    g_error.clear();

    lk.unlock();
    // ★★★ PING ONCE, IMMEDIATELY, OR A NEW LISTING IS INVISIBLE FOR FIFTEEN MINUTES. The
    //     directory cannot verify at REGISTRATION — we have no key until we read the response — so
    //     proof happens on a ping, and the next is a quarter of an hour away.
    Settings again = want;
    again.shareForSec = -1;          // ★ the window is already set; do not set it twice
    return publishOnce(again, url);
}

/**
 * Where our cloudflared lives.
 *
 * ★★★ OURS FIRST, ALWAYS. We ship a pinned build — beside the binary in a .app, in lib/vibeserver
 *     from the .deb — and that is the one this was tested against. Falling straight to PATH would
 *     mean an owner's own cloudflared (any age, any config, possibly a managed named tunnel with
 *     its own credentials) silently became the thing we drive.
 * ★ PATH remains the LAST resort, so a source build with no fetched binary still works for
 *   somebody who has one installed.
 */
std::string cloudflaredPath() {
    std::vector<std::string> candidates;
#if defined(__APPLE__)
    // ★ Contents/MacOS/cloudflared — beside vibeserver-engine, which is what /proc-less macOS
    //   gives us via _NSGetExecutablePath.
    uint32_t n = 0;
    _NSGetExecutablePath(nullptr, &n);
    std::string self(n, '\0');
    if (_NSGetExecutablePath(&self[0], &n) == 0) {
        self.resize(strlen(self.c_str()));
        const size_t slash = self.find_last_of('/');
        if (slash != std::string::npos) candidates.push_back(self.substr(0, slash) + "/cloudflared");
    }
#else
    char buf[4096];
    const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (len > 0) {
        buf[len] = '\0';
        std::string self(buf);
        const size_t slash = self.find_last_of('/');
        if (slash != std::string::npos) candidates.push_back(self.substr(0, slash) + "/cloudflared");
    }
    candidates.push_back("/usr/lib/vibeserver/cloudflared");
    candidates.push_back("/usr/local/lib/vibeserver/cloudflared");
#endif
    for (const auto& c : candidates)
        if (::access(c.c_str(), X_OK) == 0) return c;
    return "cloudflared";        // ★ PATH, and it may not be there — startTunnel says so.
}

/** ★★ A Quick Tunnel's hostname appears ONLY in cloudflared's own output — the edge assigns it —
 *     so the log is parsed rather than merely logged. Same as the Android side. */
void stopTunnel();   // ★ startTunnel retires the previous one first

std::string startTunnel(int port) {
    stopTunnel();
    /* ★★★ AND ANY TUNNEL A PREVIOUS PROCESS LEFT ON THIS PORT (Kiko, 2026-10-19, N270). stopTunnel() kills only what
     *  THIS process started — it returns at once when g_tunnelPort is 0, which it always is in a fresh process. So when
     *  a process went without stopping its tunnel (the self-restart's execv keeps the pid and runs no teardown; a crash
     *  or a kill runs none either), the old cloudflared lived on beside the new one: Kiko's "Restart server" left four
     *  tunnels for two radios, the address was taken, and the server dropped off the directory until a reboot.
     *  Matched by OUR port exactly, as stopTunnel does, so another radio's tunnel on the same box is never touched. */
    {
        char pat[192];
        snprintf(pat, sizeof pat,
                 "pkill -f 'tunnel --no-autoupdate --url http://127.0.0.1:%d ' 2>/dev/null", port);
        run(pat);
    }
    const std::string exe = cloudflaredPath();
    char cmd[1024];
    /* ★★★ --protocol http2, AND IT IS A MEASURED CHOICE, NOT A PREFERENCE. cloudflared defaults
     *     to QUIC, and QUIC made the waterfall STICKY — not slower, burstier. Measured on spectrum
     *     frame arrivals, 80 frames per run ([[demo_server_live_on_website]]):
     *         QUIC   jitter 97.6 ms   worst stall 773 ms   mean 48.9 ms
     *         http2  jitter 34-44 ms  worst stall 151-324  mean 48.5 ms
     *         LAN    jitter  5.5 ms   worst stall  64 ms   mean 49.2 ms
     *     The mean is identical on every path: this was never latency, it was frames arriving in
     *     clumps. A 773 ms stall is what an audio stutter sounds like.
     * ★★★ AND IT HAD ONLY EVER BEEN APPLIED TO ONE MACHINE. Stuart's Pi carried it in a local
     *     systemd drop-in, so every OTHER VibeServer ever installed ran the transport the
     *     measurement rejected — and a second owner independently reported audio stutters on
     *     Cloudflare (2026-08-26). A fix that lives on the author's own box is not shipped.
     * ★★ APPENDED, NOT INSERTED. stopTunnel() below kills by matching this command line; putting a
     *    flag between `--no-autoupdate` and `--url` would break that match and orphan the tunnel.
     *    If these args are ever reordered, that pattern must move with them. */
    snprintf(cmd, sizeof cmd,
             "'%s' tunnel --no-autoupdate --url http://127.0.0.1:%d --protocol http2 2>&1",
             exe.c_str(), port);
#if defined(__APPLE__) && TARGET_OS_OSX
    /* ★★★ 12-10 ON A MAC, CLOUDFLARED STARTS AT THE TOP PRIORITY CLASS (Stuart: "i dont think cloudflared is high enough
     *  priority" — the Air after a reboot, E-cores full of XProtect / mediaanalysisd: the tunnel refused to connect). Through
     *  popen() it ran at the default class (ps: PRI 31 on every thread) under our own real-time audio and network threads,
     *  though every listener's audio and waterfall pass through it. No program may make ANOTHER program's threads
     *  real-time, and cloudflared's are Go's own — so it is SPAWNED at QOS_CLASS_USER_INTERACTIVE, the highest class a
     *  process may be given without entitlements, which every thread it makes inherits.
     *  ★ Directly, not through sh -c: the class is set on the process we spawn, and a shell would put a fork between it
     *    and cloudflared. The same argv, so the command line stopTunnel()'s pkill -f matches is unchanged; stdout AND stderr
     *    into one pipe (the 2>&1 the shell gave us); stdin /dev/null; every other descriptor closed in the child
     *    (POSIX_SPAWN_CLOEXEC_DEFAULT — popen let it inherit our sockets). The drain thread closes it the same way:
     *    fclose + waitpid in place of pclose. */
    (void)cmd;
    pid_t tunnelPid = -1;
    FILE* f = nullptr;
    {
        char portArg[64];
        snprintf(portArg, sizeof portArg, "http://127.0.0.1:%d", port);
        const char* argv[] = { exe.c_str(), "tunnel", "--no-autoupdate", "--url", portArg, "--protocol", "http2", nullptr };
        int fd[2];
        if (pipe(fd) != 0) return {};
        posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
        posix_spawn_file_actions_adddup2(&fa, fd[1], 2);
        posix_spawnattr_t at; posix_spawnattr_init(&at);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT);
        posix_spawnattr_set_qos_class_np(&at, QOS_CLASS_USER_INTERACTIVE);
        const int rc = posix_spawn(&tunnelPid, exe.c_str(), &fa, &at, const_cast<char* const*>(argv), environ);
        posix_spawn_file_actions_destroy(&fa);
        posix_spawnattr_destroy(&at);
        ::close(fd[1]);
        if (rc != 0) { ::close(fd[0]); return {}; }
        (void)fcntl(fd[0], F_SETFD, FD_CLOEXEC);
        f = fdopen(fd[0], "r");
        if (!f) { ::close(fd[0]); ::kill(tunnelPid, SIGTERM); (void)waitpid(tunnelPid, nullptr, 0); return {}; }
    }
#else
    FILE* f = popen(cmd, "r");
    if (!f) return {};
#endif
    const unsigned gen = ++g_tunnelGen;
    g_tunnelPort = port;
    g_tunnelAlive = true;

    std::string found;
    char line[1024];
    /* ★★★ ONLY THE LINE THAT ANNOUNCES THE TUNNEL. This was "any https:// with .trycloudflare.com after it", which took
     *     https://api.trycloudflare.com out of cloudflared's own FAILURE line ("failed to request quick Tunnel: Post
     *     \"https://api.trycloudflare.com/tunnel\": context deadline exceeded") and published Cloudflare's API as our
     *     address (Kiko, 2026-10-26, seen on Android; this scrape had the same flaw). See tunnel_url.h. */
    for (int i = 0; i < 400 && fgets(line, sizeof line, f); i++) {
        found = vstunnel::quickTunnelUrl(line);
        if (!found.empty()) break;
    }

    /** ★★★ KEEP READING FOR THE PROCESS'S WHOLE LIFE. NOBODY DID, AND THAT ALONE WEDGED IT.
     *
     *  The scrape above stopped at the hostname and the pipe was never read again. cloudflared
     *  went on logging into a 64 KB pipe buffer that nothing emptied, filled it, and blocked for
     *  ever inside write() — so it stopped forwarding. An outage is PRECISELY when it emits a
     *  retry storm, which is why the outage itself wedged the tunnel and why it stayed wedged
     *  long after the link came back.
     *
     *  ★★ This thread also OWNS the pipe and is the only thing that closes it: calling pclose()
     *     while another thread sits in fgets() on the same FILE* is undefined. Reaching EOF here
     *     is therefore the one true report that the child has gone.
     */
#if defined(__APPLE__) && TARGET_OS_OSX
    std::thread([f, gen, tunnelPid]() {
        char buf[1024];
        while (fgets(buf, sizeof buf, f)) { /* discarded on purpose — see the note above */ }
        fclose(f);
        (void)waitpid(tunnelPid, nullptr, 0);   // ★ the spawned child, reaped as pclose() reaped the shell
#else
    std::thread([f, gen]() {
        char buf[1024];
        while (fgets(buf, sizeof buf, f)) { /* discarded on purpose — see the note above */ }
        pclose(f);
#endif
        // ★ Only if we are still the current tunnel. A newer one has its own drain thread and its
        //   own liveness, and must not be marked dead by its predecessor finishing.
        if (g_tunnelGen.load() == gen) g_tunnelAlive = false;
    }).detach();

    if (found.empty()) { stopTunnel(); return {}; }
    return found;
}

void stopTunnel() {
    // ★ The tunnel is going: loopback stops meaning "the internet" and goes back to meaning the
    //   person at the machine. See setTunnelLoopbackTrust.
    vibe::LocalSdrShim::setTunnelLoopbackTrust(false);
    // ★★ Bumping the generation first retires any drain thread still running, so its EOF cannot
    //    clear the liveness of whatever replaces this tunnel.
    g_tunnelGen++;
    g_tunnelAlive = false;
    const int port = g_tunnelPort.exchange(0);
    if (port <= 0) return;
    // ★★★ NAME THE PORT. This killed on the bare `--url http://127.0.0.1` pattern, which matches
    //     EVERY quick tunnel on the box — so one radio process stopping its tunnel would have
    //     taken down every other radio's tunnel too. The drain thread then closes the pipe.
    char pat[192];
    snprintf(pat, sizeof pat,
             "pkill -f 'tunnel --no-autoupdate --url http://127.0.0.1:%d' 2>/dev/null", port);
    run(pat);
}

void worker() {
    g_thread = true;
    int tunnelFails = 0;      // ★ consecutive failures to bring a tunnel up, for the backoff below
    /* ★★★ THE SELF-CHECK (2026-10-09). A tunnel whose PROCESS lives can carry a DEAD hostname; the drain thread sees
     *  no EOF and the directory (reached over our own network, not through the tunnel) answers "verified" for an
     *  address it does not re-prove until it changes. So every kProbeSec we fetch our own /vibeserver.json through the
     *  public address; kProbeFails dead answers in a row and the tunnel is replaced, which is a MOVE the directory does
     *  re-prove. A new hostname is unroutable for ~90 s, so each gets a grace period, doubled after every replacement
     *  that did not come good (2 … 32 min) — Cloudflare rate-limits quick-tunnel creation. One live answer resets it. */
    const long long kProbeSec = probeSecSetting();
    constexpr int kProbeFails = 3;
    int probeFails = 0, deadRecycles = 0;
    auto tunnelBorn = std::chrono::steady_clock::now();
    auto lastProbe  = std::chrono::steady_clock::now();
    while (g_running) {
        Settings want;
        { std::lock_guard<std::mutex> lk(g_mtx); want = g_want; }
        /* ★★★ AND THE LOCATOR, BECAUSE THE DIRECTORY REQUIRES IT AND WE DID NOT CHECK. Without one
         *     this worker started a tunnel, published, was refused — "a valid Maidenhead locator is
         *     required" — waited thirty seconds and did the whole thing again, for ever. An owner
         *     saw an endless wall of `publish FAILED` and no way to tell it was his own setting
         *     (a second owner's server, 2026-08-26).
         * ★★★ THE COST WAS NOT ONLY NOISE. The tunnel is started BEFORE the publish, so every lap
         *     burned a fresh *.trycloudflare.com and hammered the directory with a request that
         *     could never succeed. A permanent, owner-fixable refusal must not be retried on a
         *     timer — it must stop and SAY SO.
         * ★★ VALIDATED WITH THE SAME PARSER THE REST OF THE PRODUCT USES, so "valid here" and
         *    "valid there" cannot drift apart. Empty counts as invalid: the directory rejects it.
         * ★ Exiting is the right shape, not a giveup: apply() restarts this worker whenever the
         *   settings change, so typing a locator on the setup page picks straight back up. */
        double vlat = 0.0, vlon = 0.0;
        const bool gridOk = !want.locator.empty()
                         && vssolar::gridToLatLon(want.locator, vlat, vlon);
        if (!want.listed || want.port <= 0 || want.name.size() < 2 || !gridOk) {
            // ★★★ THE SILENT EXIT. Three ways to be unpublishable and no way to tell them apart
            //     from outside; a server simply never appeared and nobody could say why.
            std::fprintf(stderr, "[directory] worker exiting: listed=%d port=%d nameLen=%zu grid='%s' ok=%d\n",
                         want.listed ? 1 : 0, want.port, want.name.size(),
                         want.locator.c_str(), gridOk ? 1 : 0);
            // ★★ AND SAY IT WHERE THE OWNER LOOKS. statusJson() feeds the setup page; leaving
            //    g_error untouched here is what made this invisible from the browser.
            if (want.listed && !gridOk) {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_error = want.locator.empty()
                        ? "a Maidenhead locator is required to list this server (e.g. IO83 or IO83xk)"
                        : "'" + want.locator + "' is not a Maidenhead locator (e.g. IO83 or IO83xk)";
                g_listed = false;
            }
            break;
        }

        /* ★★★ NO INTERNET, NO TUNNEL — AND NO RETRY LOOP (pocket image). Stop a running tunnel
         *  (its process goes, so its RAM comes back), say so ONCE, and sleep on an atomic until the
         *  pocket service reports real connectivity. No cloudflared spawns, no publish attempts, no
         *  log lines while waiting: a box in a pocket can sit like this all day. */
        if (!g_netUp.load()) {
            stopTunnel();
            g_tunnelUrl.clear();
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_listed = false;
                g_error = "waiting for an internet connection";
            }
            std::fprintf(stderr, "[directory] no internet — tunnel paused until the box has a connection\n");
            while (g_running && !g_netUp.load()) std::this_thread::sleep_for(std::chrono::seconds(1));
            if (!g_running) break;
            std::fprintf(stderr, "[directory] internet is back — starting the tunnel\n");
            { std::lock_guard<std::mutex> lk(g_mtx); g_error.clear(); }
            tunnelFails = 0;
            continue;
        }

        std::string url = want.publicUrl;
        const bool usingTunnel = url.empty();
        if (usingTunnel) {
            /** ★★★ A DEAD TUNNEL MUST BE REPLACED, NOT REMEMBERED.
             *
             *  This asked only whether we had ever HAD a hostname. g_tunnelUrl is a string, and a
             *  string does not stop being non-empty when the process behind it exits — so after an
             *  outage the condition was false for ever and the tunnel was never restarted. The
             *  worker simply went on re-publishing a name with nothing behind it.
             *
             *  ★★ THE REPLACEMENT HOSTNAME IS A DIFFERENT ONE, AND THAT IS FINE. The edge assigns
             *     it, so a restart always yields a new *.trycloudflare.com. publishOnce PINGS with
             *     whatever url it is given and the directory refreshes it in place — its own note
             *     says "a server may move address between pings — a Quick Tunnel does exactly that
             *     on every restart". The listing and the friendly name are keyed on id+key, so
             *     they survive the cycle untouched. The random name is disposable; the identity is
             *     not.
             */
            if (!g_tunnelAlive || g_tunnelUrl.empty()) {
                g_tunnelUrl = startTunnel(want.port);
                if (g_tunnelUrl.empty()) tunnelFails++;
                else                   { tunnelFails = 0; tunnelBorn = lastProbe = std::chrono::steady_clock::now(); probeFails = 0; }
                /* ★★★ b101 DO NOT UNLIST OURSELVES WITH AN ADDRESS THAT IS NOT UP YET (Stuart's RX888, 2026-12-03 02:18:06:
                 *  "listed=0 the directory could not reach this address yet", listed again at 02:18:35). A new quick tunnel
                 *  is unroutable for its first seconds; the directory re-proves an address on every ping and, failing,
                 *  marks the listing unverified — off the map. Its row still holds the LAST address, verified, until we
                 *  ping. So an existing listing (we hold its id and key) waits here — bounded — until the new address
                 *  answers the way a visitor would reach it, and only then tells the directory: no unlisted gap. A first
                 *  registration has nothing to keep and does not wait; a tunnel that never answers is published after
                 *  the bound anyway, exactly as before. */
                if (!g_tunnelUrl.empty()) {
                    std::string id, key;
                    { std::lock_guard<std::mutex> lk(g_mtx); const std::string st = loadState(); id = jsonStr(st, "id"); key = jsonStr(st, "key"); }
                    if (!id.empty() && !key.empty()) {
                        const long long holdSec = tunnelHoldSecSetting();
                        const auto t0 = std::chrono::steady_clock::now();
                        int st = 0;
                        while (g_running && g_tunnelAlive) {
                            st = httpStatusPublic(g_tunnelUrl + "/vibeserver.json");
                            if (!tunnelAnswerIsDead(st)) break;
                            if (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count() >= holdSec) break;
                            std::this_thread::sleep_for(std::chrono::seconds(2));
                        }
                        const long long took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count();
                        std::fprintf(stderr, "[directory] new tunnel %s %s after %llds \xe2\x80\x94 the listing kept its last address meanwhile\n",
                                     g_tunnelUrl.c_str(), tunnelAnswerIsDead(st) ? "still not answering" : "answers", (long long)took);
                        lastProbe = std::chrono::steady_clock::now();
                    }
                }
                /* ★★★ AND TELL THE SERVER THE TUNNEL IS OURS. cloudflared reaches us over
                 *  127.0.0.1, so without this every visitor through it arrives as loopback — which
                 *  this codebase treats as "the person at the machine": PIN waived, bans and limits
                 *  skipped, LAN-only raw IQ served. Android has always done this; the Linux daemon
                 *  never did, and nothing here sets trustedProxies automatically. (Audit 2026-09-10.) */
                vibe::LocalSdrShim::setTunnelLoopbackTrust(!g_tunnelUrl.empty());
            }
            url = g_tunnelUrl;
        }
        if (url.empty()) {
            /* ★★★ AND SAY SO IN THE LOG, NOT ONLY IN A STATUS STRING NOBODY IS READING. When
             *     Cloudflare rate-limited quick-tunnel creation (HTTP 429, error 1015) this
             *     logged "apply: starting worker" and then NOTHING — the tunnel silently did not
             *     exist, the friendly address returned 530, and it took an hour and running
             *     cloudflared by hand to find out why (2026-09-12). The error was known here the
             *     whole time and went into a string instead of the journal.
             * ★ Rate-limited to once a minute: the worker retries on a loop and this must not
             *   become the flood it is reporting. */
            {
                static std::chrono::steady_clock::time_point saidAt{};
                const auto now = std::chrono::steady_clock::now();
                if (saidAt.time_since_epoch().count() == 0 ||
                    std::chrono::duration_cast<std::chrono::seconds>(now - saidAt).count() >= 60) {
                    saidAt = now;
                    std::fprintf(stderr, "[directory] NO TUNNEL — cloudflared did not produce a "
                                 "hostname (%d consecutive failures). Common causes: cloudflared "
                                 "missing, no outbound network, or Cloudflare rate-limiting quick "
                                 "tunnels (HTTP 429 / error 1015) after many restarts.\n",
                                 tunnelFails);
                }
            }
            std::lock_guard<std::mutex> lk(g_mtx);
            g_error = "cloudflared is not installed, or no tunnel came up";
            g_listed = false;
        } else {
            // ★★ THE LOCK IS NOT HELD ACROSS THE NETWORK CALL. curl can sit for twenty seconds,
            //    and the setup page reads statusJson() on every poll — holding it here would hang
            //    the page for as long as the directory was slow, which reads as the SERVER being
            //    stuck rather than the request.
            const bool ok = publishOnce(want, url);
            // ★★ THE OUTCOME, EVERY TIME. "listed" and the reason are the two things an owner
            //    actually needs, and until now neither left the process.
            {
                std::lock_guard<std::mutex> lk2(g_mtx);
                std::fprintf(stderr, "[directory] publish %s url='%s' listed=%d addr='%s' err='%s'\n",
                             ok ? "ok" : "FAILED", url.c_str(), g_listed ? 1 : 0,
                             g_address.c_str(), g_error.c_str());
            }
            std::lock_guard<std::mutex> lk(g_mtx);
            // ★ A renewal must never move the share window — only a deliberate change from the
            //   setup page carries a number, and it has been sent by now.
            g_want.shareForSec = -1;
        }

        // ★★ A NEW TUNNEL IS UNREACHABLE FOR ABOUT NINETY SECONDS — Cloudflare answers 530 for a
        //    hostname the edge has not yet routed. So an unverified listing is retried soon rather
        //    than punished for being new, and only a proven one waits the full interval.
        long long wait = g_listed ? g_pingSec : 30;
        // ★ A radio behind the door that did not answer this ping (still starting) — ask again soon.
        // ★★ BUT NOT EVERY 30 s FOR EVER. A radio that never starts (the Lenovo, 2026-10-18: 17 hours
        //    of 30-second publishes while OpenWebRX held its RSP) is not "still starting" after ten
        //    tries; five minutes from then on, and back to 30 s the moment one answers.
        static int unansweredRun = 0;
        unansweredRun = g_radioUnanswered ? unansweredRun + 1 : 0;
        if (g_radioUnanswered) wait = unansweredRun > 10 ? (wait < 300 ? wait : 300) : 30;
        else if (g_radioInUseElsewhere && wait > 120) wait = 120;
        // ★★ Back off a tunnel that will not start, so a cloudflared that is missing or broken is
        //    not respawned every thirty seconds for ever. Capped at five minutes so a link that
        //    does come back is still picked up promptly.
        if (usingTunnel && tunnelFails > 0) {
            wait = 15LL * tunnelFails;
            if (wait > 300) wait = 300;
        }
        for (long long t = 0; t < wait && g_running; t++) {
            // ★★★ REACT TO A TUNNEL DYING IN ABOUT A SECOND, not in up to a quarter of an hour.
            //     The whole point is that a receiver on a flaky link restores itself unattended;
            //     sleeping out a 900 s ping interval with a dead tunnel is most of an outage.
            if (usingTunnel && !g_tunnelAlive && !g_tunnelUrl.empty()) break;
            if (g_wakeNow.exchange(false)) break;   // ★ b101 a live save: publish what changed now, same address
            // ★ The internet went (the box fell back to its own hotspot): pause now, at the top of the lap.
            if (!g_netUp.load()) break;
            // ★★ b101 the owner changed what the listing shows (On tour, home, name, place) — say it now
            if (g_kick.exchange(false)) break;
            const auto now = std::chrono::steady_clock::now();
            const long long graceSec = kProbeSec << (deadRecycles < 4 ? deadRecycles : 4);
            if (usingTunnel && g_tunnelAlive && !g_tunnelUrl.empty()
                && std::chrono::duration_cast<std::chrono::seconds>(now - lastProbe).count() >= kProbeSec
                && std::chrono::duration_cast<std::chrono::seconds>(now - tunnelBorn).count() >= graceSec) {
                lastProbe = now;
                const int st = httpStatusPublic(g_tunnelUrl + "/vibeserver.json");
                if (!tunnelAnswerIsDead(st)) { probeFails = 0; deadRecycles = 0; }
                else {
                    ++probeFails;
                    std::fprintf(stderr, "[directory] own public address did not answer (%d of %d): %s — HTTP %d\n",
                                 probeFails, kProbeFails, g_tunnelUrl.c_str(), st);
                    if (probeFails >= kProbeFails) {
                        probeFails = 0; ++deadRecycles;
                        std::fprintf(stderr, "[directory] tunnel lives but its address is dead — replacing it "
                                     "(replacement %d)\n", deadRecycles);
                        { std::lock_guard<std::mutex> lk(g_mtx); g_error = "the public address stopped answering — reconnecting"; }
                        stopTunnel();
                        g_tunnelUrl.clear();
                        break;   // the next lap starts a new tunnel and publishes its hostname
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    // ★★★ RELEASE THE CLAIM. `apply()` starts a worker only if it can flip g_running false→true,
    //     so a worker that exits while leaving it TRUE makes every subsequent apply() a no-op —
    //     the listing is then dead for the life of the process and nothing says so. The exit paths
    //     above (an unset port during startup, a name not yet chosen) are exactly the ordinary
    //     early-startup states, so this is not a rare corner: it is the normal boot sequence.
    g_running = false;
    g_thread  = false;
    std::fprintf(stderr, "[directory] worker stopped\n");
}

}  // namespace

void setInternet(bool up) { g_netUp.store(up); }

void setStateDir(const std::string& dir) {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_stateDir = dir;
    }
    /* ★★★ EVERY PROCESS OF THIS SERVER CAN ANSWER THE DIRECTORY'S CHALLENGE (Stuart 12-20: "the M1 Air has dropped
     *  off the directory"). The key was loaded only by the process that runs this worker — the front door — but on the
     *  Mac each radio is its own process with its own port, and the Air's named tunnel (demo3) points at the RADIO's
     *  (48001). So the directory's verify reached a process with no key, vibeserver.json gave no dirProof, every
     *  publish came back "could not reach this address" and the listing expired. Each process now reads the saved
     *  key (directory.json, 0600, same data dir) every 5 s until there is one, then once a minute — the door may register
     *  after the radio has started, and a re-registration replaces the key. A 161-byte read; nothing sent anywhere. */
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            std::string have;
            for (;;) {
                std::string key;
                { std::lock_guard<std::mutex> lk(g_mtx); key = jsonStr(loadState(), "key"); }
                if (!key.empty() && key != have) { vibe::LocalSdrShim::setDirectoryKey(key); have = key; }
                std::this_thread::sleep_for(std::chrono::seconds(have.empty() ? 5 : 60));   // ★ quick until the door has registered
            }
        }).detach();
    });
}

void apply(const Settings& s) {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        // ★★ b101 a change the listing shows is published at once (the worker's wait loop reads g_kick)
        if (g_want.onTour != s.onTour || g_want.homeLocator != s.homeLocator || g_want.locator != s.locator || g_want.name != s.name)
            g_kick = true;
        g_want = s;
    }
    // ★★★ SAY WHAT WAS ASKED FOR. This whole subsystem was SILENT — not one log line — and
    //     `statusJson()` (the thing the comment above claims the setup page polls) is called by
    //     NOTHING in the tree, so a server that was refused by the directory, or never asked at
    //     all, looked identical to one that was listed. Two nights were spent guessing at state
    //     that the process knew all along and never said.
    std::fprintf(stderr, "[directory] apply: listed=%d port=%d name='%s' publicUrl='%s'\n",
                 s.listed ? 1 : 0, s.port, s.name.c_str(), s.publicUrl.c_str());
    if (!s.listed) { stop(); return; }
    if (g_running.exchange(true)) {
        // ★★ AND WHETHER IT ACTUALLY STARTED ONE. A worker that exits leaves g_running TRUE, so
        //    every later apply() returns here and the listing is dead for the life of the process
        //    with nothing said. g_thread tells us which of the two this is.
        std::fprintf(stderr, "[directory] apply: worker already claimed (thread alive=%d) \xe2\x80\x94 re-publishing now\n",
                     g_thread.load() ? 1 : 0);
        g_wakeNow = true;   // ★ b101 see g_wakeNow
        return;
    }
    std::fprintf(stderr, "[directory] apply: starting worker\n");
    std::thread(worker).detach();
}

void stop() {
    g_running = false;
    std::string id, key;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        const std::string state = loadState();
        id = jsonStr(state, "id"); key = jsonStr(state, "key");
    }
    // ★ Off means OFF: delist NOW so the public address is freed immediately, rather than leaving
    //   a listing to age out for a quarter of an hour after the owner said stop.
    if (!id.empty() && !key.empty())
        httpPost("/api/directory/delist", "{\"id\":\"" + esc(id) + "\",\"key\":\"" + esc(key) + "\"}");
    /* ★★★ THE FRIENDLY NAME SURVIVES A DELIST. The id and key are the directory's and go with the
     *     row; the slug is the address the owner has GIVEN OUT, and clearing it here meant the
     *     next listing derived a fresh one from the name — lenovoi5.vibeserver.vibesdr.net became
     *     stuey3d-lenovoi5 after one accidental unlist (Lenovo, 2026-09-15 21:38), and every link
     *     the owner had shared went 404. The slug is kept on its own and offered back on the next
     *     registration; the directory grants it if nobody has taken it meanwhile. */
    std::string slug;
    { std::lock_guard<std::mutex> lk(g_mtx); slug = jsonStr(loadState(), "slug"); }
    // ★ One atomic replace, not remove-then-write: a cut between the two lost the friendly name.
    if (!slug.empty()) saveState("", "", slug, 0); else clearState();
    stopTunnel();
    std::lock_guard<std::mutex> lk(g_mtx);
    g_listed = false; g_address.clear(); g_tunnelUrl.clear(); g_error.clear(); g_onTour = -1;
}

std::string statusJson() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return std::string("{\"running\":") + (g_running ? "true" : "false")
         + ",\"listed\":" + (g_listed ? "true" : "false")
         + ",\"address\":\"" + esc(g_address) + "\""
         + ",\"tunnelUrl\":\"" + esc(g_tunnelUrl) + "\""
         + ",\"error\":\"" + esc(g_error) + "\""
         // ★★ The owner's own address and whether it also has the vibesdr.net one, so the setup page can say where an
         //    opted-out listing points (it has no `address` then) rather than "registering…" for ever.
         + ",\"publicUrl\":\"" + esc(g_want.publicUrl) + "\""
         + ",\"alias\":" + (g_want.publicUrl.empty() || g_want.alias ? "true" : "false")
         // ★★ b101 whether the listing reads On tour now (null: the directory has not said — an older one, or not listed)
         + ",\"onTour\":" + (g_onTour < 0 ? "null" : g_onTour ? "true" : "false")
         + ",\"internet\":" + (g_netUp.load() ? "true" : "false") + "}";
}

}  // namespace vibedir
