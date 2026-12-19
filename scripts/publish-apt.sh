#!/usr/bin/env bash
# publish-apt.sh — build VibeServer and publish it to the VibeSDR APT repository.
#
#   scripts/publish-apt.sh              # build, index, sign, push
#   scripts/publish-apt.sh --dry-run    # everything except the push
#
# ★★★ RUN THIS ON A DEBIAN BOX — and you never start it by hand. Two wrappers run it (2026-10-18):
#   scripts/publish-apt-remote.sh   THE NORMAL ROUTE. Every package is built on the Lenovo; this script runs
#                                   there in a bookworm container with VIBE_INDEX_ONLY=1 (pool, prune, index,
#                                   page) and --next-rev, and the Mac signs, commits and pushes. The signing key
#                                   never leaves the Mac.
#   scripts/publish-apt-docker.sh   THE BACKUP, for when the Lenovo is unavailable: a bookworm container on the
#                                   Mac, once per architecture, building + indexing + signing here (key mounted
#                                   read-only). Needs colima recreated first — see that script's header.
# It needs dpkg-scanpackages and apt-ftparchive, which do not exist on the Mac.
#
# ★★ THE REPOSITORY NOW CARRIES arm64 AND amd64 (since 2026-08-20, for x86 Linux users — see
#    GitHub issue #21), armhf (2026-09-22) and i386 (2026-10-17, 32-bit x86, SSE2). Everything arch-specific below is keyed on $ARCH: the pool filenames, the
#    revision high-water mark, the prune, and the per-architecture Packages index. What is NOT
#    per-arch is the Release file, which must name EVERY architecture the repository holds — get
#    that wrong and one architecture silently disappears from apt. See the note where it is built.
#
# ★★★ WHY THE VERSION IS BUMPED AUTOMATICALLY. `apt install ./x.deb` is a SILENT NO-OP when the
# version already installed matches — it prints "already the newest version" and exits 0. That cost
# an hour on 2026-08-01 when a rebuilt binary was "deployed" and the old one kept running. On a
# public repo the same thing means nobody ever receives an update, and nothing anywhere reports it.
# So every publish gets a new Debian revision, derived from what is already in the pool. The
# upstream version still comes from CMake; this only ever appends `-N`.
set -euo pipefail

REPO_URL="https://github.com/Stuey3D/VibeServer.git"
APT_DIR="${APT_DIR:-$HOME/VibeServer}"
SRC_DIR="$(cd "$(dirname "$0")/.." && pwd)"
SIGN_KEY="packages@vibesdr.net"
# ★★★ TWO EXTRA MODES FOR THE LENOVO ROUTE (2026-10-18, scripts/publish-apt-remote.sh). With neither set this
#     script is exactly what publish-apt-docker.sh (the BACKUP route) has always run: build/index/sign/commit.
#   VIBE_INDEX_ONLY=1  copy a pre-built package into the pool, prune, index, write the page — and STOP before
#                      signing. The signing key never leaves the Mac (security audit 2026-10-03); the Lenovo has
#                      no key, so the Mac signs the Release this writes, exports KEY.gpg and commits.
#   --next-rev         print the version the next publish of $ARCH would carry (<upstream>-<rev>) and exit —
#                      the high-water-mark rule below, asked BEFORE building, so the Lenovo builds the right
#                      revision. One copy of that rule, not a second one in the Mac script.
#   VIBE_TEST_REV=0~…  (index-only) publish under a TEST revision into a scratch copy of the repository, for a
#                      dry run of the whole pipeline. `0~` sorts below -1, so it can never shadow a real
#                      package; the Mac script refuses it without --dry-run, and no marker is written for it.
#   VIBE_SUITE=beta    (2026-10-22, "Receive beta updates") publish into suite `beta` instead of `stable`: its own
#                      dists/beta (Packages, Release, signed the same way) and its own pool directory, pool/beta, so
#                      each suite's index lists ONLY its own packages and each prunes only its own. Same key, same
#                      Origin/Label. A beta publish never touches dists/stable or pool/main, and the reverse.
INDEX_ONLY="${VIBE_INDEX_ONLY:-}"
SUITE="${VIBE_SUITE:-stable}"
case "$SUITE" in stable|beta) ;; *) echo "!! VIBE_SUITE must be stable or beta (got '$SUITE')"; exit 1;; esac
NEXT_REV=0
DRY_RUN=0
# ★ An `if`, not `&&` — as the last command in the line, a REAL publish (no --dry-run) made the
#   test false and `set -e` killed the script instantly with no output. Same shape as the
#   high-water-mark bug below.
if [ "${1:-}" = "--dry-run" ]; then DRY_RUN=1; fi
if [ "${1:-}" = "--next-rev" ]; then NEXT_REV=1; fi
NOSIGN=""; if [ -n "$INDEX_ONLY" ] || [ "$NEXT_REV" = 1 ]; then NOSIGN=1; fi
# ★★ THE INSTALLER NAMES THE KEY (2026-10-18). scripts/install.sh — published beside the page as
#    https://apt.vibesdr.net/install.sh — refuses any KEY.gpg whose fingerprint is not the one written
#    in it. A new signing key without a matching edit there would publish a repository that the
#    one-liner refuses on every machine, so it is checked HERE, before a minute is spent building.
#  ★ grep -c, never grep -q in a pipeline (pipefail + SIGPIPE turns a match into a failure).
# ★ Not on the Lenovo route (NOSIGN): there is no key on that box — publish-apt-remote.sh checks this on the Mac.
if [ -z "$NOSIGN" ]; then
_keyfpr="$(gpg --with-colons --fingerprint "$SIGN_KEY" 2>/dev/null | awk -F: '$1=="fpr"{print $10; exit}')"
if [ -z "$_keyfpr" ] || [ "$(grep -c "^KEY_FPR=\"$_keyfpr\"" "$SRC_DIR/scripts/install.sh" 2>/dev/null || true)" != 1 ]; then
  echo "!! scripts/install.sh does not name the signing key (${_keyfpr:-not found}) — fix KEY_FPR there first" >&2
  exit 1
