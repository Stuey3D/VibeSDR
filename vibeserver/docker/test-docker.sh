#!/bin/bash
# test-docker.sh [arm64|amd64] — the container, end to end, with NO radio (docs/v12/DOCKER.md "Tested").
#
#   1. builds the image twice: the newest V12 beta, and one pinned to an OLDER beta from the apt pool
#   2. starts the old one (no start-up update) on fresh volumes, fed by vibeserver/fake-rtl-tcp.mjs (--tcp)
#   3. the page serves; the server runs as `vibeserver` with CAP_SYS_NICE only; NoNewPrivs
#   4. a config.json with a name and an admin password; `systemctl restart vibeserver` (the shim) picks it up
#   5. ★ the admin page's UPDATE, through the real API (nonce + HMAC, POST /vibeserver/admin/action): the
#      maintenance helper runs as root, apt upgrades, postinst says "upgraded to … and restarted. Your settings are
#      unchanged.", a NEW server process runs the new version, config.json is byte-identical
#   6. beta-off through the API; the container is RE-CREATED from the beta image and the tick stays off; beta-on
#   7. a radio absent from the bus (vibeserver@<serial> exits 3) is not restarted
#   8. the old image with the start-up update ON catches up before it starts the server
#   9. `docker stop` is clean (every unit stopped, exit 0); the settings survive every re-creation
# ★ Silent (no audio anywhere), bounded waits, everything it made removed at the end. Needs docker (colima) and the
#   network (apt.vibesdr.net). Builds go through the Mac's build lock.
set -uo pipefail
ARCH=${1:-arm64}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
LOCK=/Users/stuey3d/VibeSDR/.claude/build-lock.sh
OLD=${VSD_OLD_VERSION:-12.0.0~beta100-1}
PORT=48100; PASS=dockertest; NAME="Docker persist test $RANDOM"
IMG=vibeserver-docker:test-$ARCH; IMG_OLD=vibeserver-docker:test-old-$ARCH
C=vsdt-$ARCH; F=vsdt-fake; V="-v vsdt-etc:/etc/vibeserver -v vsdt-lib:/var/lib/vibeserver -v vsdt-maint:/var/lib/vibeserver-maint"
PASSED=0; FAILED=0
ok()   { if eval "$2"; then echo "  ok   $1"; PASSED=$((PASSED+1)); else echo "  FAIL $1"; FAILED=$((FAILED+1)); fi; }
ex()   { docker exec "$C" "$@"; }
# ★ …and returns once the SUPERVISOR has seen the helper finish (it saves the beta tick then), not just the page.
admin() { admin_ "$@"; local rc=$?; wait_for 30 '! docker exec "$C" test -e /run/vibeserver-docker/maint.running'; return $rc; }
admin_() { docker run --rm --network host --platform "linux/$(uname -m | sed 's/x86_64/amd64/;s/aarch64/arm64/')" \
            -v "$HERE/test-admin-action.mjs:/t.mjs:ro" node:22-bookworm-slim \
            node --max-old-space-size=256 /t.mjs "http://127.0.0.1:$PORT" "$PASS" "$1" "${2:-600}"; }
wait_for() {   # wait_for SECONDS 'shell test'
  local end=$((SECONDS + $1)); until eval "$2"; do [ $SECONDS -ge $end ] && return 1; sleep 1; done; }
