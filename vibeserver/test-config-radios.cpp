// ★★★ SEVERAL RADIOS IN ONE CONFIG FILE — and, more importantly, ONE radio in the OLD one.
//
// The migration is the dangerous half. Every install in the field has today's single-radio file,
// and this change gives radios two gates they never had (`enabled`, `configured`). Default either
// to false and every working receiver goes dark on upgrade — which is precisely what happened when
// config.json itself was introduced and took the demo off the air. A test on a FRESH config can
// never catch that, so the first thing here is a REAL old-format file.
#include "vibeserver_config.h"
#include "sdr_presence.h"
#include "vibe_serial.h"      // ★ configSerial — an Icom's "IC-7300 03001234" as a config serial
#include "icom_transport.h"   // ★ configSerialOf / displayNameOf / findByConfigSerial (inline; nothing to link)
#include "icom_models.h"      // ★ modelBySerial reads the RAW serial
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0, checks = 0;
static void ok(bool cond, const char* what, const std::string& extra = "") {
    checks++;
    if (cond) { std::printf("   ok   %s\n", what); return; }
    failures++;
    std::printf("   FAIL %s %s\n", what, extra.c_str());
}

int main() {
    using namespace vsconfig;
    std::string err;

    std::printf("\nAn EXISTING single-radio config must survive the upgrade\n");
    {
        // Shaped like a real one: a locked, multi-listener HF receiver, exactly like the demo Pi.
        const std::string old = R"({
          "configured": true, "mode": "locked", "sharing": "local",
          "name": "Pi500", "place": "Northampton", "locator": "IO92nh",
          "pin": "", "adminPass": "Test123",
          "freq": 6800000, "rate": 8000000, "lockFreq": 6800000, "lockRate": 8000000,
          "users": 30, "gain": 40, "rfNotch": true, "zoomSpectrum": true,
          "cpuGovernor": "performance", "port": 48000
        })";
        ServerConfig s;
        ok(fromJson(old, s, err), "it loads", err);
        ok(s.radios.size() == 1, "it became a one-radio machine", std::to_string(s.radios.size()));
        if (s.radios.size() == 1) {
            const auto& r = s.radios[0];
            ok(r.enabled,    "★ the radio is ENABLED — it was serving before the upgrade");
            ok(r.configured, "★ the radio is CONFIGURED — it must not go dark waiting for a tab");
            ok(r.mode == Mode::LockedRange, "its locked window survived");
            ok(r.lockFreq == 6800000, "the locked centre survived", std::to_string((long long)r.lockFreq));
            ok(r.users == 30, "its listener limit survived", std::to_string(r.users));
            ok(r.rfNotch && r.zoomSpectrum, "its front-end settings survived");
        }
        ok(s.adminPass == "Test123", "the admin password moved to the machine", s.adminPass);
        ok(s.place == "Northampton", "the location moved to the machine", s.place);
        ok(s.configured, "the machine is configured");
    }

    std::printf("\nThree radios, as the Pi will actually run them\n");
    {
        ServerConfig s;
        s.configured = true; s.adminPass = "Test123"; s.place = "Northampton";
        RadioConfig hf;  hf.serial = "240513CA60"; hf.driver = "sdrplay"; hf.label = "HF";
                         hf.mode = Mode::LockedRange; hf.users = 30; hf.lockFreq = 6800000;
                         hf.configured = true;
        RadioConfig fm;  fm.serial = "DD52B980BE4946DA"; fm.driver = "airspyhf"; fm.label = "FM";
                         fm.users = 1; fm.freq = 96600000; fm.demodMode = "wfm";
                         fm.configured = true;
                         fm.askBeforeTuning = true;   // ★ ask before tuning (2026-10-21) — per radio
        RadioConfig rtl; rtl.serial = "00000003"; rtl.driver = "rtlsdr"; rtl.label = "VHF";
                         rtl.enabled = false;      // switched off in the TUI
        // ★★ V12 background decoding (2026-10-22) — Nick's NAVTEX profile, a JSON string INSIDE the radio entry. Its
        //    "hz"/"from"/"to" must not leak into the flat reader of this radio or the next (hf's freq is checked below).
        hf.bgDecode = R"({"on":true,"waitMin":5,"profiles":[{"centre":500000,"from":"00:00","to":"00:00","vfos":[{"hz":489500,"mode":"usb","dec":"navtex"},{"hz":517500,"mode":"lsb","dec":"navtex"}]}]})";
        s.galleryMb = 250; s.galleryPublic = false; s.gallerySaveLive = false;
        s.landingLinks = "maps"; s.landingLinksWhere = "landing+directory";   // ★★ V12 beta98
        s.radios = {hf, fm, rtl};

        const std::string j = toJson(s);
        ServerConfig back;
        ok(fromJson(j, back, err), "a three-radio config round-trips", err);
        ok(back.radios.size() == 3, "all three came back", std::to_string(back.radios.size()));
        if (back.radios.size() == 3) {
            ok(back.radios[0].serial == "240513CA60" && back.radios[0].driver == "sdrplay",
               "★ radio 0 is the RSP, by serial", back.radios[0].serial);
            ok(back.radios[1].demodMode == "wfm" && back.radios[1].freq == 96600000,
               "★ radio 1 is the Airspy on FM");
            ok(!back.radios[2].enabled, "★ radio 2 is disabled, and stayed disabled");
            ok(back.radios[0].users == 30 && back.radios[1].users == 1,
               "★ per-radio listener limits are independent");
            ok(back.radios[1].askBeforeTuning && !back.radios[0].askBeforeTuning && !back.radios[2].askBeforeTuning,
               "★ 'ask before tuning' survives the round trip, on the radio it was set on and no other");
            ok(back.radios[0].bgDecode == hf.bgDecode && back.radios[1].bgDecode.empty() && back.radios[2].bgDecode.empty(),
               "★ background decoding profiles survive the round trip byte for byte, on their own radio", back.radios[0].bgDecode);
            ok(back.radios[0].lockFreq == 6800000 && back.radios[0].freq == hf.freq,
               "★ …and the profile's own numbers do not leak into the radio's fields");
        }
        ok(back.galleryMb == 250 && !back.galleryPublic && !back.gallerySaveLive, "the gallery's size and switches round-trip");
        ok(back.landingLinks == "maps" && back.landingLinksWhere == "landing+directory",
           "★★ beta98 maps + gallery on the landing / directory round-trips", back.landingLinks + " / " + back.landingLinksWhere);
        ok(back.adminPass == "Test123", "the shared password is stated once");
    }
    {
        std::string err;
        // ★★ V12 beta98: every word of both dropdowns round-trips; absent = today's behaviour; a hand-typed word = the default
        for (const char* w : { "off", "maps", "maps+gallery" }) for (const char* wh : { "landing", "landing+directory" }) {
            ServerConfig s, back; s.landingLinks = w; s.landingLinksWhere = wh;
            ok(fromJson(toJson(s), back, err) && back.landingLinks == w && back.landingLinksWhere == wh,
               (std::string("★★ beta98 landingLinks ") + w + " / " + wh + " round-trips").c_str());
        }
        ServerConfig a;
        ok(fromJson(R"({"radios":[]})", a, err) && a.landingLinks == "maps+gallery" && a.landingLinksWhere == "landing",
           "★★ beta98 an older config: maps + gallery on the landing only (today's behaviour)", a.landingLinks + " / " + a.landingLinksWhere);
        ServerConfig b;
        ok(fromJson(R"({"landingLinks":"everything","landingLinksWhere":"moon","radios":[]})", b, err) && b.landingLinks == "maps+gallery" && b.landingLinksWhere == "landing",
           "★★ beta98 unknown words read as the defaults", b.landingLinks + " / " + b.landingLinksWhere);
        // ★★★ beta98 THE MACHINE'S KEYS FROM THE MACHINE'S OBJECT ONLY: a hand-written file with no top-level "pin" and a
        //     radio that has one — the radio's PIN is the radio's, never the server's (Stuart 11-28: a radio's PIN only
        //     blocks that radio). The same for a key a radio entry shares (sessionLimitMin).
        ServerConfig h;
        ok(fromJson(R"({"configured":true,"name":"Hand written","radios":[{"serial":"AAA","driver":"rtlsdr","pin":"5555","sessionLimitMin":45,"enabled":true,"configured":true}]})", h, err)
           && h.pin.empty() && h.radios.size() == 1 && h.radios[0].pin == "5555",
           "★★★ beta98 no top-level \"pin\": NO server PIN; the radio keeps its own", "server pin='" + h.pin + "'");
        ok(h.sessionLimitMin == ServerConfig().sessionLimitMin, "★★★ beta98 …and a radio's sessionLimitMin is not read as the machine's",
           std::to_string(h.sessionLimitMin));
        ServerConfig h2;
        ok(fromJson(R"({"pin":"1234","radios":[{"serial":"AAA","driver":"rtlsdr","pin":"5555"}]})", h2, err) && h2.pin == "1234" && h2.radios[0].pin == "5555",
           "★★★ beta98 a top-level \"pin\" is still the server's, beside the radio's own");
        ServerConfig h3;
        ok(fromJson(R"({"radios":[{"serial":"AAA","driver":"rtlsdr","pin":"5555","name":"x \"pin\":\"9\" y"}],"pin":"4321"})", h3, err) && h3.pin == "4321",
           "★★★ beta98 the server's \"pin\" written AFTER the radios (and a radio string that looks like a key) still reads right", h3.pin);
    }

    std::printf("\nComposing what one radio's process actually runs\n");
    {
        ServerConfig s;
        s.configured = true; s.adminPass = "pw"; s.place = "Northampton"; s.name = "Pi500";
        RadioConfig r; r.label = "FM"; r.configured = true; r.users = 1;
        r.freq = 96600000; r.demodMode = "wfm"; r.port = 48001;
        s.radios.push_back(r);

        const Config c = effectiveFor(s, s.radios[0]);
        ok(c.adminPass == "pw", "it inherits the shared password");
        ok(c.place == "Northampton", "it inherits the site");
        ok(c.name == "FM", "★ listeners see the RADIO's label, not the machine name", c.name);
        ok(c.freq == 96600000 && c.demodMode == "wfm", "it gets its own radio settings");
        ok(c.port == 48001, "it gets its own port");
        ok(c.configured, "configured, because BOTH the machine and the radio are");
    }

    std::printf("\nWhat a LISTENER sees never carries a hardware serial\n");
    {
        // ★★★ TWO PLACES SHOW A RADIO'S NAME and both were leaking it: the landing page's list and
        //     the name painted across the waterfall once connected. The second was missed first
        //     time round — "SDRplay RSP1B 240513CA60" on the receiver screen (Stuart, 2026-08-09).
        ok(publicLabel("SDRplay RSP1B 240513CA60") == "SDRplay RSP1B",
           "★ a bare trailing serial goes", publicLabel("SDRplay RSP1B 240513CA60"));
        ok(publicLabel("Airspy HF+ (DD52B980BE4946DA)") == "Airspy HF+",
           "★ and a bracketed one", publicLabel("Airspy HF+ (DD52B980BE4946DA)"));
        ok(publicLabel("RTLSDRBlog Blog V4") == "RTLSDRBlog Blog V4",
           "★★ but a NAME is untouched — V4 is too short to be a serial");
        ok(publicLabel("Shack RSP1B") == "Shack RSP1B",
           "★★ and RSP1B survives, because R, S and P are not hex digits");
        ok(publicLabel("Loft antenna") == "Loft antenna", "an owner's own label is left alone");

        ServerConfig s3;
        s3.configured = true; s3.name = "Pi500";
        RadioConfig rr; rr.serial = "240513CA60"; rr.driver = "sdrplay";
        rr.label = "SDRplay RSP1B 240513CA60"; rr.configured = true;
        s3.radios.push_back(rr);
        ok(effectiveFor(s3, s3.radios[0]).name == "SDRplay RSP1B",
           "★★★ and the name a listener is shown has it stripped",
           effectiveFor(s3, s3.radios[0]).name);
    }

    std::printf("\nA machine-wide setting survives a per-radio patch\n");
    {
        // ★★★ THE ADMIN PAGE'S UPDATE SCHEDULE RIDES THE PER-RADIO PERSIST CHANNEL. main.cpp folds
        //     such a patch into one radio's entry; the schedule belongs to the MACHINE, was never
        //     copied across, and the file kept its old value while the page — reading the RUNNING
        //     value back — insisted it had saved. Only a restart showed otherwise.
        ServerConfig s2;
        s2.configured = true; s2.adminPass = "pw";
        s2.updateSrvHour = 3; s2.updateSrvDay = 0;     // Sundays at 03:00
        s2.updateAllHour = -1; s2.updateAllDay = -1;   // never
        RadioConfig r; r.serial = "A"; r.driver = "rtl"; r.configured = true; r.enabled = true;
        r.gain = 100;
        s2.radios.push_back(r);

        std::string js = toJson(s2), err;
        ServerConfig back;
        ok(fromJson(js, back, err), "the machine round-trips", err);
        ok(back.updateSrvHour == 3 && back.updateSrvDay == 0,
           "★★★ Sundays at 03:00 survives a save",
           std::to_string(back.updateSrvHour) + "/" + std::to_string(back.updateSrvDay));
        ok(back.updateAllHour == -1, "and 'never' stays never");

        // And the effective config a radio process runs with must carry it, since that is where
        // the persist handler reads it back from.
        const Config eff = effectiveFor(s2, s2.radios[0]);
        ok(eff.updateSrvHour == 3 && eff.updateSrvDay == 0,
           "★ and reaches the radio's effective config, which is what gets written back");
    }

    std::printf("\nA machine with NO radio ready still knows its own secrets\n");
    {
        // ★★★ THE FRESH-INSTALL STATE, and it locked the owner out of their own setup page. The TUI
        //     wizard writes the admin password, sets configured=false because the browser finishes
        //     setup, and points the owner at the web page — which then refused the password they
        //     had just chosen. main.cpp applied every machine-wide setting only when it had found a
        //     radio that was enabled AND configured, and on a brand-new install there is no such
        //     radio by definition. Composing against a DEFAULT radio is what the fix relies on, so
        //     that is what this pins down.
        ServerConfig s;
        s.configured = false;                 // ← the browser has not finished setup yet
        s.adminPass  = "Test123";
        s.pin        = "1234";
        s.name       = "Pi500";
        s.trustedProxies = "127.0.0.1";
        RadioConfig detected;                 // enabled by the wizard, never configured
        detected.serial = "00000001"; detected.enabled = true; detected.configured = false;
        s.radios.push_back(detected);

        const Config c = effectiveFor(s, RadioConfig{});
        ok(c.adminPass == "Test123",
           "★★★ the admin password survives with no radio configured — the setup page needs it",
           c.adminPass);
        ok(c.pin == "1234", "and the listening PIN", c.pin);
        ok(c.name == "Pi500", "and the machine's name", c.name);
        ok(c.trustedProxies == "127.0.0.1", "and the trusted proxies", c.trustedProxies);
        ok(!c.configured, "still not configured — this does not pretend setup is finished");
    }

    std::printf("\nWhere an unlocked radio starts\n");
    {
        // ★★★ The owner types a landing frequency; the radio must OPEN there. It used to open on
        //     `freq` regardless, so an RTL told to land on 648 kHz still came up at 145 MHz — the
        //     waterfall, the spectrogram and the landing page all showed a band nobody wanted, and
        //     the first listener paid for a 144 MHz retune to reach where the owner had already
        //     said (Stuart, 2026-08-08: "it always keeps going back to 145MHz").
        ServerConfig s; s.configured = true;
        RadioConfig r; r.configured = true; r.mode = Mode::SingleUser;
        r.freq = 145000000; r.landingFreq = 648000; r.demodMode = "am";
        s.radios.push_back(r);
        const Config c = effectiveFor(s, s.radios[0]);
        ok(c.freq == 648000, "★ an unlocked radio opens on its landing frequency",
           std::to_string((long long)c.freq));
        ok(c.landingFreq == 648000, "and still lands listeners there");

        // ★★ A LOCKED radio's centre is the owner's window and must NOT be dragged about by a
        //    landing frequency inside it — that would move the whole band under every listener.
        ServerConfig s2; s2.configured = true;
        RadioConfig r2; r2.configured = true; r2.mode = Mode::LockedRange;
        r2.freq = 6500000; r2.landingFreq = 7074000;
        s2.radios.push_back(r2);
        ok(effectiveFor(s2, s2.radios[0]).freq == 6500000,
           "★ a LOCKED radio keeps its own centre");

        // 0 means "same as freq" and must not be read as "tune to DC".
        ServerConfig s3; s3.configured = true;
        RadioConfig r3; r3.configured = true; r3.mode = Mode::SingleUser;
        r3.freq = 145000000; r3.landingFreq = 0;
        s3.radios.push_back(r3);
        ok(effectiveFor(s3, s3.radios[0]).freq == 145000000,
           "★ no landing frequency set leaves the centre alone");
    }

    std::printf("\n★ BOTH gates must hold, and they mean different things\n");
    {
        ServerConfig s; s.configured = true;
        RadioConfig r; r.configured = false;    // never opened its tab
        ok(!effectiveFor(s, r).configured, "★ a radio whose tab was never saved is NOT configured");
        s.configured = false; r.configured = true;
        ok(!effectiveFor(s, r).configured, "★ nor is one on a machine that is not set up");
    }

    std::printf("\nThe array splitter has to survive real text\n");
    {
        // ★★★ AN UNBALANCED BRACE, AND THAT IS THE WHOLE POINT. The first version of this test used
        //     "Loft { HF }" — which naive depth counting survives, because the braces BALANCE. It
        //     passed against an implementation with the string tracking deliberately ripped out,
        //     i.e. it proved nothing at all. A single "{" cannot balance, so depth counting that
        //     ignores strings runs past the end of this radio's object and swallows the next one.
        // ★ Every test here was run against a broken implementation before being believed. This is
        //   the third time on this project that a green test turned out to be testing nothing.
        ServerConfig s;
        RadioConfig a; a.label = "Loft {"; a.serial = "AAA"; a.users = 7;
        RadioConfig b; b.label = "Shack"; b.serial = "BBB"; b.users = 3;
        s.radios = {a, b};
        ServerConfig back;
        ok(fromJson(toJson(s), back, err), "it round-trips with an unbalanced brace in a label", err);
        ok(back.radios.size() == 2, "★ still two radios, not one or three",
           std::to_string(back.radios.size()));
        if (back.radios.size() == 2) {
            ok(back.radios[0].label == "Loft {", "★ the label is intact", back.radios[0].label);
            ok(back.radios[0].users == 7 && back.radios[1].users == 3,
               "★ and neither radio read the other's settings");
        }
    }

    std::printf("\nPorts: the primary keeps the machine's port, the rest queue behind it\n");
    {
        ServerConfig s; s.configured = true; s.port = 48000;
        RadioConfig a; a.serial="A"; a.enabled=true;  a.configured=true;
        RadioConfig b; b.serial="B"; b.enabled=true;  b.configured=true;
        RadioConfig c; c.serial="C"; c.enabled=true;  c.configured=true;
        s.radios = {a,b,c};
        ok(primaryRadio(s) == 0, "the first ready radio is primary");
        ok(portForRadio(s,0) == 48000, "★ the primary keeps 48000", std::to_string(portForRadio(s,0)));
        ok(portForRadio(s,1) == 48001, "the second gets 48001", std::to_string(portForRadio(s,1)));
        ok(portForRadio(s,2) == 48002, "the third gets 48002", std::to_string(portForRadio(s,2)));

        // ★ A LATER radio going dark must not move an EARLIER one's port — listeners are on it.
        s.radios[2].enabled = false;
        ok(portForRadio(s,1) == 48001, "★ switching off radio 3 leaves radio 2 where it was",
           std::to_string(portForRadio(s,1)));

        // The first radio not being ready hands the machine port to the next one that is.
        s.radios[2].enabled = true;
        s.radios[0].configured = false;
        ok(primaryRadio(s) == 1, "an unconfigured first radio is not primary");
        ok(portForRadio(s,1) == 48000, "★ the machine's port follows the primary",
           std::to_string(portForRadio(s,1)));

        // An owner who pinned a port for a router rule keeps it.
        s.radios[2].port = 49000;
        ok(portForRadio(s,2) == 49000, "an explicit port wins", std::to_string(portForRadio(s,2)));
    }

    std::printf("\nNo radio ready is a state, not an error\n");
    {
        ServerConfig s; s.configured = true;
        RadioConfig a; a.enabled = true; a.configured = false;   // ticked, never set up
        s.radios = {a};
        ok(primaryRadio(s) == -1, "★ nothing is primary, and nothing crashes");
        ok(portForRadio(s,0) == 48001, "and it does not squat on the machine's port",
           std::to_string(portForRadio(s,0)));
    }

    std::printf("\n★ A live PATCH must not be mistaken for an old-format file\n");
    {
        // The server persists live changes as fragments — {"gain":123} when an admin nudges it.
        ServerConfig s;
        s.configured = true; s.adminPass = "pw";
        RadioConfig a; a.serial="A"; a.label="HF"; a.enabled=true;  a.configured=true;
        RadioConfig b; b.serial="B"; b.label="FM"; b.enabled=true;  b.configured=false;
        s.radios = {a, b};

        ok(fromJson("{\"gain\":123}", s, err), "a one-field patch applies", err);
        ok(s.radios.size() == 2, "★ it did not invent a radio", std::to_string(s.radios.size()));
        if (s.radios.size() == 2) {
            ok(!s.radios[1].configured,
               "★ a radio that was NOT set up is still not set up");
            ok(s.radios[0].label == "HF" && s.radios[1].label == "FM",
               "★ and neither radio was rewritten");
        }
        ok(s.adminPass == "pw", "the admin password survived a patch");
    }

    std::printf("\n★ SIMPLE keeps the port it has always had; FULL gets a front door\n");
    {
        // A plain single-radio receiver, exactly as thousands were set up: no lock, one listener.
        const std::string simpleOld = R"({"configured":true,"mode":"single","users":1,
            "name":"Loft","adminPass":"x","freq":9410000,"rate":2400000})";
        ServerConfig s;
        ok(fromJson(simpleOld, s, err), "an old SIMPLE config loads", err);
        ok(!s.fullMode, "★ it stays SIMPLE — the switch did not exist, so it was never chosen");
        ok(!needsFrontDoor(s), "★ no front door");
        ok(portForRadio(s, 0) == 48000,
           "★ its receiver is on 48000, exactly where it has always been",
           std::to_string(portForRadio(s, 0)));

        // The demo Pi: one radio, but locked and shared — a FULL server by any reading.
        const std::string fullOld = R"({"configured":true,"mode":"locked","users":30,
            "name":"Pi500","adminPass":"x","freq":6800000,"lockFreq":6800000,"rate":8000000})";
        ServerConfig f;
        ok(fromJson(fullOld, f, err), "an old FULL config loads", err);
        ok(f.fullMode, "★ a locked, many-listener server is recognised as FULL");
        ok(needsFrontDoor(f), "★ and gets a front door — with ONE radio");
        ok(portForRadio(f, 0) == 48001, "★ its radio moves behind the front door",
           std::to_string(portForRadio(f, 0)));
    }

    std::printf("\n★ Three radios in FULL mode queue behind the front door\n");
    {
        ServerConfig s; s.configured = true; s.fullMode = true; s.port = 48000;
        RadioConfig a; a.serial="A"; a.enabled=true; a.configured=true;
        RadioConfig b; b.serial="B"; b.enabled=true; b.configured=true;
        RadioConfig c; c.serial="C"; c.enabled=true; c.configured=true;
        s.radios = {a,b,c};
        ok(portForRadio(s,0) == 48001 && portForRadio(s,1) == 48002 && portForRadio(s,2) == 48003,
           "★ 48001, 48002, 48003 — and nothing on 48000 but the front door",
           std::to_string(portForRadio(s,0)) + "," + std::to_string(portForRadio(s,1))
           + "," + std::to_string(portForRadio(s,2)));

        // ★ And the same three radios in SIMPLE mode keep the old shape.
        s.fullMode = false;
        ok(portForRadio(s,0) == 48000, "★ in SIMPLE the first radio still owns 48000",
           std::to_string(portForRadio(s,0)));
    }

    std::printf("\n★ A save must NEVER be able to delete radios\n");
    {
        ServerConfig s; s.configured = true; s.adminPass = "pw";
        RadioConfig a; a.serial="A"; a.label="HF"; a.enabled=true; a.configured=true;
        RadioConfig b; b.serial="B"; b.label="FM"; b.enabled=true; b.configured=true;
        s.radios = {a, b};

        // Exactly what a stale page posted, and it emptied the machine.
        ok(fromJson("{\"radios\":[]}", s, err), "an empty radios array is accepted", err);
        ok(s.radios.size() == 2, "★ but BOTH radios are still there",
           std::to_string(s.radios.size()));

        // A save that mentions only one radio must not remove the other.
        ok(fromJson("{\"radios\":[{\"serial\":\"A\",\"label\":\"HF\",\"users\":9}]}", s, err),
           "a save mentioning one radio applies", err);
        ok(s.radios.size() == 2, "★ the unmentioned radio survives", std::to_string(s.radios.size()));
        if (s.radios.size() == 2) {
            ok(s.radios[0].users == 9, "★ and the mentioned one was updated",
               std::to_string(s.radios[0].users));
            ok(s.radios[1].label == "FM", "★ while the other is untouched", s.radios[1].label);
        }

        // A radio we have never seen IS added — that is how new hardware arrives.
        ok(fromJson("{\"radios\":[{\"serial\":\"C\",\"label\":\"VHF\"}]}", s, err), "a new radio applies", err);
        ok(s.radios.size() == 3, "★ a genuinely new radio is added", std::to_string(s.radios.size()));
    }

    std::printf("\nA machine with no radios is a valid answer, not an error\n");
    {
        ServerConfig s; s.configured = true;
        ServerConfig back;
        ok(fromJson(toJson(s), back, err), "an empty radio list round-trips", err);
        ok(back.radios.empty(), "★ and stays empty rather than inventing one");
    }

    // ★★★ ONE RADIO PER ADDRESS — a machine setting whose DEFAULT is the safety property.
    //     Caught here first time: the toggle SAVED but never LOADED, because the getBool went into
    //     the legacy single-radio parser and not ServerConfig's. It would have read as "the setting
    //     will not stick", on multi-radio servers only, with the file on disk looking perfectly
    //     correct — the worst kind of bug to chase from a screenshot.
    std::printf("\n★ One radio per address: absent means ENFORCED, and OFF must survive a save\n");
    {
        ServerConfig a;
        ok(fromJson("{\"name\":\"x\",\"radios\":[]}", a, err), "a config predating it loads", err);
        ok(a.oneRadioPerIp, "★★ absent = ENFORCED — an older file must not read as switched off");

        ServerConfig b;
        ok(fromJson("{\"name\":\"x\",\"oneRadioPerIp\":false,\"radios\":[]}", b, err),
           "an explicit OFF loads", err);
        ok(!b.oneRadioPerIp, "★ ...and is actually off");

        ServerConfig c;
        ok(fromJson(toJson(b), c, err), "it round-trips through a save", err);
        ok(!c.oneRadioPerIp, "★★ OFF SURVIVES THE SAVE — this is what was broken");

        // ★ And the per-radio view each running radio is handed must carry it, or the process that
        //   actually enforces the rule never hears about the owner's choice.
        RadioConfig r; b.radios.push_back(r);
        ok(!effectiveFor(b, b.radios[0]).oneRadioPerIp, "★★ it reaches the radio via effectiveFor");
    }

    // ★★★ b101 ALWAYS ON ("Let go after: Never — always on", Stuart 2026-12-04): absent = off, so every existing file idles
    //     exactly as before; on survives a save, reaches the running radio, and leaves the grace it was saved with alone.
    std::printf("\n★★★ Always on: absent = off, survives a save, reaches the radio\n");
    {
        ServerConfig old;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S1\",\"idleGrace\":300}]}", old, err), "a config predating it loads", err);
        ok(old.radios.size() == 1 && !old.radios[0].alwaysOn, "★ absent = OFF — an existing radio still parks");
        ServerConfig s; s.configured = true;
        RadioConfig r; r.serial = "RX888-1"; r.alwaysOn = true; r.idleGrace = 900;
        s.radios.push_back(r);
        ServerConfig back;
        ok(fromJson(toJson(s), back, err), "it saves and loads", err);
        ok(back.radios.size() == 1 && back.radios[0].alwaysOn && back.radios[0].idleGrace == 900,
           "★★★ alwaysOn survives the save, the 15-minute grace beside it");
        if (!back.radios.empty()) {
            const Config eff = effectiveFor(back, back.radios[0]);
            ok(eff.alwaysOn && eff.idleGrace == 900, "★★★ it reaches the running radio via effectiveFor");
            Config again;
            ok(fromJson(toJson(eff), again, err, false) && again.alwaysOn, "★ ...and the running radio's own file round-trips it", err);
        }
        ServerConfig migrated;
        ok(fromJson("{\"configured\":true,\"name\":\"x\",\"alwaysOn\":true,\"idleGrace\":900}", migrated, err), "an old single-radio file loads", err);
        ok(migrated.radios.size() == 1 && migrated.radios[0].alwaysOn, "★ ...and migrates with Always on");
    }

    // ★★ THE AIRSPY R2 / MINI's CURVE PER BAND travels with the limits it belongs to — saved,
    //    loaded, and handed to the running radio. A curve that did not survive a save would put the
    //    band back on Linearity at the next restart without a word (vibe_airspy_limit.h).
    std::printf("\n★ Airspy R2 / Mini: the per-band curve round-trips with its limit and lock\n");
    {
        ServerConfig s; s.configured = true;
        RadioConfig r; r.driver = "airspy"; r.serial = "A1B2C3D4E5F60708";
        r.gainLimits = "fm:100,air:150"; r.gainLocks = "air:1"; r.gainCurves = "fm:1,air:0";
        s.radios.push_back(r);
        ServerConfig back;
        ok(fromJson(toJson(s), back, err), "it saves and loads", err);
        ok(back.radios.size() == 1 && back.radios[0].gainCurves == "fm:1,air:0",
           "★★ gainCurves survives the save", back.radios.empty() ? "" : back.radios[0].gainCurves);
        ok(back.radios.size() == 1 && back.radios[0].gainLimits == "fm:100,air:150"
           && back.radios[0].gainLocks == "air:1", "and the limit and lock beside it");
        if (!back.radios.empty())
            ok(effectiveFor(back, back.radios[0]).gainCurves == "fm:1,air:0",
               "★★ it reaches the running radio via effectiveFor");
        ServerConfig old;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S1\",\"driver\":\"airspy\",\"gainLimits\":\"fm:100\"}]}",
                    old, err), "a config written before the curve existed loads", err);
        ok(old.radios.size() == 1 && old.radios[0].gainCurves.empty(),
           "★ ...with no curve, which the server reads as Linearity");
    }

    // ★★★ THE AERIAL'S RANGES AND FILTERS (2026-10-06). An old file has neither and must load with
    //     both empty (= nothing shown anywhere); a new one must survive the writer the setup page
    //     reads and the reader behind it — a field in only one of them is the fault this file
    //     keeps recording.
    std::printf("\nAntenna ranges and filters: old files load empty, new ones round-trip\n");
    {
        ServerConfig old;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S1\",\"driver\":\"rtlsdr\","
                    "\"antenna\":\"Discone\",\"antennaIcon\":\"discone\"}]}", old, err),
           "a config written before ranges/filters existed loads", err);
        ok(old.radios.size() == 1 && old.radios[0].antennaRanges.empty() && old.radios[0].antennaFilters.empty(),
           "★ ...with no ranges and no filters, so nothing is shown");
        ok(old.radios[0].antenna == "Discone" && old.radios[0].antennaIcon == "discone",
           "and the aerial it had is untouched");

        ServerConfig s; s.configured = true; s.fullMode = true;
        RadioConfig a; a.serial = "P2"; a.driver = "rtlsdr"; a.configured = true;
        a.antenna = "Loop"; a.antennaRanges = "0-300MHz Wideband loop; [B] 144-146MHz 2 m";
        a.antennaFilters = "bandstop 87.5-108MHz FM band-stop; highpass 1.7MHz \"MW\" filter";
        s.radios = {a};
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && back.radios.size() == 1, "a radio with both saves and loads", err);
        ok(back.radios[0].antennaRanges == a.antennaRanges, "★★ the ranges survive the writer",
           back.radios[0].antennaRanges);
        ok(back.radios[0].antennaFilters == a.antennaFilters, "★★ the filters survive it — quotes and all",
           back.radios[0].antennaFilters);
        ok(back.radios[0].antenna == "Loop", "the description beside them is not mixed up with them",
           back.radios[0].antenna);

        // ★ An over-long list is cut at a whole entry, never mid-name.
        std::string longer;
        for (int k = 0; k < 60; k++) longer += (k ? "; " : "") + std::string("144-146MHz Two metres");
        ServerConfig big;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S2\",\"driver\":\"rtlsdr\","
                    "\"antennaRanges\":\"" + longer + "\"}]}", big, err), "an over-long list loads", err);
        const std::string& got = big.radios.empty() ? std::string() : big.radios[0].antennaRanges;
        ok(!got.empty() && got.size() <= 800 && got.substr(got.size() - 6) == "metres",
           "★ ...clamped to 800 characters at an entry boundary", std::to_string(got.size()));

        // ★★ V12 the owner's per-PORT names (vibe_port_names.h): round trip, kept apart from `antenna`, and cleaned on load.
        RadioConfig u; u.serial = "31A0B7C"; u.driver = "usrp"; u.configured = true; u.antenna = "Roof mast";
        u.antennaNames = "{\"RX2 (A)\":\"Discone\",\"TX/RX (A)\":\"FM \\\"Yagi\\\"\"}";
        ServerConfig us; us.configured = true; us.fullMode = true; us.radios = {u};
        ServerConfig usBack;
        ok(fromJson(toJson(us), usBack, err) && usBack.radios.size() == 1, "a radio with port names saves and loads", err);
        ok(usBack.radios[0].antennaNames == u.antennaNames, "★★ the port names survive the writer — quotes and all",
           usBack.radios[0].antennaNames);
        ok(usBack.radios[0].antenna == "Roof mast", "…and the aerial description beside them is its own field");
        ServerConfig dirty;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S3\",\"driver\":\"sdrplay\","
                    "\"antennaNames\":\"{\\\"A\\\":\\\"  Long\\\\twire  \\\",\\\"B\\\":\\\"\\\"}\"}]}", dirty, err),
           "a radio with untidy port names loads", err);
        ok(!dirty.radios.empty() && dirty.radios[0].antennaNames == "{\"A\":\"Long wire\"}",
           "★ ...cleaned on load (tab → space, trimmed, the empty name dropped)",
           dirty.radios.empty() ? "" : dirty.radios[0].antennaNames);
        ServerConfig junk;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S4\",\"driver\":\"usrp\",\"antennaNames\":\"not json\"}]}", junk, err)
           && !junk.radios.empty() && junk.radios[0].antennaNames.empty(), "★ a malformed blob loads as no names", err);

        // ★★ b101 the Antenna ports group (vibe_antenna_ports.h): round trip, cleaned on load, a malformed blob = none.
        RadioConfig dx; dx.serial = "RSPDX1"; dx.driver = "sdrplay"; dx.configured = true;
        dx.antennaPorts = "{\"inUse\":[\"A\",\"B\"],\"default\":\"A\",\"auto\":true,\"returnDefault\":false,\"rows\":["
                          "{\"lo\":0,\"hi\":200000000,\"unit\":\"MHz\",\"port\":\"A\"},{\"lo\":200000000,\"hi\":2000000000,\"unit\":\"MHz\",\"port\":\"B\"}]}";
        ServerConfig ds; ds.configured = true; ds.fullMode = true; ds.radios = {dx};
        ServerConfig dsBack;
        ok(fromJson(toJson(ds), dsBack, err) && dsBack.radios.size() == 1 && dsBack.radios[0].antennaPorts == dx.antennaPorts,
           "★★ the Antenna ports group survives the writer", dsBack.radios.empty() ? "" : dsBack.radios[0].antennaPorts);
        ServerConfig dord;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S5\",\"driver\":\"sdrplay\",\"antennaPorts\":"
                    "\"{\\\"rows\\\":[{\\\"lo\\\":5,\\\"hi\\\":1,\\\"port\\\":\\\"A\\\"},{\\\"lo\\\":0,\\\"hi\\\":30000000,\\\"port\\\":\\\"B\\\"}]}\"}]}", dord, err)
           && !dord.radios.empty() && dord.radios[0].antennaPorts.find("\"port\":\"A\"") == std::string::npos
           && dord.radios[0].antennaPorts.find("\"port\":\"B\"") != std::string::npos,
           "★ ...cleaned on load (a row with from ≥ to dropped)", dord.radios.empty() ? "" : dord.radios[0].antennaPorts);
        ServerConfig djunk;
        ok(fromJson("{\"name\":\"x\",\"radios\":[{\"serial\":\"S6\",\"driver\":\"sdrplay\",\"antennaPorts\":\"[oops\"}]}", djunk, err)
           && !djunk.radios.empty() && djunk.radios[0].antennaPorts.empty(), "★ a malformed Antenna ports blob loads as none", err);
    }

    // ★★★ THE USB-CHANGE ACTIONS (Stuart, 2026-10-04): a radio that has gone away is REMOVED or
    //     PAUSED from the setup page, and a new one is ADDED or REPLACES an old one. Each is a pure
    //     edit of the config, so each is checked here without a server.
    auto threeRadios = []() {
        ServerConfig s; s.configured = true; s.fullMode = true; s.port = 48000;
        RadioConfig a; a.serial = "00000001"; a.driver = "rtlsdr";  a.label = "V4 FM";
                       a.configured = true; a.gainLimits = "fm:250"; a.antenna = "Discone"; a.usbPath = "1-2";
        RadioConfig b; b.serial = "240513CA60"; b.driver = "sdrplay"; b.label = "HF";
                       b.configured = true; b.users = 30;
        RadioConfig c; c.serial = "DD52B980BE4946DA"; c.driver = "airspyhf"; c.label = "HF+";
                       c.configured = true;
        s.radios = {a, b, c};
        return s;
    };

    std::printf("\nREMOVE deletes exactly one radio\n");
    {
        ServerConfig s = threeRadios();
        ok(applySdrChange(s, "remove", "240513CA60", "", "", "", err), "remove succeeds", err);
        ok(s.radios.size() == 2 && s.radios[0].serial == "00000001" && s.radios[1].serial == "DD52B980BE4946DA",
           "★ only the named radio went, the others kept their place");
        ok(!applySdrChange(s, "remove", "240513CA60", "", "", "", err), "removing it again is refused");
        ok(!applySdrChange(s, "remove", "../etc", "", "", "", err), "★ a serial outside the alphabet is refused");
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && back.radios.size() == 2, "the removal survives a save", err);
    }

    std::printf("\nPAUSE keeps every setting; RESUME brings it back\n");
    {
        ServerConfig s = threeRadios();
        ok(applySdrChange(s, "pause", "00000001", "", "", "", err), "pause succeeds", err);
        const auto& r = s.radios[0];
        ok(!r.enabled, "★ paused = enabled false (the reconcile stops its unit)");
        ok(r.configured && r.gainLimits == "fm:250" && r.antenna == "Discone" && r.usbPath == "1-2",
           "★★ every setting is still there");
        ok(primaryRadio(s) == 1, "a paused radio is not the primary", std::to_string(primaryRadio(s)));
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && !back.radios[0].enabled && back.radios[0].gainLimits == "fm:250",
           "the pause survives a save, settings and all");
        ok(applySdrChange(back, "resume", "00000001", "", "", "", err) && back.radios[0].enabled,
           "resume sets enabled again", err);
        ok(back.radios[0].gainLimits == "fm:250" && back.radios[0].configured, "★ with its settings intact");
    }

    std::printf("\nREPLACE re-points the serial and keeps everything else\n");
    {
        ServerConfig s = threeRadios();
        ok(applySdrChange(s, "replace", "00000001", "00000007", "rtlsdr", "", err), "replace succeeds", err);
        const auto& r = s.radios[0];
        ok(r.serial == "00000007", "★ the entry now names the new radio", r.serial);
        ok(r.usbPath.empty(), "★ the old USB socket is forgotten");
        ok(r.label == "V4 FM" && r.gainLimits == "fm:250" && r.antenna == "Discone" && r.configured && r.enabled,
           "★★ label, limits, aerial and both gates are kept");
        ok(s.radios.size() == 3, "no radio was added or lost");
        ServerConfig t = threeRadios();
        ok(!applySdrChange(t, "replace", "00000001", "999", "airspy", "", err),
           "★ a different driver is refused — the settings are that driver's");
        ok(!applySdrChange(t, "replace", "00000001", "240513CA60", "rtlsdr", "", err),
           "★ a serial already in the config is refused");
        ok(!applySdrChange(t, "replace", "00000001", "-rf", "rtlsdr", "", err),
           "★ a new serial systemctl would read as an option is refused");
    }

    std::printf("\nADD adopts a radio the same way the TUI does\n");
    {
        ServerConfig s = threeRadios();
        ok(applySdrChange(s, "add", "00000009", "", "rtlsdr", "RTL-SDR Blog V4", err), "add succeeds", err);
        ok(s.radios.size() == 4 && s.radios[3].serial == "00000009" && s.radios[3].enabled && !s.radios[3].configured,
           "★ appended, enabled, NOT configured — on air once its tab is saved");
        ok(!applySdrChange(s, "add", "00000009", "", "rtlsdr", "", err), "adding it twice is refused");
        ok(s.radios[3].rate == 2'400'000, "an added RTL keeps the RTL rate (2.4 MS/s)");
        ServerConfig h;
        ok(applySdrChange(h, "add", "DD52B980BE4946DA", "", "airspyhf", "Airspy HF+", err), "add an HF+", err);
        ok(h.radios[0].rate == 912'000,
           "★ an added HF+ gets ITS OWN rate (912 kS/s), not the RTL default (Stuart's pocket box, 2026-10-10)");
    }

    std::printf("\nDISPLAY ORDER moves the cards and NOTHING ELSE\n");
    {
        ServerConfig s = threeRadios();
        int portsBefore[3]; for (size_t i = 0; i < 3; i++) portsBefore[i] = portForRadio(s, i);
        const int primBefore = primaryRadio(s);
        auto d0 = displayOrder(s);
        ok(d0.size() == 3 && d0[0] == 0 && d0[1] == 1 && d0[2] == 2, "★ no order set = array order");
        ok(setDisplayOrder(s, {"DD52B980BE4946DA", "00000001", "240513CA60"}, err), "the owner drags them", err);
        auto d = displayOrder(s);
        ok(d.size() == 3 && d[0] == 2 && d[1] == 0 && d[2] == 1, "★ shown in the dragged order");
        bool same = true; for (size_t i = 0; i < 3; i++) same = same && portForRadio(s, i) == portsBefore[i];
        ok(same, "★★★ every radio keeps its PORT — ports follow the array, never the display order");
        ok(primaryRadio(s) == primBefore, "★★★ the primary is unchanged");
        ok(s.radios[0].serial == "00000001", "★ the array itself was not reordered");
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && displayOrder(back)[0] == 2, "the order survives a save", err);
        // A page that predates `order` posts the radios without it — must not undo the owner's order.
        ServerConfig merged = back;
        ok(fromJson(R"({"radios":[{"serial":"DD52B980BE4946DA","driver":"airspyhf","label":"HF+ renamed","configured":true}]})",
                    merged, err), "an old page's save merges", err);
        ok(merged.radios[2].order == 0 && merged.radios[2].label == "HF+ renamed",
           "★★ an absent `order` keeps the owner's order", std::to_string(merged.radios[2].order));
        ok(!setDisplayOrder(s, {"00000001", "00000001"}, err), "a radio listed twice is refused");
        ok(!setDisplayOrder(s, {"nope"}, err), "an unknown radio is refused");
        // Partial list: the unlisted follow, in their current display order.
        ServerConfig p = threeRadios();
        ok(setDisplayOrder(p, {"240513CA60"}, err), "a partial order is accepted", err);
        auto dp = displayOrder(p);
        ok(dp[0] == 1 && dp[1] == 0 && dp[2] == 2, "★ the unlisted follow, nothing dropped");
        // Stability: equal keys keep array order.
        ServerConfig q = threeRadios(); q.radios[0].order = 5; q.radios[1].order = 5; q.radios[2].order = 1;
        auto dq = displayOrder(q);
        ok(dq[0] == 2 && dq[1] == 0 && dq[2] == 1, "★ the sort is stable for equal positions");
    }

    std::printf("\nvalidSerial matches vibeserver-radios' alphabet\n");
    {
        ok(validSerial("00000001") && validSerial("240513CA60") && validSerial("a1:b2_c3.d-4"), "real serials pass");
        ok(!validSerial("") && !validSerial("-x") && !validSerial(".x") && !validSerial("a/b")
           && !validSerial("a b") && !validSerial("a@b") && !validSerial(std::string(65, 'a')),
           "★ empty, leading -/., slash, space, @, over 64 are refused");
    }

    // ★★★ THE IC-7300 THAT NEVER APPEARED (2026-11-03, a Pi 4). Its CP2102's USB serial is "IC-7300 <number>" with a
    //     SPACE; validSerial and vibeserver-radios both refused it, so the radio could not be added or started. It is
    //     now known by vibe::configSerial's form everywhere it is stored or matched. (Made-up numbers, 0300xxxx.)
    std::printf("\nAn Icom's serial with a space: cleaned, kept unique, matched, migrated\n");
    {
        using vibe::configSerial;
        const std::string raw1 = "IC-7300 03001234", raw2 = "IC-7300 03005678";
        ok(configSerial(raw1) == "IC-7300_03001234", "★★★ \"IC-7300 03001234\" → \"IC-7300_03001234\" (replaced, not cut)",
           configSerial(raw1));
        ok(validSerial(configSerial(raw1)), "★★★ …and passes validSerial");
        ok(configSerial(raw1) != configSerial(raw2), "★★ two 7300s stay two radios — the number after the space is kept");
        ok(configSerial("00000001") == "00000001" && configSerial("240513CA60") == "240513CA60"
           && configSerial("3b52ab5dac9d3f4b") == "3b52ab5dac9d3f4b" && configSerial("a1:b2_c3.d-4") == "a1:b2_c3.d-4"
           && configSerial("usb:1-1.2") == "usb:1-1.2",
           "★ every serial that already fits is unchanged (no config, status file or unit moves)");
        ok(configSerial("  IC-7300 03001234 \n") == "IC-7300_03001234", "padding is dropped, not turned into '_'");
        ok(configSerial("-x") == "_x" && configSerial(".x") == "_x" && validSerial(configSerial("-x")),
           "a leading '-' or '.' becomes '_' (never an option, never a relative path)");
        ok(configSerial(std::string(100, 'A')).size() == 64, "never longer than 64");
        ok(configSerial("my dongle") == "my_dongle", "an RTL EEPROM serial with a space is cleaned the same way");
        ok(configSerial("") == "" && configSerial("   ") == "", "nothing → nothing (no identity, as before)");
        // ★ Whatever goes in, what comes out is either empty or something validSerial — and so systemd — accepts.
        bool allOk = true; std::string bad;
        const char* odd[] = {"a/b", "a@b", "a\\b", "$(id)", "a;b", "x\x01y", "\xc3\xa9t\xc3\xa9", "IC-7300\t1", "@", "/"};
        for (const char* s : odd) { const std::string c = configSerial(s); if (!c.empty() && !validSerial(c)) { allOk = false; bad = s; } }
        ok(allOk, "★ junk in → a valid serial (or none) out, every time", bad);

        // The radio on the bus vs the config: raw on one side, cleaned on the other.
        icom::UsbIcom a, b;
        a.path = "usb:1-1.2"; a.serial = raw1; a.model = "IC-7300";
        b.path = "usb:1-1.3"; b.serial = raw2; b.model = "IC-7300";
        ok(icom::configSerialOf(a) == "IC-7300_03001234", "icom::configSerialOf is the config form");
        icom::UsbIcom noSer; noSer.path = "usb:3-2"; noSer.model = "IC-7300";
        ok(icom::configSerialOf(noSer) == "usb:3-2" && validSerial(icom::configSerialOf(noSer)),
           "no USB serial → the socket path, as before");
        ok(icom::displayNameOf(a) == "Icom IC-7300 (03001234)", "★ the name reads naturally: \"Icom IC-7300 (03001234)\"",
           icom::displayNameOf(a));
        icom::UsbIcom odd1; odd1.serial = "XYZ 1"; odd1.path = "usb:1-4";
        ok(icom::displayNameOf(odd1) == "Icom radio (XYZ 1)", "a serial without the model is shown whole");
        const std::vector<icom::UsbIcom> bus = {a, b};
        const icom::UsbIcom* hit = icom::findByConfigSerial(bus, "IC-7300_03005678");
        ok(hit && hit->path == "usb:1-1.3", "★★★ the config serial finds ITS radio on the bus — the second 7300, not the first");
        hit = icom::findByConfigSerial(bus, raw1);
        ok(hit && hit->path == "usb:1-1.2", "a raw serial (typed by a person) finds it too");
        ok(!icom::findByConfigSerial(bus, "IC-7300_03009999") && !icom::findByConfigSerial(bus, ""),
           "an unknown or empty serial finds nothing (never 'the first Icom')");
        ok(icom::modelBySerial(a.serial.c_str()) && icom::modelBySerial(icom::configSerialOf(a).c_str()),
           "the model is read off the raw serial — and the cleaned one still names it");

        // ADD from the Setup page: the found list now carries the cleaned serial, which sdr-change accepts.
        ServerConfig s;
        ok(!applySdrChange(s, "add", raw1, "", "icom", "", err), "the raw serial is still refused by sdr-change (the guard stays)");
        ok(applySdrChange(s, "add", icom::configSerialOf(a), "", "icom", icom::displayNameOf(a), err),
           "★★★ ADD with the cleaned serial is accepted", err);
        ok(applySdrChange(s, "add", icom::configSerialOf(b), "", "icom", icom::displayNameOf(b), err),
           "★★ …and a second 7300 is its own radio", err);
        ok(s.radios.size() == 2 && s.radios[0].serial != s.radios[1].serial, "two radios, two serials");
        // …and the Setup page's detected list sees it as known, so it is not offered twice.
        using vibe::DetectedRadio;
        DetectedRadio da; da.driver = "icom"; da.serial = icom::configSerialOf(a);
        DetectedRadio db; db.driver = "icom"; db.serial = icom::configSerialOf(b);
        ok(vibe::decidePresence("icom", s.radios[0].serial, {da, db}, -1, 0) == vibe::Presence::Attached,
           "★★ radioPresence: the configured Icom is ATTACHED (matched by the cleaned serial)");
        ok(da.serial != db.serial, "two 7300s do not collide (serialsCollide compares exactly these)");
        bool known = false; for (const auto& r : s.radios) if (r.serial == db.serial) known = true;
        ok(known, "the detected list matches it to its config entry (not offered as new again)");

        // ★★★ MIGRATION: the TUI, a settings POST or a hand edit could have saved the raw form (none of them asked
        //     validSerial). It is read in the config form, and a raw + cleaned pair folds into one radio.
        ServerConfig m;
        ok(fromJson("{\"radios\":[{\"serial\":\"IC-7300 03001234\",\"driver\":\"icom\",\"label\":\"Shack\"}]}", m, err),
           "a config holding the raw serial loads", err);
        ok(m.radios.size() == 1 && m.radios[0].serial == "IC-7300_03001234",
           "★★★ …and the serial is migrated to the config form", m.radios.empty() ? "" : m.radios[0].serial);
        ServerConfig back;
        ok(fromJson(toJson(m), back, err) && back.radios.size() == 1 && back.radios[0].serial == "IC-7300_03001234"
           && back.radios[0].label == "Shack", "it saves and reloads cleaned, settings kept");
        ok(fromJson("{\"radios\":[{\"serial\":\"IC-7300 03001234\",\"label\":\"New\"}]}", back, err)
           && back.radios.size() == 1 && back.radios[0].label == "New",
           "★ a POST with the raw serial merges INTO the cleaned radio, never a duplicate");
        ServerConfig rtl;
        ok(fromJson("{\"radios\":[{\"serial\":\"00000001\"},{\"serial\":\"240513CA60\"}]}", rtl, err)
           && rtl.radios.size() == 2 && rtl.radios[0].serial == "00000001" && rtl.radios[1].serial == "240513CA60",
           "a serial that already fits is not touched by the migration");

        // ★★ AND THE SAME CHECK vibeserver-radios RUNS AS ROOT, in real bash, on what configSerial makes.
        //    The function is extracted from the script itself, so a drift between the two fails here.
        //    (test_vibeserver_radios.py covers the script's own refusals and its full reconcile.)
        FILE* f = std::fopen("vibeserver/linux/vibeserver-radios", "r");
        if (!f) {
            std::printf("   (skipped the bash check: run from the repo root to find vibeserver-radios)\n");
        } else {
            std::string sh; char buf[4096]; size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) sh.append(buf, n);
            std::fclose(f);
            const size_t a0 = sh.find("valid_serial() {"), a1 = a0 == std::string::npos ? a0 : sh.find("\n}\n", a0);
            ok(a1 != std::string::npos, "valid_serial() found in vibeserver-radios");
            if (a1 != std::string::npos) {
                char path[] = "/tmp/vs-serial-XXXXXX";
                const int fd = mkstemp(path);
                std::string prog = sh.substr(a0, a1 + 3 - a0);
                for (const std::string& c : {configSerial(raw1), configSerial(raw2), configSerial("my dongle"),
                                             configSerial("-x"), configSerial(std::string(100, 'A'))})
                    prog += "valid_serial '" + c + "' || { echo 'REFUSED " + c + "'; exit 1; }\n";
                prog += "valid_serial 'IC-7300 03001234' && { echo 'RAW ACCEPTED'; exit 1; }\nexit 0\n";
                const bool wrote = fd >= 0 && ::write(fd, prog.data(), prog.size()) == (ssize_t)prog.size();
                if (fd >= 0) ::close(fd);
                const int rc = wrote ? std::system((std::string("bash ") + path).c_str()) : -1;
                ::unlink(path);
                ok(rc == 0, "★★★ bash valid_serial accepts every cleaned serial and still refuses the raw one");
            }
        }
    }

    // ★★★ STUART'S HARD RULE: a radio LENT to another program, or held by anything else, is NEVER
    //     reported as unplugged. "Absent" needs the BUS as a witness (sdr_presence.h).
    std::printf("\nPresence: busy and lent are never 'absent'\n");
    {
        using vibe::Presence; using vibe::decidePresence; using vibe::DetectedRadio;
        auto det = [](const char* drv, const char* ser) { DetectedRadio d; d.driver = drv; d.serial = ser; return d; };
        // An RSP lent to OpenWebRX: the SDRplay API omits it, but the bus still counts it.
        ok(decidePresence("sdrplay", "240513CA60", {}, 1, 0) == Presence::Uncertain,
           "★★★ RSP released to OpenWebRX (API cannot see it, bus can) → NOT absent");
        ok(decidePresence("sdrplay", "240513CA60", {}, 0, 0) == Presence::Absent,
           "an RSP with nothing of its kind on the bus → absent");
        // A dongle another program holds, whose serial could not be read (open failed).
        ok(decidePresence("rtlsdr", "00000003", {det("rtlsdr", "")}, 1, 0) == Presence::Uncertain,
           "★★★ RTL held elsewhere, serial unreadable → NOT absent");
        // Two dongles on the bus, both named, neither ours: provably gone.
        ok(decidePresence("rtlsdr", "00000003", {det("rtlsdr", "00000001"), det("rtlsdr", "00000002")}, 2, 0)
           == Presence::Absent, "every RTL on the bus named, none ours → absent");
        ok(decidePresence("rtlsdr", "00000001", {det("rtlsdr", "00000001")}, 1, 0) == Presence::Attached,
           "named by the driver → attached");
        // A sibling radio process of ours streams the only RSP the API cannot see; ours is gone.
        ok(decidePresence("sdrplay", "AAA", {}, 1, 1) == Presence::Absent,
           "★ the only unseen RSP is our own sibling's → this one is absent");
        ok(decidePresence("airspyhf", "DD52", {}, -1, 0) == Presence::Uncertain,
           "★★ the bus walk failed → no witness, never absent");
        ok(decidePresence("hackrf", "", {}, 0, 0) == Presence::Uncertain, "no serial to look for → never absent");
        ok(decidePresence("airspy", "X", {det("airspyhf", "X")}, 0, 0) == Presence::Absent,
           "★ another DRIVER's device with the same serial is not this radio");
    }

    // ★★★ "IN USE BY ANOTHER APP" IS SAID ONLY WHEN KNOWN (Stuart, 2026-10-04).
    std::printf("\nIn use elsewhere: known, never guessed\n");
    {
        using vibe::knownInUseElsewhere;
        ok(knownInUseElsewhere(true, -1, -1, 0), "★ an RTL's own LIBUSB_ERROR_BUSY is proof");
        ok(!knownInUseElsewhere(false, 1, -1, 0), "★★ no claim information (macOS) → never said");
        ok(!knownInUseElsewhere(false, -1, 1, 0), "★★ no bus count → never said");
        ok(knownInUseElsewhere(false, 1, 1, 0), "one HF+ on the bus, claimed, none of ours running → known");
        ok(!knownInUseElsewhere(false, 1, 0, 0), "one on the bus, nobody has claimed it → not 'in use'");
        ok(!knownInUseElsewhere(false, 2, 1, 1), "★ our sibling holds the only claimed one → not this radio");
        ok(knownInUseElsewhere(false, 2, 2, 1), "two RSPs: our sibling holds one, another program the other → known");
        ok(!knownInUseElsewhere(false, 3, 2, 1),
           "★ an extra unclaimed RSP on the bus makes it ambiguous which is ours → never said");
    }

    // ★★★ THE SDRplay API'S OWN WORD (the Lenovo, 2026-10-18: OpenWebRX held the RSP1A for 17 h, sysfs
    //     showed nothing countable, every 5-second restart recorded "not found" and nobody was told).
    std::printf("\nIn use elsewhere: an RSP a working SDRplay API does not list\n");
    {
        using vibe::knownInUseElsewhere; using vibe::knownInUseFor;
        ok(knownInUseElsewhere(false, 1, -1, 0, 0),
           "★★★ one RSP on the bus, the API answered and listed none, none of ours running → known");
        ok(knownInUseElsewhere(false, 1, 0, 0, 0), "★ …even when sysfs shows no claim at all (the Lenovo)");
        ok(!knownInUseElsewhere(false, 1, -1, 0, -1), "★★ the API did not answer (service down) → never said");
        ok(!knownInUseElsewhere(false, 0, -1, 0, 0), "nothing of its kind on the bus → not 'in use' (unplugged)");
        ok(!knownInUseElsewhere(false, 1, -1, 1, 0), "★ the only unlisted RSP is our sibling's → not this radio");
        ok(knownInUseElsewhere(false, 2, -1, 1, 0), "two RSPs: our sibling streams one, the other is unlisted → known");
        ok(knownInUseElsewhere(false, 2, -1, 0, 1), "two RSPs, the API lists one (not ours), the other unlisted → known");
        ok(!knownInUseElsewhere(false, 2, -1, 1, 1),
           "★ our sibling RELEASED its RSP (listed AND counted) → nothing left over, never said (safe side)");
        ok(!knownInUseElsewhere(false, -1, -1, 0, 0), "★★ no bus count → never said, whatever the API says");
        ok(!knownInUseFor("airspyhf", false, 1, -1, 0, 0), "★ the API's count is an RSP rule — an HF+ ignores it");
        ok(!knownInUseFor("sdrplay", true, 1, -1, 0, -1), "★ the RTL busy flag is an RTL rule — an RSP ignores it");
        ok(knownInUseFor("sdrplay", false, 1, -1, 0, 0), "and an RSP uses the API's count");
    }

    // ★★★ THE RADIO-STATUS STATE MACHINE: what each attempt records. Busy only when known; opened clears
    //     at once; unplugged is never "busy". Driven through the sequences the field actually produces.
    std::printf("\nRadio status: busy → open → busy, busy vs unplugged\n");
    {
        using vibe::radioRecordState;
        auto eq = [](const char* a, const char* b) { return std::string(a) == b; };
        // The Lenovo: an RSP held by OpenWebRX through the SDRplay API service, then released, then taken again.
        ok(eq(radioRecordState("sdrplay", false, false, false, 1, 0, 0, 0), "busy"), "RSP held by OWRX → busy");
        ok(eq(radioRecordState("sdrplay", true, true, false, 1, 0, 0, 1), ""), "OWRX stops, the RSP opens → record cleared");
        ok(eq(radioRecordState("sdrplay", false, false, false, 1, 1, 0, 0), "busy"), "OWRX takes it again → busy again");
        // Unplugged, not lent.
        ok(eq(radioRecordState("sdrplay", false, false, false, 0, 0, 0, 0), "notfound"),
           "★★★ RSP unplugged (nothing on the bus) → notfound, NEVER busy");
        ok(eq(radioRecordState("sdrplay", false, false, false, 1, -1, 0, -1), "notfound"),
           "★ SDRplay service down: nothing proves anything → notfound (the door judges it uncertain)");
        // An RTL held by rtl_tcp: named (opening for the serial works), the claim says LIBUSB_ERROR_BUSY.
        ok(eq(radioRecordState("rtlsdr", true, false, true, 1, -1, 0, -1), "busy"), "RTL held by rtl_tcp → busy");
        ok(eq(radioRecordState("rtlsdr", true, true, false, 1, -1, 0, -1), ""), "rtl_tcp stops → opened, cleared");
        ok(eq(radioRecordState("rtlsdr", true, false, false, 1, -1, 0, -1), "openfailed"),
           "★ RTL named, open failed for another reason (wedged chip) → openfailed, not 'another app'");
        ok(eq(radioRecordState("rtlsdr", false, false, false, 0, -1, 0, -1), "notfound"), "RTL unplugged → notfound");
        // Airspy HF+ / Airspy / HackRF: libusb drivers; the claim shows in sysfs as usbfs.
        ok(eq(radioRecordState("airspyhf", true, false, false, 1, 1, 0, -1), "busy"), "HF+ claimed by SDR++ → busy");
        ok(eq(radioRecordState("hackrf", false, false, false, 1, 1, 0, -1), "busy"),
           "HackRF claimed elsewhere, serial unreadable → busy");
        ok(eq(radioRecordState("airspy", true, false, false, 1, 0, 0, -1), "openfailed"),
           "Airspy R2 would not open, nobody holds it → openfailed");
        ok(eq(radioRecordState("airspy", true, false, false, 1, 1, 0, -1), "busy"), "Airspy R2 claimed elsewhere → busy");
        // ★ A listed RSP that will not open is NOT judged by the API's count (ours is in it).
        ok(eq(radioRecordState("sdrplay", true, false, false, 1, 0, 0, 1), "openfailed"),
           "★ RSP listed but SelectDevice failed, no claim → openfailed");
    }

    // The sysfs reader, against a fake tree shaped like /sys/bus/usb/devices.
    std::printf("\nsysfs: who has claimed which radio\n");
    {
        char tmpl[] = "/tmp/vs-sysfs-XXXXXX";
        const char* rootC = mkdtemp(tmpl);
        ok(rootC != nullptr, "a scratch tree");
        if (rootC) {
            const std::string root = rootC;
            auto mk = [&](const std::string& rel) { ::mkdir((root + "/" + rel).c_str(), 0755); };
            auto put = [&](const std::string& rel, const std::string& v) {
                if (FILE* f = std::fopen((root + "/" + rel).c_str(), "w")) { std::fputs(v.c_str(), f); std::fclose(f); }
            };
            auto dev = [&](const std::string& d, const char* vid, const char* pid, const char* itfDriver) {
                mk(d); put(d + "/idVendor", vid); put(d + "/idProduct", pid);
                mk(d + ":1.0");
                if (itfDriver) ::symlink((std::string("../../../bus/usb/drivers/") + itfDriver).c_str(),
                                         (root + "/" + d + ":1.0/driver").c_str());
            };
            dev("1-1",   "03eb\n", "800c\n", "usbfs");       // an HF+ another program holds
            dev("1-2",   "1df7\n", "3050\n", nullptr);       // an RSP1B nobody holds
            dev("1-3",   "1df7\n", "3000\n", "usbfs");       // an RSP1A somebody holds
            dev("1-4",   "1d50\n", "6089\n", "usbfs");       // a HackRF somebody holds
            dev("1-5",   "1d50\n", "60a1\n", "uvcvideo");    // an Airspy bound to some other kernel driver
            dev("2-1",   "046d\n", "c52b\n", "usbfs");       // a mouse receiver: not a radio
            int sp = -1, ahf = -1, hrf = -1, asp = -1;
            ok(vibe::sysfsClaimedCounts(root, sp, ahf, hrf, asp), "the tree reads");
            ok(ahf == 1 && sp == 1 && hrf == 1 && asp == 0,
               "★ claimed through usbfs: HF+ 1, RSP 1 of 2, HackRF 1; a kernel driver is not usbfs",
               std::to_string(ahf) + " " + std::to_string(sp) + " " + std::to_string(hrf) + " " + std::to_string(asp));
            ok(!vibe::sysfsClaimedCounts(root + "/nope", sp, ahf, hrf, asp), "an unreadable root = unknown");
            std::string cmd = "rm -rf '" + root + "'";
            (void)!std::system(cmd.c_str());
        }
    }

    std::printf("\nThe waterfall rate is per radio (Stuart, 2026-10-11: 5 fps stayed 20)\n");
    {
        ServerConfig s; std::string err;
        ok(fromJson(R"({"radios":[{"serial":"A","maxFps":20,"fftRate":20},{"serial":"B","maxFps":20,"fftRate":20}]})", s, err),
           "a two-radio machine at 20 fps", err);
        // The page posts each radio with its own rate — the SDRplay slowed, the RTL left at 20.
        ok(fromJson(R"({"radios":[{"serial":"A","maxFps":5,"fftRate":5},{"serial":"B","maxFps":20,"fftRate":20}]})", s, err),
           "the setup page saves radio A at 5, radio B at 20", err);
        ok(s.radios.size() == 2 && s.radios[0].fftRate == 5 && s.radios[0].maxFps == 5
           && s.radios[1].fftRate == 20, "★ A runs at 5 and B stays at 20");
        ServerConfig back; ok(fromJson(toJson(s), back, err) && back.radios.size() == 2
           && back.radios[0].fftRate == 5 && back.radios[1].fftRate == 20, "★ and both survive a save and reload");
        ok(fromJson(R"({"gain":123})", s, err) && s.radios[0].fftRate == 5, "a patch without a rate leaves it alone");
    }

    std::printf("\nThe 10-fps default (2026-10-20): NEW radios start at 10, a saved 20 stays 20, no migration\n");
    {
        ServerConfig s;
        ok(fromJson(R"({"radios":[{"serial":"N"}]})", s, err) && s.radios.size() == 1, "a fresh radio with no rates", err);
        ok(s.radios[0].fftRate == 10 && s.radios[0].maxFps == 10, "★ a fresh radio runs at 10 under a ceiling of 10",
           std::to_string(s.radios[0].fftRate) + "/" + std::to_string(s.radios[0].maxFps));
        RadioConfig blank;
        ok(blank.fftRate == 10 && blank.maxFps == 10, "a radio added by the setup page (struct default) is 10 / 10");
        Config one;
        ok(one.fftRate == 10 && one.maxFps == 10, "the machine default is 10 / 10 too");
        ok((s = ServerConfig{}, fromJson(R"({"radios":[{"serial":"S","maxFps":0,"fftRate":20}]})", s, err))
           && s.radios[0].fftRate == 20 && s.radios[0].maxFps == 0, "★ a saved Smoother (no ceiling, 20) stays 20", err);
        ok((s = ServerConfig{}, fromJson(R"({"radios":[{"serial":"T","maxFps":20,"fftRate":20}]})", s, err))
           && s.radios[0].fftRate == 20 && s.radios[0].maxFps == 20, "a saved 20 / 20 stays 20 / 20", err);
        ServerConfig back; ok(fromJson(toJson(s), back, err) && back.radios[0].fftRate == 20 && back.radios[0].maxFps == 20,
           "★ and it is still 20 after a save and reload — no migration on save");
        // Files that saved only ONE of the two predate both being written: read with the OLD defaults.
        ok((s = ServerConfig{}, fromJson(R"({"radios":[{"serial":"U","fftRate":20}]})", s, err))
           && s.radios[0].fftRate == 20 && s.radios[0].maxFps == 0, "only fftRate 20 saved: no ceiling, 20 (as before)", err);
        ok((s = ServerConfig{}, fromJson(R"({"radios":[{"serial":"V","maxFps":0}]})", s, err))
           && s.radios[0].fftRate == 20 && s.radios[0].maxFps == 0, "only maxFps 0 saved: 20 (the old default rate)", err);
        ok((s = ServerConfig{}, fromJson(R"({"radios":[{"serial":"W","maxFps":5}]})", s, err))
           && s.radios[0].fftRate == 5 && s.radios[0].maxFps == 5, "only maxFps 5 saved: 5", err);
        Config c1; ok(fromJson(R"({"fftRate":20})", c1, err, false) && c1.fftRate == 20 && c1.maxFps == 0,
           "the single-radio reader keeps the same rule");
        double m = 10, f = 10; legacyFps(false, false, m, f);
        ok(m == 10 && f == 10, "legacyFps: neither saved leaves the new defaults");
    }

    /* ★★★ beta96 b96-setupux THE MACHINE'S FRAME RATE + A PER-RADIO OVERRIDE (Stuart 11-26). Two radios: one follows the
     *  server's default, one keeps its own. An old file (no fpsFollow, no fpsDefault) changes nothing. */
    std::printf("\nThe server's frame rate, followed or overridden per radio (beta96)\n");
    {
        ServerConfig s; std::string e;
        ok(fromJson(R"({"radios":[{"serial":"A","maxFps":20,"fftRate":20},{"serial":"B","maxFps":5,"fftRate":5}]})", s, e),
           "an old two-radio file (20 and 5, no fpsDefault / fpsFollow)", e);
        ok(s.fpsDefault == 10 && !s.radios[0].fpsFollow && !s.radios[1].fpsFollow, "★ absent = no radio follows; the default is 10");
        ok(effectiveFps(s, s.radios[0]) == 20 && effectiveFps(s, s.radios[1]) == 5, "★ identical behaviour: A runs 20, B runs 5");
        Config ea = effectiveFor(s, s.radios[0]), eb = effectiveFor(s, s.radios[1]);
        ok(ea.fftRate == 20 && ea.maxFps == 20 && eb.fftRate == 5 && eb.maxFps == 5, "the flatten hands each worker its own rate");

        ok(fromJson(R"({"fpsDefault":20,"radios":[{"serial":"A","fpsFollow":true,"maxFps":10,"fftRate":10},{"serial":"B","fpsFollow":false,"maxFps":5,"fftRate":5}]})", s, e),
           "the page saves: server 20, A follows, B overrides at 5 (the B210 shape)", e);
        ea = effectiveFor(s, s.radios[0]); eb = effectiveFor(s, s.radios[1]);
        ok(ea.fftRate == 20 && ea.maxFps == 20, "★ A (following) runs at the server's 20 — rate AND ceiling",
           std::to_string(ea.fftRate) + "/" + std::to_string(ea.maxFps));
        ok(eb.fftRate == 5 && eb.maxFps == 5, "★ B (override) keeps 5 whatever the server says");
        ok(s.radios[0].fftRate == 10 && s.radios[0].maxFps == 10, "A's own 10 is kept underneath, untouched");
        ok(effectiveFps(s, s.radios[0]) == 20 && effectiveFps(s, s.radios[1]) == 5, "effectiveFps agrees (hwinfo's fpsEff)");

        ServerConfig back; ok(fromJson(toJson(s), back, e) && back.fpsDefault == 20 && back.radios[0].fpsFollow
           && !back.radios[1].fpsFollow && back.radios[0].fftRate == 10, "★ all of it survives a save and reload", e);
        ok(fromJson(R"({"fpsDefault":5})", back, e) && back.fpsDefault == 5 && effectiveFor(back, back.radios[0]).fftRate == 5
           && effectiveFor(back, back.radios[1]).fftRate == 5, "the server's rate changed to 5: A follows it to 5, B stays 5", e);
        ok(fromJson(R"({"fpsDefault":10})", back, e) && effectiveFor(back, back.radios[1]).fftRate == 5,
           "server 10: the override still wins");
        ServerConfig bad; ok(fromJson(R"({"fpsDefault":0,"radios":[{"serial":"Z","fpsFollow":true}]})", bad, e) && bad.fpsDefault == 10
           && effectiveFps(bad, bad.radios[0]) == 10, "a hand-edited fpsDefault 0 falls back to 10, never a stalled waterfall");
        ok((bad = ServerConfig{}, fromJson(R"({"fpsDefault":500,"radios":[{"serial":"Z"}]})", bad, e)) && bad.fpsDefault == 10,
           "…and 500 too");
        RadioConfig fresh; ok(!fresh.fpsFollow, "a struct-default radio does not follow (the page chooses for a new one)");
        RadioConfig own; own.fftRate = 20; own.maxFps = 8; ServerConfig sc;
        ok(effectiveFps(sc, own) == 8, "own rate 20 under a ceiling of 8 runs at 8 (as the engine does)");
    }

    /* ★★★ V12: ADS-B AS THE LANDING + KEEP IT RUNNING — every hop a per-radio field takes, because this file has lost
     *  one at each of them before (dabRateBoost at the flatten, the band lists at the API writer, landingDab* twice). */
    std::printf("\nADS-B landing and keep-running travel every hop\n");
    {
        ServerConfig s;
        s.configured = true; s.adminPass = "Test123";
        RadioConfig r; r.serial = "ADSB1"; r.driver = "rtlsdr"; r.enabled = r.configured = true;
        r.landingAdsb = true; r.adsbKeepRunning = true;
        RadioConfig q; q.serial = "PLAIN"; q.driver = "rtlsdr"; q.enabled = q.configured = true;
        s.radios = { r, q };
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && back.radios.size() == 2, "the machine round-trips", err);
        if (back.radios.size() == 2) {
            ok(back.radios[0].landingAdsb && back.radios[0].adsbKeepRunning, "★ the radio file keeps landingAdsb + adsbKeepRunning");
            ok(!back.radios[1].landingAdsb && !back.radios[1].adsbKeepRunning, "and another radio keeps neither (both OFF by default)");
            const Config c = effectiveFor(back, back.radios[0]);
            ok(c.landingAdsb && c.adsbKeepRunning, "★ the flatten carries both to the worker (effectiveFor)");
            Config c2;
            ok(fromJson(toJson(c), c2, err, false) && c2.landingAdsb && c2.adsbKeepRunning, "the flat Config round-trips both", err);
            const Config p = effectiveFor(back, back.radios[1]);
            ok(!p.landingAdsb && !p.adsbKeepRunning, "the plain radio's flatten has neither");
        }
        // ★ The old single-radio file becomes a one-radio machine with them intact (migrateSingleRadio).
        ServerConfig m;
        ok(fromJson(R"({"configured":true,"adminPass":"x","landingAdsb":true,"adsbKeepRunning":true})", m, err)
           && m.radios.size() == 1 && m.radios[0].landingAdsb && m.radios[0].adsbKeepRunning,
           "★ a single-radio file migrates with both", err);
        // ★ A live patch (the radio process's own save) can switch keep-running off and leave the landing.
        Config live; live.landingAdsb = true; live.adsbKeepRunning = true;
        ok(fromJson(R"({"adsbKeepRunning":false})", live, err, false) && live.landingAdsb && !live.adsbKeepRunning,
           "a patch turning keep-running off leaves the landing alone", err);
        Config none;
        ok(!none.landingAdsb && !none.adsbKeepRunning, "★ never default on");
    }

    /* ★★★ beta96 THE LANDING MAP + KEEP-RUNNING MODES (vibe_keep_store.h) — every hop, and beta95's ADS-B pair migrating in
     *  unchanged. */
    std::printf("\nLanding map + keep-running modes travel every hop; beta95's ADS-B landing migrates unchanged\n");
    {
        ServerConfig s;
        s.configured = true; s.adminPass = "Test123";
        RadioConfig a; a.serial = "V4L1"; a.driver = "rtlsdr"; a.enabled = a.configured = true;
        a.landingAdsb = true; a.adsbKeepRunning = true;                          // beta95's words only
        RadioConfig v; v.serial = "V4L4"; v.driver = "rtlsdr"; v.enabled = v.configured = true;
        v.landingMap = "avmar"; v.landingModes = "vdl2"; v.mapKeep = true;       // beta96: VDL2 kept
        RadioConfig r; r.serial = "RSP1B"; r.driver = "sdrplay"; r.enabled = r.configured = true;
        r.landingMap = "avmar"; r.landingModes = "acars,vdl2"; r.mapKeep = false;
        s.radios = { a, v, r };
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && back.radios.size() == 3, "three radios round-trip", err);
        if (back.radios.size() == 3) {
            const RadioConfig& A = back.radios[0]; const RadioConfig& V = back.radios[1]; const RadioConfig& R = back.radios[2];
            ok(A.landingMap == "avmar" && A.landingModes == "adsb" && A.mapKeep && A.landingAdsb && A.adsbKeepRunning,
               "★ beta95's ADS-B + keep reads as the map, ADS-B, kept — and still says landingAdsb/adsbKeepRunning");
            ok(V.landingMap == "avmar" && V.landingModes == "vdl2" && V.mapKeep && !V.landingAdsb && !V.adsbKeepRunning,
               "★ VDL2 kept travels; the old ADS-B pair is OFF for it (an older build idles that radio, never lands in ADS-B)");
            ok(R.landingModes == "vdl2,acars" && !R.mapKeep, "the third radio's ACARS + VDL2 (not kept) is its own");
            const Config cv = effectiveFor(back, back.radios[1]);
            ok(cv.landingMap == "avmar" && cv.landingModes == "vdl2" && cv.mapKeep, "★ the flatten carries the map to the worker");
            Config c2;
            ok(fromJson(toJson(cv), c2, err, false) && c2.landingModes == "vdl2" && c2.mapKeep && !c2.landingAdsb, "the flat Config round-trips it", err);
        }
        // ★ a beta95 page or app saving only the old words: ADS-B off never clears a VDL2 landing it cannot know about…
        Config live; live.landingMap = "avmar"; live.landingModes = "vdl2"; live.mapKeep = true;
        ok(fromJson(R"({"landingAdsb":false,"adsbKeepRunning":false})", live, err, false) && live.landingModes == "vdl2" && live.mapKeep,
           "an old writer's ADS-B off leaves a VDL2 keep alone", err);
        // …but clears an ADS-B one
        Config la; la.landingMap = "avmar"; la.landingModes = "adsb"; la.mapKeep = true; la.landingAdsb = la.adsbKeepRunning = true;
        ok(fromJson(R"({"landingAdsb":false,"adsbKeepRunning":false})", la, err, false) && la.landingMap.empty() && !la.landingAdsb,
           "an old writer's ADS-B off clears an ADS-B landing", err);
        // the new words win over the old in the same body
        Config nw;
        ok(fromJson(R"({"landingAdsb":true,"adsbKeepRunning":true,"landingMap":"avmar","landingModes":"ais","mapKeep":true})", nw, err, false)
           && nw.landingModes == "ais" && nw.mapKeep && !nw.landingAdsb, "both sets in one body: the new words decide", err);
        // a single-radio file with beta95's ADS-B pair migrates onto its one radio
        ServerConfig m;
        ok(fromJson(R"({"configured":true,"adminPass":"x","landingAdsb":true,"adsbKeepRunning":false})", m, err)
           && m.radios.size() == 1 && m.radios[0].landingMap == "avmar" && m.radios[0].landingModes == "adsb" && !m.radios[0].mapKeep,
           "★ a single-radio beta95 file: ADS-B landing, not kept", err);
        Config none;
        ok(none.landingMap.empty() && none.landingModes.empty() && !none.mapKeep, "★ never default on");
        // ★★★ b96-bgsplit the BACKGROUND choice, every hop
        ok(none.bgMode.empty(), "★ background: manual by default");
        if (back.radios.size() == 3) {
            ok(back.radios[0].bgMode == "adsb" && back.radios[1].bgMode == "vdl2" && back.radios[2].bgMode.empty(),
               "★ the old words become the background: beta95 ADS-B kept → adsb, VDL2 kept → vdl2, not kept → manual");
        }
        ServerConfig sp; sp.configured = true; sp.adminPass = "Test123";
        RadioConfig la2; la2.serial = "LA"; la2.driver = "rtlsdr"; la2.enabled = la2.configured = true;
        la2.bgMode = "ais"; la2.landingFreq = 96.6e6; la2.demodMode = "wfm";                  // Listen-Amateur: bg AIS, FM landing
        RadioConfig mx; mx.serial = "MX"; mx.driver = "rtlsdr"; mx.enabled = mx.configured = true;
        mx.bgMode = "ais"; mx.landingMap = "avmar"; mx.landingModes = "adsb";                // bg AIS, land on the map in ADS-B
        sp.radios = { la2, mx };
        ServerConfig sb;
        ok(fromJson(toJson(sp), sb, err) && sb.radios.size() == 2, "two split radios round-trip", err);
        if (sb.radios.size() == 2) {
            const RadioConfig& L = sb.radios[0]; const RadioConfig& M = sb.radios[1];
            ok(L.bgMode == "ais" && L.landingMap.empty() && !L.mapKeep && !L.landingAdsb && !L.adsbKeepRunning,
               "★ bg AIS + FM landing: kept; the mirrors OFF (an older build idles, never lands in AIS)");
            ok(M.bgMode == "ais" && M.landingModes == "adsb" && M.landingAdsb && !M.adsbKeepRunning && !M.mapKeep,
               "★ bg AIS + map in ADS-B: the ADS-B landing mirrored, no keep mirror");
            const Config cl = effectiveFor(sb, sb.radios[0]);
            ok(cl.bgMode == "ais", "★ the flatten carries the background to the worker");
            Config c3; ok(fromJson(toJson(cl), c3, err, false) && c3.bgMode == "ais", "the flat Config round-trips it", err);
        }
        Config part; part.bgMode = "ais";
        ok(fromJson(R"({"users":3})", part, err, false) && part.bgMode == "ais", "a partial update leaves the background alone", err);
        Config old2; old2.bgMode = "ais";
        ok(fromJson(R"({"landingAdsb":false,"adsbKeepRunning":false})", old2, err, false) && old2.bgMode == "ais",
           "a beta95 writer's ADS-B off never clears background AIS", err);
        Config k96; k96.bgMode = "ais";
        ok(fromJson(R"({"landingMap":"avmar","landingModes":"vdl2","mapKeep":true})", k96, err, false) && k96.bgMode == "vdl2",
           "a b96-keeprun writer (keep words, no bgMode): the background follows them", err);
        Config both;
        ok(fromJson(R"({"landingMap":"avmar","landingModes":"vdl2","mapKeep":true,"bgMode":"ism:915"})", both, err, false) && both.bgMode == "ism:915" && !both.mapKeep,
           "bgMode in the body wins over mapKeep (ISM 915 — any band of the plan)", err);
    }

    std::printf("\nThe single-mode radio travels every hop; the owner's ticks stay underneath\n");
    {
        ServerConfig s;
        s.configured = true; s.adminPass = "Test123";
        RadioConfig p; p.serial = "PAUL"; p.driver = "rtlsdr"; p.enabled = p.configured = true;
        p.singleMode = "adsb"; p.blockedModes = "dab,ais";
        RadioConfig g; g.serial = "GEN"; g.driver = "rtlsdr"; g.enabled = g.configured = true;
        s.radios = { p, g };
        ServerConfig back;
        ok(fromJson(toJson(s), back, err) && back.radios.size() == 2 && back.radios[0].singleMode == "adsb" && back.radios[1].singleMode.empty(),
           "★ singleMode per radio, General by default", err);
        if (back.radios.size() == 2) {
            ok(back.radios[0].blockedModes == "dab,ais", "★ the owner's own ticks are kept untouched underneath (General gives them back)");
            ok(effectiveFor(back, back.radios[0]).singleMode == "adsb", "the flatten carries it to the worker");
        }
        Config c;
        ok(fromJson(R"({"singleMode":"ism:868"})", c, err, false) && c.singleMode == "ism:868", "ISM on its band", err);
        ok(fromJson(R"({"singleMode":"rm -rf"})", c, err, false) && c.singleMode.empty(), "a token it does not know is General", err);
        ok(fromJson(R"({"singleMode":"sat"})", c, err, false) && c.singleMode == "sat", "SATELLITES", err);
    }

    // ★★ beta91 a GET body sent back whole: spotReportStatus (read-only status, folded into GET /vibeserver/config) carries
    //    its OWN "radios" list AHEAD of the real one — the radios must come from the top level, never the status rows
    {
        const std::string back = R"({"name":"Round trip","adminPass":"Test123",)"
            R"("spotReportStatus":{"on":false,"radios":[{"on":false,"label":"Test radio","grid":"IO92nh"}]},)"
            R"("dirStatus":{"running":false,"error":""},)"
            R"("radios":[{"serial":"rt-1","label":"Test radio","enabled":true,"configured":true,"users":4}]})";
        ServerConfig s; std::string err;
        ok(fromJson(back, s, err), "a GET body sent back loads", err);
        ok(s.radios.size() == 1 && s.radios[0].serial == "rt-1", "★ its radio is the REAL one, not the status row",
           std::to_string(s.radios.size()) + (s.radios.empty() ? "" : " " + s.radios[0].serial));
        const std::string onlyStatus = R"({"name":"x","spotReportStatus":{"radios":[{"label":"A"}]}})";
        ServerConfig s2; std::string e2;
        (void)fromJson(onlyStatus, s2, e2);
        bool took = false; for (const auto& r : s2.radios) if (r.label == "A") took = true;
        ok(!took, "no top-level radios: the status rows are never taken as radios (an old file's one-radio migration may still apply)");
        const std::string inStr = R"({"name":"a "radios": [] trick","radios":[{"serial":"rt-2","enabled":true,"configured":true}]})";
        ServerConfig s3; std::string e3;
        ok(fromJson(inStr, s3, e3) && s3.radios.size() == 1 && s3.radios[0].serial == "rt-2", "a key-like text inside a string is skipped");
    }

    std::printf("\n%s%d checks\n", failures ? "FAILURES — " : "", checks);
    if (failures) std::printf("%d FAILED\n", failures);
    return failures ? 1 : 0;
}
