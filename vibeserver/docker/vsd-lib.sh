# VibeServer in a container — the shared half of the supervisor (sourced, never run).
#
# ★★★ WHAT THIS REPLACES. On a Linux box the package's systemd units run VibeServer:
#       vibeserver.service              the front door            (Restart=always, 5 s)
#       vibeserver-radios.service       oneshot: reconciles one vibeserver@<serial> per extra radio
#       vibeserver@<serial>.service     one radio, one process     (Restart=always, 5 s; exit 3 = radio absent, not restarted)
#       vibeserver-rsp.service          OpenRSP's RSP driver service, started when an RSP (USB 1df7) is on the bus
#       vibeserver-radios-replug        udev → `vibeserver-radios --start-missing` when an SDR is plugged in
#       vibeserver-maintenance.path     /var/lib/vibeserver/maintenance.request appears → vibeserver-maintenance, as root
#     A container has no systemd. This file is the same process tree, with the same restart rules, run by a shell
#     supervisor (vibeserver-docker) — and a `systemctl` on PATH (vsd-systemctl) that does what the PACKAGE's own scripts
#     ask of systemd: vibeserver-radios, vibeserver-maintenance and postinst run UNCHANGED, so the Setup page's update,
#     restart and beta tick behave exactly as they do on a Pi, down to "upgraded to … and restarted. Your settings are
#     unchanged."
# ★★ /run/systemd/system IS CREATED, ON PURPOSE. It is what both the server (haveServiceManager: "something else
#    starts my radios and restarts me") and postinst ("restart the running service after an upgrade") ask. With it,
#    the front door leaves the radios to vibeserver-radios and a settings save exits for the runner to restart —
#    exactly the systemd shape. ★ b101: and the runner's restart of the door restarts the radios with it (PartOf — see
#    vsd-unit), while a save that changes ONE radio asks only that radio's process to restart (restart_target.h). Every systemctl call any package makes then lands in vsd-systemctl, which accepts
#    what it does not know (daemon-reload, another package's unit) as a quiet success.
# ★ Bash. Runs as root inside the container only.

VSD_LIB=/usr/local/lib/vibeserver-docker
VSD_RUN=/run/vibeserver-docker
VSD_UNITS=$VSD_RUN/units
VSD_LOGDIR=/var/log/vibeserver-docker
VSD_LOG=$VSD_LOGDIR/journal.log
# ★ Root's state that must outlive the container (the beta tick). Inside the maintenance directory — root:vibeserver
#   0750, a volume — in a 0700 root subdirectory the daemon can neither read nor write. See vsd_beta_save.
VSD_STATE=/var/lib/vibeserver-maint/docker
VSD_REQ=/var/lib/vibeserver/maintenance.request
VSD_RSP_BIN=/usr/lib/vibeserver/openrsp/sdrplay_apiService

vsd_say() { printf 'vibeserver-docker: %s\n' "$*" | vsd_tee; }
# ★ Every line goes to `docker logs` (PID 1's stdout — a runner started from inside the maintenance helper must NOT
#   write into the helper's tee, or the update log would never close) AND to the journal file journalctl reads.
# ★★★ READ A LINE AT A TIME (b101, 2026-12-02). Debian's awk is MAWK, which reads a pipe in 4 KB blocks: a line sat in
#   its buffer until ~30 more arrived, then the whole block was stamped at once — up to ~7 s late on a quiet server
#   (the server itself line-buffers stdout; `sed -u` passes each line on). `-W interactive` = mawk reads line by line
#   (checked in debian:bookworm-slim: plain stamps 4 s late, interactive on the second). gawk has no such option and
#   needs none.
VSD_AWK_LINES=()
awk -W version 2>&1 | head -1 | grep -qi mawk && VSD_AWK_LINES=(-W interactive)
vsd_tee() {
  local out=/proc/1/fd/1
  [ -w "$out" ] || out=/dev/stdout
  mkdir -p "$VSD_LOGDIR" 2>/dev/null
  # ★ The file is opened and CLOSED per line, so the supervisor can rotate it under a long-running unit.
  awk "${VSD_AWK_LINES[@]}" -v f="$VSD_LOG" '{ l = strftime("%Y-%m-%dT%H:%M:%S%z") " " $0; print l; fflush(); print l >> f; close(f) }' >> "$out" 2>/dev/null || cat >/dev/null
}
# ── unit names ────────────────────────────────────────────────────────────────────────────────────
vsd_norm() { local u=${1%.service}; printf '%s' "$u"; }
vsd_kind() {
  case "$1" in
    vibeserver)                  echo front ;;
    vibeserver@*)                echo radio ;;
    vibeserver-radios)           echo radios ;;
    vibeserver-radios-replug)    echo replug ;;
    vibeserver-rsp)              echo rsp ;;
    vibeserver-maintenance)      echo maint ;;
    vibeserver-maintenance.path) echo maintpath ;;
    *)                           echo other ;;
  esac
}
# ★ The serial is checked the way vibeserver-radios checks it — it becomes a file name here.
vsd_valid_unit() {
  case "$1" in vibeserver@*) [[ "${1#vibeserver@}" =~ ^[A-Za-z0-9_:][A-Za-z0-9._:-]{0,63}$ ]] ;; *) [[ "$1" =~ ^[A-Za-z0-9@._:-]{1,96}$ ]] ;; esac
}