fi
fi
bash -n "$SRC_DIR/scripts/install.sh" || { echo "!! scripts/install.sh has a syntax error" >&2; exit 1; }
ARCH="$(dpkg --print-architecture)"
# ★★★ armhf IS CROSS-COMPILED (2026-09-22) — see vibeserver/linux/armhf-toolchain.cmake. The container
#     is the Mac's native arm64 and the PACKAGE is armhf, so the architecture being published comes
#     from the caller, not from dpkg. Everything keyed on $ARCH (pool, index, high-water mark) follows.
CROSS_CMAKE=""
if [ -n "${VIBE_CROSS_ARCH:-}" ]; then
  ARCH="$VIBE_CROSS_ARCH"
  CROSS_CMAKE="-DCMAKE_TOOLCHAIN_FILE=/opt/$ARCH-toolchain.cmake"
  # ★★ armhf also carries the ARMv6 SCALAR build (Pi Zero / Pi 1), built first against the Raspbian
  #    sysroot in the cross image and packaged into lib/vibeserver/armv6 — postinst picks by CPU.
  [ "$ARCH" = "armhf" ] && CROSS_CMAKE="$CROSS_CMAKE -DVIBE_ARMV6_STAGE=/build/armv6-stage"
  # ★ dpkg-shlibdeps reads these to resolve the ARMHF libraries rather than the host's.
  export DEB_HOST_ARCH="$ARCH" DEB_HOST_MULTIARCH=arm-linux-gnueabihf DEB_HOST_GNU_TYPE=arm-linux-gnueabihf
fi
# ★★★ A PRE-BUILT PACKAGE IS INDEXED WHEREVER THIS RUNS (2026-10-17, for i386 beside amd64). The docker
#     wrapper now runs the prebuilt pass in the host's own container rather than emulating the target
#     just to call dpkg-scanpackages, so the architecture comes from the caller here as well. ONLY with
#     a pre-built package: on the build path it would stamp a host-arch binary with another arch's name.
#  ★ The package's own Architecture: is still checked against it below — the caller is not trusted.
if [ -n "${VIBE_PUBLISH_ARCH:-}" ]; then
  # ★ --next-rev builds nothing either, so it may name the architecture it is asking about.
  [ -n "${VIBE_PREBUILT_DEB:-}" ] || [ "$NEXT_REV" = 1 ] || { echo "!! VIBE_PUBLISH_ARCH without VIBE_PREBUILT_DEB — refusing"; exit 1; }
  ARCH="$VIBE_PUBLISH_ARCH"
fi
if [ -n "$INDEX_ONLY" ] && [ -z "${VIBE_PREBUILT_DEB:-}" ]; then
  echo "!! VIBE_INDEX_ONLY indexes a pre-built package — set VIBE_PREBUILT_DEB"; exit 1
fi
if [ -n "${VIBE_TEST_REV:-}" ]; then
  [ -n "$INDEX_ONLY" ] || { echo "!! VIBE_TEST_REV is for the index-only dry run (publish-apt-remote.sh --test-rev)"; exit 1; }
  case "$VIBE_TEST_REV" in 0~*) ;; *) echo "!! a test revision must start 0~ (sorts below every real one)"; exit 1;; esac
fi

if [ "$NEXT_REV" = 1 ]; then
  :   # ★ only grep/sed/ls — it runs in a plain bookworm-slim container, before any build image exists
elif [ -n "$NOSIGN" ]; then
  for t in dpkg-scanpackages apt-ftparchive dpkg-deb rsync; do
    command -v "$t" >/dev/null || { echo "missing: $t (apt install dpkg-dev apt-utils)"; exit 1; }
  done
else
  for t in dpkg-scanpackages apt-ftparchive gpg dpkg-deb cmake git rsync; do
    command -v "$t" >/dev/null || { echo "missing: $t (apt install dpkg-dev apt-utils gnupg)"; exit 1; }
  done
  gpg --list-secret-keys "$SIGN_KEY" >/dev/null 2>&1 || { echo "no signing key for $SIGN_KEY"; exit 1; }
fi

# ── The artefact repository (clone on first run) ─────────────────────────────
# ★ On the Lenovo route the repository is a COPY synced from the Mac's clone (no .git): never clone or pull it.
if [ -n "$NOSIGN" ]; then
  [ -d "$APT_DIR/dists/stable" ] || { echo "!! $APT_DIR is not a copy of the apt repository"; exit 1; }
elif [ ! -d "$APT_DIR/.git" ]; then
  echo "==> cloning $REPO_URL -> $APT_DIR"
  git clone "$REPO_URL" "$APT_DIR"
else
  git -C "$APT_DIR" pull --ff-only -q || true
fi
# ★★★ ONE POOL DIRECTORY PER SUITE (2026-10-22). dpkg-scanpackages indexes a DIRECTORY, so a beta sitting beside the
#     stable packages would be listed in the STABLE index — every machine in the world offered V12 without asking.
#     Stable keeps pool/main exactly where it has always been (its Filename: lines do not change); betas live in
#     pool/beta. Both are under the one repository root, served by the same Pages site.
POOL_ROOT="pool/main"; [ "$SUITE" = beta ] && POOL_ROOT="pool/beta"
POOL="$APT_DIR/$POOL_ROOT/v/vibeserver"
DIST="$APT_DIR/dists/$SUITE"
# ★ Not for --next-rev: an empty binary-<arch> directory would add that architecture to the next Release.
[ "$NEXT_REV" = 1 ] || mkdir -p "$POOL" "$DIST/main/binary-$ARCH"

# ── Version: upstream from CMake, revision from what is already published ────
UPSTREAM="$(grep -oE 'project\([^)]*VERSION[[:space:]]+[0-9.]+' "$SRC_DIR/vibeserver/CMakeLists.txt" \
            | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)"
