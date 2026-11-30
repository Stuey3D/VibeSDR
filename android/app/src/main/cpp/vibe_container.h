// ★★ V12 IS THIS SERVER RUNNING IN A CONTAINER? (Docker, Podman — vibeserver/docker, docs/v12/DOCKER.md, 2026-11-30)
//
// ★★★ WHY IT MATTERS: a container shares the HOST's kernel and machine. The CPU governor (sysfs is read-only in
//     there), reboot and power-off are the host's to set — so the setup page says "set by the host" instead of
//     offering a governor that would silently do nothing, and the admin page offers no Reboot / Power off
//     (AGENTS.md: never a control whose every use is a no-op).
// ★ Three answers, any one is enough: the image says so (VIBESERVER_CONTAINER, set by vibeserver/docker/Dockerfile —
//   the one we control), Docker's /.dockerenv, Podman's /run/.containerenv. Not the cgroup path: under cgroup v2 a
//   container's /proc/self/cgroup is just "0::/", the same as a host's.
// ★ Read once. Linux only — everywhere else it is false.
#pragma once

#include <cstdlib>
#if defined(__linux__) && !defined(__ANDROID__)
#include <unistd.h>
#endif

inline bool vibeInContainer() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool in = [] {
        const char* e = std::getenv("VIBESERVER_CONTAINER");
        if (e && *e && !(e[0] == '0' && e[1] == 0)) return true;
        return ::access("/.dockerenv", F_OK) == 0 || ::access("/run/.containerenv", F_OK) == 0;
    }();
    return in;
#else
    return false;
#endif
}
