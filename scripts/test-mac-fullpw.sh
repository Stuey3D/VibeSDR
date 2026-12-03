#!/bin/bash
# test-mac-fullpw.sh — ★★★ b101 the Mac app's VibeServer Full must not overwrite an admin password changed in the browser.
# Compiles the app's REAL FullMode.swift (with the C radio list stubbed — no radio, no window) and drives
# FullMode.writeForStart through the owner's sequence against a scratch config (VIBESERVER_CONFIG):
#   1 first password saved in the window → written · 2 changed on the setup page → a Start leaves it alone (other keys kept)
#   3 changed again in the window → written · 4 config lost its password → the window's is written · 5 file stays 0600.
# usage: scripts/test-mac-fullpw.sh   (macOS, ~10 s)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d "${TMPDIR:-/tmp}/vs-fullpw.XXXXXX")"; trap 'rm -rf "$T"' EXIT
cat > "$T/stubs.c" <<'C'
#include "vibeserver_api.h"
void vs_radios_refresh(void) {}
int vs_radio_count(void) { return 0; }
const char* vs_radio_serial(int i) { (void)i; return ""; }
const char* vs_radio_driver(int i) { (void)i; return ""; }
const char* vs_radio_name(int i) { (void)i; return ""; }
int vs_radio_serials_collide(void) { return 0; }
C
cat > "$T/main.swift" <<'S'
import Foundation
var pass = 0, fail = 0
func ok(_ c: Bool, _ what: String) { if c { pass += 1 } else { fail += 1 }; print("   \(c ? "ok  " : "FAIL") \(what)") }
func cfg() -> [String: Any] { (try? JSONSerialization.jsonObject(with: Data(contentsOf: FullMode.configURL))) as? [String: Any] ?? [:] }
func browserSets(_ k: String, _ v: Any) { var j = cfg(); j[k] = v; try! FullMode.writePrivate(JSONSerialization.data(withJSONObject: j), to: FullMode.configURL) }
let radio = FullMode.Radio(index: 0, driver: "rtlsdr", serial: "00000001", name: "Test RTL", serve: true)
// the app's own state: what the window holds, and whether it is new
var appPw = "", pending = false
func save(_ pw: String) { appPw = pw; pending = true }                 // Server.setFullPassword
func start() -> Bool { let w = try! FullMode.writeForStart(radios: [radio], appPassword: appPw, pending: pending); if w { pending = false }; return w }

save("first-pw")
ok(start(), "1 first password typed in the window is written")
ok(cfg()["adminPass"] as? String == "first-pw", "1 config holds it")
browserSets("adminPass", "browser-pw"); browserSets("pin", "1234"); browserSets("name", "Shack")
ok(!start(), "2 a Start after a browser change does not write the password")
ok(cfg()["adminPass"] as? String == "browser-pw", "2 the browser's password survives Start")
ok(!start(), "2 …and a second Start (the app opening at login)")
ok(cfg()["adminPass"] as? String == "browser-pw" && cfg()["pin"] as? String == "1234" && cfg()["name"] as? String == "Shack",
   "2 password, PIN and name all kept")
save("app-new")
ok(start(), "3 changed again in the window: written")
ok(cfg()["adminPass"] as? String == "app-new", "3 config holds the window's new one")
ok(!start(), "3 the next Start leaves it")
var j = cfg(); j.removeValue(forKey: "adminPass"); try! FullMode.writePrivate(JSONSerialization.data(withJSONObject: j), to: FullMode.configURL)
ok(start() && cfg()["adminPass"] as? String == "app-new", "4 a config with no password gets the window's")
let mode = (try? FileManager.default.attributesOfItem(atPath: FullMode.configURL.path)[.posixPermissions] as? Int) ?? 0
ok(mode == 0o600, "5 config.json is 0600")
print(fail == 0 ? "PASS: \(pass) ok" : "FAIL: \(fail) failed, \(pass) ok"); exit(fail == 0 ? 0 : 1)
S
clang -c -I "$ROOT/vibeserver" "$T/stubs.c" -o "$T/stubs.o"
swiftc -O -import-objc-header "$ROOT/vibeserver/vibeserver_api.h" -I "$ROOT/vibeserver" \
  "$ROOT/vibeserver/mac/FullMode.swift" "$T/main.swift" "$T/stubs.o" -o "$T/t" 2>&1 | grep -v warning || true
VIBESERVER_CONFIG="$T/cfg/config.json" "$T/t"