page_up() { [ "$(ex curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$PORT/" 2>/dev/null)" = 200 ]; }
run_c() {      # run_c IMAGE [docker run options…]
  local img=$1; shift
  docker rm -f "$C" >/dev/null 2>&1
  docker run -d --name "$C" --platform "linux/$ARCH" --network host --cap-add SYS_NICE "$@" $V "$img" >/dev/null
  wait_for 600 'docker logs "$C" 2>&1 | grep "starting vibeserver" >/dev/null' && wait_for 60 page_up
}
stop_c() { docker stop -t 30 "$C" >/dev/null; }
cleanup() {
  [ "${VSD_KEEP:-0}" = 1 ] && { echo "(VSD_KEEP=1: $C, $F and the vsdt-* volumes left for a look)"; return 0; }
  docker rm -f "$C" "$F" >/dev/null 2>&1
  docker volume rm vsdt-etc vsdt-lib vsdt-maint >/dev/null 2>&1
}
trap cleanup EXIT

echo "== build ($ARCH)"
if [ "${VSD_SKIP_BUILD:-0}" != 1 ]; then
  "$LOCK" nice -n 10 docker buildx build --platform "linux/$ARCH" --load -t "$IMG" "$HERE" >/dev/null 2>&1 || { echo "build failed"; exit 1; }
  "$LOCK" nice -n 10 docker buildx build --platform "linux/$ARCH" --load --build-arg "VIBESERVER_VERSION=$OLD" -t "$IMG_OLD" "$HERE" >/dev/null 2>&1 \
    || { echo "build (old) failed"; exit 1; }
fi
NEW=$(docker run --rm --platform "linux/$ARCH" --entrypoint dpkg-query "$IMG" -W -f='${Version}' vibeserver)
echo "   newest: $NEW   old: $OLD"

cleanup
docker volume create vsdt-etc >/dev/null; docker volume create vsdt-lib >/dev/null; docker volume create vsdt-maint >/dev/null
docker run -d --name "$F" --network host -v "$ROOT/vibeserver/fake-rtl-tcp.mjs:/fake.mjs:ro" node:22-bookworm-slim \
  node --max-old-space-size=512 /fake.mjs --port 12345 >/dev/null
# ★ The owner's options file, as they would edit it: the fake source instead of a USB radio.
docker run --rm --platform "linux/$ARCH" --entrypoint sh -v vsdt-etc:/etc/vibeserver "$IMG_OLD" -c \
  "cp /usr/share/vibeserver/vibeserver.conf /etc/vibeserver/ && sed -i 's/^VIBESERVER_ARGS=.*/VIBESERVER_ARGS=\"--tcp 127.0.0.1:12345 --port $PORT\"/' /etc/vibeserver/vibeserver.conf"

echo "== 1. old image, start-up update off"
ok "container starts and the page serves"  'run_c "$IMG_OLD" -e VIBESERVER_UPDATE_ON_START=0'
ok "it runs the old version ($OLD)"        '[ "$(ex dpkg-query -W -f="\${Version}" vibeserver)" = "$OLD" ]'
SP=$(ex sh -c 'for c in /proc/[0-9]*; do grep -q "^Name:.vibeserver$" $c/status 2>/dev/null && { cat $c/status; break; }; done')
ok "the server runs as vibeserver (uid 100)" 'grep -qE "^Uid:[[:space:]]+100[[:space:]]" <<<"$SP"'
ok "…with CAP_SYS_NICE alone (ambient)"     'grep -qE "^CapAmb:[[:space:]]+0000000000800000$" <<<"$SP"'
ok "…and no new privileges"                 'grep -qE "^NoNewPrivs:[[:space:]]+1$" <<<"$SP"'
ok "systemctl (the shim) says it is active" 'ex systemctl is-active --quiet vibeserver'

echo "== 2. settings"
docker run --rm -v vsdt-etc:/e node:22-bookworm-slim node -e "
  const fs=require('fs'); fs.writeFileSync('/e/config.json', JSON.stringify({configured:true, name:'$NAME', adminPass:'$PASS', sharing:'local'}));"
ex chown vibeserver:vibeserver /etc/vibeserver/config.json
ex systemctl restart vibeserver
ok "the server reads them after a restart"  'wait_for 30 "docker logs $C 2>&1 | grep \"name=.$NAME.\" >/dev/null" && wait_for 30 page_up'
ok "the server can write its config dir"    'ex runuser -u vibeserver -- sh -c "touch /etc/vibeserver/.t && rm /etc/vibeserver/.t"'
sleep 3
MD5=$(ex md5sum /etc/vibeserver/config.json | cut -d" " -f1)
PID0=$(ex cat /run/vibeserver-docker/units/vibeserver.pid)

echo "== 3. UPDATE from the admin page"
OUT=$(admin update 900 2>&1)
echo "$OUT" | grep -E "POST|upgraded|done" | sed 's/^/   /'
ok "the request was accepted"               'echo "$OUT" | grep "HTTP 200" >/dev/null'
ok "postinst: upgraded … and restarted"     'echo "$OUT" | grep "VibeServer: upgraded to $NEW and restarted. Your settings are unchanged." >/dev/null'
ok "the new version is installed"           '[ "$(ex dpkg-query -W -f="\${Version}" vibeserver)" = "$NEW" ]'
ok "a NEW server process is running"        'wait_for 30 page_up && [ "$(ex cat /run/vibeserver-docker/units/vibeserver.pid)" != "$PID0" ]'
ok "config.json is unchanged"               '[ "$(ex md5sum /etc/vibeserver/config.json | cut -d" " -f1)" = "$MD5" ]'
ok "the request file is gone"               '! ex test -e /var/lib/vibeserver/maintenance.request'
ok "the downloaded .deb was tidied away"    '! ex sh -c "ls /var/cache/apt/archives/vibeserver_*.deb" >/dev/null 2>&1'

echo "== 4. restart from the admin page"
PID1=$(ex cat /run/vibeserver-docker/units/vibeserver.pid)
OUT=$(admin restart 120 2>&1)
ok "restart: a new server process"          'wait_for 30 page_up && [ "$(ex cat /run/vibeserver-docker/units/vibeserver.pid)" != "$PID1" ]'

echo "== 4b. Download diagnostics (no journald here: the journalctl shim prints the container's journal file)"
OUT=$(admin diagnostics 300 2>&1)
ok "diagnostics.txt is made, 0640 root:vibeserver" '[ "$(ex stat -c %a:%U:%G /var/lib/vibeserver-maint/diagnostics.txt)" = 640:root:vibeserver ]'
ok "…and carries the server's log"          'ex grep "vibeserver: VibeServer listening on port $PORT" /var/lib/vibeserver-maint/diagnostics.txt >/dev/null'

echo "== 5. beta tick across a re-created container"
OUT=$(admin beta-off 300 2>&1)
ok "beta-off removed the beta source"       '! ex test -e /etc/apt/sources.list.d/vibesdr-beta.list'
stop_c
ok "re-created from the (beta) image"       'run_c "$IMG"'
ok "…and the tick is still OFF"             '! ex test -e /etc/apt/sources.list.d/vibesdr-beta.list && docker logs $C 2>&1 | grep "beta updates: off" >/dev/null'
ok "…and the settings are still there"      'docker logs $C 2>&1 | grep "name=.$NAME." >/dev/null'
OUT=$(admin beta-on 300 2>&1)
ok "beta-on puts it back"                   'ex grep "^deb \[.*\] https://apt.vibesdr.net beta main$" /etc/apt/sources.list.d/vibesdr-beta.list >/dev/null'
ok "root's copy of the tick is root-only"   '[ "$(ex stat -c %a:%U /var/lib/vibeserver-maint/docker)" = 700:root ]'

echo "== 6. a radio that is not on the bus (vibeserver-radios → vibeserver@<serial>)"
# ★ A second radio in the config that is not plugged in: the radios oneshot starts its unit, the radio process exits 3,
#   and it is NOT restarted (RestartPreventExitStatus=3) — the supervisor's USB watch starts it on arrival instead.
docker run --rm -v vsdt-etc:/e node:22-bookworm-slim node -e "
  const fs=require('fs'), p='/e/config.json', c=JSON.parse(fs.readFileSync(p));
  c.radios=[{serial:'NOSUCHRADIO1', driver:'rtlsdr', enabled:true, configured:true}]; fs.writeFileSync(p, JSON.stringify(c));"
ex chown vibeserver:vibeserver /etc/vibeserver/config.json
ex systemctl restart vibeserver-radios
ok "vibeserver-radios started vibeserver@NOSUCHRADIO1" 'wait_for 30 "docker logs $C 2>&1 | grep \"vibeserver-radios: serving NOSUCHRADIO1\" >/dev/null"'
ok "…which exited 3 and stays down"         'wait_for 60 "docker logs $C 2>&1 | grep \"NOSUCHRADIO1: the radio is not on the USB bus\" >/dev/null" && sleep 7 && ! ex systemctl is-active --quiet vibeserver@NOSUCHRADIO1 && [ "$(docker logs $C 2>&1 | grep -c "starting vibeserver@NOSUCHRADIO1")" = 1 ]'
ok "list-units --all still names it"        'ex systemctl list-units --plain --no-legend --all "vibeserver@*.service" | grep "^vibeserver@NOSUCHRADIO1.service .*inactive" >/dev/null'
docker run --rm -v vsdt-etc:/e node:22-bookworm-slim node -e "
  const fs=require('fs'), p='/e/config.json', c=JSON.parse(fs.readFileSync(p)); delete c.radios; fs.writeFileSync(p, JSON.stringify(c));"
ex chown vibeserver:vibeserver /etc/vibeserver/config.json
ex systemctl restart vibeserver-radios
ok "taken out of the config: forgotten"     '! ex systemctl list-units --plain --no-legend --all "vibeserver@*.service" | grep NOSUCHRADIO1 >/dev/null'

echo "== 7. catch-up on start"
stop_c
ok "the old image starts"                   'run_c "$IMG_OLD"'
ok "…having installed $NEW first"           'docker logs $C 2>&1 | grep "a newer VibeServer is available: $NEW" >/dev/null && [ "$(ex dpkg-query -W -f="\${Version}" vibeserver)" = "$NEW" ]'
ok "…before the server started"             '[ "$(docker logs $C 2>&1 | grep -n "upgraded to $NEW" | cut -d: -f1 | head -1)" -lt "$(docker logs $C 2>&1 | grep -n "starting vibeserver" | cut -d: -f1 | head -1)" ]'

# ★ OPTIONAL: a package built from this branch (VSD_LOCAL_DEB=…/vibeserver_…_<arch>.deb) — the server's own container
#   rules (vibe_container.h), which no published package has yet: no Reboot / Power off, "Set by the host".
if [ -n "${VSD_LOCAL_DEB:-}" ]; then
  echo "== 7b. this branch's server ($(basename "$VSD_LOCAL_DEB"))"
  docker cp "$VSD_LOCAL_DEB" "$C:/tmp/local.deb" >/dev/null
  ex sh -c 'DEBIAN_FRONTEND=noninteractive apt-get install -y --allow-downgrades /tmp/local.deb' > /dev/null 2>&1
  ok "installed, and postinst restarted it"   'wait_for 60 page_up && [ "$(ex dpkg-query -W -f="\${Version}" vibeserver)" = "$(dpkg-deb -f "$VSD_LOCAL_DEB" Version 2>/dev/null || docker run --rm -v "$VSD_LOCAL_DEB:/d.deb:ro" --entrypoint dpkg-deb "$IMG" -f /d.deb Version)" ]'
  ok "no Reboot / Power off offered"          'wait_for 30 "docker logs $C 2>&1 | grep \"maintenance actions offered: restart,update-check\" >/dev/null" && [ -z "$(docker logs $C 2>&1 | grep "maintenance actions offered" | tail -1 | grep -E "reboot|shutdown")" ]'
  ok "hardware JSON says container:true"      'ex curl -s "http://127.0.0.1:$PORT/vibeserver/hardware" | grep "\"container\":true" >/dev/null'
  ok "the setup page carries Set by the host" 'ex curl -s "http://127.0.0.1:$PORT/" | grep "id=\"govHost\"" >/dev/null || ex sh -c "strings /usr/bin/vibeserver | grep -q govHost"'
fi

echo "== 8. stop"
stop_c
ok "docker stop: exit 0"                    '[ "$(docker inspect -f "{{.State.ExitCode}}" $C)" = 0 ]'
ok "…every unit stopped first"              'docker logs $C 2>&1 | tail -3 | grep "vibeserver-docker: stopped" >/dev/null'

echo "== $PASSED passed, $FAILED failed ($ARCH)"
[ "$FAILED" = 0 ]