vsd_pid() { local p; p=$(cat "$VSD_UNITS/$1.pid" 2>/dev/null) || return 1; [ -n "$p" ] && kill -0 "$p" 2>/dev/null && echo "$p"; }
vsd_active() {
  case "$(vsd_kind "$1")" in
    radios)    [ -f "$VSD_UNITS/vibeserver-radios.active" ] ;;
    maintpath) return 0 ;;                       # the supervisor's own loop — always watching
    maint)     [ -f "$VSD_RUN/maint.running" ] ;;
    front|radio|rsp) vsd_pid "$1" >/dev/null ;;
    *)         return 1 ;;
  esac
}

# ── the RSP driver service's two conditions (vibeserver-rsp.service) ─────────────────────────────
vsd_rsp_ok() { [ ! -e /opt/sdrplay_api/sdrplay_apiService ] && [ -x "$VSD_RSP_BIN" ]; }
vsd_rsp_present() { grep -qsx 1df7 /sys/bus/usb/devices/*/idVendor; }

# ── start / stop ──────────────────────────────────────────────────────────────────────────────────
# ★ A runner is DETACHED (setsid, fds to /dev/null): it must outlive whatever asked for it — postinst inside
#   the maintenance helper, the helper itself — and must never hold that helper's log pipe open.
vsd_spawn_runner() {
  setsid -f "$VSD_LIB/vsd-unit" "$1" </dev/null >/dev/null 2>&1
  local i
  for i in $(seq 1 40); do vsd_pid "$1" >/dev/null && return 0; sleep 0.05; done
  return 0
}

vsd_start() {
  local u; u=$(vsd_norm "$1")
  vsd_valid_unit "$u" || return 1
  case "$(vsd_kind "$u")" in
    front)
      vsd_active "$u" || { vsd_say "starting $u"; vsd_spawn_runner "$u"; }
      # ★ Wants=vibeserver-radios.service — the radios come up whenever the front door does (vibeserver.service).
      vsd_active vibeserver-radios || ( setsid -f /usr/local/bin/systemctl start vibeserver-radios </dev/null >/dev/null 2>&1 )
      ;;
    radio)
      : > "$VSD_UNITS/$u.known"
      vsd_active "$u" || { vsd_say "starting $u"; vsd_spawn_runner "$u"; } ;;
    rsp)
      vsd_active "$u" && return 0
      # ★ ConditionPathExists / ConditionFileIsExecutable: a skipped unit is a SUCCESS in systemd, not an error.
      vsd_rsp_ok || return 0
      vsd_say "starting $u (an RSP is on the bus)"; vsd_spawn_runner "$u" ;;
    radios)
      # ★ ONE AT A TIME, as systemd runs one job per unit: the front door's start and postinst's `start
      #   vibeserver-radios` can ask together, and two reconciles would restart every radio twice. The second waits,
      #   then finds it active — a start of an active oneshot is a no-op.
      (
        flock 9
        vsd_active "$u" && exit 0
        /usr/lib/vibeserver/vibeserver-radios 2>&1 | sed -u 's/^/vibeserver-radios: /' | vsd_tee
        rc=${PIPESTATUS[0]}
        [ "$rc" = 0 ] && : > "$VSD_UNITS/vibeserver-radios.active"
        exit "$rc"
      ) 9>"$VSD_RUN/radios.lock"
      return $? ;;
    replug)
      /usr/lib/vibeserver/vibeserver-radios --start-missing 2>&1 | sed -u 's/^/vibeserver-radios-replug: /' | vsd_tee || true ;;
    maint|maintpath) return 0 ;;
    *) return 0 ;;                                   # ★ another package's unit: nothing to run, and no reason to fail its postinst
  esac
}

# ★ TERM the runner (it passes TERM to its process and waits out the unit's stop timeout), and wait for it to go.
vsd_stop_one() {
  local u=$1 p i
  p=$(vsd_pid "$u") || { rm -f "$VSD_UNITS/$u.pid"; return 0; }
  vsd_say "stopping $u"
  kill -TERM "$p" 2>/dev/null
  for i in $(seq 1 1100); do kill -0 "$p" 2>/dev/null || break; sleep 0.1; done
  kill -0 "$p" 2>/dev/null && kill -KILL "$p" 2>/dev/null
  rm -f "$VSD_UNITS/$u.pid"
}
vsd_radio_units() { local f; for f in "$VSD_UNITS"/vibeserver@*.known; do [ -e "$f" ] || continue; f=${f##*/}; echo "${f%.known}"; done; }

