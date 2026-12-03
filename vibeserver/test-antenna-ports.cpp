// ★★★ A MULTI-PORT RADIO'S "ANTENNA PORTS" GROUP — vibe_antenna_ports.h (b101, Stuart 2026-12-03). Checked:
//   1. Stuart's RSPdx: A 0–200 MHz, B 200–2000 MHz, C not in use — 10 MHz, 100 MHz → A; 250 MHz, 1 GHz → B; 2.5 GHz →
//      the default (A); C hidden from hwinfo `antennas` (kept in `antennasAll`) and refused to listeners;
//   2. overlapping rows: the FIRST row wins; rows naming a port out of use are skipped; the default = the owner's, else
//      the first port the radio lists;
//   3. AN UNCONFIGURED RADIO BEHAVES EXACTLY AS TODAY — a fresh RSPdx and a fresh B210: never switches, nothing new in
//      hwinfo but `antennaMode`, every port listed, listeners may switch, no return to default, no manual hold;
//   4. back-compat: only the old free text → followed exactly as before (first match, nothing covers = leave it, today's
//      tick: no manual hold, no default); once the group is saved, its rows win;
//   5. return to default: off → nothing; on + auto off → the default; on + auto on → the rows decide (no forced port);
//   6. the manual hold: a hand-picked aerial stands until the band's answer changes;
//   7. the listener lock: locked → refused, admin → accepted, unlocked → accepted; a port out of use refused for both;
//      auto + locked → the server still switches by band;
//   8. RSPduo + B210 port names, validation / bounds / escaping, the stored form round-trips;
//   9. antennaMode: switchable / band-fixed (an Airspy HF+ Dual Port: HF 0.5 kHz–31 MHz, VHF 60–260 MHz) / single
//      (an HF+ Discovery, today's RX888 — unchanged), names carried for band inputs.
#include "vibe_antenna_ports.h"

#include <cstdio>
#include <string>

using namespace vibe;
namespace ap = antports;
static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("   %s   %s\n", ok ? "ok" : "FAIL", what.c_str()); if (!ok) fails++; }
static bool has(const std::string& s, const std::string& f) { return s.find(f) != std::string::npos; }

