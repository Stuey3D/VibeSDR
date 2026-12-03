#!/bin/bash
# test-mac-selfupdate.sh — ★★★ b101 the Mac app updates itself from the admin page, END TO END, on two real app copies.
#
# Needs a TEST build (VIBE_TEST_UPDATE=1 ./vibeserver/mac/build-app.sh --no-copy) and a Developer ID identity in the login
# keychain (the Team ID check compares the download with the running copy: both are signed with it here, no notarising).
# Nothing touches the installed VibeServer: every copy runs from a scratch folder under its OWN bundle id (own settings,
# own Keychain items, own config via VIBESERVER_CONFIG), on its own port, with the fake rtl_tcp radio.
#   1 refused: a TAMPERED download (a file changed after signing) — nothing changes, the reason is shown
#   2 refused: an AD-HOC signed download (not this developer) — nothing changes
#   3 UPDATE: 90.0.0 → 90.0.1 swaps in place, relaunches, serves again in the same mode (Simple), log says so
#   4 ROLLBACK: 90.0.2 that cannot start — the helper puts 90.0.1 back and opens it; the log says so
# usage: scripts/test-mac-selfupdate.sh [built VibeServer.app]     (~4 min)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="${1:-$ROOT/vibeserver/build/VibeServer.app}"
BID=com.stuey3d.vibeserver.b101upd
W="$(mktemp -d "${TMPDIR:-/tmp}/vs-selfupd.XXXXXX")"
IDENT="$(security find-identity -v -p codesigning | sed -n 's/.*) \([0-9A-F]\{40\}\) "Developer ID Application.*/\1/p' | head -1)"
[ -n "$IDENT" ] || { echo "   not run — no Developer ID identity in the keychain"; exit 3; }
FEEDPORT=48197; SRVPORT=48093; ADMIN=selfupd-admin-pw
pass=0; fail=0
ok() { if [ "$1" = 0 ]; then pass=$((pass+1)); echo "   ok   $2"; else fail=$((fail+1)); echo "   FAIL $2"; fi; }
APP="$W/run/VibeServer.app"; BIN="$APP/Contents/MacOS/VibeServer"
# ★ pgrep pattern without the /var → /private/var difference (`open` launches by the resolved path)
PAT="$(basename "$W")/run/VibeServer.app/Contents/MacOS/VibeServer"

cleanup() {
  pkill -f "$(basename "$W")/cfg/app-update/relaunch.sh" 2>/dev/null; pkill -f "$(basename "$W")/run/" 2>/dev/null; pkill -f "fake-rtl-tcp.mjs --port 12399" 2>/dev/null; kill "$FEED" 2>/dev/null
  defaults delete "$BID" >/dev/null 2>&1
  rm -rf "$W"
}
trap cleanup EXIT

# ── the copies: same build, a version each, signed like a release (minus notarisation)
mkcopy() {   # mkcopy <dir> <version> <sign: dev|adhoc> [broken]
  rm -rf "$1/VibeServer.app"; mkdir -p "$1"; cp -R "$SRC" "$1/VibeServer.app"
  local a="$1/VibeServer.app"
  /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $BID" -c "Set :CFBundleShortVersionString $2" "$a/Contents/Info.plist"
  rm -f "$a/Contents/MacOS/vibeserver-rspd"
  if [ "${4:-}" = broken ]; then printf '#!/bin/sh\nexit 1\n' > "$a/Contents/MacOS/VibeServer"; chmod +x "$a/Contents/MacOS/VibeServer"; fi
  if [ "$3" = dev ]; then
    for exe in "$a/Contents/MacOS/"*; do codesign --force --timestamp=none --options runtime \
        --entitlements "$ROOT/vibeserver/mac/VibeServer.entitlements" --sign "$IDENT" "$exe" >/dev/null 2>&1; done
    codesign --force --timestamp=none --options runtime --entitlements "$ROOT/vibeserver/mac/VibeServer.entitlements" \
      --sign "$IDENT" "$a" >/dev/null 2>&1
  else codesign --force --deep --sign - "$a" >/dev/null 2>&1; fi
}
mkdir -p "$W/feed" "$W/cfg" "$W/home"
echo "── building the copies (90.0.0 runs; 90.0.1 genuine; 90.0.1 tampered; 90.0.1 ad-hoc; 90.0.2 broken)"
mkcopy "$W/run" 90.0.0 dev
mkcopy "$W/c1" 90.0.1 dev;            (cd "$W/c1" && ditto -c -k --keepParent VibeServer.app "$W/feed/VibeServer-90.0.1.zip")
mkcopy "$W/ct" 90.0.1 dev;            echo tampered >> "$W/ct/VibeServer.app/Contents/Resources/COPYING.faad2" 2>/dev/null \
                                      || echo tampered > "$W/ct/VibeServer.app/Contents/Resources/tamper.txt"
                                      (cd "$W/ct" && ditto -c -k --keepParent VibeServer.app "$W/feed/VibeServer-90.0.1-t.zip")