vsd_stop() {
  local u; u=$(vsd_norm "$1")
  vsd_valid_unit "$u" || return 1
  case "$(vsd_kind "$u")" in
    front)
      # ★ PartOf=vibeserver.service: stopping the front door stops every radio and the radios oneshot with it.
      local r; for r in $(vsd_radio_units); do vsd_stop_one "$r"; done
      rm -f "$VSD_UNITS/vibeserver-radios.active"
      vsd_stop_one "$u" ;;
    radio|rsp) vsd_stop_one "$u" ;;
    radios)    rm -f "$VSD_UNITS/vibeserver-radios.active" ;;
    *) return 0 ;;
  esac
}

vsd_restart() {
  local u; u=$(vsd_norm "$1")
  case "$(vsd_kind "$u")" in
    # ★ PartOf propagates RESTART: the radios go down with the front door and vibeserver-radios (re-run by the
    #   start) restarts each one the config still wants — the same end state as systemd's.
    front) vsd_stop "$u"; vsd_start "$u" ;;
    radios) vsd_stop "$u"; vsd_start "$u" ;;
    radio|rsp) vsd_stop_one "$u"; vsd_start "$u" ;;
    *) vsd_start "$u" ;;
  esac
}

vsd_stop_all() {
  local r
  for r in $(vsd_radio_units); do vsd_stop_one "$r"; done
  rm -f "$VSD_UNITS/vibeserver-radios.active"
  vsd_stop_one vibeserver
  vsd_stop_one vibeserver-rsp
}

# ── the beta tick, kept across a re-created container ─────────────────────────────────────────────
# ★★ The tick IS a file in /etc/apt/sources.list.d (vibeserver-maintenance, "BETA UPDATES"), and /etc/apt is the
#    image's, not a volume — so a `docker compose pull` would quietly put an owner back on whatever the image was
#    built with. The file is copied into root's own corner of the maintenance volume after every maintenance run,
#    and put back at start. Root-only (0700): the unprivileged daemon can never plant an apt source here.
VSD_BETA_LIST=/etc/apt/sources.list.d/vibesdr-beta.list
vsd_beta_save() {
  install -d -o root -g root -m 0700 "$VSD_STATE" 2>/dev/null || return 0
  [ -L "$VSD_STATE" ] && return 0
  if [ -f "$VSD_BETA_LIST" ] && [ ! -L "$VSD_BETA_LIST" ]; then
    cp -f "$VSD_BETA_LIST" "$VSD_STATE/beta.list.tmp" && mv -f "$VSD_STATE/beta.list.tmp" "$VSD_STATE/beta.list"
    echo on > "$VSD_STATE/beta"
  else
    rm -f "$VSD_STATE/beta.list"; echo off > "$VSD_STATE/beta"
  fi
}
vsd_beta_restore() {
  [ -d "$VSD_STATE" ] && [ ! -L "$VSD_STATE" ] || { vsd_beta_save; return 0; }
  case "$(cat "$VSD_STATE/beta" 2>/dev/null)" in
    on)  if [ -f "$VSD_STATE/beta.list" ] && grep -qE '^deb \[[^]]*\] https://apt\.vibesdr\.net beta main$' "$VSD_STATE/beta.list"; then
           install -m 0644 "$VSD_STATE/beta.list" "$VSD_BETA_LIST"
         fi ;;
    off) rm -f "$VSD_BETA_LIST" ;;
    *)   vsd_beta_save ;;                         # ★ first start on this volume: the image's choice is the owner's until they tick
  esac
}

# ── in a container, what can the radios' processes open? ──────────────────────────────────────────
# ★★★ USB WITHOUT A HOST udev RULE. /dev/bus/usb is the HOST's (bind-mounted), so the nodes carry the host's
#     owner and mode: on a host with no rule for the radio that is root:root 0664 — group-writable by GID 0. The
#     radio processes run as `vibeserver` (as under systemd), so they are given, as supplementary groups, the GIDs
#     that own the SDR nodes right now (plugdev and audio as the unit file says, plus e.g. 0). Nothing on the host
#     is changed — no chmod of its device nodes — and an RX888 that re-enumerates after its firmware load comes
#     back with the same host defaults, so the same group still opens it.
# ★ The groups of any serial devices (/dev/ttyUSB*, /dev/ttyACM*) and sound devices (/dev/snd/*: a TEF's line-in, an
#   Icom's codec) passed in — the host's gids, which need not match the image's — comma-separated, de-duplicated.
vsd_tty_gids() {
  local g out="" seen=" "
  for g in $(stat -c %g /dev/ttyUSB* /dev/ttyACM* /dev/snd/* 2>/dev/null | sort -un); do
    [ "$g" = 0 ] && continue   # ★ never the root group
    case "$seen" in *" $g "*) ;; *) seen="$seen$g "; out="$out${out:+,}$g" ;; esac
  done
  printf '%s' "$out"
}
vsd_usb_gids() {
  local g out="" seen=" "
  for g in $(stat -c %g /dev/bus/usb/*/* 2>/dev/null | sort -un); do
    case "$seen" in *" $g "*) ;; *) seen="$seen$g "; out="$out${out:+,}$g" ;; esac
  done
  printf '%s' "$out"
}
