# VibeServer in Docker (V12, experimental — 2026-11-30)

A container image of VibeServer, built **from the published apt package** (apt.vibesdr.net), for a home server
that already runs other things — first of all the UberSDR box (Ubuntu, Ryzen 5 5500, RX888), where VibeServer must
be removable without leaving anything behind. Everything lives in `vibeserver/docker/`.

Not published to any registry. Nothing here touches apt, the apps or any other server.

## RESUME HERE

- Branch `docker-image` (off `v12-experimental`, not merged). Image + supervisor + compose + test are done and pass
  on this Mac (colima) for arm64 and amd64 — see **Tested**.
- The small server change (`vibe_container.h`: no Reboot / Power off in the admin page, "Set by the host" on the
  Processor card) is in the source but **not in any published package yet** — it arrives with the next beta built
  from a branch that has it. Until then the admin page in a container still shows Reboot / Power off; pressing them
  only logs "the machine is the host's" (the `systemctl` shim refuses), nothing happens.
- Next step (Stuart's order): run it on the UberSDR box (commands below), then the RX888 driver inside it.

## Install on the UberSDR box

From the Mac, copy the folder over (the image is built on the box — nothing is pushed anywhere):

```bash
scp -r ~/VibeSDR-v12/.claude/worktrees/docker-image/vibeserver/docker  <user>@<ubersdr-box>:~/vibeserver-docker
```

On the box:

```bash
cd ~/vibeserver-docker
# ★ one program per radio: stop whatever holds the RX888 first (UberSDR's radiod container)
docker compose build                 # FROM debian:bookworm-slim + apt install vibeserver (the V12 beta suite)
docker compose up -d
docker compose logs -f               # "VibeServer listening on port 48000", then the setup page's address
```

Then open `http://<box>:48000/` and set it up as on any server (the first-run setup page).

`docker-compose.yml` runs it with `network_mode: host` (mDNS, the Cloudflare tunnel, one port per radio from 48000),
`cap_add: SYS_NICE` (the DSP threads raise their own priority, as the systemd units allow), the whole `/dev/bus/usb`
plus `device_cgroup_rules: c 189:* rmw`, `shm_size: 256m` (the RSP driver service's shared memory),
`stop_grace_period: 30s` and `restart: unless-stopped`.

## Update

Three ways, all from apt.vibesdr.net:

1. **The admin page, inside the container** — *Update VibeServer*, *Check for updates*, *Receive beta updates*, *Back
   to stable*, the map packs: the same buttons and the same log as on a Pi. The server writes its request, the
   supervisor runs the package's own `vibeserver-maintenance` as root, apt installs, and postinst says
   *"VibeServer: upgraded to … and restarted. Your settings are unchanged."*
2. **Every start** — before the server starts, the supervisor asks apt.vibesdr.net (our repository only, ~1 s) whether
   there is a newer VibeServer in the suites this container has (stable, + beta when ticked) and installs it first.
   An old image, or one rebuilt from a stale cache, catches up by itself. `VIBESERVER_UPDATE_ON_START=0` turns that off.
3. **A fresh image** (optional, also picks up Debian's own updates): `docker compose build --pull --no-cache && docker compose up -d`.
   Watchtower is not needed — the container updates itself.

★ An update made inside the container lives in the container. `docker compose up -d --force-recreate` (or a new
image) starts again from the image's version — and step 2 then installs the newest one again. The settings never move:
they are on the volumes.

## Revert to UberSDR

```bash
cd ~/vibeserver-docker
docker compose down          # stops and removes the container; the host is as it was (no unit, no udev rule, no /etc)
# docker compose down -v     # …and delete VibeServer's settings, gallery and logs too
# docker image rm vibeserver:v12
```

then start UberSDR's stack again. `docker compose up -d` brings VibeServer back with its settings.

## USB

- **The whole bus, not one device.** An RX888 (FX3), an RSP and an Airspy HF+ after a firmware load leave the bus and
  come back with a new device number. `/dev/bus/usb` is bind-mounted and the cgroup rule `c 189:* rmw` allows any USB
  device node, including one that appears after the container started.
- **No host udev rule is needed in the usual case.** The nodes keep the HOST's owner and mode (a host with no rule
  for the radio: `root:root 0664`). The radio processes run as `vibeserver`, as on a Pi, and the supervisor gives them
  the groups that own the SDR nodes at that moment (plugdev, audio, and e.g. GID 0) — so a node the host makes
  group-writable opens, and nothing on the host is changed (no chmod of its device nodes).
- **Only if the host makes the radio owner-only (mode 0600)** does it need one rule, on the host:
  ```
  # /etc/udev/rules.d/99-vibeserver-docker.rules — the RX888's FX3 (bootloader and running firmware)
  SUBSYSTEM=="usb", ATTRS{idVendor}=="04b4", MODE="0666"
  ```
  `sudo udevadm control --reload-rules && sudo udevadm trigger`, and delete the file to revert.
- **Plugging a radio in** works as on a Pi: the supervisor watches `/sys/bus/usb/devices` once a second and does
  what the package's udev rule does — `vibeserver-radios --start-missing` for an SDR arriving, and the RSP driver
  service when an RSP (1df7) appears. The list of radios is read from the package's own `99-vibeserver-sdr.rules`.
- An Icom's USB audio or serial port needs its own device rule — commented in `docker-compose.yml`.

## What a container cannot do, and what the server says about it

The machine is the host's. With the server change on this branch (`android/app/src/main/cpp/vibe_container.h` —
"in a container" is `VIBESERVER_CONTAINER` set by the image, or `/.dockerenv`, or Podman's `/run/.containerenv`;
not the cgroup path, which under cgroup v2 reads the same as a host's):

| Control | In a container |
|---|---|
| Setup → SERVER → Processor (CPU governor) | the select is replaced by **"Set by the host"** and how to set it there; the *Currently: …* readout stays |
| Admin → Reboot / Power off | not offered (left out of the server's maintenance list; the page draws only what is offered) |
| Restart, updates, beta tick, back to stable, maps, diagnostics | all work — apt is inside |
| Update ALL system packages | works on the container's Debian packages (gone again with a re-created container; `build --pull` covers it) |

The governor on the UberSDR box, if wanted: `sudo cpupower frequency-set -g performance` (host-wide; it affects UberSDR
too — the reason it is the host's to choose).

## How it works

No systemd in a container, so `vibeserver/docker/` replaces it with a small shell supervisor that runs **the same
process tree with the same rules**, and a `systemctl` that does what the package's own scripts ask of systemd —
so `vibeserver-radios`, `vibeserver-maintenance` and `postinst` run unchanged.

| On a Pi (systemd) | In the container |
|---|---|
| `vibeserver.service` — Restart=always 5 s, User=vibeserver, CAP_SYS_NICE ambient, NoNewPrivileges, UMask 0027 | `vsd-unit vibeserver` — the same, through `setpriv` |
| `vibeserver@<serial>` — one per radio; exit 3 = not on the bus, not restarted | `vsd-unit vibeserver@<serial>` — the same |
| `vibeserver-radios` — oneshot reconcile, Wants= from the front door | run whenever the front door starts (the package's own script) |
| `vibeserver-rsp` — OpenRSP, started by udev on an RSP | started at boot / on arrival when 1df7 is on the bus, Restart=on-failure 1 s |
| udev → `vibeserver-radios-replug` | the supervisor's USB watch (1 s) |
| `vibeserver-maintenance.path` → `.service` as root | the supervisor's loop (1 s) runs `/usr/lib/vibeserver/vibeserver-maintenance` |
| PartOf= (restart/stop the front door takes the radios with it — its automatic restart too) | `vsd-lib.sh` vsd_stop / vsd_restart; `vsd-unit`'s restart loop (b101) |
| journald (capped 200 MB) | `docker logs`, and `/var/log/vibeserver-docker/journal.log` (20 MB + one older); `journalctl` prints it, so *Download diagnostics* carries the log |
| `vibeserver-governor` (ExecStartPre) | not run — the host's |

- `/run/systemd/system` is created on purpose (after the start-up update): it is how the server and postinst ask
  "is there a service manager?". With it the front door leaves the radios to `vibeserver-radios` and a settings save
  exits for the runner to restart, exactly the systemd shape.
- ★ b101 (vibeserver/restart_target.h): a save that changes only ONE radio's restart fields restarts that radio's
  process alone — the door drops `/run/vibeserver/<serial>.restart-request` and the radio restarts itself; the door,
  the other radios and the listing stay up. A whole-server save restarts the door, and `vsd-unit` now restarts the
  radios with it (an image built before that fix still works: the door also asks each radio on its way out). The
  `vsd-unit` change reaches a box only with a rebuilt base image (`docker compose build`), not with an apt update.
- The shim is linked into `/usr/bin` as well: apt runs dpkg with `DPkg::Path=/usr/sbin:/usr/bin:/sbin:/bin`, and
  without it postinst could not restart the server after an admin-page update ("systemctl: not found … left stopped").
- tini is PID 1 (reaps the detached unit runners); `docker stop` → the supervisor stops every radio, then the front
  door, then the RSP service, and exits 0.

**Volumes** (all three are what the package keeps; nothing else persists):

| Path | Holds |
|---|---|
| `/etc/vibeserver` | `config.json` (+ `.bak`, `.boot`), `vibeserver.conf`, the benchmark |
| `/var/lib/vibeserver` | gallery (with `.avmsgs/` day files), ADS-B, ban list, connection log, directory key, spectrogram, EiBi, map data |
| `/var/lib/vibeserver-maint` | maintenance log, update offer, diagnostics — and `docker/` (root 0700): the **beta tick** |

★ The beta tick is an apt source file in `/etc/apt/sources.list.d`, which is the image's. The supervisor copies it into
root's own corner of the maintenance volume after every maintenance run (and at stop) and puts it back at start, so a
re-created container keeps the owner's choice. The daemon cannot write there, so it can never plant an apt source.

**Image** (`vibeserver/docker/Dockerfile`): `debian:bookworm-slim` (glibc 2.36; the packages need ≥ 2.35) + tini,
the key checked by fingerprint `2B54962707D8119929E1FB2BFC384096D89F0AE7` exactly as `scripts/install.sh` does, the
stable source, and the beta source when `VIBESERVER_SUITE=beta` (the default — V12 is published to beta only).
`VIBESERVER_VERSION=<v>` pins one version (from the pool if the index no longer lists it) — the test uses it. ~400 MB (arm64).

## Tested (this Mac, colima, 2026-11-30)

`vibeserver/docker/test-docker.sh arm64` — **37/37** (with step 10) — and `… amd64` under emulation — **31/31**
(steps 1–9, run on the images from commit 3bea60741, before the radios-oneshot lock, procps and the diagnostics step
were added; not re-run since). No radio — the IQ comes from
`vibeserver/fake-rtl-tcp.mjs` in a node container on the same host network (`--tcp`). It checks:

1. an image pinned to the older beta (12.0.0~beta100-1, from the apt pool) starts and serves the page;
2. the server runs as `vibeserver`, CAP_SYS_NICE (ambient) only, NoNewPrivs;
3. a config with a name and an admin password is picked up through `systemctl restart vibeserver` (the shim);
4. ★ **the admin page's Update, through the real API** (nonce + HMAC, `POST /vibeserver/admin/action`, the log
   followed through `/vibeserver/admin/maintenance-log`): apt upgrades to 12.0.0~beta100-2, postinst prints
   *"upgraded to 12.0.0~beta100-2 and restarted. Your settings are unchanged."*, a new server process runs the new
   version, `config.json` is byte-identical, the request file and the downloaded .deb are gone;
5. the admin page's Restart gives a new process; *Download diagnostics* makes `diagnostics.txt` (0640
   root:vibeserver) carrying the server's log through the `journalctl` shim;
6. beta-off through the API → the container is re-created from the beta image → the tick is still off and the
   settings are still there → beta-on puts it back; root's copy is 0700 root;
7. a second radio in the config that is not plugged in: `vibeserver-radios` starts `vibeserver@<serial>`, it exits 3
   and is not restarted, `list-units --all` names it; taken out of the config, it is forgotten;
8. the old image with the start-up update on installs 12.0.0~beta100-2 **before** the server starts;
9. `docker stop` stops every unit and exits 0;
10. with `VSD_LOCAL_DEB=` a package built from this branch (arm64 `12.0.0~beta100-99docker`, built with
    `build-deb.sh` in the bookworm build image): installed in the container, postinst restarts it, the maintenance
    list has no reboot/shutdown, `/vibeserver/hardware` says `"container":true`, the setup page carries "Set by the host".

**Not tested here:** any real radio (no USB in colima's VM, and Stuart's radios are not ours to take) — so the USB
group logic, the RSP service start, the replug watch and an RX888's re-enumeration are untested on hardware; mDNS
alongside a host avahi-daemon; the Processor card drawn in a real browser (the page and the
`container` flag were checked over HTTP, not rendered).

## Open (for Stuart)

- **Publish an image per release?** (GHCR / Docker Hub — the design note says yes, later; nothing is published now.)
- **mDNS on a host with avahi-daemon**: both want UDP 5353 on the host network. Untested; if `vibeserver.local`
  does not answer on the UberSDR box, that is the first suspect.
- **The image's suite**: built for the beta suite (V12). A stable-suite image (`VIBESERVER_SUITE=stable`) is 11.x.
