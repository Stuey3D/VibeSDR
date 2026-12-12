// mac_app_update.h — ★★★ b101 THE MAC APP UPDATES ITSELF FROM THE ADMIN PAGE (Stuart 12-01: "allow the mac app to be
// updated via the admin menu remotely").
//
// The admin page's MAINTENANCE section already has CHECK FOR UPDATES and UPDATE VIBESERVER; on Linux they write a
// request that a root helper (apt) acts on. On a Mac the thing to update is the APP — VibeServer.app — and only the app
// can replace itself and start again. So the server's side here is deliberately tiny and the same in both modes:
//   • VibeServer Simple runs the core IN the app (vs_start → VsConfig.appUpdateDir);
//   • VibeServer Full runs this binary as a CHILD of the app (env VIBESERVER_APP_UPDATE_DIR, inherited by every radio).
// Either way the admin route (already behind the admin proof — the same gate as every maintenance action) writes ONE
// WORD, "update-check" or "update", to <dir>/request; the app watches that directory and does the work; the app writes
// what it is doing to <dir>/log (ending "__VIBESERVER_DONE__<code>", the Linux helper's own convention, so the page
// follows it with no new code) and what it found to <dir>/offer.json (shown as the admin status's `updates`).
// ★★ WHY A FILE AND NOT A SOCKET: the directory is the app's own, created 0700 — only a process running as this user can
//    put a request there, and a request is a NAME from a fixed list, never a command or a URL. The download address,
//    the checks and the swap are all the app's; nothing the page sends reaches them.
#pragma once
#include "local_sdr_shim.h"
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace vibemacupd {

/** Read a small file we expect to be ours: a regular file, not a link. Bounded (tail `cap` bytes). */
inline bool readOwn(const std::string& path, std::string& out, size_t cap = 16 * 1024) {
    out.clear();
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::getuid()) { ::close(fd); return false; }
    off_t len = st.st_size, from = 0;
    if ((size_t)len > cap) { from = len - (off_t)cap; len = (off_t)cap; }
    out.resize((size_t)len);
    const ssize_t got = ::pread(fd, &out[0], (size_t)len, from);
    ::close(fd);
    out.resize(got > 0 ? (size_t)got : 0);
    return true;
}

/** Offer CHECK FOR UPDATES and UPDATE VIBESERVER, carried out by the Mac app watching `dir`. */
inline void install(const std::string& dir) {
    using vibe::LocalSdrShim;
    LocalSdrShim::setMaintenanceActions("update-check,update,beta-on,beta-off");   // ★ 12-12 + RECEIVE BETA UPDATES
    LocalSdrShim::setAdminActionHandler([dir](const std::string& action, std::string& err) -> bool {
        if (action != "update-check" && action != "update" && action != "beta-on" && action != "beta-off") {
            err = "unknown action: " + action; return false;
        }
        const std::string req = dir + "/request", tmp = dir + "/request.tmp";
        struct stat st{};
        if (::lstat(req.c_str(), &st) == 0) { err = "the app has not picked up the last request yet"; return false; }
        ::unlink(tmp.c_str());
        const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) { err = "could not write the update request (is the app running?)"; return false; }
        const bool w = ::write(fd, action.data(), action.size()) == (ssize_t)action.size();
        ::close(fd);
        // ★ Rename, so the app can never read half a word. The previous run's log goes now, so the page's first poll is
        //   "waiting", never the old run's finished text (the Linux 2026-09-10 lesson).
        if (!w || ::rename(tmp.c_str(), req.c_str()) != 0) { ::unlink(tmp.c_str()); err = "could not submit the update request"; return false; }
        ::unlink((dir + "/log").c_str());
        std::printf("VibeServer: app update '%s' requested\n", action.c_str());
        return true;
    });
    LocalSdrShim::setAdminLogHandler([dir](std::string& text, bool& running, int& exitCode) {
        text.clear(); running = false; exitCode = 0;
        struct stat rq{};
        if (::lstat((dir + "/request").c_str(), &rq) == 0) {
            // ★ Bounded: an app that never picks it up must not leave the page saying "waiting" for ever.
            if (std::time(nullptr) - (std::time_t)rq.st_mtime > 30) {
                text = "VibeServer (the Mac app) has not picked up the request after 30 seconds — is it still running?";
                exitCode = 1; return;
            }
            text = "Waiting for the VibeServer app to pick this up…"; running = true; return;
        }
        if (!readOwn(dir + "/log", text)) return;
        const std::string kDone = "__VIBESERVER_DONE__";
        const size_t at = text.rfind(kDone);
        if (at == std::string::npos) { running = !text.empty(); return; }
        exitCode = std::atoi(text.c_str() + at + kDone.size());
        text.erase(at);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    });
    // ★ What the app last found — {"app":"mac","installed":…,"offer":"stable"|"none"|"",…} — for the line under the buttons.
    LocalSdrShim::setUpdateOfferHandler([dir]() -> std::string {
        std::string j;
        if (!readOwn(dir + "/offer.json", j, 2048)) return "";
        while (!j.empty() && (j.back() == '\n' || j.back() == ' ')) j.pop_back();
        return (!j.empty() && j.front() == '{' && j.back() == '}') ? j : std::string();
    });
}

}  // namespace vibemacupd