[ -n "$UPSTREAM" ] || { echo "could not read the version from vibeserver/CMakeLists.txt"; exit 1; }
# ★ V11 betas: `set(VIBESERVER_PRERELEASE "b1")` in the same file makes the package 11.0.0~b1 (CMake
#   appends it). Read it here too, or the version check below refuses every beta (it did, for B1).
PRE="$(sed -n 's/^set(VIBESERVER_PRERELEASE "\([A-Za-z0-9.]*\)").*/\1/p' "$SRC_DIR/vibeserver/CMakeLists.txt" | head -1)"
[ -n "$PRE" ] && UPSTREAM="${UPSTREAM}~${PRE}"
# ★★★ NEVER REUSE A REVISION NUMBER. This used to walk up from 1 looking for a gap — and the
# PRUNE below deletes old revisions, so it kept finding the numbers it had just freed. A publish
# after a prune therefore shipped a DIFFERENT package under a version that had already been
# public: apt on a machine holding the original sees the same version string and refuses to
# upgrade, silently, for ever. (Hit on 2026-08-07: a build went out as 2.0.0-1 for the second
# time, minutes after 2.0.0-4 was pruned.)
# ★★ So the high-water mark comes from three places, and we take the largest: what is in the pool,
#    what the PUBLISHED index still advertises, and a marker that survives pruning. Any one of
#    them alone can be made to forget.
# ★★★ AND EACH SOURCE MUST BE ALLOWED TO SAY "NOTHING". These were `[ -n "$r" ] && [ "$r" -gt
#     "$HIGH" ] && HIGH="$r"` — the last command in the block, so under `set -e` a source with
#     nothing to contribute FAILED THE SCRIPT. It could only ever survive when a revision of this
#     exact upstream version was already published, which meant the FIRST publish of any new
#     version died at exit 1 with not one line of output. (Hit on 3.0.0.) An `if` cannot do that.
# ★★★ AND THE HIGH-WATER MARK IS PER ARCHITECTURE, since amd64 joined arm64 (2026-08-20). It used
#     to scan `_*.deb` — every arch — so publishing amd64 right after arm64 made it 3.1.55-2 while
#     arm64 was 3.1.55-1, and the two architectures of ONE release drifted apart in version for no
#     reason. An (upstream, revision) pair may safely repeat across architectures: they are
#     different files with different Filename: lines and apt indexes them separately. What must
#     never repeat is the pair WITHIN one architecture, and that is exactly what this now tracks.
# ★★★ AND ACROSS BOTH SUITES (2026-10-22). A machine with beta updates ticked sees BOTH indexes, so one (upstream,
#     revision) pair must never name two different files, whichever suite each went to. The pools and indexes of
#     both are read; the marker below was never per suite. (The PRUNE is per suite — see there.)
bump() { [ -n "${1:-}" ] && [ "$1" -gt "$HIGH" ] 2>/dev/null && HIGH="$1"; return 0; }
HIGH=0
for f in "$APT_DIR"/pool/main/v/vibeserver/vibeserver_"${UPSTREAM}"-*_"${ARCH}".deb \
         "$APT_DIR"/pool/beta/v/vibeserver/vibeserver_"${UPSTREAM}"-*_"${ARCH}".deb; do
  [ -e "$f" ] || continue
  bump "$(basename "$f" | sed -nE "s/^vibeserver_${UPSTREAM}-([0-9]+)_.*/\1/p")"
done
for PKGS in "$APT_DIR"/dists/stable/main/binary-"$ARCH"/Packages "$APT_DIR"/dists/beta/main/binary-"$ARCH"/Packages; do
  if [ -f "$PKGS" ]; then
    bump "$(grep -oE "^Version: ${UPSTREAM}-[0-9]+" "$PKGS" | grep -oE '[0-9]+$' | sort -n | tail -1)"
  fi
done
# ★★ The marker is PER UPSTREAM VERSION. It used to be one shared file, which carried 2.0.0's
#    revision 15 into 3.0.0 and would have started it at 16 — legal, but it reads like fourteen
#    releases nobody can find. What must never repeat is an (upstream, revision) PAIR, and
#    3.0.0-1 has never been 2.0.0-1.
# ★ Written just below, before the prune. Use $MARK for both — the write used to spell the path
#   out in full, so a `grep MARK` said the file was read and never written, and I believed it.
MARK="$APT_DIR/.highest-revision-$UPSTREAM-$ARCH"
[ -f "$MARK" ] && bump "$(tr -cd '0-9' < "$MARK")"
# ★★★ AND THE OLD SHARED MARKER IS STILL READ. Every arm64 revision published before the split
#     recorded itself in `.highest-revision-$UPSTREAM` with no arch in the name. Renaming the file
#     without reading it would hand arm64 a revision number it has ALREADY PUBLISHED — the precise
#     disaster the comment above describes, arriving through the fix for something else.
[ -f "$APT_DIR/.highest-revision-$UPSTREAM" ] && bump "$(tr -cd '0-9' < "$APT_DIR/.highest-revision-$UPSTREAM")"
REV=$((HIGH + 1))
FULLVER="${UPSTREAM}-${REV}"
if [ "$NEXT_REV" = 1 ]; then echo "$FULLVER"; exit 0; fi
TEST_REV=""
if [ -n "${VIBE_TEST_REV:-}" ]; then
  echo "==> TEST revision $VIBE_TEST_REV instead of $REV — a dry run into a scratch repository"
  REV="$VIBE_TEST_REV"; FULLVER="${UPSTREAM}-${REV}"; TEST_REV=1
fi
echo "==> publishing vibeserver $FULLVER ($ARCH) to suite $SUITE"

