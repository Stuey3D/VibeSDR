// tui.cpp — the ONLY two things a terminal is still for: first-run, and getting back in.
//
// ★★★ WHAT THIS USED TO BE, AND WHY IT ISN'T. This was "the macOS menu bar over SSH": 26 fields in
// five sections, scrolling inside an 80x24 window. Stuart, 2026-08-04:
//     "TUI is literally just used to get the server running, I found it too unintuitive and not
//      very easy to use. Bare minimum in here to get the server displaying in a real browser, then
//      all the config is done in the browser with a proper visual page."
// So the "one config schema, THREE editors" rule is now TWO editors: the browser (everything) and
// the macOS menu bar (the Mac product). ★ A list of every option is not a design — that is exactly
// what made this screen unusable, and re-adding fields here is how it grows back.
//
// ★★ THE RULE FOR THIS FILE: if a setting can be reached from the browser, it does NOT belong
// here. This screen is credentials and recovery only.
//
// ★★★ THE TUI IS NOT THE SERVER. systemd owns the daemon's lifetime; closing the SSH session must
// never stop the radio. This only edits config and asks systemd to restart.

#include <locale.h>
#include <ncurses.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>      // ★ isdigit — PINs are digits only

#include "vibeserver_config.h"
#include "radios.h"
#include "usrp_source.h"   // ★ V12: compiledIn() — whether this build names the USRP at all
#include "vibeserver_api.h"