mkcopy "$W/ca" 90.0.1 adhoc;          (cd "$W/ca" && ditto -c -k --keepParent VibeServer.app "$W/feed/VibeServer-90.0.1-a.zip")
mkcopy "$W/cb" 90.0.2 dev broken;     (cd "$W/cb" && ditto -c -k --keepParent VibeServer.app "$W/feed/VibeServer-90.0.2.zip")
codesign --verify --deep --strict "$W/run/VibeServer.app" >/dev/null 2>&1; ok $? "the running copy verifies (Developer ID, not notarised)"

# ── the local release feed: /releases answers from $W/feed/current.json (switched per scenario), /dl/<file> the zips
cat > "$W/feed.mjs" <<'JS'
import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const dir = process.argv[2], port = +process.argv[3];
http.createServer((q, r) => {
  if (q.url.startsWith('/releases')) { r.writeHead(200, {'content-type':'application/json'}); r.end(fs.readFileSync(path.join(dir,'current.json'))); return; }
  const f = path.join(dir, path.basename(q.url));
  if (q.url.startsWith('/dl/') && fs.existsSync(f)) { const b = fs.readFileSync(f); r.writeHead(200, {'content-length': b.length}); r.end(b); return; }
  r.writeHead(404); r.end();
}).listen(port, '127.0.0.1');
JS
node "$W/feed.mjs" "$W/feed" $FEEDPORT & FEED=$!
feed() {   # feed <version> <zip>
  local sz; sz=$(stat -f %z "$W/feed/$2")
  printf '[{"tag_name":"vibeserver-v12-something","assets":[]},{"tag_name":"vibeserver-mac-v%s","draft":false,"assets":[{"name":"VibeServer-%s.zip","size":%s,"browser_download_url":"http://127.0.0.1:%s/dl/%s"}]}]' \
    "$1" "$1" "$sz" "$FEEDPORT" "$2" > "$W/feed/current.json"
}
(cd "$ROOT" && node vibeserver/fake-rtl-tcp.mjs --port 12399 --rate 2400000 --tones 1 >/dev/null 2>&1 &)

# ── the old copy's own settings: chosen Simple, serving at launch, its own port (admin password: VIBE_TEST_ADMIN_PASSWORD)
defaults delete "$BID" >/dev/null 2>&1
defaults write "$BID" serverChoiceMade -bool true; defaults write "$BID" fullMode -bool false
defaults write "$BID" advertise -bool false
defaults write "$BID" port -int $SRVPORT
UPD="$W/cfg/app-update"
launch() { env HOME="$W/home" VIBE_TEST_ADMIN_PASSWORD="$ADMIN" VIBE_TEST_TCP_SOURCE=127.0.0.1:12399 VIBESERVER_CONFIG="$W/cfg/config.json" \
  VIBE_TEST_UPDATE_FEED="http://127.0.0.1:$FEEDPORT/releases" "$BIN" >"$W/app.log" 2>&1 & }
base="http://127.0.0.1:$SRVPORT"
proof() { local n; n=$(curl -s "$base/vibeserver/auth" | sed -n 's/.*"nonce":"\([^"]*\)".*/\1/p')
  printf 'vs_admin_nonce=%s&vs_admin_auth=%s' "$n" "$(printf '%s' "$n" | openssl dgst -sha256 -hmac "$ADMIN" -r | cut -d' ' -f1)"; }
up() { for _ in $(seq 1 ${1:-40}); do curl -s -o /dev/null "$base/vibeserver.json" && return 0; sleep 1; done; return 1; }
action() { curl -s -X POST -H 'content-type: application/json' -d "{\"action\":\"$1\"}" "$base/vibeserver/admin/action?$(proof)"; }
logtext() { curl -s "$base/vibeserver/admin/maintenance-log?$(proof)"; }
waitdone() { for _ in $(seq 1 ${1:-60}); do j=$(logtext); case "$j" in *'"running":false'*'"text":"'?*) echo "$j"; return 0;; esac; sleep 1; done; echo "$j"; return 1; }
ver() { /usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$APP/Contents/Info.plist" 2>/dev/null; }

echo "── the old copy (90.0.0) serving VibeServer Simple on :$SRVPORT"
# ★ Serving at launch (autoStart), then autoStart is switched OFF — so the copy after the update serves again only
#   because the update resumes it (updResume), which is what this proves. No window, no click.
defaults write "$BID" autoStart -bool true
launch; up 40; ok $? "90.0.0 is serving"
defaults write "$BID" autoStart -bool false
sleep 2
st=$(curl -s "$base/vibeserver/admin/status?$(proof)")
case "$st" in *'"maintenance":"update-check,update"'*) ok 0 "the admin status offers CHECK FOR UPDATES and UPDATE";; *) ok 1 "maintenance offered: $(echo "$st" | grep -o '"maintenance":"[^"]*"')";; esac
case "$st" in *'"app":"mac"'*) ok 0 "…and says it is the Mac app (the page hides the apt schedule)";; *) ok 1 "updates.app=mac missing";; esac
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -d '{"action":"update"}' "$base/vibeserver/admin/action"); [ "$code" = 401 ]; ok $? "without the admin proof the action is refused ($code)"

