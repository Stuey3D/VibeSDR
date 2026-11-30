# syntax=docker/dockerfile:1
# VibeServer in a container — built FROM the published apt package, never from source.
#
#   docker buildx build --platform linux/amd64,linux/arm64 -t vibeserver:v12 vibeserver/docker
#
# ★★ The image is the package as `apt install vibeserver` installs it, plus a small supervisor (no systemd in a
#    container — see vsd-lib.sh). The apt source stays configured inside, so the Setup page's Update, the beta tick and
#    the start-up catch-up all work from apt.vibesdr.net exactly as on a Pi. See docs/v12/DOCKER.md.
# ★ Debian bookworm: glibc 2.36 (every package Depends: libc6 >= 2.35). amd64 and arm64 are published.
FROM debian:bookworm-slim

# ★ beta = the V12 line (12.0.0~betaN — V12 is published to the beta suite only). stable = 11.x. The owner can change
#   it afterwards with "Receive beta updates" on the admin page; that choice is kept on the volume.
ARG VIBESERVER_SUITE=beta
# ★ Pin one version (tests: an older build, to prove the self-update). Empty = the newest in the suite.
ARG VIBESERVER_VERSION=

ENV VIBESERVER_CONTAINER=docker \
    LANG=C.UTF-8

# ★ procps: `uptime` for Download diagnostics (vibeserver-maintenance's no-python path), `ps` for a person looking in.
# ★★ The key is checked by FINGERPRINT before it is trusted — the same check scripts/install.sh makes.
RUN set -eux; \
    export DEBIAN_FRONTEND=noninteractive; \
    apt-get update; \
    apt-get install -y --no-install-recommends ca-certificates curl gpg tini procps; \
    curl -fsSL https://apt.vibesdr.net/KEY.gpg -o /tmp/vibesdr.asc; \
    fpr=$(gpg --show-keys --with-colons /tmp/vibesdr.asc | awk -F: '/^fpr:/ {print $10; exit}'); \
    [ "$fpr" = 2B54962707D8119929E1FB2BFC384096D89F0AE7 ] || { echo "apt.vibesdr.net key fingerprint is $fpr — refusing it"; exit 1; }; \
    gpg --dearmor < /tmp/vibesdr.asc > /usr/share/keyrings/vibesdr.gpg; \
    chmod 644 /usr/share/keyrings/vibesdr.gpg; rm -f /tmp/vibesdr.asc; \
    arch=$(dpkg --print-architecture); \
    echo "deb [arch=$arch signed-by=/usr/share/keyrings/vibesdr.gpg] https://apt.vibesdr.net stable main" \
      > /etc/apt/sources.list.d/vibesdr.list; \
    if [ "$VIBESERVER_SUITE" = beta ]; then \
      printf '%s\n' "# VibeServer BETA updates. Written by the admin page (Receive beta updates);" \
        "# untick it there, or delete this file and run apt update, to go back to stable releases only." \
        "deb [arch=$arch signed-by=/usr/share/keyrings/vibesdr.gpg] https://apt.vibesdr.net beta main" \
        > /etc/apt/sources.list.d/vibesdr-beta.list; \
    fi; \
    apt-get update; \
    if [ -n "$VIBESERVER_VERSION" ]; then \
      apt-get install -y --no-install-recommends --allow-downgrades "vibeserver=$VIBESERVER_VERSION" \
      || { curl -fsSL -o /tmp/vs.deb "https://apt.vibesdr.net/pool/$( [ "$VIBESERVER_SUITE" = beta ] && echo beta || echo main )/v/vibeserver/vibeserver_$(echo "$VIBESERVER_VERSION" | sed 's/~/%7E/g')_${arch}.deb" \
           && apt-get install -y --no-install-recommends --allow-downgrades /tmp/vs.deb && rm -f /tmp/vs.deb; }; \
    else \
      apt-get install -y --no-install-recommends vibeserver; \
    fi; \
    apt-get purge -y --auto-remove gpg; \
    apt-get clean; rm -rf /var/lib/apt/lists/*; \
    vibeserver --version 2>/dev/null || true

COPY vsd-lib.sh vsd-unit vibeserver-docker /usr/local/lib/vibeserver-docker/
COPY vsd-systemctl /usr/local/bin/systemctl
COPY journalctl /usr/local/bin/journalctl
RUN chmod 755 /usr/local/lib/vibeserver-docker/vsd-unit /usr/local/lib/vibeserver-docker/vibeserver-docker \
      /usr/local/bin/systemctl /usr/local/bin/journalctl \
 && ln -s /usr/local/bin/systemctl /usr/local/lib/vibeserver-docker/vsd-systemctl \
 && ln -s /usr/local/bin/systemctl /usr/bin/systemctl \
 && ln -s /usr/local/bin/journalctl /usr/bin/journalctl
# ★★ ALSO IN /usr/bin: apt runs dpkg — and so postinst — with DPkg::Path=/usr/sbin:/usr/bin:/sbin:/bin, which has no
#    /usr/local. Without these links an update from the admin page installed the new package and postinst said
#    "systemctl: not found … it was not running, so it has been left stopped", leaving the OLD server running.

# ★ Everything the server keeps: its config (and benchmark), its data (gallery, .avmsgs day files, ban list, connection
#   log, directory key, spectrogram, map data), and root's maintenance directory (update log, offer, the beta tick).
VOLUME ["/etc/vibeserver", "/var/lib/vibeserver", "/var/lib/vibeserver-maint"]

# ★ No EXPOSE: run with --network host (mDNS, the tunnel, 48000 and up — one port per radio).
STOPSIGNAL SIGTERM
ENTRYPOINT ["/usr/bin/tini", "--", "/usr/local/lib/vibeserver-docker/vibeserver-docker"]