namespace {

/** ★★ THE SAME FILE THE SERVER READS, INCLUDING THE OVERRIDE. This was hard-coded while the
 *  server honoured $VIBESERVER_CONFIG, so the two could edit different files while both believing
 *  they were editing "the" config — and a setting changed here would simply never appear. It also
 *  made the setup screens untestable without touching a live receiver's real configuration. */
static const std::string& confPath() {
    static const std::string p = [] {
        const char* e = getenv("VIBESERVER_CONFIG");
        return (e && *e) ? std::string(e) : std::string("/etc/vibeserver/config.json");
    }();
    return p;
}
#define CONF (confPath().c_str())

std::string run(const char* cmd) {
    std::string out; char buf[256];
    FILE* f = popen(cmd, "r");
    if (!f) return out;
    while (fgets(buf, sizeof buf, f)) out += buf;
    pclose(f);
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

std::string svcState()  { return run("systemctl is-active vibeserver 2>/dev/null"); }

/** ★★★ RESTART THE SERVICE — IF THERE IS ONE. Returns false when there is not.
 *
 *  Five screens told the user "server restarted" after firing `systemctl restart` at a machine
 *  with no systemd, where it does nothing at all. Changing your admin password and being told the
 *  server picked it up, when no server is even running, is worse than an error: it is a screen
 *  that lies, and the user believes it and goes looking elsewhere.
 *
 *  ★ Callers append restartNote() so the message matches what actually happened. */
bool svcRestart() {
    if (svcState().empty()) return false;
    run("sudo systemctl restart vibeserver 2>&1");
    return true;
}
const char* restartNote(bool restarted) {
    return restarted ? " Server restarted."
                     : " Restart it yourself to pick it up (vibeserver --serve).";
}
/** ★★★ ASK THE DRIVER, NOT `lsusb`.
 *
 *  This used to shell out to `lsusb` and grep for likely-looking vendor strings. Two ways that
 *  lied, and both were reported on the same evening:
 *
 *  ★★ `lsusb` LIVES IN usbutils, WHICH WE DO NOT DEPEND ON. On a minimal Debian or Ubuntu the
 *     command simply does not exist, `run()` returns empty, and the wizard says "No radio
 *     detected" — while `vibeserver --device 0` opens the very same dongle and runs perfectly,
 *     because THAT path asks librtlsdr. A setup screen that contradicts the working server sends
 *     the user hunting through udev rules and USB cables for a fault that is not there.
 *  ★ And grepping vendor strings can only ever guess. A device we cannot open still matches
 *    'realtek'; a device we CAN open under an unfamiliar name does not.
 *
 *  vs_device_count()/vs_device_name() are the same enumeration the server itself starts from, so
 *  this screen now agrees with it by construction — including RSPs and Airspy HF+s, which lsusb
 *  matching handled only by luck. */
std::string radioLine() {
    // ★ FIRST CHOICE: the driver, because it is the same enumeration the server starts from and
    //   it names the radio properly ("RTLSDRBlog Blog V4", not a USB ID).
    if (vs_device_count() > 0) {
        const char* n = vs_device_name(0);
        return (n && *n) ? std::string(n) : std::string("SDR");
    }
    // ★★★ SECOND CHOICE, AND NOT REDUNDANT — the two methods fail in OPPOSITE situations, which is
    //     exactly why neither can be trusted alone. Measured, both on the same evening:
    //
    //     · The DRIVER misses an SDRplay whose API is busy or still letting go. deviceCount()
    //       gives up after 2 s, and sdrplay_api's open waits on a SYSTEM-WIDE lock, so seconds
    //       after stopping the service it still reported nothing with an RSP1B plugged in.
    //     · `lsusb` misses everything on a machine without usbutils, which we do not depend on —
    //       that is the fault that had a user hunting through udev rules while
    //       `vibeserver --device 0` ran the same dongle perfectly.
    //
    //  ★ So: ask the driver, and if it says nothing, ask the USB bus before believing it. A false
    //    "no radio" is the single most expensive thing this screen can say — it sends people
    //    looking for a hardware fault that is not there.
    // ★ HackRF (1d50:6089) and Airspy R2/Mini (1d50:60a1) by ID as well as by name: both sit
    //   under the OpenMoko vendor ID, and an old usb.ids may not name either.
    // ★ V12: and an Ettus USRP B2xx (2500:0020-0023, NI 3923:7813/7814) — only where this build drives one.
    if (vibe::UsrpSource::compiledIn())
        return run("lsusb 2>/dev/null | grep -iE 'airspy|sdrplay|rtl|realtek|1df7|hackrf|1d50:6089|1d50:60a1|ettus|2500:002[0-3]|3923:781[34]' "
                   "| sed 's/.*ID [0-9a-f:]* //' | head -1");
    return run("lsusb 2>/dev/null | grep -iE 'airspy|sdrplay|rtl|realtek|1df7|hackrf|1d50:6089|1d50:60a1' "
               "| sed 's/.*ID [0-9a-f:]* //' | head -1");
}
std::string myIp() { return run("hostname -I 2>/dev/null | awk '{print $1}'"); }

/** ★★ THE PORT THE SERVICE IS ACTUALLY ON — and not somebody else's.
 *  A bare `ss` scan returns the FIRST listening socket on the box, which on a Pi you have just
 *  SSH'd into is port 22: the screen then cheerfully told you to point a browser at your own SSH
 *  daemon. Look only inside the range VibeServer picks from. Never report a port we cannot
 *  attribute to ourselves. (Kept verbatim from the old screen — the reasoning has not changed.) */
std::string listenPort() {
    std::string p = run("ss -tln 2>/dev/null | grep -oE ':(4800[0-9]|480[1-4][0-9])\\b' "
                        "| head -1 | tr -d ':'");
    return p.empty() ? std::string("48000") : p;
}

/** ★★★ READ IT THROUGH sudo, BECAUSE WE CANNOT READ IT DIRECTLY.
 *  config.json is 0600 and owned by the SERVICE user; the TUI runs as a human. A plain fopen()
 *  therefore fails exactly as it would on a missing file — and that is a DATA-LOSS bug, not a
 *  cosmetic one: the screen concluded "not set up yet", offered the first-run wizard, and
 *  finishing it would have overwritten a working server's entire configuration. Caught on the Pi
 *  demo, 2026-08-05, where it cheerfully offered to set up an already-configured receiver.
 *  ★★ Returns: 1 = read and parsed, 0 = genuinely absent, -1 = EXISTS BUT UNREADABLE.
 *     The caller must treat -1 as "do not touch anything", because the one thing worse than
 *     refusing to help is destroying the config we were asked to recover. */
int loadConfigViaSudo(vsconfig::Config& cfg, std::string& err) {
    if (run(("test -e " + std::string(CONF) + " && echo yes").c_str()) != "yes") return 0;
    const std::string j = run(("sudo cat " + std::string(CONF) + " 2>/dev/null").c_str());
    if (j.empty()) { err = "cannot read " + std::string(CONF) + " (need sudo)"; return -1; }
    if (!vsconfig::fromJson(j, cfg, err)) return -1;
    return 1;
}

/** Save via a temp file and `sudo install`, because the TUI runs as a human and the config belongs
 *  to the service user. ★ 0600: it holds the admin password and the PIN in clear. */
bool saveConfig(const vsconfig::Config& c, std::string& err) {
    char tmp[] = "/tmp/vibeserver-config.XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) { err = "could not create a temporary file"; return false; }
    const std::string j = vsconfig::toJson(c);
    if (write(fd, j.data(), j.size()) != (ssize_t)j.size()) {
        close(fd); unlink(tmp); err = "short write"; return false;
    }
    close(fd);
    std::string cmd = std::string("sudo install -o vibeserver -g vibeserver -m600 ")
                    + tmp + " " + CONF + " 2>&1";
    std::string out = run(cmd.c_str());
    unlink(tmp);
    if (!out.empty()) { err = out; return false; }
    return true;
}


/** The whole machine, radios and all. ★ Reads today's single-radio file too — see loadServer. */
int loadServerViaSudo(vsconfig::ServerConfig& cfg, std::string& err) {
    if (run(("test -e " + std::string(CONF) + " && echo yes").c_str()) != "yes") return 0;
    const std::string j = run(("sudo cat " + std::string(CONF) + " 2>/dev/null").c_str());
    if (j.empty()) { err = "cannot read " + std::string(CONF) + " (need sudo)"; return -1; }
    if (!vsconfig::fromJson(j, cfg, err)) return -1;
    return 1;
}

bool saveServerConfig(const vsconfig::ServerConfig& c, std::string& err) {
    char tmp[] = "/tmp/vibeserver-config.XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) { err = "could not create a temporary file"; return false; }
    const std::string j = vsconfig::toJson(c);
    if (write(fd, j.data(), j.size()) != (ssize_t)j.size()) {
        close(fd); unlink(tmp); err = "short write"; return false;
    }
    close(fd);
    const std::string cmd = std::string("sudo install -o vibeserver -g vibeserver -m600 ")
                          + tmp + " " + CONF + " 2>&1";
    const std::string out = run(cmd.c_str());
    unlink(tmp);
    if (!out.empty()) { err = out; return false; }
    return true;
}

/** ★★★ RE-READ, MUTATE, WRITE — NEVER write back the copy loaded when the TUI opened.
 *  The TUI used to be the only thing that wrote config.json, so holding a copy for the life of the
 *  screen was safe. It is not any more: the SERVER now writes it too, whenever an admin changes
 *  the gain from the client (see the persist handler in main.cpp). So a TUI left open while
 *  someone sets the gain, followed by a password reset here, would write back the stale copy and
 *  silently revert the gain — a read-modify-write race with a second writer that did not exist
 *  when this was written.
 *  ★★ The same lesson the live-persist path learned from the other side: a change to ONE field
 *     must not carry an opinion about every other field. Patch, do not overwrite.
 *  ★ have < 0 (exists but unreadable) refuses, exactly as at startup — the one thing worse than
 *    failing to help is destroying the config we were asked to recover. */
bool updateConfig(vsconfig::Config& cfg, const std::function<void(vsconfig::Config&)>& mutate,
                  std::string& err) {
    vsconfig::Config fresh;
    const int have = loadConfigViaSudo(fresh, err);
    if (have < 0) return false;
    if (have == 0) fresh = cfg;          // nothing on disk yet: our copy is the only truth there is
    mutate(fresh);
    if (!saveConfig(fresh, err)) return false;
    cfg = fresh;                          // keep the screen showing what is actually stored
    return true;
}

// ── Small input helpers ──────────────────────────────────────────────────────
void centreLine(int row, const char* s) { mvprintw(row, 2, "%s", s); }

/** One prompt, echoed or masked. Returns false if the user pressed Esc. */
bool prompt(int row, const char* label, std::string& value, bool mask, const char* help) {
    while (true) {
        move(row, 0); clrtoeol();
        move(row + 1, 0); clrtoeol();
        attron(A_BOLD); mvprintw(row, 2, "%s", label); attroff(A_BOLD);
        std::string shown = mask ? std::string(value.size(), '*') : value;
        mvprintw(row, 24, "%s_", shown.c_str());
        if (help) { attron(COLOR_PAIR(4)); mvprintw(row + 1, 4, "%s", help); attroff(COLOR_PAIR(4)); }
        refresh();
        int c = getch();
        if (c == 27) return false;
        if (c == '\n' || c == KEY_ENTER) return true;
        if (c == KEY_BACKSPACE || c == 127 || c == 8) { if (!value.empty()) value.pop_back(); continue; }
        if (c >= 32 && c < 127) value += (char)c;
    }
}

void header(const char* subtitle) {
    erase();
    attron(A_BOLD); mvprintw(0, 2, "VibeSDR  ·  VibeServer"); attroff(A_BOLD);
    attron(COLOR_PAIR(4)); mvprintw(1, 2, "%s", subtitle); attroff(COLOR_PAIR(4));
    mvprintw(2, 2, "----------------------------------------------------------------");
}

void message(int row, int pair, const char* s) {
    attron(COLOR_PAIR(pair)); mvprintw(row, 2, "%s", s); attroff(COLOR_PAIR(pair));
}

// ── 1. THE FIRST-RUN WIZARD ──────────────────────────────────────────────────
// ★★★ THREE QUESTIONS, ONE SCREEN EACH, AND NOTHING ELSE. Everything the old screen asked for —
// name, place, locator, frequency, rate, gain, limits, notches — moved to the browser. What is
// left is what a browser cannot be reached without.
//
// ★★ THE NAME IS DELIBERATELY NOT ASKED HERE. It was, in the first draft. But mDNS stays off until
// setup completes, so nothing needs a name until the browser page — and the URL this prints is an
// IP ADDRESS, which works with no name at all. Asking here and editing there is the two-editors
// drift this whole change exists to kill. The browser owns the name.
bool runWizard(vsconfig::Config& cfg, std::vector<vibe::DetectedRadio>& radios,
               std::vector<bool>& serve) {
    // ── Step 1: which radios to serve ────────────────────────────────────────
    // ★★★ ALL OF THEM, TICKED, BY DEFAULT. Someone who plugged three radios in wants three
    //     receivers; making them opt each one in would be asking a question they have already
    //     answered with their hands. Space unticks the odd one out — the dongle that is on loan to
    //     another program, or the one they have not decided about yet.
    // ★★ AND THIS IS ONLY HALF THE GATE. Ticking a radio here says "serve this"; it still has to be
    //    configured in its own tab in the browser before it goes on air. The two are separate on
    //    purpose — see briefs/BRIEF-multi-radio.md.
    int cursor = 0;
    while (true) {
        header("First-time setup  ·  step 1 of 3");
        radios = vibe::detectRadios();
        if (serve.size() != radios.size()) serve.assign(radios.size(), true);

        if (radios.empty()) {
            /* ★★★ 103-2 A TEF6686 OWNER MUST GET PAST THIS (Stuart 12-07, Listen Amateur: a Pi with only a TEF sat on "No
             *  radio detected" for good). A TEF is ADDED in the browser, never detected — its CH340 serial port could be
             *  anything (vibe_setup_page.h "+ ADD A TEF6686 RECEIVER") — so this screen could never see it, and it refused
             *  to go on. Where a USB serial port exists, `t` carries on with no SDR ticked: the password and the service as
             *  usual, then the browser's Setup page adds the TEF (a server with no radio ready shows SERVER ADMIN). */
            std::string serialPort;
            for (const char* pat : { "/dev/ttyUSB", "/dev/ttyACM" })
                for (int n = 0; n < 8 && serialPort.empty(); n++) {
                    const std::string dev = std::string(pat) + std::to_string(n);
                    if (::access(dev.c_str(), F_OK) == 0) serialPort = dev;
                }
            message(4, 2, "No radio detected.");
            mvprintw(6, 2, "Plug an SDR into this machine, then press  r  to look again.");
            // ★ V12: the USRP is named only where this build can drive one (amd64 / arm64) — never offered on a Pi 2.
            mvprintw(7, 2, vibe::UsrpSource::compiledIn()
                ? "Supported: RTL-SDR, Airspy HF+, Airspy R2/Mini, SDRplay RSP, HackRF, Ettus USRP B2xx (experimental)."
                : "Supported: RTL-SDR, Airspy HF+, Airspy R2/Mini, SDRplay RSP, HackRF.");
            mvprintw(8, 2, "A TEF6686 receiver is not detected here: it is added in the browser's Setup page.");
            if (!serialPort.empty()) {
                attron(COLOR_PAIR(1));
                mvprintw(10, 2, "USB serial port found: %s — a TEF6686?  Press  t  to carry on and add it in the browser.", serialPort.c_str());
                attroff(COLOR_PAIR(1));
            }
            attron(A_BOLD);
            mvprintw(12, 2, serialPort.empty() ? "r = look again    q = quit" : "t = carry on (TEF6686)    r = look again    q = quit");
            attroff(A_BOLD);
            refresh();
            int c = getch();
            if (c == 'q') return false;
            if ((c == 't' || c == 'T') && !serialPort.empty()) { serve.clear(); break; }   // ★ no SDR; the TEF is added in the browser
            continue;                      // ★ Never proceed to a server that cannot receive.
        }

        message(4, 1, radios.size() == 1 ? "Radio found:" : "Radios found:");
        int row = 6;
        for (size_t i = 0; i < radios.size(); i++) {
            const bool here = ((int)i == cursor);
            // ★ THE SERIAL ONLY WHEN IT ADDS SOMETHING. The Airspy's own name already ends with
            //   it ("Airspy HF+ (DD52B980BE4946DA)"), so a fixed serial column printed it twice —
            //   and collided with any name longer than the column was wide.
            std::string line = radios[i].name;
            if (!radios[i].serial.empty() &&
                line.find(radios[i].serial) == std::string::npos)
                line += "   " + radios[i].serial;
            if (here) attron(A_REVERSE);
            mvprintw(row, 2, " [%c] %-60s", serve[i] ? 'x' : ' ', line.c_str());
            if (here) attroff(A_REVERSE);
            row++;
        }
        row++;
        attron(COLOR_PAIR(4));
        if (radios.size() > 1) {
            mvprintw(row++, 2, "Each ticked radio becomes its own receiver, with its own settings.");
            mvprintw(row++, 2, "You will set each one up in the browser afterwards.");
        } else {
            mvprintw(row++, 2, "This is the receiver VibeServer will serve.");
        }
        // ★★ RTL dongles ship with the SAME serial, and two of them are then indistinguishable —
        //    so settings would follow the wrong radio. Say so HERE, where the owner can still act,
        //    rather than letting them discover it when their locked frequency range moves.
        if (vibe::serialsCollide(radios)) {
            row++;
            attron(COLOR_PAIR(2));
            mvprintw(row++, 2, "Two radios report the same serial number, so they cannot be told apart.");
            attroff(COLOR_PAIR(2));
            mvprintw(row++, 2, "Give one a new one:  vibeserver --set-rtl-serial <number> <serial>");
        }
        attroff(COLOR_PAIR(4));

        int ticked = 0;
        for (bool b : serve) if (b) ticked++;
        row++;
        attron(A_BOLD);
        mvprintw(row, 2, radios.size() > 1 ? "Space = serve / do not serve    Enter = continue    r = look again    q = quit"
                                           : "Enter = continue    r = look again    q = quit");
        attroff(A_BOLD);
        if (ticked == 0) {
            attron(COLOR_PAIR(2));
            mvprintw(row + 1, 2, "Tick at least one radio — a server with none cannot receive anything.");
            attroff(COLOR_PAIR(2));
        }
        refresh();

        const int c = getch();
        if (c == 'q') return false;
        if (c == 'r') { serve.clear(); continue; }
        if (c == KEY_UP   && cursor > 0) cursor--;
        if (c == KEY_DOWN && cursor + 1 < (int)radios.size()) cursor++;
        if (c == ' ' && cursor < (int)serve.size()) serve[cursor] = !serve[cursor];
        if ((c == '\n' || c == KEY_ENTER) && ticked > 0) break;
    }

    // ── Step 2: the admin password — MANDATORY ───────────────────────────────
    // ★★★ There is no way to skip this, and that is a CHANGE. It used to be optional, and blank
    // meant nothing was protected. But this password is now what unlocks the browser setup page,
    // so a blank one would leave that page — and the whole radio — open to anyone who can reach
    // the machine.
    while (true) {
        header("First-time setup  ·  step 2 of 3");
        mvprintw(4, 2, "Choose an admin password.");
        attron(COLOR_PAIR(4));
        mvprintw(5, 2, "You will need it to finish setup in a browser, and to change");
        mvprintw(6, 2, "settings later. It also protects things that can DAMAGE the radio:");
        mvprintw(7, 2, "bias-T, direct sampling and calibration.");
        attroff(COLOR_PAIR(4));
        std::string a, b;
        if (!prompt(9,  "Password", a, true, "At least 6 characters.")) continue;
        if (a.size() < 6) { message(13, 2, "Too short — at least 6 characters."); getch(); continue; }
        if (!prompt(11, "Type it again", b, true, nullptr)) continue;
        if (a != b) { message(13, 2, "Those did not match. Try again."); getch(); continue; }
        cfg.adminPass = a;
        break;
    }

    // ── Step 3: the PIN — optional ───────────────────────────────────────────
    {
        header("First-time setup  ·  step 3 of 3");
        /* ★★ SAY WHICH PIN THIS IS, now that there are two kinds. This one covers EVERY radio on
         *  the machine; a single radio can also carry its own, set from the setup page, and either
         *  key then opens it. Before per-radio PINs existed "a PIN" was unambiguous — it is not
         *  any more, and an owner who wanted to reserve one radio would otherwise lock all of
         *  them here and wonder why (Stuart, 2026-09-23). */
        mvprintw(4, 2, "Set a PIN for the WHOLE server? (optional)");
        attron(COLOR_PAIR(4));
        mvprintw(5, 2, "This PIN decides who may CONNECT at all, on EVERY radio here. Leave");
        mvprintw(6, 2, "it blank and anyone who can reach this machine may listen — which is");
        mvprintw(7, 2, "usually what you want on your own network.");
        mvprintw(8, 2, "To lock just ONE radio, leave this blank and set that radio's own PIN");
        mvprintw(9, 2, "on the setup page in a browser. This one stays the master key.");
        attroff(COLOR_PAIR(4));
        std::string pin;
        prompt(11, "Server PIN, all radios, DIGITS ONLY (blank = none)", pin, false,
               "Press Enter to skip.");
        /* ★★ DIGITS ONLY, AND STRIPPED HERE. Every listener's PIN box is a numeric keypad on a
         *  phone, so a PIN with a letter in it cannot be typed by the people it is for — the owner
         *  would set it at a desk and lock out every visitor on a handset. Stripping rather than
         *  refusing keeps the wizard moving; what is stored is what is shown back. */
        pin.erase(std::remove_if(pin.begin(), pin.end(),
                                 [](unsigned char ch){ return !std::isdigit(ch); }), pin.end());
        cfg.pin = pin;
    }
    return true;
}

// ── 2. STATUS + RECOVERY ─────────────────────────────────────────────────────
// ★★ THE LOCK-OUT ESCAPE HATCH, and the one thing the browser cannot be. Stuart, 2026-08-04:
//     "the TUI needs to remain a backup to reset the admin password etc if required as that can
//      only be accessed on the server itself or via SSH anyway."
// ★★★ The security argument is sound, not a compromise: reaching this screen already requires a
// shell on the machine. Anyone with that can read the config, stop the service or reinstall the
// package anyway — so SSH access is a STRICTLY STRONGER credential than the admin password.
// Demanding the forgotten password here would protect nothing and lock out only the owner.
// ★ And realistically it is a LAST RESORT after first setup, so it is plain on purpose. Four
// actions, confirm each, say what happened. The design effort goes into the browser page.
void statusScreen(vsconfig::Config& cfg) {
    std::string msg;
    int radioCursor = 0;
    while (true) {
        header("Status and recovery");
        const std::string st = svcState();
        const bool up = (st == "active");
        mvprintw(4, 2, "Service :");
        attron(up ? COLOR_PAIR(1) : COLOR_PAIR(2));
        mvprintw(4, 14, "%s", up ? "running" : (st.empty() ? "not installed" : st.c_str()));
        attroff(up ? COLOR_PAIR(1) : COLOR_PAIR(2));
        // ★★★ A RUNNING SERVER HOLDS THE DEVICE, so enumerating it here finds NOTHING — and
        //     printing "none detected" next to "Service: running" is the same contradiction that
        //     sent a user hunting through udev rules, only inverted: the screen would be calling a
        //     working receiver broken. If the service is up, the radio is by definition fine;
        //     what we cannot do is name it, so say that instead of guessing.
        // ★ Stop serving (x) and this line fills in — which is also exactly when you need it, in
        //   the middle of swapping one radio for another.
        // ★★★ EVERY RADIO THIS MACHINE KNOWS ABOUT, not just the one we can enumerate right now.
        //
        //     The list used to exist ONLY in the first-run wizard, so on a server that was already
        //     set up there was no way to see or change which radios are served — and the one line
        //     that was here showed a single radio, which on a three-radio machine is simply wrong
        //     (Stuart, 2026-08-08: "the TUI cannot see all 3 and only shows the RTL").
        //
        // ★★ FROM THE CONFIG, not from enumeration. A running server HOLDS its device, so
        //    enumerating finds everything except the radio you most want to see. The config knows
        //    what the owner chose; enumeration only says what is unclaimed this second.
        vsconfig::ServerConfig srvCfg;
        { std::string e; loadServerViaSudo(srvCfg, e); }
        int row = 5;
        if (srvCfg.radios.empty()) {
            std::string radio = radioLine();
            const char* radioTxt = !radio.empty() ? radio.c_str()
                                 : up             ? "in use by the running server"
                                                  : "none detected";
            mvprintw(row++, 2, "Radio   : %s", radioTxt);
        } else {
            mvprintw(row++, 2, "Radios  :");
            for (size_t i = 0; i < srvCfg.radios.size(); i++) {
                const auto& r = srvCfg.radios[i];
                const bool sel = ((int)i == radioCursor);
                if (sel) attron(A_REVERSE);
                mvprintw(row, 12, " [%c] %-24s ", r.enabled ? 'x' : ' ',
                         (r.label.empty() ? r.driver : r.label).c_str());
                if (sel) attroff(A_REVERSE);
                attron(COLOR_PAIR(r.enabled && r.configured ? 1 : 4));
                // ★ THREE STATES, and they are not the same. Not ticked = the owner does not want
                //   it. Ticked but never set up = it will not be served until its tab is saved,
                //   which is invisible unless said here.
                mvprintw(row, 40, "%s", !r.enabled ? "not served"
                                      : !r.configured ? "set up in the browser" : "serving");
                attroff(COLOR_PAIR(r.enabled && r.configured ? 1 : 4));
                row++;
            }
            attron(COLOR_PAIR(4));
            mvprintw(row++, 12, "up/down to choose, space to serve it or not");
            attroff(COLOR_PAIR(4));
        }
        // ★ FLOWING, not fixed. These were rows 6, 8 and 9 — correct while the radio above them
        //   was one line, and overlapping the moment it became a LIST: the radios drew straight
        //   through "Settings:" and the browser address (Stuart, 2026-08-08: "the TUI is all
        //   mashed up"). Nothing on this screen may assume the height of what is above it.
        mvprintw(row++, 2, "Settings: %s", cfg.configured ? "configured" : "NOT set up yet");
        row++;

        const std::string ip = myIp(), port = listenPort();
        attron(A_BOLD);
        mvprintw(row, 2, "Open this in a browser:");
        attron(COLOR_PAIR(3));
        mvprintw(row++, 27, "http://%s:%s/", ip.c_str(), port.c_str());
        attroff(COLOR_PAIR(3));
        attroff(A_BOLD);
        attron(COLOR_PAIR(4));
        mvprintw(row++, 2, "All settings live there. Setup from the VibeSDR app is coming soon.");
        attroff(COLOR_PAIR(4));

        // ★★ CHANGING THE RADIO IS ITS OWN SECTION, not a footnote under "locked out". Swapping
        //    an RSP for an Airspy is a normal thing to do with a receiver, and the only reason it
        //    needs help at all is that the SERVICE HOLDS THE DEVICE: unplugging underneath a
        //    running server is how you get "could not open (is another program using it?)" on the
        //    way back in. Stop, swap, start — the machine can say that better than a wiki can.
        // ★★★ NO SERVICE MEANS NO systemd — AND EVERY KEY HERE ASSUMED ONE. On a machine without
        //     it (a container, a VM, a phone chroot) `systemctl` silently does nothing, so
        //     "restart the server" restarted nothing and the user finished setup with no server
        //     running at all and no clue why. Meanwhile passing any flag ran one perfectly.
        //     Say plainly that we cannot manage a service here, and run the thing ourselves.
        const bool svcExists = !st.empty();
        row++;
        attron(A_BOLD); mvprintw(row++, 2, "Changing the radio"); attroff(A_BOLD);
        // ★ EVERY ROW FLOWS FROM HERE. These were fixed line numbers, which was fine while the
        //   screen above them was one line tall — and wrong the moment it became a list of radios.
        if (!svcExists) {
            attron(COLOR_PAIR(3));
            mvprintw(row++, 4, "s   start serving here, in this terminal  (Ctrl-C to stop)");
            attroff(COLOR_PAIR(3));
            attron(COLOR_PAIR(4));
            mvprintw(row++, 4, "There is no system service on this machine, so nothing can start it");
            mvprintw(row++, 4, "for you at boot. The same command by hand:  vibeserver --serve");
            attroff(COLOR_PAIR(4));
        } else if (up) {
            mvprintw(row++, 4, "x   stop serving and release the radio  (then unplug it)");
        } else {
            attron(COLOR_PAIR(3));
            mvprintw(row++, 4, "s   start serving with the radio that is plugged in now");
            attroff(COLOR_PAIR(3));
        }

        row++;
        attron(A_BOLD); mvprintw(row++, 2, "If you are locked out"); attroff(A_BOLD);
        mvprintw(row++, 4, "p   reset the admin password");
        mvprintw(row++, 4, "n   reset or clear the SERVER PIN (all radios)");
        mvprintw(row++, 4, "z   reset to not-set-up  (the browser will ask you to set it up again)");
        mvprintw(row++, 4, "d   look for a newly plugged radio");
        mvprintw(row++, 4, "r   restart the server");
        mvprintw(row++, 4, "q   quit");

        if (!msg.empty()) message(row + 1, 3, msg.c_str());
        refresh();

        int c = getch();
        msg.clear();
        if (c == 'q') return;
        // ★★ TOGGLING A RADIO IS A CONFIG CHANGE, SO IT IS SAVED IMMEDIATELY — and re-read first,
        //    because the SERVER writes this file too (an admin changing gain persists it). Writing
        //    back a copy held across a screen would silently revert whatever it had saved.
        if (c == KEY_UP   && radioCursor > 0) radioCursor--;
        else if (c == KEY_DOWN && radioCursor + 1 < (int)srvCfg.radios.size()) radioCursor++;
        else if (c == ' ' && radioCursor < (int)srvCfg.radios.size()) {
            vsconfig::ServerConfig fresh; std::string e;
            if (loadServerViaSudo(fresh, e) <= 0 || radioCursor >= (int)fresh.radios.size()) {
                msg = "Could not read the configuration.";
            } else {
                auto& r = fresh.radios[radioCursor];
                r.enabled = !r.enabled;
                if (!saveServerConfig(fresh, e)) msg = "Save failed: " + e;
                else msg = std::string(r.label.empty() ? r.driver : r.label)
                         + (r.enabled ? " will be served — restart to apply."
                                      : " will not be served — restart to apply.");
            }
        }
        /* ★★★ ADOPT A RADIO PLUGGED IN AFTER SETUP. This screen lists the CONFIG, deliberately —
         *     see the note above about a running server holding its device — but the consequence
         *     was that a NEW radio could never appear here at all, and the only list built from
         *     enumeration lives in the first-run wizard. So plugging a second dongle into a
         *     working server left the owner with nowhere to go (Stuart, 2026-08-25: "I've received
         *     the rtl-sdr v4l and it isnt showing in the TUI to serve it ... we are lacking a
         *     refresh button in the TUI").
         *  ★★ AND ENUMERATION IS EXACTLY RIGHT FOR THIS ONE JOB, for the same reason it is wrong
         *     for the list: it finds only what nothing is holding, and a radio that is not yet in
         *     the config is by definition not being served. The devices it cannot see are the ones
         *     already working, which are also the ones we must not touch.
         *  ★★ ADD ONLY. A radio missing from this scan may simply be in use, or unplugged for a
         *     minute; removing it because it did not answer would throw away an owner's settings
         *     for a temporary condition. Untick with space (= PAUSED: settings kept), then
         *     delete in the browser — the setup page lists paused and missing radios above
         *     its tabs with Remove (and Resume / Pause) beside each.
         *  ★ Matched on driver+serial. RTL dongles ship with duplicate default serials, which is
         *    what usbPath exists to break — so two identical unconfigured dongles will still read
         *    as one here. Rare, recoverable, and better than refusing to adopt anything. */
        else if (c == 'd') {
            vsconfig::ServerConfig fresh; std::string e;
            if (loadServerViaSudo(fresh, e) <= 0) {
                msg = "Could not read the configuration.";
            } else {
                const auto found = vibe::detectRadios();
                int added = 0;
                for (const auto& det : found) {
                    bool known = false;
                    for (const auto& r : fresh.radios)
                        if (r.driver == det.driver && r.serial == det.serial) { known = true; break; }
                    if (known) continue;
                    vsconfig::RadioConfig nr;
                    nr.driver     = det.driver;
                    nr.serial     = det.serial;
                    nr.label      = det.name;
                    nr.enabled    = true;    // ★ they plugged it in; that is the answer to "serve it?"
                    nr.configured = false;   // ★ …but it still goes on air only once its tab is saved
                    fresh.radios.push_back(nr);
                    added++;
                }
                if (added == 0) {
                    msg = up ? "Nothing new. A radio already being served cannot be seen while the "
                               "server holds it — press x to stop first if you are swapping one."
                             : "Nothing new found.";
                } else if (!saveServerConfig(fresh, e)) {
                    msg = "Save failed: " + e;
                } else {
                    msg = std::to_string(added) + (added == 1 ? " radio added" : " radios added")
                        + " — set it up in the browser, then restart to put it on air.";
                }
            }
        }
        else if (c == 'x' && up) {
            // ★ STOP, not restart. The whole point is to let go of the USB device so the user can
            //   physically unplug it; a restart would grab it straight back.
            mvprintw(21, 2, "Stopping…"); refresh();
            run("sudo systemctl stop vibeserver 2>&1");
            msg = "Stopped. The radio is released — swap it now, then press s.";
        } else if (c == 's' && !svcExists) {
            // ★ HAND THE TERMINAL OVER. exec, not fork: the user asked for a server, and a TUI
            //   sitting in front of one it cannot control is what got us here. Ctrl-C stops it.
            std::string found = radioLine();
            if (found.empty()) {
                msg = "No radio found. Plug one in, then press s again.";
            } else {
                endwin();
                std::printf("Starting VibeServer with %s — Ctrl-C to stop.\n", found.c_str());
                std::fflush(stdout);
                execlp("vibeserver", "vibeserver", "--serve", (char*)nullptr);
                std::fprintf(stderr, "could not start vibeserver — run: vibeserver --serve\n");
                return;
            }
        } else if (c == 's' && !up) {
            // ★★ LOOK BEFORE STARTING. Starting with nothing plugged in leaves a service that is
            //    "active" and cannot receive, which reads as a broken install rather than an
            //    empty USB port. Say what was found, and refuse politely when nothing was.
            std::string found = radioLine();
            if (found.empty()) {
                msg = "No radio found. Plug one in, then press s again.";
            } else {
                mvprintw(21, 2, "Starting with %s…", found.c_str()); refresh();
                run("sudo systemctl start vibeserver 2>&1");
                msg = "Serving " + found + ".";
            }
        } else if (c == 'r') {
            mvprintw(21, 2, "Restarting… (listeners will reconnect)"); refresh();
            msg = svcRestart() ? "Restarted."
                               : "There is no system service here — press s to serve instead.";
        } else if (c == 'p') {
            header("Reset the admin password");
            attron(COLOR_PAIR(4));
            mvprintw(4, 2, "You do not need the old one — having a shell on this machine");
            mvprintw(5, 2, "is already stronger proof than the password is.");
            attroff(COLOR_PAIR(4));
            std::string a, b;
            if (!prompt(7, "New password", a, true, "At least 6 characters. Esc to cancel.")) continue;
            if (a.size() < 6) { msg = "Too short — nothing changed."; continue; }
            if (!prompt(9, "Type it again", b, true, nullptr)) continue;
            if (a != b) { msg = "Those did not match — nothing changed."; continue; }
            std::string err;
            if (!updateConfig(cfg, [&](vsconfig::Config& c){ c.adminPass = a; }, err))
                { msg = "Save failed: " + err; continue; }
            const bool rs = svcRestart();
            msg = std::string("Admin password changed.") + restartNote(rs);
        } else if (c == 'n') {
            header("Reset the SERVER PIN");
            attron(COLOR_PAIR(4));
            /* ★★ NAMED, because clearing "the PIN" here does NOT clear a PIN an owner has set on a
             *  single radio from the setup page — those are separate keys and this screen cannot
             *  see them. Someone locked out of one radio who came here, blanked this and found
             *  themselves still locked out would reasonably think the reset was broken. */
            mvprintw(4, 2, "This is the SERVER PIN: who may connect at all, on EVERY radio.");
            mvprintw(5, 2, "Leave blank to remove it.");
            mvprintw(6, 2, "A PIN set on a SINGLE radio is separate and is cleared from the");
            mvprintw(7, 2, "setup page — removing this one does not remove those.");
            attroff(COLOR_PAIR(4));
            std::string pin;
            if (!prompt(9, "Server PIN, all radios, DIGITS ONLY (blank = none)", pin, false,
                        "Esc to cancel.")) continue;
            pin.erase(std::remove_if(pin.begin(), pin.end(),      // ★ see the wizard's note
                                     [](unsigned char ch){ return !std::isdigit(ch); }), pin.end());
            std::string err;
            if (!updateConfig(cfg, [&](vsconfig::Config& c){ c.pin = pin; }, err))
                { msg = "Save failed: " + err; continue; }
            const bool rs = svcRestart();
            msg = std::string(pin.empty() ? "PIN removed." : "PIN changed.") + restartNote(rs);
        } else if (c == 'z') {
            header("Reset to not-set-up");
            mvprintw(4, 2, "The next visit in a browser will ask you to set this server up again.");
            attron(COLOR_PAIR(4));
            mvprintw(5, 2, "Your admin password and PIN are KEPT — you will need the password");
            mvprintw(6, 2, "to sign in. Nothing else is lost until you save new settings.");
            attroff(COLOR_PAIR(4));
            attron(A_BOLD); mvprintw(8, 2, "Press  y  to confirm, anything else to cancel."); attroff(A_BOLD);
            refresh();
            if (getch() != 'y') { msg = "Cancelled."; continue; }
            std::string err;
            if (!updateConfig(cfg, [&](vsconfig::Config& c){ c.configured = false; }, err))
                { msg = "Save failed: " + err; continue; }
            svcRestart();
            msg = "Reset. Open the address above in a browser to set it up again.";
        }
    }
}

} // namespace

int vibeserverTui() {
    /* ★★★ SAY WHAT THE PASSWORD IS FOR, BEFORE ASKING FOR IT.
     *
     *  The very first thing this program did was shell out to `sudo cat`, so a person running
     *  `vibeserver` for the first time met a bare "[sudo] password for ..." with no explanation of
     *  what wanted root or why. Stuart, 2026-09-11: "cant expect people to randomly allow sudo
     *  access." He is right, and anybody who types their root password into an unexplained prompt
     *  from software they installed five minutes ago has been taught a habit we should not be
     *  teaching.
     *
     *  ★★ AND IT DOES NOT PROMISE ONE PROMPT. This said "needs your administrator password once",
     *     which is not true: sudo caches for about fifteen minutes, so changing a setting later, or
     *     a run tomorrow, asks again. A sentence a user can catch you out on costs more than the
     *     reassurance it buys.
     *  ★★ ASKED ONLY WHEN IT WILL ACTUALLY BE ASKED. `sudo -n true` succeeds silently when the
     *     credentials are already cached or the account needs no password, so a second run inside
     *     the timeout says nothing — an explanation that appears every time is noise, and noise is
     *     what people learn to click past.
     *  ★ Printed BEFORE initscr(), because this is the one moment the terminal is still plain: a
     *    sudo prompt underneath a curses screen is invisible, and the program looks hung.
     *  ★ `sudo -v` takes the password here, with the reason still on screen, rather than leaving it
     *    to surface from inside an unrelated-looking command further down. */
    if (std::system("sudo -n true >/dev/null 2>&1") != 0) {
        std::printf(
            "\nVibeServer needs administrator access to set itself up.\n\n"
            "  Two things need it:\n"
            "    - registering VibeServer as a system service, so your radio starts serving\n"
            "      automatically whenever this machine boots\n"
            "    - writing the settings to %s, which is owned by the\n"
            "      server and kept unreadable by your own account, because your admin password\n"
            "      and any listening PIN are stored in it\n\n"
            "  The radio itself does NOT need this: the install put you in the plugdev group, so\n"
            "  the dongle opens as you. Administrator access is only for the two things above.\n\n"
            "  You are being asked by sudo, not by VibeServer, and nothing leaves this machine.\n"
            "  Prefer not to? Press Ctrl-C and run it without a service:  vibeserver --serve\n\n",
            CONF);
        std::fflush(stdout);
        // ★ The result is deliberately ignored: if the password is refused or wrong, the read below
        //   fails and prints its own, more specific message about the configuration.
        (void)!std::system("sudo -v");
    }

    vsconfig::Config cfg;
    std::string err;
    const int have = loadConfigViaSudo(cfg, err);
    if (have < 0) {
        // ★★★ REFUSE RATHER THAN RISK IT. A config that exists but cannot be read must never be
        //     treated as absent — that path leads straight to the wizard overwriting it.
        std::fprintf(stderr,
            "VibeServer: %s\n"
            "  The configuration exists but this account cannot read it, so I will not\n"
            "  offer to replace it. Run:  sudo vibeserver\n", err.c_str());
        return 1;
    }

    // ★★★ TELL ncurses WE SPEAK UTF-8, BEFORE initscr(). Without this it runs in the C locale, cannot
    //     interpret a multibyte sequence, and escapes each BYTE separately — so an em-dash came out
    //     as "?~@~T" in the middle of a status line (Stuart, 2026-08-08). It looks like corrupted
    //     memory rather than a text-encoding problem, which is a bad first impression from the
    //     first screen anyone sees.
    // ★ LC_ALL, "" honours the user's own environment rather than forcing one on them: a terminal
    //   that genuinely is not UTF-8 then keeps working, it simply gets the plain-ASCII fallback.
    setlocale(LC_ALL, "");
    initscr(); noecho(); cbreak(); keypad(stdscr, TRUE); curs_set(0);
    start_color(); use_default_colors();
    init_pair(1, COLOR_GREEN,  -1);
    init_pair(2, COLOR_RED,    -1);
    init_pair(3, COLOR_YELLOW, -1);
    init_pair(4, COLOR_CYAN,   -1);

    // ★ Running `vibeserver` again after setup must NOT re-run the wizard. Anything already
    //   configured goes straight to status and recovery.
    // ★★★ AND THE HALF-WAY STATE IS ITS OWN SCREEN. The wizard saves `configured = false` because
    //     the BROWSER finishes setup — so between the two, `!cfg.configured` sent the owner
    //     straight back into the wizard. That is the wrong screen for the one question they are
    //     most likely to have come back with: "what was that address again?". They already gave
    //     us a name and a password; asking for them again treats a half-finished setup as no
    //     setup at all. Show them the address, and let them re-run the wizard only if they say so.
    bool wizardWanted = (have == 0);
    if (have == 1 && !cfg.configured) {
        header("Setup started");
        const std::string ip0 = myIp(), port0 = listenPort();
        message(4, 3, "This server has been started but setup is not finished.");
        mvprintw(6, 2, "Finish it in a browser on any machine on this network:");
        attron(A_BOLD | COLOR_PAIR(3));
        mvprintw(8, 4, "http://%s:%s/", ip0.c_str(), port0.c_str());
        attroff(A_BOLD | COLOR_PAIR(3));
        attron(COLOR_PAIR(4));
        mvprintw(10, 2, "Sign in with the admin password you chose here.");
        attroff(COLOR_PAIR(4));
        mvprintw(12, 2, "Press  W  to start the setup questions again, or any other key to exit.");
        refresh();
        const int k = getch();
        if (k != 'w' && k != 'W') { endwin();
            std::printf("\nFinish setup at  http://%s:%s/\n\n", ip0.c_str(), port0.c_str());
            return 0; }
        wizardWanted = true;
    }
    if (wizardWanted) {
        std::vector<vibe::DetectedRadio> detected;
        std::vector<bool> serve;
        if (!runWizard(cfg, detected, serve)) { endwin(); return 0; }
        std::string serr;

        // ★★★ WRITE THE MACHINE, NOT JUST A RADIO. Load first so an existing file is PATCHED —
        //     the same read-modify-write rule as everywhere else here, and it matters more now:
        //     re-running the wizard on a working multi-radio server must keep each radio's
        //     settings, changing only which ones are ticked and the shared secrets.
        vsconfig::ServerConfig srv;
        loadServerViaSudo(srv, serr);
        srv.configured = false;   // ★★ The BROWSER finishes setup; this only makes it reachable.
        // ★ Written, not assumed: a headless server has no GUI to offer Simple in, so it is always
        //   Full — and the file should say so rather than leaving the daemon to infer it.
        srv.fullMode = true;
        srv.adminPass  = cfg.adminPass;
        srv.pin        = cfg.pin;

        // ★ Match by SERIAL, so a radio keeps its settings across a re-run even if the list order
        //   has changed since. A radio we have never seen is added; one that is no longer attached
        //   is KEPT but untouched — unplugging a dongle for an afternoon must not erase how it was
        //   set up.
        for (size_t i = 0; i < detected.size(); i++) {
            vsconfig::RadioConfig* found = nullptr;
            for (auto& r : srv.radios)
                if (!r.serial.empty() && r.serial == detected[i].serial) { found = &r; break; }
            if (!found) {
                vsconfig::RadioConfig r;
                r.serial = detected[i].serial;
                r.driver = detected[i].driver;
                r.label  = detected[i].name;
                srv.radios.push_back(r);
                found = &srv.radios.back();
            }
            found->enabled = i < serve.size() ? serve[i] : true;
        }

        if (!saveServerConfig(srv, serr)) {
            endwin();
            std::fprintf(stderr, "VibeServer: could not save the configuration — %s\n", serr.c_str());
            return 1;
        }
        // ★★★ "VibeServer is running" HAD BETTER BE TRUE. This enabled and restarted a service,
        //     then said so — on a machine with no systemd both commands do nothing, and the user
        //     was sent to a browser address with no server behind it. They concluded the WEB
        //     SERVER was broken; in fact nothing had ever been started.
        const bool haveSvc = !svcState().empty();
        if (haveSvc) {
            run("sudo systemctl enable vibeserver 2>&1");
            run("sudo systemctl restart vibeserver 2>&1");
        }

        // ── Hand over to the browser, and be specific about it ────────────────
        // ★★★ THE FIRST CONNECTION IS BY IP ADDRESS, ALWAYS. No .local, no discovery, no name:
        // mDNS is not running yet and the name does not exist yet. Setup is what creates the
        // friendly name and turns discovery on.
        header("Ready");
        const std::string ip = myIp(), port = listenPort();
        // ★ Without a service we are about to BECOME the server, so say what will be true a line
        //   from now rather than claiming something is already running in the background.
        message(4, 1, haveSvc ? "VibeServer is running."
                              : "VibeServer is ready to start.");
        mvprintw(6, 2, "Finish setting it up in a browser on any machine on this network:");
        attron(A_BOLD | COLOR_PAIR(3));
        mvprintw(8, 4, "http://%s:%s/", ip.c_str(), port.c_str());
        attroff(A_BOLD | COLOR_PAIR(3));
        attron(COLOR_PAIR(4));
        mvprintw(10, 2, "Sign in with the admin password you just chose.");
        mvprintw(11, 2, "Setup from the VibeSDR app is coming soon.");
        attroff(COLOR_PAIR(4));
        mvprintw(13, 2, "Run  vibeserver  again at any time for status, or to reset the password.");
        attron(A_BOLD); mvprintw(15, 2, "Press any key to finish."); attroff(A_BOLD);
        refresh();
        getch();
        endwin();
        // ★ Print it to the terminal as well: the curses screen vanishes on exit, and the address
        //   is the ONE thing they need to keep.
        std::printf("\nVibeServer is %s.\n  Open  http://%s:%s/  to finish setup.\n\n",
                    haveSvc ? "running" : "starting", ip.c_str(), port.c_str());
        std::fflush(stdout);
        // ★★★ NO SERVICE, SO BE THE SERVER. Otherwise setup ends by handing the user an address
        //     that answers nothing, which is exactly how this was reported.
        if (!haveSvc) {
            std::printf("No system service on this machine, so it runs here. Ctrl-C to stop.\n"
                        "Start it again later with:  vibeserver --serve\n\n");
            std::fflush(stdout);
            execlp("vibeserver", "vibeserver", "--serve", (char*)nullptr);
            std::fprintf(stderr, "could not start vibeserver — run: vibeserver --serve\n");
            return 1;
        }
        return 0;
    }

    statusScreen(cfg);
    endwin();
    return 0;
}