# ★★★ WHAT GETS COPIED INTO THE BUILD ROOT — and what emphatically does not.
#     The Linux build reads `vibeserver/` and `android/app/src/main/cpp/`. It has never read
#     node_modules, Pods, or the ios/tvos projects, and copying them cost ~GB per publish. On
#     2026-08-20 that overflowed colima's 12 GB disk MID-RSYNC and the publish died with "No space
#     left on device" naming a maccatalyst React framework — an error that sends you to look at the
#     Mac, at Xcode, at anything except a copy step that had no business carrying the file at all.
# ★★ EXCLUDED FROM THE COPY, NOT FROM THE TREE. Nothing on the developer's machine is removed; the
#    standing rule against stripping node_modules/Pods is about the working tree and is unaffected.
# ★★ THE FUZZ CORPUS IS LIVE. scripts/fuzz-dab.sh writes into vibeserver/fuzz-corpus while it
#    runs, and rsync exits 24 ("file has vanished") if a run is in flight — which failed a package
#    build mid-audit, 2026-09-10. None of these belong in a .deb anyway.
COPY_EXCLUDES=(--exclude build --exclude .git --exclude node_modules --exclude Pods
               --exclude tvos --exclude ios --exclude spike --exclude web/dist
               --exclude fuzz-corpus --exclude build-fuzz --exclude build-san
               --exclude fuzz-crashes
               --exclude .cxx --exclude lite --exclude '*.zip' --exclude .armhf-out
               --exclude tools/vibeiq/out --exclude screenshots
               --exclude 'build-*' --exclude .claude --exclude .gradle
               --exclude '*.raw' --exclude '*.iq16' --exclude '*.cf32')
# ★ AN ARRAY, so the glob patterns reach rsync as patterns — unquoted in a string they would be
#   expanded by the shell against whatever directory the script happens to be standing in.
# ★★ THE DOCKER VM HAS A 12 GB DISK (2026-09-22). The copy was 4.2 GB — Android .cxx intermediates,
#    the Lite app, old release zips — none of which the Linux server reads, and with the build
#    images beside it the arm64 publish died "No space left on device" mid-rsync.

# ★★★ A .deb BUILT SOMEWHERE ELSE — VIBE_PREBUILT_DEB.
#
#     The emulated architecture is the problem this exists for. Building amd64 under qemu on an
#     Apple Silicon Mac segfaults the compiler outright, on a DIFFERENT FILE each run, which is
#     how you tell it from a code fault — five separate failures on 2026-08-27 alone, before and
#     after JOBS=1. Retrying works often enough to be tempting and wastes a quarter of an hour
#     each time it does not.
#
# ★★ SO BUILD IT ON A REAL MACHINE OF THAT ARCHITECTURE and hand the file to this script. It is
#    still built in the bookworm container over there, so the Depends: line is derived the same
#    way — that is the whole reason the build root exists and it is not being bypassed.
#
# ★★★ EVERY CHECK BELOW STILL RUNS ON IT: the settings-wizard probe, the glibc baseline assert
#     and the version match. Those are the valuable part of this script, and a package that
#     arrived from another box deserves them MORE than one built here, not less. The only thing
#     skipped is the compile.
#
# ★ The signing key never travels. Indexing and signing happen here, on the machine that has it.
if [ -n "${VIBE_PREBUILT_DEB:-}" ]; then
  [ -f "$VIBE_PREBUILT_DEB" ] || { echo "!! VIBE_PREBUILT_DEB does not exist: $VIBE_PREBUILT_DEB"; exit 1; }
  DEB="$VIBE_PREBUILT_DEB"
  # ★★★ AND IT MUST BE FOR THE ARCHITECTURE BEING PUBLISHED. The version is checked further down
  #     and caught a mismatch the first time this was used in anger; the ARCHITECTURE was not
  #     checked at all, and that is the one that gets you.
  # ★★★ MEASURED, 2026-09-21: publishing both arches in one run with VIBE_PREBUILT_DEB set — and
  #     without `--arch amd64` — fed the AMD64 package to the ARM64 pass. It published happily. The
  #     commit read "vibeserver 5.6.34-1 (arm64)" and added vibeserver_5.6.34-1_amd64.deb to the
  #     pool, with no arm64 package anywhere in it. arm64's index still pointed at the previous
  #     release, so a Pi upgrading would have got nothing — which is the only reason this was a
  #     near miss rather than shipping x86 binaries to ARM machines.
  #  ★ The deb says what it is; ask it, rather than trusting the caller to have paired
  #    VIBE_PREBUILT_DEB with the matching --arch.
  _pkgarch="$(dpkg-deb -f "$DEB" Architecture 2>/dev/null \
              || ar p "$DEB" control.tar.gz 2>/dev/null | tar -xzO ./control 2>/dev/null \
                 | sed -n 's/^Architecture: *//p')"
  [ "$_pkgarch" = "$ARCH" ] || {
    echo "!! VIBE_PREBUILT_DEB is a '$_pkgarch' package but this run publishes '$ARCH'"
    echo "!! pair it with --arch $_pkgarch, or build the right one — see"
    echo "!! build_emulated_arch_on_real_hardware"
    exit 1; }
  echo "==> using a pre-built package: $(basename "$DEB") ($_pkgarch)"
