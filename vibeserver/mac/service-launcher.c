/* ★★★ VIBESERVER AS A SERVICE (Stuart 12-08, built 12-12): "all I am is one macOS update Welcome Screen away from a stuck
 * server and crawling under a desk". The app's login item only runs once someone has logged in; after a macOS update the
 * Mac can sit at a welcome / Setup Assistant screen with nobody logged in, and the server stays off the air.
 *
 * This is the LaunchDaemon's program (Contents/Library/LaunchDaemons/com.stuey3d.vibeserver.service.plist, registered by
 * the app's "Run as a service" switch through SMAppService.daemon). launchd starts it at BOOT, before any login, as root;
 * it does three things and then BECOMES the engine (exec, so launchd watches the engine itself and KeepAlive restarts it
 * after a crash):
 *   1. finds the user who switched the service on — the app writes a marker file in that user's own VibeServer folder
 *      (~/Library/Application Support/VibeServer/run-as-service) before registering, and deletes it when switched off;
 *   2. drops to that user (never runs the engine as root) with their HOME, so the engine reads the SAME config, store,
 *      gallery and logs the app's engine does — VIBESERVER_CONFIG points at that config, exactly as the app sets it;
 *   3. sends the engine's output to ~/Library/Logs/VibeServer/engine.log (the app's engine logs to a pipe; a service with
 *      no log could not be diagnosed — the previous log is kept as engine.1.log).
 * No marker (switched off while starting, or a marker deleted by hand): it waits quietly and runs nothing — KeepAlive
 * would otherwise restart an exiting program every 10 s for ever.
 * ★ The engine is started with NO arguments — the front door — as the app and systemd do. No VIBESERVER_PARENT_PID: the
 *   front door must not watch for an app that is not its parent here.
 * ★ FileVault ON keeps the disk locked until someone logs in; then nothing of ours can run early. The switch says so. */
#include <glob.h>
#include <time.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <mach-o/dyld.h>
#include <libgen.h>
#include <signal.h>
#include <sys/wait.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

/* ★★ THE MAC MUST NOT SLEEP UNDER A SERVICE. Logged in, Amphetamine and the app keep it awake; at a welcome screen
 *  neither runs, and a Mac set to sleep after a minute idle (the Air is) would start the server and then sleep. So this
 *  program stays as the engine's PARENT, holding "no idle system sleep" for as long as the engine runs, passing launchd's
 *  stop on to it and exiting with its status (KeepAlive restarts the pair). Idle sleep only: closing a lid still sleeps
 *  a laptop, as it does today. */
static volatile pid_t g_child = 0;
static volatile sig_atomic_t g_stopping = 0;
static void forward(int sig) { if (sig == SIGTERM || sig == SIGINT) g_stopping = 1; if (g_child > 0) kill(g_child, sig); }

/* ★★★ 12-12 NO SLEEP WITH THE LID CLOSED EITHER (Stuart 12-12: "if we can make vibeserver run without amphetamine that
 *  would be great"). The idle-sleep assertion does not stop LID-CLOSE sleep, and Amphetamine (which did, on the Air) does
 *  not run before login — so at a post-update welcome screen with the lid shut the Mac would sleep under the service.
 *  `pmset -a disablesleep 1` (what Amphetamine's closed-display mode leans on) is set as root while the service serves and
 *  put back to 0 only when the service is STOPPED (switched off, shutdown) — never on an engine crash, whose restart 10 s
 *  later must not find the Mac asleep. Killed outright, the flag stays until the next start / switch-off sets it again. */
static void sleepDisabled(int on) {
    pid_t p = fork();
    if (p == 0) {
        execl("/usr/bin/pmset", "pmset", "-a", "disablesleep", on ? "1" : "0", (char*)NULL);
        _exit(127);
    }
    if (p > 0) { int st; while (waitpid(p, &st, 0) < 0) { } }
}

#define MARKER_GLOB "/Users/*/Library/Application Support/VibeServer/run-as-service"

static void say(const char* s) { fprintf(stderr, "vibeserver-service: %s\n", s); }

