// ★★★ THE ETTUS USRP B2xx's POLICY AND WIRE SHAPE, TESTED WITHOUT A RADIO (V12, 2026-11-02 — docs/v12/USRP.md).
//
// No B2xx exists on the build Mac. Every DECISION usrp_source.cpp and the shim make comes from vibe_usrp_caps.h, so
// this drives that header: the USB ids, the rates by USB link and the default by host, the gain list read from a
// range, the RX ports and their labels (and that those labels survive the owner's per-band aerial parser), which
// image file is loaded (owner override first, per file), and the `radio` object hwinfo carries — from a stubbed
// CapsView, so the shape is checked without UHD.
// ★ Built two ways. scripts/run-tests.sh compiles it header-only (no UHD): then UsrpSource is the inline stub, and
//   the stub's promises are checked (zero devices, a refusal in words). The CMake target test-usrp-caps, made only
//   where UHD is linked (amd64 / arm64 / Mac), defines VIBE_HAVE_USRP and links the real source: then "no USRP on
//   this machine" must be a clean answer, not a hang, an exception or a firmware download.
#include "usrp_source.h"
#include "vibe_usrp_caps.h"
#include "vibe_usrp_images.h"
#include "vibeserver_config.h"
#include "vibe_bands.h"
#include "sdr_presence.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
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
static bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }
static void touch(const std::string& p) { FILE* f = std::fopen(p.c_str(), "w"); if (f) { std::fputs("x", f); std::fclose(f); } }

using namespace vibe::usrpcaps;