else
# ── Build, INSIDE A DEBIAN BOOKWORM ROOT ─────────────────────────────────────
# ★★★ NOT ON THE HOST. CPack derives Depends: from whatever the build machine links against, so
#     building on this Pi (trixie) stamped the package `libc6 (>= 2.38), libstdc++6 (>= 14)` and
#     it became UNINSTALLABLE on Debian 12 and Ubuntu 22.04 — while nothing in the source needs
#     either, as it is plain C++17 that gcc-12 compiles unchanged.
#
# ★★ AND THE FAILURE WAS WORSE THAN A REFUSAL. apt names the offending libraries, so the obvious
#    response is to upgrade them — which on a distribution not built for them takes the rest of
#    the machine with it. It cost a user their working OpenWebRX before we understood why.
#
# ★ The build root is the OLDEST distribution we intend to support, and that is the whole trick:
#   glibc and libstdc++ are backward compatible, so a binary built against 2.36 runs on 2.41,
#   but never the other way round. Create it once with:
#
#     sudo apt install mmdebstrap
#     sudo mmdebstrap --arch=arm64 --variant=buildd bookworm "$BUILD_ROOT"
#     sudo chroot "$BUILD_ROOT" apt-get install -y cmake librtlsdr-dev libusb-1.0-0-dev \
#                    libopus-dev libfftw3-dev libncursesw5-dev pkg-config file
#     # ★★ libncursesw5-dev is NOT optional for a release: without it the settings WIZARD is
#     #    silently dropped and `vibeserver` starts a daemon instead. Shipped that way once, as
#     #    3.0.0-2. CMake now refuses under VIBESERVER_STRICT_RADIOS rather than warning.
#     # SDRplay headers — extracted, NOT installed (the API is dlopen'd, so headers are all we
#     # need, and VIBESERVER_STRICT_RADIOS below fails the build without them):
#     ./SDRplay_RSP_API-Linux-3.15.2.run --noexec --target /tmp/sdrplay-x
#     sudo cp /tmp/sdrplay-x/inc/sdrplay_api*.h "$BUILD_ROOT/usr/local/include/"
#
# ★★ mmdebstrap, NOT debootstrap. debootstrap fetches one package at a time with its own serial
#    wget, and on the Pi it repeatedly WEDGED — 111 packages downloaded, then no progress at all
#    for minutes with every core idle and no disk activity. Raw throughput to the same mirror
#    measured 10.9 MB/s at the time, and IPv6 and Wi-Fi power save were both ruled out, so this
#    is not the network. mmdebstrap goes through apt, downloads in parallel, and built the same
#    root in 61 SECONDS after debootstrap had failed to finish in fifteen minutes (2026-08-08).
# ★★★ OR BE THE BUILD ROOT ALREADY. scripts/publish-apt-docker.sh runs this same script inside a
#     bookworm container on the Mac, and there a chroot would be a build root inside a build root.
#     The reason that exists: the Pi is both the build box AND the machine being wiped to test
#     fresh installs, so every format destroyed the chroot, the signing key and the source — twice
#     in one evening, and the second rebuild is what shipped a release with no setup wizard,
#     because the dependency list only existed in somebody's memory. A build box you can format by
#     accident is not a build box. (2026-08-08)
# ★ The test is the DISTRIBUTION, not "am I in a container" — what matters for the Depends: line
#   is being bookworm, however we got here.
if [ -r /etc/os-release ] && grep -q 'VERSION_CODENAME=bookworm' /etc/os-release; then
  NATIVE_BUILD=1
  BUILD_ROOT=""
  echo "==> building natively — this machine IS bookworm"
  # ★★ COPY THE SOURCE, exactly as the chroot path does, and for the same two reasons. The source
  #    arrives as a MOUNT of the Mac's working tree, so building in place would (a) drop a Linux
  #    build/ directory into the tree the developer is editing and (b) pick up whatever is already
  #    there — a stale CMakeCache.txt from a macOS configure names /opt/homebrew/bin/cmake, and the
  #    build dies with "No such file or directory" pointing at a path that cannot exist here.
  # ★ --exclude build is the line that matters; .git is excluded only for speed.
  mkdir -p /build
  rsync -a --delete "${COPY_EXCLUDES[@]}" "$SRC_DIR/" /build/VibeSDR/
else
  NATIVE_BUILD=0
  BUILD_ROOT="${VIBESERVER_BUILD_ROOT:-/srv/bookworm}"
  if [ ! -x "$BUILD_ROOT/usr/bin/g++" ]; then
    echo "!! no build root at $BUILD_ROOT — see the comment above; refusing to build against"
    echo "   this machine's libraries, which is what shipped an uninstallable package before."
    exit 1
  fi
  sudo mkdir -p "$BUILD_ROOT/build"
  sudo cp /etc/resolv.conf "$BUILD_ROOT/etc/resolv.conf"
  for d in proc sys dev dev/pts; do
    sudo mountpoint -q "$BUILD_ROOT/$d" || sudo mount --bind "/$d" "$BUILD_ROOT/$d"
  done
  sudo rsync -a --delete "${COPY_EXCLUDES[@]}" "$SRC_DIR/" "$BUILD_ROOT/build/VibeSDR/"
fi

# ★ One command, run either through the chroot or straight. Keeping a single copy of the cmake
#   invocation matters more than it looks: two copies drift, and the one that drifts is the one
#   that quietly stops passing VIBESERVER_STRICT_RADIOS.
BUILD_SRC="/build/VibeSDR"
runbuild() { sudo chroot "$BUILD_ROOT" /bin/bash -c "$1"; }
if [ "$NATIVE_BUILD" = "1" ]; then
  runbuild() { /bin/bash -c "$1"; }   # ★ BUILD_SRC stays /build/VibeSDR — the copy, not the mount