int main(void) {
    /* The engine sits beside us in Contents/MacOS. */
    char self[PATH_MAX], real[PATH_MAX], engine[PATH_MAX];
    uint32_t sz = sizeof self;
    if (_NSGetExecutablePath(self, &sz) != 0 || !realpath(self, real)) { say("cannot find myself"); return 1; }
    snprintf(engine, sizeof engine, "%s/vibeserver-engine", dirname(real));
    if (access(engine, X_OK) != 0) { say("no vibeserver-engine beside me"); return 1; }

    for (;;) {
        /* The newest marker owned by an ordinary user, inside that user's own home. */
        glob_t g; memset(&g, 0, sizeof g);
        const char* best = NULL; time_t bestT = 0; uid_t bestUid = 0;
        if (glob(MARKER_GLOB, 0, NULL, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc; i++) {
                struct stat st;
                if (lstat(g.gl_pathv[i], &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid == 0) continue;
                struct passwd* pw = getpwuid(st.st_uid);
                if (!pw || !pw->pw_dir) continue;
                size_t n = strlen(pw->pw_dir);
                if (strncmp(g.gl_pathv[i], pw->pw_dir, n) != 0 || g.gl_pathv[i][n] != '/') continue;
                if (!best || st.st_mtime > bestT) { best = g.gl_pathv[i]; bestT = st.st_mtime; bestUid = st.st_uid; }
            }
        }
        if (!best) { globfree(&g); sleep(30); continue; }

        struct passwd* pw = getpwuid(bestUid);
        if (!pw) { globfree(&g); sleep(30); continue; }
        char home[PATH_MAX], user[256], cfg[PATH_MAX], logDir[PATH_MAX], logF[PATH_MAX], logOld[PATH_MAX], upd[PATH_MAX];
        snprintf(home, sizeof home, "%s", pw->pw_dir);
        snprintf(user, sizeof user, "%s", pw->pw_name);
        const gid_t gid = pw->pw_gid;
        /* The marker's one optional line: updateDir=<the app's update folder> (VIBESERVER_APP_UPDATE_DIR) */
        upd[0] = 0;
        FILE* f = fopen(best, "r");
        if (f) {
            char line[PATH_MAX + 16];
            while (fgets(line, sizeof line, f)) {
                line[strcspn(line, "\r\n")] = 0;
                if (strncmp(line, "updateDir=", 10) == 0) snprintf(upd, sizeof upd, "%s", line + 10);
            }
            fclose(f);
        }
        globfree(&g);

        /* The parent: hold the assertion, wait for the engine, hand on launchd's signals. */
        pid_t pid = fork();
        if (pid < 0) { say("fork failed"); sleep(10); return 1; }
        if (pid > 0) {
            g_child = pid;
            signal(SIGTERM, forward); signal(SIGINT, forward); signal(SIGHUP, forward);
            sleepDisabled(1);
            IOPMAssertionID aid = 0;
            IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                                        CFSTR("VibeServer is serving (run as a service)"), &aid);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0) { /* EINTR from a forwarded signal: keep waiting */ }
            if (aid) IOPMAssertionRelease(aid);
            if (g_stopping) sleepDisabled(0);   // ★ stopped on purpose: the Mac may sleep again; a crash keeps it awake
            return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        }
        if (initgroups(user, (int)gid) != 0 || setgid(gid) != 0 || setuid(bestUid) != 0 || setuid(0) == 0) {
            say("could not become the owning user — not running the engine as root");
            sleep(30); return 1;
        }
        snprintf(cfg, sizeof cfg, "%s/Library/Application Support/VibeServer/config.json", home);
        snprintf(logDir, sizeof logDir, "%s/Library/Logs/VibeServer", home);
        snprintf(logF, sizeof logF, "%s/engine.log", logDir);
        snprintf(logOld, sizeof logOld, "%s/engine.1.log", logDir);
        mkdir(logDir, 0755);
        rename(logF, logOld);
        int fd = open(logF, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, 0); if (nul > 0) close(nul); }

        setenv("HOME", home, 1); setenv("USER", user, 1); setenv("LOGNAME", user, 1);
        setenv("PATH", "/usr/bin:/bin:/usr/sbin:/sbin", 1);
        setenv("VIBESERVER_CONFIG", cfg, 1);
        setenv("VIBESERVER_SERVICE", "1", 1);
        if (upd[0]) setenv("VIBESERVER_APP_UPDATE_DIR", upd, 1);
        unsetenv("VIBESERVER_PARENT_PID");
        if (chdir(home) != 0) { /* not fatal */ }
        fprintf(stderr, "vibeserver-service: starting the engine as %s (config %s)\n", user, cfg);
        fflush(stderr);
        char* argv[] = { engine, NULL };
        execv(engine, argv);
        say("could not start the engine");
        return 1;
    }
}