int main() {
    std::printf("== USB identity\n");
    ok(nameForUsbId(0x2500, 0x0020) && std::string(nameForUsbId(0x2500, 0x0020)) == "B200/B210",
       "2500:0020 is \"B200/B210\" — the PID cannot tell them apart, so the name does not guess");
    ok(nameForUsbId(0x2500, 0x0021) && std::string(nameForUsbId(0x2500, 0x0021)) == "B200mini", "2500:0021 B200mini");
    ok(nameForUsbId(0x2500, 0x0022) && std::string(nameForUsbId(0x2500, 0x0022)) == "B205mini", "2500:0022 B205mini");
    ok(nameForUsbId(0x3923, 0x7814) && std::string(nameForUsbId(0x3923, 0x7814)) == "B210", "3923:7814 NI-branded B210");
    ok(!nameForUsbId(0x0bda, 0x2838), "an RTL dongle is not a USRP");
    ok(!nameForUsbId(0x04b4, 0x00f3), "a bare Cypress FX3 bootloader is not claimed as a USRP");
    ok(displayName("B210", "30AD2C1") == "Ettus USRP B210 (30AD2C1)", "display name carries the serial");
    ok(displayName("", "") == "Ettus USRP B2xx", "no model, no serial — still a name, never empty");
    // ★★ 2026-11-02, a tester's B210 clone: the descriptor read "31A0B7C ?" and the Setup page refused it.
    ok(cleanSerial("31A0B7C ?") == "31A0B7C", "a clone's serial with a space and a '?' after it is its leading part");
    ok(cleanSerial("30AD2C1") == "30AD2C1", "a clean serial is unchanged");
    ok(cleanSerial("  F5A3B2\x01junk") == "F5A3B2", "leading blanks dropped, cut at the first byte a serial cannot hold");
    ok(cleanSerial("???") == "", "all junk: no serial (found by type alone)");
    ok(cleanSerial(std::string(100, 'A')).size() == 64, "never longer than a config serial may be");

    std::printf("== sample rates\n");
    const auto r2 = ratesFor(2), r3 = ratesFor(3), r0 = ratesFor(0);
    ok(!r2.empty() && r2.back() == 8000000u, "USB 2 tops out at 8 MS/s");
    ok(!r3.empty() && r3.back() == 16000000u, "USB 3 tops out at 16 MS/s");
    ok(r0 == r2, "an UNKNOWN link is treated as USB 2 — the conservative reading");
    ok(r2.front() == 1000000u && r3.front() == 1000000u, "1 MS/s floor on both");
    bool asc = true; for (size_t i = 1; i < r3.size(); i++) asc = asc && r3[i] > r3[i - 1];
    ok(asc, "the list is ascending and has no duplicates");
    ok(defaultRate(Host::Arm64) == 2400000u, "arm64 (Pi 4/5 class) defaults to 2.4 MS/s");
    ok(defaultRate(Host::X86_64) == 4000000u && defaultRate(Host::Apple) == 4000000u, "x86-64 and the Mac default to 4 MS/s");
    ok(nearestRate(r2, 0, Host::Arm64) == 2400000u, "a fresh radio (no saved rate) gets the host default");
    ok(nearestRate(r2, 2.4e6, Host::X86_64) == 2400000u, "an RTL-era saved 2.4 MS/s is kept");
    ok(nearestRate(r2, 20e6, Host::X86_64) == 8000000u, "a saved 20 MS/s on USB 2 snaps to 8");
    ok(nearestRate(r3, 12e6, Host::X86_64) == 12500000u, "12 MS/s on USB 3 snaps to 12.5");
    ok(nearestRate({}, 2e6, Host::Arm64) == 0, "an empty list answers 0, never a guess");
    ok(nearestRate(r2, 2048000.0, Host::Arm64) == 2048000u && nearestRate(r3, 2048000.0, Host::X86_64) == 2048000u,
       "DAB's 2.048 MS/s is offered exactly (it was 2.0 -> readback fail -> 2.4: two re-rates every DAB block change)");

    std::printf("== the USB link (b101, vibe_usb_link.h — the same rule as the RX888)\n");
    {
        ok(toLibusb(2) == vibe::usblink::kHigh && toLibusb(3) == vibe::usblink::kSuper && toLibusb(0) == vibe::usblink::kUnknown,
           "this radio's speed scale maps onto libusb's");
        ok(vibe::usblink::fits(8e6, kBytesPerSample, vibe::usblink::kHigh) && !vibe::usblink::fits(10e6, kBytesPerSample, vibe::usblink::kHigh),
           "8 MS/s of sc16 (32 MB/s) fits USB 2's 35 MB/s; 10 does not — the old typed 8 MS/s top, now derived");
        const std::string n2 = usbNote(2, 8e6);
        ok(n2.find("USB 2") != std::string::npos && n2.find("8 MS/s") != std::string::npos && n2.find("USB 3 port") != std::string::npos
           && n2.find("power supply") != std::string::npos && usbNote(3, 16e6).empty() && usbNote(0, 8e6).empty(),
           "USB 2: the words name the link, the top, the fix and the B210's power; none on USB 3 or unknown", n2);
        linkCap() = 5e6;
        const auto c2 = ratesFor(2), c3 = ratesFor(3);
        ok(!c2.empty() && c2.back() == 5000000u && c3.back() == 16000000u, "a remembered step-down caps USB 2 (5 MS/s), never USB 3");
        ok(vibe::usblink::stepDown(std::vector<double>(r2.begin(), r2.end()), 8e6) == 5e6, "the step from 8 MS/s is 5");
        ok(vibe::usblink::linkBound(8e6, kBytesPerSample, vibe::usblink::kHigh) && vibe::usblink::linkBound(5e6, kBytesPerSample, vibe::usblink::kHigh)
           && !vibe::usblink::linkBound(4e6, kBytesPerSample, vibe::usblink::kHigh), "link-bound on USB 2 above 4.4 MS/s; at 4 a drop is the host's");
        linkCap() = 0;
        ok(ratesFor(2).back() == 8000000u, "no cap: 8 MS/s again");
        /* ★★★ b101 rate-step: the owner's automatic step-down works on ANY link (Stuart 12-05) — a cap made on USB 3 applies
         *  on USB 3 only, a USB 2 one on USB 2 (and unknown, read as USB 2) only; keepHz (the saved rate) cannot defeat it */
        linkCap() = 12500000; linkCapSpeed() = vibe::usblink::kSuper;
        const auto k3 = ratesFor(3, 0, 16000000), k2 = ratesFor(2);
        ok(!k3.empty() && k3.back() == 12500000u && k2.back() == 8000000u && linkCapApplies(3) && !linkCapApplies(2),
           "a USB 3 step-down caps USB 3 (16 → 12.5 MS/s, even with 16 the saved rate), never USB 2");
        linkCap() = 5000000; linkCapSpeed() = vibe::usblink::kHigh;
        ok(ratesFor(2).back() == 5000000u && ratesFor(0).back() == 5000000u && ratesFor(3).back() == 16000000u,
           "a USB 2 step-down caps USB 2 and unknown, never USB 3");
        linkCap() = 0; linkCapSpeed() = 0;
        {
            using A = vibe::usblink::DropAction;
            const auto r3 = ratesFor(3);
            const std::vector<double> d3(r3.begin(), r3.end());
            ok(vibe::usblink::onDrops(false, d3, 16e6).action == A::kAdvise, "OFF (the default): a USRP overflowing at 16 MS/s is warned about, never restarted");
            const auto st = vibe::usblink::onDrops(true, d3, 16e6);
            ok(st.action == A::kStep && st.toHz == 12.5e6, "ON: 16 → 12.5 MS/s on USB 3 (no link-bound requirement once opted in)");
            ok(vibe::usblink::onDrops(true, d3, 1e6).action == A::kNothingLower, "at 1 MS/s: nothing lower");
        }
        CapsView c; c.usbSpeed = 2; c.rates = ratesFor(2); c.usbNote = usbNote(2, 8e6); c.stepNote = "It overflowed at 8 MS/s";
        const std::string j = capsJson(c);
        ok(j.find("\"usbNote\":\"This USRP is connected at USB 2") != std::string::npos && j.find("\"stepNote\":\"It overflowed") != std::string::npos,
           "hwinfo carries the link note and the step-down");
        ok(j.find("dropping") == std::string::npos, "a step is not flagged as a warning");
        c.dropping = true; c.stepNote = vibe::usblink::adviseNote(8e6, 5e6, "4 buffers were lost in the last minute");
        const std::string jw = capsJson(c);
        ok(jw.find("\"dropping\":true") != std::string::npos && jw.find("drop to a lower rate automatically") != std::string::npos,
           "a warning (step-down off): flagged `dropping`, the words name the box to tick");
    }

    std::printf("== gain\n");
    const auto g = gainList(0, 76, 1);   // UHD 4.9.0.1's AD9361 RX range (ad9361_ctrl.hpp)
    ok(g.size() == 77 && g.front() == 0 && g.back() == 760, "0-76 dB in 1 dB steps = 77 entries, in tenths");
    ok(gainList(0, 76, 0.25).size() == 77, "a sub-dB step is listed at 1 dB");
    ok(gainList(10, 5, 1).empty() && gainList(0, 10, -1).size() == 11, "stop < start = empty; a bad step = 1 dB");
    ok(nearestGain(g, 305) == 300 || nearestGain(g, 305) == 310, "nearest step to 30.5 dB");
    ok(nearestGain(g, 9999) == 760 && nearestGain(g, -50) == 0, "clamped to the range");

    std::printf("== RX ports\n");
    const auto b200 = ports({{"TX/RX", "RX2"}});
    const auto l200 = labels(b200, 1);
    ok(l200.size() == 2 && l200[0] == "RX2" && l200[1] == "TX/RX", "B200: RX2 first, then TX/RX, no channel letter");
    const auto b210 = ports({{"TX/RX", "RX2"}, {"TX/RX", "RX2"}});
    const auto l210 = labels(b210, 2);
    ok(l210.size() == 4 && l210[0] == "RX2 (A)" && l210[1] == "TX/RX (A)" && l210[2] == "RX2 (B)" && l210[3] == "TX/RX (B)",
       "B210: both channels, socket then (channel)");
    ok(labels(ports({{"RX2"}}), 1).empty(), "ONE choice publishes NO list — no selector is drawn");
    ok(labels(ports({{"RX2", "CAL"}}), 1).empty(), "an internal path is never offered as a socket");
    Port pt;
    ok(portFor(b210, 2, "rx2 (b)", pt) && pt.chan == 1 && pt.socket == "RX2", "a label maps back, case-insensitively");
    ok(!portFor(b210, 2, "RX1", pt) && !portFor(b200, 1, "RX2 (B)", pt), "a port the radio does not have is refused");
    for (const auto& l : l210) ok(l.find(':') == std::string::npos, "no label contains a colon (the aerial parser splits on it)", l);
    {
        // ★ The owner's per-band aerial list, through the SAME parser the server uses (vibe_bands.h).
        const auto rules = vibebands::parseAntennaList("0-400MHz RX2, 400MHz+ TX/RX");
        ok(vibebands::antennaAt(rules, 100e6) == "RX2", "\"0-400MHz RX2\" picks RX2 at 100 MHz", vibebands::antennaAt(rules, 100e6));
        ok(vibebands::antennaAt(rules, 1.2e9) == "TX/RX", "\"400MHz+ TX/RX\" picks TX/RX at 1.2 GHz", vibebands::antennaAt(rules, 1.2e9));
        const auto r210 = vibebands::parseAntennaList("0-400MHz RX2 (A), 400MHz+ RX2 (B)");
        const std::string a = vibebands::antennaAt(r210, 100e6), b = vibebands::antennaAt(r210, 2e9);
        ok(portFor(b210, 2, a, pt) && pt.chan == 0, "a B210 rule \"RX2 (A)\" resolves to channel A", a);
        ok(portFor(b210, 2, b, pt) && pt.chan == 1, "a B210 rule \"RX2 (B)\" resolves to channel B", b);
    }

    std::printf("== images\n");
    ok(std::string(firmwareFile()) == "usrp_b200_fw.hex", "firmware is UHD's usrp_b200_fw.hex");
    ok(std::string(fpgaFileFor("B210")) == "usrp_b210_fpga.bin" && std::string(fpgaFileFor("B200")) == "usrp_b200_fpga.bin",
       "B200 / B210 FPGA names");
    ok(std::string(fpgaFileFor("B200mini")) == "usrp_b200mini_fpga.bin" && std::string(fpgaFileFor("B206mini")) == "usrp_b205mini_fpga.bin",
       "minis — and the B206mini takes the B205mini image, as UHD maps it");
    ok(fpgaFileFor("X310") == nullptr && fpgaFileFor("") == nullptr, "anything else has no image — refused in words, not guessed");
    {
        char tmpl[] = "/tmp/vibe-usrp-test-XXXXXX";
        const char* d = mkdtemp(tmpl);
        ok(d != nullptr, "a scratch directory");
        if (d) {
            const std::string root = d, ovr = root + "/override", ship = root + "/ship";
            mkdir(ovr.c_str(), 0755); mkdir(ship.c_str(), 0755);
            touch(ship + "/usrp_b200_fw.hex"); touch(ship + "/usrp_b210_fpga.bin");
            const std::vector<std::string> dirs = { "", ovr, ship };
            ok(resolveImage("usrp_b210_fpga.bin", dirs) == ship + "/usrp_b210_fpga.bin", "with no override, the shipped image");
            touch(ovr + "/usrp_b210_fpga.bin");   // ★ a clone's third-party FPGA image, put there by its owner
            ok(resolveImage("usrp_b210_fpga.bin", dirs) == ovr + "/usrp_b210_fpga.bin", "the owner's override wins");
            ok(resolveImage("usrp_b200_fw.hex", dirs) == ship + "/usrp_b200_fw.hex",
               "PER FILE: an override of the FPGA alone still takes our firmware");
            ok(resolveImage("usrp_b200mini_fpga.bin", dirs).empty(), "missing everywhere = \"\" (a broken install, said in words)");
            mkdir((ship + "/usrp_b205mini_fpga.bin").c_str(), 0755);
            ok(resolveImage("usrp_b205mini_fpga.bin", dirs).empty(), "a DIRECTORY with the image's name is not an image");
            ok(resolveImage("usrp_b200_fw.hex", { ship + "/" }) == ship + "/usrp_b200_fw.hex", "a trailing slash is not doubled");
            std::string rm = "rm -rf '" + root + "'"; (void)!std::system(rm.c_str());
        }
    }

    std::printf("== hwinfo radio object (stubbed CapsView)\n");
    {
        CapsView c;
        c.model = "B210"; c.serial = "30AD2C1"; c.hasAgc = true; c.agcOn = false; c.usbSpeed = 3;
        c.fminHz = 50e6; c.fmaxHz = 6e9; c.rates = ratesFor(3); c.antennas = l210; c.antenna = "RX2 (A)";
        const std::string j = capsJson(c);
        ok(j.rfind(",\"radio\":{", 0) == 0 && j.back() == '}', "a `,\"radio\":{…}` fragment, as radioCapsJson returns");
        ok(has(j, "\"driver\":\"usrp\"") && has(j, "\"model\":\"USRP B210\"") && has(j, "\"serial\":\"30AD2C1\""), "driver, model, serial");
        ok(has(j, "\"ranges\":[[50000000,6000000000]]"), "the radio's own tuning range", j);
        ok(has(j, "\"rates\":[1000000,") && has(j, ",16000000]"), "the USB 3 rate list");
        ok(has(j, "\"antennas\":[\"RX2 (A)\",\"TX/RX (A)\",\"RX2 (B)\",\"TX/RX (B)\"]") && has(j, "\"antenna\":\"RX2 (A)\""),
           "the ports and the one in use travel together");
        ok(has(j, "\"hwAgc\":true") && has(j, "\"agcOn\":false") && has(j, "\"usb\":3"), "AGC capability + state, USB link");
        ok(has(j, "\"vibeAgc\":false"), "the chip's own AGC is not called VibeAGC");
        c.vibeAgc = true; c.agcOn = true;
        ok(has(capsJson(c), "\"vibeAgc\":true"), "VibeAGC is named when it is the loop");
        c.vibeAgc = false; c.agcOn = false;
        {   // ★★ 12-19 the gain listeners are told (Stuart's B210: slider 76, radio 40)
            ok(liveGainTenth(true, true, 400) == 400 && liveGainTenth(false, true, 760) == 760, "the live gain: the loop's, or the one set by hand");
            ok(liveGainTenth(true, false, 400) == -1, "the chip's own AGC: no figure is claimed");
            int last = -1;
            ok(liveGainMove(true, 400, last) == 0 && liveGainMove(true, 400, last) == 0, "a start and a hold say nothing");
            ok(liveGainMove(true, 410, last) == 1 && liveGainMove(true, 380, last) == -1, "a step up and a step down are told");
            ok(liveGainMove(false, 600, last) == 0 && liveGainMove(true, 600, last) == 0, "a gain set by hand is never told as the loop's");
        }
        ok(has(j, "\"hasBiasT\":false") && has(j, "\"noDirectSampling\":true") && has(j, "\"noTunerBw\":true"),
           "what it has NOT is said, so nothing dead is drawn");
        c.antennas = labels(b200, 1); c.antenna = "RX2"; c.model = "B200mini"; c.hasAgc = false; c.agcOn = true; c.usbSpeed = 2;
        const std::string j2 = capsJson(c);
        ok(has(j2, "\"antennas\":[\"RX2\",\"TX/RX\"]") && has(j2, "\"model\":\"USRP B200mini\""), "B200mini: two plain sockets");
        ok(has(j2, "\"hwAgc\":false") && has(j2, "\"agcOn\":false"), "no AGC capability = agcOn can never read true");
        c.antennas.clear(); c.antenna = "";
        const std::string j3 = capsJson(c);
        ok(has(j3, "\"antennas\":[]") && !has(j3, "\"antenna\":"), "one socket: an EMPTY list and no `antenna` field");
        c.serial = "a\"b\\c";
        ok(has(capsJson(c), "\"serial\":\"a\\\"b\\\\c\""), "device-supplied strings are escaped");
    }

    std::printf("== owner options: what is offered (fake capability lists)\n");
    {
        const std::vector<std::string> b210Clock = {"internal", "external", "gpsdo"};   // UHD lists gpsdo on every B210
        ok(hasGpsdo({"ref_locked", "gps_locked", "gps_time"}) && !hasGpsdo({"ref_locked"}), "a GPSDO is fitted only with a gps_locked sensor");
        const auto noG = sourceChoices(b210Clock, false), withG = sourceChoices(b210Clock, true);
        ok(noG.size() == 2 && noG[0] == "internal" && noG[1] == "external", "no GPSDO fitted → no GPSDO choice, though UHD lists it");
        ok(withG.size() == 3 && withG[2] == "gpsdo", "a GPSDO fitted → offered");
        ok(sourceChoices({"internal"}, false).empty(), "one source = NO selector");
        ok(sourceChoices({}, true).empty(), "nothing reported = nothing offered");
        ok(sourceChoices({"none", "internal", "external", "mimo"}, false) == std::vector<std::string>({"internal", "external"}),
           "UHD's other names (none, mimo) are not offered");
        ok(refuseSource("", noG, "reference clock").empty() && refuseSource("internal", {}, "reference clock").empty(),
           "internal / unset is never refused, even with no choice");
        ok(refuseSource("external", noG, "reference clock").empty(), "a listed source is accepted");
        ok(has(refuseSource("gpsdo", noG, "reference clock"), "no GPSDO fitted"), "a GPSDO asked of a board without one is refused in words",
           refuseSource("gpsdo", noG, "reference clock"));
        ok(has(refuseSource("external", {}, "time source"), "does not offer"), "a source the radio did not list is refused in words");
        ok(has(refuseSource("bogus", noG, "reference clock"), "not a reference clock"), "an unknown name is refused");
        ok(has(refuseCombination("B200mini", "external", "external"), "one reference socket"), "a mini cannot take external for both");
        ok(refuseCombination("B210", "external", "external").empty(), "a B210 can (separate REF and PPS sockets)");

        ok(!bwRangeUseful(0, 0) && !bwRangeUseful(56e6, 56e6) && !bwRangeUseful(1e6, 1.5e6), "a trivial bandwidth range is no control");
        ok(bwRangeUseful(200e3, 56e6), "the AD9361's 0.2-56 MHz range is a control");
        ok(bwChoices(0, 0).empty(), "trivial range → no bandwidth choices");
        const auto bc = bwChoices(200e3, 56e6);
        ok(!bc.empty() && bc.front() == 200000u && bc.back() == 56000000u, "choices span the radio's own range");
        bool inside = true; for (auto b : bwChoices(1e6, 10e6)) inside = inside && b >= 1000000u && b <= 10000000u;
        ok(inside, "never a choice outside the range");
        OptionCaps oc; oc.bwLo = 200e3; oc.bwHi = 56e6; oc.bwAdjustable = true;
        Options o; o.rxBwHz = 5e6;
        ok(refuseBw(5e6, oc).empty() && bwFor(o, 2.4e6, oc) == 5e6, "a fixed bandwidth inside the range is used");
        o.rxBwHz = 0;
        ok(bwFor(o, 2.4e6, oc) == 2.4e6, "AUTO follows the sample rate");
        o.rxBwHz = 80e6;
        ok(has(refuseBw(80e6, oc), "outside") && bwFor(o, 4e6, oc) == 4e6, "outside the range: refused in words, AUTO used");
        OptionCaps fixedBw;
        o.rxBwHz = 5e6;
        ok(has(refuseBw(5e6, fixedBw), "cannot be set") && bwFor(o, 4e6, fixedBw) == 4e6, "a radio with no bandwidth control: AUTO, said");

        Options saved;
        ok(validateSaved(saved).empty(), "the defaults pass the save");
        ok(saved.dcOffset && saved.iqBalance, "DC-offset and IQ-balance correction default ON (UHD's default)");
        saved.clock = "gpsdo"; saved.time = "external"; saved.rxBwHz = 10e6;
        ok(validateSaved(saved).empty(), "known names and a real bandwidth pass the save (the RADIO decides if it has them)");
        saved.clock = "/etc/passwd";
        ok(!validateSaved(saved).empty(), "an unknown clock name is refused at the save");
        saved.clock = ""; saved.rxBwHz = 1;
        ok(!validateSaved(saved).empty(), "an impossible bandwidth is refused at the save");
    }

    std::printf("== owner options in hwinfo (stubbed view)\n");
    {
        CapsView c;
        c.model = "B210"; c.rates = ratesFor(3);
        const std::string none = capsJson(c);
        ok(has(none, "\"clockSources\":[]") && has(none, "\"gpsdo\":false") && has(none, "\"dcOffset\":false")
           && !has(none, "\"dcOffsetOn\"") && !has(none, "rxBwRange") && !has(none, "refLocked") && !has(none, "\"clock\":"),
           "a radio that reported nothing: empty lists, false capabilities, no state — nothing to draw", none);
        c.oc.clockSources = {"internal", "external"}; c.oc.timeSources = {"internal", "external"};
        c.oc.dcOffset = c.oc.iqBalance = true; c.oc.bwLo = 200e3; c.oc.bwHi = 56e6; c.oc.bwAdjustable = true; c.oc.refSensor = true;
        c.clock = "external"; c.time = "internal"; c.refLocked = 1; c.dcOffsetOn = true; c.iqBalanceOn = false;
        c.rxBwHz = 2.4e6; c.rxBwAuto = true; c.optionsNote = "this radio has no GPSDO fitted, so the reference clock stays internal";
        const std::string j = capsJson(c);
        ok(has(j, "\"clockSources\":[\"internal\",\"external\"]") && has(j, "\"clock\":\"external\"") && has(j, "\"refLocked\":true"),
           "the clock choices, the clock in force and its lock");
        ok(has(j, "\"dcOffset\":true,\"dcOffsetOn\":true") && has(j, "\"iqBalance\":true,\"iqBalanceOn\":false"), "correction capability + state together");
        ok(has(j, "\"rxBwRange\":[200000,56000000]") && has(j, "\"rxBwChoices\":[200000,") && has(j, "\"rxBwAuto\":true") && has(j, "\"rxBwHz\":2400000"),
           "the bandwidth range, choices, AUTO and the figure in force");
        ok(has(j, "\"optionsNote\":\"this radio has no GPSDO"), "a refusal travels in words");
        ok(!has(j, "gpsLocked"), "no GPSDO = no GPS lock field");
        c.oc.gpsdo = true; c.gpsLocked = 0;
        ok(has(capsJson(c), "\"gpsdo\":true,\"gpsLocked\":false"), "a GPSDO fitted: its lock state");
    }

    std::printf("== owner options persisted per radio (vsconfig)\n");
    {
        vsconfig::RadioConfig r;
        ok(r.usrpClock.empty() && r.usrpDcOffset && r.usrpIqBalance && r.usrpRxBw == 0, "a new radio: internal, both corrections on, AUTO");
        ok(!r.autoStepDown, "★ b101 a new radio: automatic step-down OFF (warn, never a surprise restart)");
        r.autoStepDown = true;
        r.serial = "31A0B7C"; r.driver = "usrp";
        r.usrpClock = "external"; r.usrpTime = "gpsdo"; r.usrpDcOffset = false; r.usrpIqBalance = true; r.usrpRxBw = 5000000;
        vsconfig::ServerConfig s; s.radios.push_back(r);
        const std::string js = vsconfig::toJson(s);
        vsconfig::ServerConfig back; std::string e;
        ok(vsconfig::fromJson(js, back, e) && back.radios.size() == 1, "the machine config round-trips", e);
        if (!back.radios.empty()) {
            const auto& b = back.radios[0];
            ok(b.usrpClock == "external" && b.usrpTime == "gpsdo" && !b.usrpDcOffset && b.usrpIqBalance && b.usrpRxBw == 5000000,
               "every USRP option survives the save and the load");
            const vsconfig::Config eff = vsconfig::effectiveFor(back, b);
            ok(eff.usrpClock == "external" && !eff.usrpDcOffset && eff.usrpRxBw == 5000000, "and reaches the radio's effective config");
            ok(b.autoStepDown && eff.autoStepDown, "★ b101 the owner's autoStepDown survives the save + load and reaches the effective config");
        }
        vsconfig::ServerConfig old; std::string e2;
        ok(vsconfig::fromJson("{\"radios\":[{\"serial\":\"X1\",\"driver\":\"usrp\"}]}", old, e2) && !old.radios.empty()
           && old.radios[0].usrpDcOffset && old.radios[0].usrpIqBalance && old.radios[0].usrpClock.empty() && !old.radios[0].autoStepDown,
           "a config written before these existed reads as the defaults", e2);
    }

    std::printf("== the board's own image: names, sizes, contents\n");
    {
        ok(ownerImageName("usrp_b210_fpga.bin") && ownerImageName("usrp_b200_fw.hex"), "UHD's own names are accepted");
        ok(!ownerImageName("../usrp_b210_fpga.bin") && !ownerImageName("/etc/passwd") && !ownerImageName("usrp_b210_fpga.bin.bak")
           && !ownerImageName(""), "nothing else is a name — never a path");
        ok(refuseImageSize("usrp_b210_fpga.bin", 5207532).empty(), "a 5.2 MB 7-series clone image is a plausible size");
        ok(refuseImageSize("usrp_b210_fpga.bin", 4224356).empty(), "Ettus's 4.2 MB Spartan-6 image is a plausible size");
        ok(!refuseImageSize("usrp_b210_fpga.bin", 500000).empty() && !refuseImageSize("usrp_b210_fpga.bin", 17u << 20).empty(),
           "an FPGA image below 1 MB or above 16 MB is refused");
        ok(refuseImageSize("usrp_b200_fw.hex", 514346).empty() && !refuseImageSize("usrp_b200_fw.hex", 9u << 20).empty(),
           "the FX3 firmware's own size bounds");
        // ★ synthetic heads — never the tester's file (it has no licence to be in the repo)
        std::vector<unsigned char> s7(256, 0xFF), s6(256, 0xFF);
        const unsigned char bw[8] = {0x00, 0x00, 0x00, 0xBB, 0x11, 0x22, 0x00, 0x44}, sync[4] = {0xAA, 0x99, 0x55, 0x66};
        std::copy(bw, bw + 8, s7.begin() + 0x20); std::copy(sync, sync + 4, s7.begin() + 0x30);
        std::copy(sync, sync + 4, s6.begin() + 0x10);
        ok(classifyImage(s7.data(), s7.size()) == ImageKind::Series7, "FF, the bus-width detect, FF, the sync word = 7-series");
        ok(classifyImage(s6.data(), s6.size()) == ImageKind::Spartan6, "FF then the sync word, no bus-width detect = Spartan-6");
        ok(has(imageKindWords(ImageKind::Series7), "7-series (Kintex/Artix)") && has(imageKindWords(ImageKind::Spartan6), "Spartan-6"),
           "both are named for the owner");
        ok(refuseImageHead("usrp_b210_fpga.bin", s7.data(), s7.size()).empty() && refuseImageHead("usrp_b210_fpga.bin", s6.data(), s6.size()).empty(),
           "either bitstream is accepted as an FPGA image");
        std::vector<unsigned char> late(512, 0xFF); std::copy(sync, sync + 4, late.begin() + 300);
        ok(!refuseImageHead("usrp_b210_fpga.bin", late.data(), late.size()).empty(), "a sync word past the first 256 bytes is not a bitstream");
        const unsigned char zip[] = "PK\x03\x04rest", html[] = "  <!doctype html>", hex[] = ":0400000000000000FC\n",
                            img[] = "CY\x1c\xb0rest", junk[] = "\x01\x02\x03\x04\x05\x06\x07\x08";
        ok(has(refuseImageHead("usrp_b210_fpga.bin", zip, sizeof zip - 1), "zip"), "a zip is refused, saying unzip it");
        ok(has(refuseImageHead("usrp_b210_fpga.bin", html, sizeof html - 1), "web page"), "a saved web page is refused");
        ok(has(refuseImageHead("usrp_b210_fpga.bin", junk, sizeof junk - 1), "not a Xilinx FPGA bitstream"), "anything else is refused in words");
        ok(has(refuseImageHead("usrp_b210_fpga.bin", hex, sizeof hex - 1), "FX3 firmware"), "firmware under the FPGA's name is refused");
        ok(refuseImageHead("usrp_b200_fw.hex", hex, sizeof hex - 1).empty(), "Intel HEX is accepted as the firmware");
        ok(classifyImage(img, sizeof img - 1) == ImageKind::Fx3Img && has(refuseImageHead("usrp_b200_fw.hex", img, sizeof img - 1), "Intel HEX"),
           "an FX3 .img is recognised by its CY signature and refused (UHD loads only .hex)");
        ok(!refuseImageHead("usrp_b200_fw.hex", s7.data(), s7.size()).empty(), "a bitstream is not firmware");
    }

    std::printf("== the board's own image: the folder (write, list, remove)\n");
    {
        char tmpl[] = "/tmp/vibe-usrp-own-XXXXXX";
        const char* d = mkdtemp(tmpl);
        if (d) {
            const std::string dir = std::string(d) + "/uhd-images";   // ★ created by the first write
            std::vector<unsigned char> img(2u << 20, 0x5A);
            std::fill(img.begin(), img.begin() + 0x20, 0xFF);
            const unsigned char bw[8] = {0x00, 0x00, 0x00, 0xBB, 0x11, 0x22, 0x00, 0x44}, sync[4] = {0xAA, 0x99, 0x55, 0x66};
            std::copy(bw, bw + 8, img.begin() + 0x20); std::fill(img.begin() + 0x28, img.begin() + 0x30, 0xFF);
            std::copy(sync, sync + 4, img.begin() + 0x30);
            std::string err;
            {
                vibe::usrpimages::Writer w;
                bool okw = w.begin(dir, "usrp_b210_fpga.bin", img.size(), err);
                for (size_t off = 0; okw && off < img.size(); off += 7000)
                    okw = w.write(img.data() + off, std::min<size_t>(7000, img.size() - off), err);
                ok(okw && w.finish(err), "a 7-series image is written in pieces and saved", err);
            }
            const auto l = vibe::usrpimages::list(dir);
            ok(l.size() == 1 && l[0].name == "usrp_b210_fpga.bin" && l[0].bytes == (long long)img.size(), "it is listed under UHD's name");
            ok(has(vibe::usrpimages::listJson(dir), "7-series"), "the listing says what it is");
            ok(resolveImage("usrp_b210_fpga.bin", {dir, "/nonexistent"}) == dir + "/usrp_b210_fpga.bin", "and the image search finds it first");
            {
                vibe::usrpimages::Writer w;
                std::vector<unsigned char> bad(2u << 20, 0x00);
                bool okw = w.begin(dir, "usrp_b210_fpga.bin", bad.size(), err);
                okw = okw && w.write(bad.data(), bad.size(), err);
                ok(!okw && has(err, "not a Xilinx"), "a bad replacement is refused…", err);
            }
            ok(vibe::usrpimages::sameFile(dir + "/usrp_b210_fpga.bin", dir + "/usrp_b210_fpga.bin") == 1
               && vibe::usrpimages::list(dir).size() == 1 && vibe::usrpimages::list(dir)[0].bytes == (long long)img.size(),
               "…and the good one is left exactly as it was");
            {
                DIR* dd = opendir(dir.c_str()); int n = 0;
                while (dd) { struct dirent* de = readdir(dd); if (!de) break; if (de->d_name[0] != '.' || std::string(de->d_name).size() > 2) n++; }
                if (dd) closedir(dd);
                ok(n == 1, "no temporary file is left behind");
            }
            {
                vibe::usrpimages::Writer w;
                ok(!w.begin(dir, "../escape.bin", 2u << 20, err), "a client-supplied path is never a name", err);
                bool okw = w.begin(dir, "usrp_b210_fpga.bin", img.size(), err);
                okw = okw && w.write(img.data(), 100000, err);
                ok(okw && !w.finish(err) && has(err, "ended early"), "a short upload is refused", err);
            }
            ok(!vibe::usrpimages::remove(dir, "config.json", err), "remove refuses anything but UHD's names");
            ok(vibe::usrpimages::remove(dir, "usrp_b210_fpga.bin", err) && vibe::usrpimages::list(dir).empty(), "remove takes it away");
            ok(vibe::usrpimages::remove(dir, "usrp_b210_fpga.bin", err), "removing what is not there is not an error");

            std::printf("== this computer's UHD images (fake root)\n");
            const std::string root = std::string(d) + "/root", ship = std::string(d) + "/ship";
            mkdir(ship.c_str(), 0755); mkdir(root.c_str(), 0755);
            for (const char* p : {"/usr", "/usr/share", "/usr/share/uhd", "/usr/share/uhd/images", "/usr/share/uhd/4.6.0", "/usr/share/uhd/4.6.0/images",
                                  "/usr/local", "/usr/local/share", "/usr/local/share/uhd"})
                mkdir((root + p).c_str(), 0755);
            auto put = [](const std::string& p, const std::vector<unsigned char>& b) { FILE* f = std::fopen(p.c_str(), "wb"); std::fwrite(b.data(), 1, b.size(), f); std::fclose(f); };
            std::vector<unsigned char> fw(100000, 'A'); fw[0] = ':';
            std::vector<unsigned char> fw2 = fw; fw2[500] = 'B';
            std::vector<unsigned char> s6(2u << 20, 0xFF); std::copy(sync, sync + 4, s6.begin() + 0x10);
            put(ship + "/usrp_b200_fw.hex", fw); put(ship + "/usrp_b210_fpga.bin", s6);
            put(root + "/usr/share/uhd/images/usrp_b210_fpga.bin", img);          // the clone's image — differs from ours
            put(root + "/usr/share/uhd/images/usrp_b200_fw.hex", fw);             // the same firmware as ours
            put(root + "/usr/share/uhd/4.6.0/images/usrp_b210_fpga.bin", s6);     // a genuine image — the same as ours
            put(root + "/usr/share/uhd/4.6.0/images/usrp_b200_fw.hex", fw2);      // older firmware — differs
            put(root + "/usr/share/uhd/images/README", fw);                        // not ours to list
            unsetenv("UHD_IMAGES_DIR");
            const auto sd = vibe::usrpimages::systemDirs(root);
            ok(sd.size() == 2 && sd[0] == root + "/usr/share/uhd/images" && sd[1] == root + "/usr/share/uhd/4.6.0/images",
               "the system folders found: /usr/share/uhd/images and /usr/share/uhd/<version>/images; a missing one skipped",
               sd.empty() ? "" : sd[0]);
            setenv("UHD_IMAGES_DIR", "/usr/share/uhd/images:/opt/none", 1);
            ok(vibe::usrpimages::systemDirs(root).size() == 2, "UHD_IMAGES_DIR is looked at, and a folder already listed is not listed twice");
            unsetenv("UHD_IMAGES_DIR");
            const auto sf = vibe::usrpimages::scanSystem(sd, ship);
            ok(sf.size() == 4, "four B2xx files; a README is not one", std::to_string(sf.size()));
            int diffs = 0, sames = 0;
            for (const auto& f : sf) { if (f.sameAsShipped == 0) diffs++; if (f.sameAsShipped == 1) sames++; }
            ok(diffs == 2 && sames == 2, "each compared byte-for-byte with what VibeServer ships");
            const std::string sj = vibe::usrpimages::scanJson(sd, sf);
            ok(has(sj, "\"same\":false") && has(sj, "\"same\":true") && has(sj, "7-series") && has(sj, "\"from\":1"), "the scan's JSON", sj.substr(0, 200));
            auto copied = vibe::usrpimages::adopt(sd, 0, "usrp_b210_fpga.bin", dir, ship, err);
            ok(copied.size() == 1 && copied[0] == "usrp_b210_fpga.bin", "adopting the clone image copies it — and NOT the firmware beside it, which is ours already", err);
            vibe::usrpimages::remove(dir, "usrp_b210_fpga.bin", err);
            copied = vibe::usrpimages::adopt(sd, 1, "usrp_b210_fpga.bin", dir, ship, err);
            ok(copied.size() == 2 && copied[1] == "usrp_b200_fw.hex", "from a folder whose firmware differs, the firmware comes too");
            ok(vibe::usrpimages::adopt(sd, 9, "usrp_b210_fpga.bin", dir, ship, err).empty() && has(err, "not one of"), "a folder index we did not list is refused");
            ok(vibe::usrpimages::adopt(sd, 0, "../../etc/shadow", dir, ship, err).empty(), "and a name that is not UHD's");
            std::string rm = "rm -rf '" + std::string(d) + "'"; (void)!std::system(rm.c_str());
        }
    }

    std::printf("== the owner is told what to do\n");
    {
        const std::string a = cloneFpgaAdvice("RuntimeError: fx3 is in state 5", "B210");
        ok(has(a, "needs its maker's FPGA image") && has(a, "upload usrp_b210_fpga.bin in Setup") && has(a, "fx3 is in state 5"),
           "a clone's FPGA load failure says which file to upload, and where", a);
        ok(has(cloneFpgaAdvice("b200: FPGA load timed out", "B200mini"), "usrp_b200mini_fpga.bin"), "the file follows the product");
        ok(cloneFpgaAdvice("LookupError: KeyError: No devices found", "B210").empty(), "another failure is not mistaken for it");
        const std::string b = busyAdvice("", true);
        ok(has(b, "Another program is using this USRP") && has(b, "OpenWebRX+"), "nothing answering = another program has it, said plainly", b);
        ok(has(busyAdvice("usb claim interface failed: LIBUSB_ERROR_BUSY", false), "stop it first"), "a BUSY claim is the same answer");
        ok(busyAdvice("ValueError: bad rate", false).empty(), "an unrelated error keeps UHD's own words");
    }

    std::printf("== sysfs claimed counts (fake tree)\n");
    {
        char tmpl[] = "/tmp/vibe-usrp-sysfs-XXXXXX";
        const char* d = mkdtemp(tmpl);
        if (d) {
            const std::string root = d;
            auto dev = [&](const std::string& n, const char* vid, const char* pid, bool claimed) {
                mkdir((root + "/" + n).c_str(), 0755);
                FILE* f = std::fopen((root + "/" + n + "/idVendor").c_str(), "w"); std::fputs(vid, f); std::fclose(f);
                f = std::fopen((root + "/" + n + "/idProduct").c_str(), "w"); std::fputs(pid, f); std::fclose(f);
                mkdir((root + "/" + n + ":1.0").c_str(), 0755);
                if (claimed) (void)!symlink("../../../bus/usb/drivers/usbfs", (root + "/" + n + ":1.0/driver").c_str());
            };
            dev("1-1", "2500", "0020", true);    // a B210 something has claimed
            dev("1-2", "2500", "0021", false);   // a B200mini nobody holds
            dev("1-3", "1d50", "6089", true);    // a HackRF, claimed
            int sp, ahf, hrf, asp, usrp = -1;
            ok(vibe::sysfsClaimedCounts(root, sp, ahf, hrf, asp, &usrp), "the tree reads");
            ok(usrp == 1 && hrf == 1, "one claimed B2xx, one claimed HackRF; the free mini is not counted",
               "usrp=" + std::to_string(usrp) + " hrf=" + std::to_string(hrf));
            int u2 = 7;
            ok(!vibe::sysfsClaimedCounts(root + "/nope", sp, ahf, hrf, asp, &u2) && u2 == 0, "an unreadable root = unknown, count zeroed");
            ok(vibe::sysfsClaimedCounts(root, sp, ahf, hrf, asp), "the four-count callers are unchanged (usrp optional)");
            std::string rm = "rm -rf '" + root + "'"; (void)!std::system(rm.c_str());
        }
    }

    std::printf("== the source, with no radio attached\n");
    {
        vibe::UsrpSource s;
        std::string err;
#if defined(VIBE_HAVE_USRP)
        ok(vibe::UsrpSource::compiledIn(), "this build links UHD");
        const int n = vibe::UsrpSource::deviceCount();
        std::printf("   (B2xx on this machine's bus: %d)\n", n);
        if (n == 0) {
            ok(vibe::UsrpSource::deviceName(0).empty() && vibe::UsrpSource::deviceSerial(0).empty(), "no device = no name, no serial");
            ok(!s.open(0, 2.4e6, 100e6, 0, err) && err == "no USRP at that index", "open says \"no USRP at that index\"", err);
            ok(!s.isOpen() && s.sampleRates().empty() && s.antennas().empty(), "nothing half-open afterwards");
        }
        ok(!s.open(-1, 2.4e6, 100e6, 0, err), "a negative index is refused");
#else
        ok(!vibe::UsrpSource::compiledIn(), "no UHD in this build: the inline stub");
        ok(vibe::UsrpSource::deviceCount() == 0 && vibe::UsrpSource::deviceName(0).empty(), "the stub lists nothing");
        ok(!s.open(0, 2.4e6, 100e6, 0, err) && has(err, "no USRP support"), "and refuses an open in words", err);
#endif
        s.close(); s.stop();
        ok(true, "close/stop on a never-opened source are harmless");
    }

    std::printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