echo "── CHECK FOR UPDATES"
feed 90.0.1 VibeServer-90.0.1.zip
action update-check >/dev/null; j=$(waitdone 30)
case "$j" in *'90.0.1 is available'*'"exitCode":0'*|*'"exitCode":0'*'90.0.1 is available'*) ok 0 "check: 90.0.1 is available";; *) ok 1 "check: $j";; esac

for sc in t a; do
  echo "── refused: $( [ $sc = t ] && echo 'a TAMPERED download' || echo 'an AD-HOC signed download (another signer)')"
  feed 90.0.1 "VibeServer-90.0.1-$sc.zip"
  action update >/dev/null; j=$(waitdone 90)
  case "$j" in *'"exitCode":1'*) ok 0 "refused with exit 1: $(echo "$j" | grep -o 'Not updated: [^"\\]*' | head -1)";; *) ok 1 "not refused: $j";; esac
  [ "$(ver)" = 90.0.0 ] && pgrep -f "$PAT" >/dev/null && curl -s -o /dev/null "$base/vibeserver.json"; ok $? "nothing changed: 90.0.0 still installed, running and serving"
  ls -a "$W/run" | grep -q update-; [ $? != 0 ]; ok $? "no staged or set-aside copy left beside it"
done

echo "── UPDATE 90.0.0 → 90.0.1"
feed 90.0.1 VibeServer-90.0.1.zip
oldpid=$(pgrep -f "$PAT" | head -1)
action update >/dev/null
for _ in $(seq 1 60); do [ "$(ver)" = 90.0.1 ] && ! kill -0 "$oldpid" 2>/dev/null && break; sleep 1; done
[ "$(ver)" = 90.0.1 ]; ok $? "the bundle in $W/run is now 90.0.1 (swapped in place)"
up 60; ok $? "the new copy is serving again"
sleep 3
newpid=$(pgrep -f "$PAT" | head -1); [ -n "$newpid" ] && [ "$newpid" != "$oldpid" ]; ok $? "a new process runs from the same path ($oldpid → $newpid)"
j=$(waitdone 30); case "$j" in *'"exitCode":0'*'Updated: VibeServer 90.0.1 is running and serving'*) ok 0 "the admin log ends: Updated: VibeServer 90.0.1 is running and serving";; *) ok 1 "log: $j";; esac
curl -s "$base/vibeserver.json" | grep -q '"lanOnly"'; ok $? "same mode: VibeServer Simple (lanOnly) again"
ls -a "$W/run" | grep -q update-old; [ $? != 0 ]; ok $? "the previous copy was removed once the new one was up"

echo "── ROLLBACK: 90.0.2 cannot start"
feed 90.0.2 VibeServer-90.0.2.zip
action update >/dev/null
# ★ The swap happens, the broken copy never comes up, and after the helper's 90 s the old one is back: wait for its word.
sawNew=1
for _ in $(seq 1 200); do
  [ "$(ver)" = 90.0.2 ] && sawNew=0
  case "$(logtext 2>/dev/null)" in *'is running again'*) break;; esac
  sleep 1
done
[ $sawNew = 0 ]; ok $? "90.0.2 was swapped in first (it verifies — it just cannot start)"
[ "$(ver)" = 90.0.1 ]; ok $? "90.0.1 is back in place"
up 60; ok $? "…and serving again"
sleep 3
j=$(waitdone 30); case "$j" in *'"exitCode":1'*'did not come up'*'VibeServer 90.0.1 is running again'*) ok 0 "the log says: the new copy did not come up, 90.0.1 is running again";; *) ok 1 "log: $j";; esac
ls -a "$W/run" | grep -q -E 'update-|failed-update'; [ $? != 0 ]; ok $? "nothing left beside it"

echo
[ $fail = 0 ] && echo "PASS: $pass ok" || echo "FAIL: $fail failed, $pass ok"
[ $fail = 0 ]