int main() {
    std::printf("test-antenna-ports\n");
    const std::vector<std::string> dxPorts = { "A", "B", "C" };
    const std::string stuart =
        "{\"inUse\":[\"A\",\"B\"],\"default\":\"A\",\"auto\":true,\"returnDefault\":false,\"rows\":["
        "{\"lo\":0,\"hi\":200000000,\"unit\":\"MHz\",\"port\":\"A\"},{\"lo\":200000000,\"hi\":2000000000,\"unit\":\"MHz\",\"port\":\"B\"}]}";
    const std::string dxCaps = ",\"radio\":{\"driver\":\"sdrplay\",\"model\":\"RSPdx\",\"antennas\":[\"A\",\"B\",\"C\"],\"antenna\":\"A\",\"antennaLocked\":false}";

    // 1. Stuart's RSPdx
    {
        const auto s = ap::parse(stuart);
        check(s.saved && s.autoSwitch && s.rows.size() == 2 && s.inUse.size() == 2, "Stuart's RSPdx parses: A, B in use, two rows, auto on");
        check(ap::pickAt(s, "", 10e6, dxPorts) == "A", "10 MHz → A");
        check(ap::pickAt(s, "", 100e6, dxPorts) == "A", "100 MHz → A");
        check(ap::pickAt(s, "", 250e6, dxPorts) == "B", "250 MHz → B");
        check(ap::pickAt(s, "", 1e9, dxPorts) == "B", "1 GHz → B");
        check(ap::pickAt(s, "", 2.5e9, dxPorts) == "A", "2.5 GHz (outside every row) → the default antenna, A");
        check(ap::pickAt(s, "", 200e6, dxPorts) == "A", "200 MHz, on both rows' edge → the first row, A");
        check(!ap::inUse(s, "C") && ap::inUse(s, "a"), "C is not in use; ports match case-insensitively");
        const std::string cut = ap::withInUse(dxCaps, s);
        check(has(cut, "\"antennas\":[\"A\",\"B\"]") && has(cut, "\"antennasAll\":[\"A\",\"B\",\"C\"]"),
              "hwinfo: C hidden from `antennas`, the whole list kept in `antennasAll`: " + cut);
        check(!ap::listenerMaySwitch(s, false, false, "C") && !ap::listenerMaySwitch(s, false, true, "C"),
              "a switch to C (out of use) is refused — listener and admin alike");
        const std::string hw = ap::hwinfoJson(s, "", dxPorts);
        check(has(hw, "\"auto\":true") && has(hw, "\"default\":\"A\"")
              && has(hw, "\"rules\":[[\"A\",0,200000000],[\"B\",200000000,2000000000]]"), "hwinfo antennaPorts: " + hw);
    }
    // 2. overlaps, out-of-use rows, the default
    {
        const auto s = ap::parse("{\"inUse\":[],\"auto\":true,\"rows\":[{\"lo\":0,\"hi\":300000000,\"port\":\"B\"},"
                                 "{\"lo\":0,\"hi\":30000000,\"port\":\"A\"}]}");
        check(ap::pickAt(s, "", 7e6, dxPorts) == "B", "overlapping rows: the FIRST row wins (B), not the narrower");
        check(ap::pickAt(s, "", 1e9, dxPorts) == "A", "no default saved → the first port the radio lists (A)");
        const auto t = ap::parse("{\"inUse\":[\"A\",\"C\"],\"default\":\"B\",\"auto\":true,\"rows\":[{\"lo\":0,\"hi\":30000000,\"port\":\"B\"},"
                                 "{\"lo\":0,\"hi\":30000000,\"port\":\"C\"}]}");
        check(t.def.empty(), "a default that is not in use is dropped");
        check(ap::pickAt(t, "", 7e6, dxPorts) == "C", "a row naming a port out of use is skipped (B) → the next row (C)");
        check(ap::pickAt(t, "", 1e9, dxPorts) == "A", "…and the default falls to the first in-use port (A)");
        const auto off = ap::parse("{\"auto\":false,\"default\":\"B\",\"rows\":[{\"lo\":0,\"hi\":30000000,\"port\":\"C\"}]}");
        check(ap::pickAt(off, "0-30MHz A", 7e6, dxPorts) == "" && ap::pickAt(off, "", 1e9, dxPorts) == "",
              "auto OFF: never switches by itself (rows and old text both ignored)");
    }
    // 3. unconfigured = today, exactly
    {
        const ap::Setup fresh = ap::parse("");
        check(!fresh.saved && fresh.inUse.empty() && !fresh.autoSwitch && !fresh.returnDefault, "a fresh radio: not saved");
        for (double hz : { 7e6, 100e6, 433e6, 1.2e9 })
            check(ap::pickAt(fresh, "", hz, dxPorts) == "", "fresh RSPdx at " + std::to_string((long long)hz) + " Hz: never switches");
        check(ap::hwinfoJson(fresh, "", dxPorts) == "", "fresh RSPdx: no antennaPorts in hwinfo");
        check(ap::withInUse(dxCaps, fresh) == dxCaps, "fresh RSPdx: every port listed, hwinfo `antennas` untouched");
        check(ap::listenerMaySwitch(fresh, false, false, "C"), "fresh RSPdx: a listener may switch to any port (lock off, as today)");
        check(ap::returnTarget(fresh, "", dxPorts) == "", "fresh RSPdx: no return to default (stays where left, as today)");
        const std::string b210 = ",\"radio\":{\"driver\":\"usrp\",\"model\":\"USRP B210\",\"antennas\":[\"RX2 (A)\",\"TX/RX (A)\",\"RX2 (B)\",\"TX/RX (B)\"],\"antenna\":\"RX2 (A)\"}";
        const std::vector<std::string> bPorts = ap::portsOf(b210);
        check(bPorts.size() == 4 && bPorts[1] == "TX/RX (A)", "B210 ports read from hwinfo");
        check(ap::pickAt(fresh, "", 100e6, bPorts) == "" && ap::withInUse(b210, fresh) == b210
              && ap::hwinfoJson(fresh, "", bPorts) == "" && ap::returnTarget(fresh, "", bPorts) == "",
              "fresh B210: never switches, every port listed, nothing new, no return");
        check(has(ap::withMode(b210, {}), "\"antennaMode\":\"switchable\"") && has(ap::withMode(dxCaps, {}), "\"antennaMode\":\"switchable\""),
              "…and both say antennaMode switchable (a new field only)");
    }
    // 4. back-compat with the free text
    {
        const std::string map = "0-30MHz Antenna C, 30-150MHz Antenna A, 150MHz+ antenna B";
        const ap::Setup none;
        check(ap::autoOn(none, map), "never saved + free text → auto counts as ON");
        check(ap::pickAt(none, map, 7e6, dxPorts) == "C" && ap::pickAt(none, map, 100e6, dxPorts) == "A"
              && ap::pickAt(none, map, 433e6, dxPorts) == "B", "the old free text picks exactly as parseAntennaList/antennaAt");
        check(ap::pickAt(none, "0-30MHz C", 100e6, dxPorts) == "", "free text, nothing covers → leave it (no default invented)");
        check(ap::pickAt(none, "0-300MHz A, 0-30MHz B", 7e6, dxPorts) == "A", "free text keeps FIRST MATCH WINS");
        check(ap::returnTarget(none, map, dxPorts) == "", "free text: no return to default");
        const auto s = ap::parse(stuart);
        check(ap::pickAt(s, map, 7e6, dxPorts) == "A" && ap::pickAt(s, map, 433e6, dxPorts) == "B",
              "once saved, the rows win over the free text");
        check(has(ap::hwinfoJson(none, map, dxPorts), "[\"C\",0,30000000]"), "free text published as rules for listeners");
    }
    // 5. return to default
    {
        auto s = ap::parse(stuart);
        check(ap::returnTarget(s, "", dxPorts) == "", "return off → nothing happens when the listener leaves");
        s.returnDefault = true;
        check(ap::returnTarget(s, "", dxPorts) == "", "return on + auto on → no forced port: the rows decide where the next listener tunes");
        s.autoSwitch = false;
        check(ap::returnTarget(s, "", dxPorts) == "A", "return on + auto off → the default antenna (A)");
        s.def.clear();
        check(ap::returnTarget(s, "", { "B", "A" }) == "B", "…no default chosen → the first port the radio lists");
    }
    // 6. the manual hold
    {
        ap::ManualHold h;
        check(!h.holds("A"), "no manual choice → the rule applies");
        h.chooseNow();
        check(h.holds("A"), "chosen by hand: the first tick learns what the band wanted (A) and leaves the listener's choice");
        check(h.holds("A") && h.holds("a"), "…and keeps leaving it while the band still wants A");
        check(!h.holds("B") && !h.active, "the dial moves into B's row → the hold ends and the rule applies");
        h.chooseNow(); h.holds(""); check(h.holds("") && !h.holds("A"), "chosen where no row covers, then tuned into A's row → A");
    }
    // 7. the listener lock
    {
        const auto s = ap::parse(stuart);
        check(ap::listenerMaySwitch(s, false, false, "B"), "allowed (default): a listener's switch is accepted");
        check(!ap::listenerMaySwitch(s, true, false, "B"), "not allowed: a listener's switch is REFUSED");
        check(ap::listenerMaySwitch(s, true, true, "B"), "not allowed: a signed-in admin's switch is accepted");
        check(ap::pickAt(s, "", 250e6, dxPorts) == "B", "auto on + lock on: the server still switches by band");
    }
    // 8. RSPduo / B210 names, validation, round trip
    {
        const auto duo = ap::parse("{\"inUse\":[\"Tuner 1 50\\u03a9\",\"Tuner 1 Hi-Z\"],\"auto\":true,\"rows\":["
                                   "{\"lo\":0,\"hi\":30000000,\"port\":\"Tuner 1 Hi-Z\"},{\"lo\":30000000,\"hi\":2000000000,\"port\":\"Tuner 1 50\\u03a9\"}]}");
        const std::vector<std::string> duoPorts = { "Tuner 1 50\xCE\xA9", "Tuner 1 Hi-Z", "Tuner 2 50\xCE\xA9" };
        check(ap::pickAt(duo, "", 7e6, duoPorts) == "Tuner 1 Hi-Z" && ap::pickAt(duo, "", 145e6, duoPorts) == "Tuner 1 50\xCE\xA9",
              "RSPduo: Hi-Z on HF, 50 Ω above (UTF-8 port names)");
        check(!ap::inUse(duo, "Tuner 2 50\xCE\xA9"), "RSPduo: tuner 2 out of use");
        const auto b = ap::parse("{\"default\":\"TX/RX (A)\",\"auto\":true,\"rows\":[{\"lo\":400000000,\"hi\":1000000000000,\"port\":\"RX2 (B)\"}]}");
        const std::vector<std::string> bPorts = { "RX2 (A)", "TX/RX (A)", "RX2 (B)", "TX/RX (B)" };
        check(ap::pickAt(b, "", 433e6, bPorts) == "RX2 (B)" && ap::pickAt(b, "", 100e6, bPorts) == "TX/RX (A)",
              "B210: 400 MHz+ on RX2 (B), elsewhere the default TX/RX (A)");
        check(ap::parse("not json").saved == false && ap::parse("[1]").saved == false
              && ap::parse("{\"default\":\"\\uZZZZ\"}").saved == false, "malformed = not saved, never a crash");
        const auto d = ap::parse("{\"rows\":[{\"lo\":5,\"hi\":5,\"port\":\"A\"},{\"lo\":-1,\"hi\":5,\"port\":\"A\"},"
                                 "{\"lo\":1,\"hi\":2,\"port\":\"\"},{\"lo\":\"1\",\"hi\":2,\"port\":\"A\"},7,"
                                 "{\"lo\":1,\"hi\":5e15,\"unit\":\"<b>\",\"port\":\"A\"}]}");
        check(d.rows.size() == 1 && d.rows[0].hi == ap::kTop && d.rows[0].unit.empty(),
              "from ≥ to, negative, no port, non-numbers dropped; top clamped; unknown unit dropped");
        std::string many = "{\"rows\":[";
        for (int i = 0; i < 50; i++) many += std::string(i ? "," : "") + "{\"lo\":0,\"hi\":1,\"port\":\"A\"}";
        check(ap::parse(many + "]}").rows.size() == ap::kMaxRows, "at most 32 rows");
        check(!ap::parse(std::string("{\"rows\":[") + std::string(5000, ' ') + "]}").saved, "a blob over 4000 bytes dropped whole");
        const std::string js = ap::normalise("{\"inUse\":[\"A\\\"</script>\"],\"rows\":[]}");
        check(!has(js, "</script>") && has(js, "\\u003c/script\\u003e"), "escaped (no raw </script>): " + js);
        check(ap::normalise(stuart) == stuart, "a clean blob round-trips byte for byte");
        check(ap::normalise("") == "", "an untouched radio writes nothing");
    }
    // 9. antennaMode
    {
        ap::Setup hf; hf.saved = true; hf.hfDual = true;
        const auto in = ap::bandInputsFor("airspyhf", hf);
        check(in.size() == 2 && in[0].name == "HF" && in[0].hi == 31e6 && in[1].name == "VHF" && in[1].lo == 60e6 && in[1].hi == 260e6,
              "HF+ Dual Port: HF 0.5 kHz–31 MHz, VHF 60–260 MHz");
        check(ap::bandInputAt(in, 7e6) == "HF" && ap::bandInputAt(in, 145e6) == "VHF" && ap::bandInputAt(in, 45e6) == "",
              "the input serving 7 MHz is HF, 145 MHz VHF, 45 MHz (the hole) none");
        const std::string hfCaps = ",\"radio\":{\"driver\":\"airspyhf\",\"model\":\"Airspy HF+\"}";
        const std::string m = ap::withMode(hfCaps, in);
        check(has(m, "\"antennaMode\":\"band-fixed\"") && has(m, "\"bandInputs\":[{\"name\":\"HF\",\"lo\":500,\"hi\":31000000}"),
              "HF+ Dual Port → band-fixed + its inputs: " + m);
        check(has(portnames::withNames(m, "{\"HF\":\"Long wire\"}"), "\"antennaNames\":{\"HF\":\"Long wire\"}"),
              "band inputs carry the owner's names (HF Antenna: Long wire)");
        check(!has(m, "\"antennas\":"), "…and offer no switch (no `antennas` list)");
        check(ap::bandInputsFor("airspyhf", ap::Setup{}).empty() && has(ap::withMode(hfCaps, {}), "\"antennaMode\":\"single\""),
              "HF+ Discovery (not marked dual): single, as today");
        const std::string rx = ",\"radio\":{\"driver\":\"rx888\",\"model\":\"RX888 MkII\"}";
        check(ap::bandInputsFor("rx888", hf).empty() && has(ap::withMode(rx, ap::bandInputsFor("rx888", hf)), "\"antennaMode\":\"single\""),
              "RX888: single HF input, unchanged until its tuner input exists");
        check(ap::withMode(ap::withMode(rx, {}), {}) == ap::withMode(rx, {}), "never twice");
    }
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