fi
runbuild "
  # ★★★ THE INNER SHELL NEEDS ITS OWN -e AND pipefail, AND THE ABSENCE OF THEM ALMOST SHIPPED A
  #     PACKAGE BUILT FROM STALE OBJECTS. This whole block is a STRING handed to bash -c, so the
  #     outer script's \`set -euo pipefail\` does not reach it — and \`cmake --build … | tail -1\`
  #     reports TAIL's status, not the compiler's. On 2026-08-26 the compiler segfaulted, make
  #     printed 'Error 2', and the script sailed on into cpack, which packaged whatever object
  #     files happened to be lying about. It got away with it because cpack re-ran the compile and
  #     the retry worked; nothing about that was guaranteed.
  # ★★★ This is the SAME trap memory/mac_only_compile_is_not_a_build already records — 'cmd | tail
  #     hides the exit status, and a fix that does nothing may simply not be in the binary'. It was
  #     written down, and the release script still had it.
  set -euo pipefail
  cd $BUILD_SRC/vibeserver
  if [ \"${VIBE_CROSS_ARCH:-}\" = armhf ]; then
    cmake -S . -B build-armv6 -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=/opt/armv6-toolchain.cmake \
          -DVIBE_LINUX_DEPS=/opt/vibe-deps-v6 >/dev/null
    cmake --build build-armv6 --target vibeserver -j\"${JOBS:-$(nproc)}\" | tail -1
    # ★ grep -c, never -q, under pipefail (SIGPIPE turns a match into a failure).
    [ \"\$(readelf -A build-armv6/vibeserver | grep -c 'Tag_CPU_arch: v6' || true)\" -gt 0 ] \
      || { echo '!! the ARMv6 build is not ARMv6'; exit 1; }
    # ★ ONE FILE since 2026-10-18: librtlsdr is linked in, there is no ARMv6 .so to stage beside it.
    mkdir -p /build/armv6-stage && cp build-armv6/vibeserver /build/armv6-stage/
  fi
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVIBESERVER_DEB_REV=$REV \
        -DVIBESERVER_STRICT_RADIOS=ON $CROSS_CMAKE >/dev/null
  # ★★★ JOBS IS SETTABLE BECAUSE AN EMULATED BUILD CANNOT TAKE nproc. Under qemu, four concurrent
  #     compilers on translation units this size segfault the compiler outright — three failures in
  #     one evening (2026-08-26), on a DIFFERENT FILE each time, which is exactly how you tell it
  #     from a code bug. More VM memory did not help (4 -> 8 -> 12 GiB); it is not the total, it is
  #     what several qemu-translated compilers do at once. publish-apt-docker.sh passes JOBS=1 for
  #     the non-native architecture and leaves the native one at full speed.
  cmake --build build -j"${JOBS:-$(nproc)}" | tail -1
  cd build && cpack >/dev/null"
DEB="$(ls -t "$BUILD_ROOT$BUILD_SRC/vibeserver/build"/vibeserver_*.deb | head -1)"
fi   # end of the local build — see VIBE_PREBUILT_DEB

# ★★★ AND THE BUILD MUST CONTAIN WHAT A RELEASE CONTAINS. CMake now refuses outright when a
#     release feature is missing, but only for the ones anybody thought to guard — so check the
#     shipped binary too, against the thing a new owner actually does. 3.0.0-2 went out with the
#     settings wizard compiled out because the rebuilt build root had no ncurses; the package was
#     valid, installed cleanly, and answered `vibeserver` by starting a daemon.
# ★ Asking the BINARY, not the build log: the log is what nobody read the first time.
# ★★★ grep -c, NOT grep -q, AND THE REASON IS `set -o pipefail`. With -q, grep exits the moment it
#     matches, dpkg-deb upstream dies of SIGPIPE, and pipefail reports the PIPELINE as failed — so
#     a package that DOES contain the wizard fails the check that exists to prove it does. A guard
#     that cries wolf gets deleted, which would have cost us the guard AND the bug it catches.
# ★ Verified both ways against a known-good package before being trusted: this probe said "no
#   wizard" about a binary whose wizard string I had just counted three times.
WIZARD="$(dpkg-deb --fsys-tarfile "$DEB" 2>/dev/null | grep -ca 'First-time setup' || true)"
if [ "${WIZARD:-0}" -eq 0 ]; then
  echo "!! the packaged binary has no settings wizard in it — ncurses was missing from the build"
  echo "   root. \`vibeserver\` would start a daemon instead of the setup screen."
  exit 1
fi

# ★★ ASSERT THE BASELINE, every publish. The point of the build root is the Depends: line it
#    produces, so a silent regression to a newer libc is the one failure that must never ship.
BAD="$(dpkg-deb -f "$DEB" Depends | tr ',' '\n' | grep -E 'libc6 \(>= 2\.(3[6-9]|[4-9])|libstdc\+\+6 \(>= 1[3-9]' || true)"
if [ -n "$BAD" ]; then
  echo "!! this package demands a newer runtime than the build root should produce:"
  echo "$BAD"
  echo "   it would be uninstallable on the systems the build root exists to support."
  exit 1
fi
# ★★★ AND NOTHING BUT libc6 (Stuart, 2026-10-18): every library is linked in, so Depends may name only
#     libc6 and the tools we exec. CPack already refuses such a package (linux/check-deb-depends.cmake);
#     this catches a pre-built package from the Lenovo as well.
EXTRA="$(dpkg-deb -f "$DEB" Depends | tr ',' '\n' | sed 's/^ *//; s/ *(.*$//' | grep -vxE 'adduser|curl|gzip|libc6' || true)"
if [ -n "$EXTRA" ]; then
  echo "!! this package depends on system libraries it must carry itself:"
  echo "$EXTRA"
  exit 1
fi
echo "==> built $(basename "$DEB")"

# ★ Sanity: the package must actually carry the version we think it does, or the pool fills with
#   files whose names and contents disagree and apt believes the FILENAME.
PKGVER="$(dpkg-deb -f "$DEB" Version)"
[ "$PKGVER" = "$FULLVER" ] || { echo "version mismatch: package says $PKGVER, expected $FULLVER"; exit 1; }
# ★★★ UNDER ITS CANONICAL NAME, ALWAYS. The docker wrapper stages a pre-built package as
#     "$SRC_DIR/.prebuilt-<name>" so it sits inside a path Docker Desktop will share, and this
#     copied that HIDDEN name straight into the pool. The prune below globs vibeserver_*.deb, so
#     every dot-prefixed amd64 package it ever published became immortal: 124 files and 2.59 GB
#     going back to 4.1.44, in a git repository that had reached 10.8 GB, with Pages builds up
#     from 460 s to 876 s and one of them failing outright (2026-09-11).
# ★ The KEEP policy below was right the whole time. It was the NAME that escaped it.
NEWDEB="$POOL/$(basename "$DEB" | sed 's/^\.prebuilt-//')"
cp "$DEB" "$NEWDEB"
# ★ Record the high-water mark BEFORE pruning, so a pruned revision can never be handed out again.
# ★ Never for a test revision: the marker is a number, and `0~remote1` would read back as 1.
[ -n "$TEST_REV" ] || echo "$REV" > "$MARK"

# ── Prune ────────────────────────────────────────────────────────────────────
# ★★ THE POOL IS NOT AN ARCHIVE. Every publish adds a .deb and nothing ever removed one, so the
#    repository — and the clone on a build box with a 32 GB card (Stuart) — grows forever to hold
#    versions nobody will install: apt only ever offers the newest. Keeping the last few is enough
#    to roll back by hand if a release turns out bad, which is the only reason to keep any.
KEEP=3
# ★ Both spellings: the canonical one, and any dot-prefixed straggler from before the copy above
#   was fixed. A prune that cannot see half the pool is not a prune.
# ★★★ NEWEST BY VERSION, NOT BY FILE TIME (2026-10-18). This was `ls -t`, and ~/VibeServer is now a
#     `--depth 1` clone: every file in a fresh checkout has the SAME mtime, so "the newest 3" was whatever
#     order ls broke the tie in — it could delete 11.0.7-1 and keep 11.0.4-3. The package just copied in is
#     always kept (KEEP-1 others beside it), so even a test revision that sorts low survives its own publish.
#   ★ sort -V orders Debian versions correctly for ours (digits, dots, -rev, ~pre); both routes run bookworm.
# ★★ PER SUITE: $POOL is this suite's own directory, so a beta publish can never prune a stable package (or the
#    reverse). A read loop rather than mapfile, which bash 3.2 lacks — so scripts/test_publish_apt_suites.py can run
#    this exact script on the Mac with the Debian tools stubbed.
OLD=()
while IFS= read -r _old; do OLD+=("$_old"); done < <(
                   for f in "$POOL"/vibeserver_*_"$ARCH".deb "$POOL"/.prebuilt-vibeserver_*_"$ARCH".deb; do
                     [ -e "$f" ] && [ "$f" != "$NEWDEB" ] || continue
                     v="$(basename "$f" | sed -E 's/^(\.prebuilt-)?vibeserver_//; s/_[^_]*\.deb$//')"
                     printf '%s\t%s\n' "$v" "$f"
                   done | sort -V -r -k1,1 | tail -n +"$KEEP" | cut -f2-)
if [ ${#OLD[@]} -gt 0 ]; then
  printf '==> pruning %d old package(s), keeping the newest %d\n' "${#OLD[@]}" "$KEEP"
  rm -f "${OLD[@]}"
fi

# ── Index ────────────────────────────────────────────────────────────────────
# ★ Paths in Packages must be RELATIVE TO THE REPOSITORY ROOT, so scanpackages runs from there.
# ★★ THIS SUITE'S POOL ONLY (pool/main for stable, pool/beta for beta) — see POOL_ROOT. It scanned all of `pool`
#    before suites existed; with only pool/main in it, the stable index is byte-for-byte what it was.
( cd "$APT_DIR" && dpkg-scanpackages --arch "$ARCH" "$POOL_ROOT" /dev/null \
    > "dists/$SUITE/main/binary-$ARCH/Packages" )
gzip -9kf "$DIST/main/binary-$ARCH/Packages"
echo "==> indexed $(grep -c '^Package:' "$DIST/main/binary-$ARCH/Packages") package(s)"

# ★★★ EVERY ARCHITECTURE THE REPOSITORY HOLDS, NOT THE ONE WE JUST BUILT. This said "$ARCH", and
#     with a second architecture in the pool that is actively destructive: publishing amd64 would
#     have stamped `Architectures "amd64"` on the Release file, and every Pi in the world would
#     then be told this repository has nothing for arm64 — an existing install stops seeing
#     updates, silently, with no error anywhere. The arm64 Packages file would still be sitting
#     right there, correct and signed and ignored.
# ★★ Derived from what is ON DISK rather than from a list kept up here, so adding armhf or riscv64
#    later is a build, not a build plus an edit somebody forgets.
ALL_ARCHES="$(cd "$DIST/main" && ls -d binary-* 2>/dev/null | sed 's/^binary-//' | sort | tr '\n' ' ' | sed 's/ $//')"
echo "==> repository architectures: $ALL_ARCHES"

# ★★ ONE CONFIG PER SUITE: aptftp.conf stays stable's (unchanged), aptftp-beta.conf is beta's. Same Origin and Label
#    on purpose: a machine whose owner ticked beta AND turned on automatic updates (install.sh --auto-updates, which
#    matches origin=VibeSDR,label=VibeSDR) takes betas automatically too — and a machine without the beta source
#    never sees the suite at all, so the shared pattern cannot reach it. unattended-upgrades never downgrades.
# ★ NO NotAutomatic/ButAutomaticUpgrades: with them apt would hold a ticked box on stable and the tick would do nothing.
CONF="aptftp.conf"; DESC="VibeServer — turn an SDR into a network receiver"
if [ "$SUITE" = beta ]; then CONF="aptftp-beta.conf"; DESC="VibeServer betas — the next version early (opt-in)"; fi
cat > "$APT_DIR/$CONF" <<EOF
APT::FTPArchive::Release::Origin "VibeSDR";
APT::FTPArchive::Release::Label "VibeSDR";
APT::FTPArchive::Release::Suite "$SUITE";
APT::FTPArchive::Release::Codename "$SUITE";
APT::FTPArchive::Release::Architectures "$ALL_ARCHES";
APT::FTPArchive::Release::Components "main";
APT::FTPArchive::Release::Description "$DESC";
EOF
( cd "$APT_DIR" && apt-ftparchive -c "$CONF" release "dists/$SUITE" > "dists/$SUITE/Release" )

# ── Sign ─────────────────────────────────────────────────────────────────────
# ★★★ NOT HERE ON THE LENOVO ROUTE: the key is on the Mac only. The Mac signs Release (InRelease + Release.gpg),
#     exports KEY.gpg and commits — see publish-apt-remote.sh. The page and install.sh are still written below.
if [ -z "$INDEX_ONLY" ]; then
# InRelease (inline signature) is what modern apt prefers; Release.gpg is kept for older clients.
rm -f "$DIST/InRelease" "$DIST/Release.gpg"
gpg --default-key "$SIGN_KEY" --batch --yes --clearsign -o "$DIST/InRelease" "$DIST/Release"
gpg --default-key "$SIGN_KEY" --batch --yes -abs -o "$DIST/Release.gpg" "$DIST/Release"
gpg --armor --export "$SIGN_KEY" > "$APT_DIR/KEY.gpg"
echo "==> signed with $(gpg --list-keys --keyid-format=long "$SIGN_KEY" | sed -n '2p' | tr -s ' ')"
fi

# ── Landing page ─────────────────────────────────────────────────────────────
# ★★ THE PAGE DESCRIBES THE WHOLE POOL, not this build. With two architectures the page is written
#    by whichever one published LAST, so anything derived from $ARCH/$FULLVER alone would advertise
#    amd64's version to Pi users half the time. Both substitutions are read back out of the signed
#    indexes instead, so the page cannot disagree with what apt will actually serve.
# ★★ BOTH SUITES, whichever one just published: the stable versions and .deb lines from dists/stable, the betas listed
#    on their own line from dists/beta — so a beta publish cannot leave the page advertising a beta as "current".
SDIST="$APT_DIR/dists/stable"; BDIST="$APT_DIR/dists/beta"
ARCHVERSIONS=""; DEBLINES=""; BETAVERSIONS=""
for a in $(cd "$BDIST/main" 2>/dev/null && ls -d binary-* 2>/dev/null | sed 's/^binary-//' | sort); do
  bv="$(grep -oE "^Version: [0-9][^ ]*" "$BDIST/main/binary-$a/Packages" 2>/dev/null | awk '{print $2}' | sort -V | tail -1)"
  if [ -n "$bv" ]; then BETAVERSIONS="${BETAVERSIONS:+$BETAVERSIONS, }$a $bv"; fi
done
[ -n "$BETAVERSIONS" ] || BETAVERSIONS="no beta published at the moment"
for a in $(cd "$SDIST/main" 2>/dev/null && ls -d binary-* 2>/dev/null | sed 's/^binary-//' | sort); do
  av="$(grep -oE "^Version: [0-9][^ ]*" "$SDIST/main/binary-$a/Packages" 2>/dev/null | awk '{print $2}' | sort -V | tail -1)"
  [ -n "$av" ] || continue
  # ★★★ NO BARE `&` HERE. In a sed REPLACEMENT `&` means "everything the pattern matched", so an
  #     innocent `&middot;` separator expanded to `__ARCHVERSIONS__middot;` and published the
  #     placeholder to the live page. Escaped at the point of use below; kept out of the value.
  ARCHVERSIONS="${ARCHVERSIONS:+$ARCHVERSIONS, }$a $av"
  DEBLINES="${DEBLINES:+$DEBLINES\n}sudo apt install ./vibeserver_${av}_${a}.deb"
done
# ★ Escape & in both replacements, for the reason above — the versions carry none today, but a
#   separator or a filename gaining one must not be able to corrupt the page silently.
ARCHVERSIONS="${ARCHVERSIONS//&/\\&}"; DEBLINES="${DEBLINES//&/\\&}"; BETAVERSIONS="${BETAVERSIONS//&/\\&}"
sed -e "s/__ARCHVERSIONS__/$ARCHVERSIONS/g" -e "s/__BETAVERSIONS__/$BETAVERSIONS/g" \
    "$SRC_DIR/scripts/apt-index.html" \
  | sed -e "s|__DEBLINES__|$DEBLINES|g" > "$APT_DIR/index.html"
# ★★ THE ONE-LINE INSTALLER rides along with every publish, like the page, so
#    `curl -fsSL https://apt.vibesdr.net/install.sh | sudo bash` is always the script in this tree —
#    edit scripts/install.sh, never the copy in the artefact repo. (Checked against the signing key
#    at the TOP of this script, before anything is built — see "THE INSTALLER NAMES THE KEY".)
install -m 0644 "$SRC_DIR/scripts/install.sh" "$APT_DIR/install.sh"
touch "$APT_DIR/.nojekyll"     # Pages would otherwise skip files starting with an underscore

# ── Commit locally — the Mac does the pushing ────────────────────────────────
# ★★★ THIS MACHINE HOLDS NO GITHUB CREDENTIAL, deliberately. Stuart: "I may clean down the Pi at
#     any time and lose everything on it." A build box that can publish is a build box whose
#     wipe-and-reinstall has to be planned around; one that only commits is disposable. So the
#     work happens here (arm64, Debian tooling) and `scripts/publish-apt-push.sh` on the Mac
#     fetches this commit over SSH and pushes it — the Mac already has the credential, the key
#     backup and Time Machine, and its clone is the copy of the pool that must survive.
if [ -n "$INDEX_ONLY" ]; then
  echo "==> indexed $FULLVER ($ARCH, $SUITE) — unsigned; the Mac signs and commits"
  exit 0
fi
cd "$APT_DIR"
git add -A
git -c user.name="VibeSDR release" -c user.email="packages@vibesdr.net" \
    commit -q -m "vibeserver $FULLVER ($ARCH)$([ "$SUITE" = beta ] && echo ' — BETA suite')" || { echo "nothing to commit"; exit 0; }
echo "==> committed $FULLVER locally ($APT_DIR)"
[ "$DRY_RUN" = "1" ] && { echo "==> dry run: stopping here"; exit 0; }
echo "==> now run on the Mac:  scripts/publish-apt-push.sh"
echo "    (it pushes, then reclaims this clone — nothing here needs to survive)"

