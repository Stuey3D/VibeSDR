# VibeSDR V5 — local-SDR shim, NATIVE-ONLY (GPL-free).
#
# V5 rips out SDR++ Brown / FFTW / VOLK entirely. The on-device DSP is now the
# clean-room `vibedsp` engine (RxPipeline) and the localhost HTTP/WebSocket +
# RTL-TCP networking uses the clean-room `net_shim`. The ONLY remaining native
# dependency is librtlsdr (prebuilt in the android-sdr-kit), needed to open the
# USB RTL-SDR and drive its hardware controls — that is itself GPL but is the
# device driver, linked as a shared lib, not bundled DSP.
#
# Prebuilt librtlsdr (+ rtl-sdr.h) comes from the android-sdr-kit, extracted to
# ./sdr-kit/<ABI>/{include,lib}.

cmake_minimum_required(VERSION 3.22)
project(vibelocalsdr)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Locations ---------------------------------------------------------------
set(SDR_KIT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/sdr-kit" CACHE PATH "Prebuilt SDR deps root")
if (NOT EXISTS "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librtlsdr.so")
    message(FATAL_ERROR "sdr-kit librtlsdr missing for ABI '${ANDROID_ABI}' at ${SDR_KIT_ROOT}")
endif()

# --- vibedsp: V5 clean-room GPL-free DSP -------------------------------------
# Static lib linked into the shim. Its vendored KissFFT symbols are PREFIXED
# (vibe_*) to avoid colliding with ft8_lib's own KissFFT, also linked into the
# shim. Plain C++17; no SDR++/GPL dependency.
# ★ ONE SOURCE LIST — see vibedsp/SOURCES. Do not list .cpp files here. ★★ The Android build was
# MISSING channelizer.cpp and zoomspec.cpp on 2026-08-02 and would have failed to link next; it
# reads the same list as the tests, the server and the iOS archive now.
# ★ Match only lines that LOOK LIKE FILENAMES (no spaces, ending .cpp). Comments and blanks
#   are therefore ignored WHATEVER they contain — a `;` in a comment used to split the line
#   in two (CMake lists are semicolon-separated) and the tail was read as a source file.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/vibedsp/SOURCES" VIBEDSP_NAMES REGEX "^[A-Za-z0-9_./-]+\\.cpp$")
set(VIBEDSP_SRC "")
foreach(f ${VIBEDSP_NAMES})
    list(APPEND VIBEDSP_SRC vibedsp/${f})
endforeach()
add_library(vibedsp STATIC
    ${VIBEDSP_SRC}
    vibedsp/third_party/kissfft/kiss_fft.c
    vibedsp/third_party/kissfft/kiss_fftr.c
    vibedsp/third_party/pffft/pffft.c)
set_target_properties(vibedsp PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
# -O3 for the DSP hot loops (the RelWithDebInfo default is only -O2). AArch64 has
# mandatory NEON; the engine also uses explicit NEON intrinsics (simd_internal.h).
target_compile_options(vibedsp PRIVATE -O3 -ffp-contract=fast)
target_include_directories(vibedsp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vibedsp")
target_compile_definitions(vibedsp PRIVATE
    kiss_fft_alloc=vibe_kiss_fft_alloc kiss_fft=vibe_kiss_fft
    kiss_fft_stride=vibe_kiss_fft_stride kiss_fft_cleanup=vibe_kiss_fft_cleanup
    kiss_fft_next_fast_size=vibe_kiss_fft_next_fast_size
    kiss_fftr_alloc=vibe_kiss_fftr_alloc kiss_fftr=vibe_kiss_fftr kiss_fftri=vibe_kiss_fftri)

# --- VibeSDR local-SDR shim --------------------------------------------------
# Opens an RTL-SDR from a USB fd via librtlsdr (rtlsdr_open_sys_dev), runs the
# vibedsp engine, and serves the UberSDR protocol over net_shim. ft8_lib (kgoba,
# MIT) provides the FT8/FT4 core with its own self-contained KISS FFT.
file(GLOB DIGIMODE_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/decoders/digimodes/*.cpp")
file(GLOB FT8_LIB_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/ft8_lib/ft8/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/ft8_lib/fft/kiss_fft.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/ft8_lib/fft/kiss_fftr.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/ft8_lib/common/monitor.c")

# ★★ libairspyhf, VENDORED AND PATCHED. Upstream (BSD-3) has no file-descriptor entry point,
# and Android's UsbManager hands you an fd and forbids enumeration — so a stock build cannot
# open the radio at all. cpp/libairspyhf/ adds airspyhf_open_fd() on libusb_wrap_sys_device(),
# exactly as librtlsdr's rtlsdr_open_sys_dev() does for dongles. See the note in airspyhf.c.
# ★ Compiled here rather than prebuilt: it is two small C files, and vendoring the source keeps
# the patch visible in the tree instead of buried in a binary nobody can inspect.
set(AIRSPYHF_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/libairspyhf/airspyhf.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/libairspyhf/iqbalancer.c")

# ★★ libhackrf, VENDORED AND PATCHED, for exactly the same reason as libairspyhf above: upstream
# (GPL-2-or-later, compatible with this repo's GPL-3) has no file-descriptor entry point, and on
# Android there is no other way in — UsbManager hands the app an already-open fd and forbids
# enumeration, so hackrf_device_list_open() has no list to index. cpp/libhackrf/ adds
# hackrf_open_fd() on libusb_wrap_sys_device(), and skips the configuration/kernel-detach step
# that a wrapped fd cannot do. See the VIBESDR PATCH notes in hackrf.c.
set(HACKRF_SRC "${CMAKE_CURRENT_SOURCE_DIR}/libhackrf/hackrf.c")

# ★★ libairspy, VENDORED — Airspy R2 / Mini (2026-09-22, a user request via Stuart).
# A DIFFERENT library from libairspyhf above, and permissive: airspy.c/.h/airspy_commands.h are
# BSD-3-Clause, iqconverter*/filters.h are MIT (libairspy/LICENSE). Both notices ship in the app's
# credits, and BSD clause 3 means the Airspy name must not be used to promote VibeSDR.
# ★ No DOOR patch needed: upstream already has airspy_open_fd() on libusb_wrap_sys_device(), which
#   is the entry point Android forces (UsbManager hands out an fd and forbids enumeration).
# ★★ Two marked VibeSDR patches since 2026-09-30 (a deeper raw ring, and a thread hook so its
#    streaming threads take the IQ priority) — see airspy.c. Same pair as libairspyhf.
set(AIRSPY_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/libairspy/airspy.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/libairspy/iqconverter_float.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/libairspy/iqconverter_int16.c")

add_library(vibelocalsdr SHARED
    vibe_localsdr_jni.cpp local_sdr_shim.cpp net_shim.cpp
    mdns_responder.cpp vibe_affinity.cpp
    # ★ V12 TRANSCRIBE: the recogniser feed (vibedsp/ssb_offset — resample to 16 kHz, SSB auto-tune), shared with iOS.
    vibe_ssb_jni.cpp
    # ★ V12 BINAURAL TUNING: the far-ear spatialiser + offset sources (vibedsp/binaural), shared with iOS.
    vibe_binaural_jni.cpp
    # ★ The client NR / NB on network (UberSDR) audio — vibedsp/voice_clean, shared with iOS and VibeServer.
    vibe_voice_clean_jni.cpp
    # ★★★ COUNTRY AND NETWORK LOOKUP — THE SAME FILES THE DAEMON USES, not a copy. The admin page
    #     said "No country data yet" on Android for ever, and the Network column read "unknown",
    #     because these two were only ever compiled into the Linux/macOS daemon (Stuart,
    #     2026-08-22: "it should be built the same way as the Linux version which works").
    # ★★ Their DOWNLOAD half cannot work here — both shell out to curl, and asndb to gunzip — so
    #    the app fetches and calls geoip::ingest / asndb::ingest instead. That is the same division
    #    of labour as the EiBi schedule, which the app has always downloaded on this platform.
    # ★ Referenced in place rather than copied: one parser, one band of behaviour, and no second
    #   file to drift.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/geoip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/asndb.cpp
    # ★★★ AND THE PROCESS RUNNER THEY CALL. The three files below replaced their hand-quoted shell
    #     command lines with fork+execvp (see vibeserver/proc.h — one of them was a real command
    #     injection from data decoded off the air). Android never TAKES those paths: it has no curl
    #     and fetches through VibeHttp instead. But "never called" is not "never linked", and
    #     leaving this out cost a red CodeQL run with two undefined symbols at ld.lld
    #     (2026-09-10). ★ This is the whole reason the compiled java-kotlin analysis exists — the
    #     daemon built clean on the Mac and on the Pi, and only the NDK link caught it.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/proc.cpp
    # ★ RadioDNS — the broadcaster's own station logo by PI code. Shared with the daemon; its curl
    #   transport is replaced here by VibeHttp (Android has no curl). See radiodns.h setFetcher.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/radiodns.cpp
    # ★★ V12 SATELLITE DATA — the Linux server's sats.json sync (daily, holds, the on-open fetch), the same file; its
    #    curl transport replaced by VibeMapGL.fetchSats (vibe_localsdr_jni.cpp nativeInitSats). Never CelesTrak.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/satcat.cpp
    # ★ SCM_RIGHTS hand-off — how the front-door process gives an accepted socket to the radio.
    #   Full mode does not link without it, and nothing else references it, so its absence is
    #   invisible until the day Full mode is switched on.
    fd_passing.cpp
    # ★ BOTH radio sources (Android has an RSP too since 2026-10-22, see VIBE_HAVE_SDRPLAY below). They are written as
    # "real implementation #ifdef <SDK> #else no-op stubs", and the shim references their
    # methods unconditionally — a runtime branch still emits a link-time symbol, so leaving
    # one out does not save anything, it just fails to link (found on iOS, 2026-07-27).
    sdrplay_source.cpp airspyhf_source.cpp hackrf_source.cpp airspy_source.cpp
    # ★★★ ICOM, RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md Phase 4, 2026-10-22) — the same three files the Linux and Mac
    #     servers build: the CI-V allow-list, the libusb CP210x/CDC transport (here on a UsbManager fd, "fd:"), and the
    #     audio sources (here the "push" one, fed by the app's AudioRecord). Nothing in them runs until an Icom is
    #     started: no thread, no libusb context, no allocation at load.
    icom_source.cpp icom_transport.cpp icom_audio.cpp
    # ★★ A TEF6686 (b104) — the Linux server's own tef_source.cpp: XDR over the ESP32's USB serial (a UsbManager fd,
    #    "serialfd:"; CH340/CH9102/ESP32 USB in icom_transport.cpp) and the receiver's line-in from the app's AudioRecord
    #    ("push", stereo). Nothing runs until a TEF is started.
    tef_source.cpp
    ${AIRSPYHF_SRC}
    ${HACKRF_SRC}
    ${AIRSPY_SRC}
    spyserver/spyserver_messages.cpp spyserver/spyserver_client.cpp
    decoders/fsk_common.cpp decoders/rtty_rx.cpp decoders/navtex_rx.cpp   # RTTY + NAVTEX (clean room, docs/v12/CLEAN-FSK.md)
    decoders/rtty_auto.cpp
    decoders/radiofax.cpp
    decoders/ft8_decoder.cpp
    decoders/ftx_fine.cpp
    decoders/sstv_rx.cpp
    decoders/auto_notch.cpp
    decoders/time_decoder.cpp
    decoders/tone_id.cpp   # ★ V12: CTCSS / DCS tone ID on NFM
    decoders/same_decoder.cpp     # ★ V12: EAS / SAME (47 CFR § 11.31)
    decoders/selcal_decoder.cpp   # ★ V12: SELCAL (ICAO Annex 10 Vol III, Amendment 91)
    decoders/textmodes.cpp        # ★ V12: MFSK16/32, OLIVIA/CONTESTIA, THOR, DOMINOEX
    decoders/mt63.cpp             # ★ V12: MT63 (inside the text-mode key)
    decoders/ale_decoder.cpp      # ★ V12: 2G HF ALE (MIL-STD-188-141 Appendix A)
    decoders/feld_hell.cpp        # ★ V12: FELD HELL, drawn
    decoders/paging_decoder.cpp   # ★ V12: PAGING (POCSAG / FLEX, AUTO) — the app's own radio + servers' owners (vibe_paging_gate.h)
    decoders/cw_skimmer.cpp
    decoders/ndb_skimmer.cpp
    decoders/drm/drm_receiver.cpp   # ★ V12 DRM (decoders/drm/, vibe_drm_listener.h)
    decoders/psk_skimmer.cpp
    decoders/rtty_skimmer.cpp
    decoders/dsc_decoder.cpp
    decoders/sitor_a.cpp
    decoders/jtty_decoder.cpp
    # ★ V12: digital spots (decoders/digi_mode.h) + every mode engine in decoders/digimodes/ (globbed)
    decoders/digi_modes.cpp
    decoders/digi_tuner.cpp
    decoders/digi_spotter.cpp
    decoders/sat_skim.cpp   # ★★★ beta97 the satellite digital-mode skimmer
    ${DIGIMODE_SRC}
    ${FT8_LIB_SRC})
set_target_properties(vibelocalsdr PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
# ★ -std=c++17 on the C++ sources ONLY: the target also carries vendored C (libairspyhf, libhackrf)
#   and a plain CMake + NDK 27 configure refuses the flag on them outright (found building the
#   armeabi-v7a / API 21 engine for VibeServer Lite, 2026-09-18).
target_compile_options(vibelocalsdr PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=c++17> -O3 -ffp-contract=fast)
target_include_directories(vibelocalsdr PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/ft8_lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/vibedsp"
    "${SDR_KIT_ROOT}/${ANDROID_ABI}/include")

# ── libopus: compressed VibeServer audio (Opus), at parity with the macOS core ────────────────
# Vendored per-ABI static lib built by tools/build_opus_android.sh. VIBE_HAVE_OPUS gates the Opus
# path in local_sdr_shim.cpp; without the lib the shim falls back to raw PCM. Fail loudly if the
# ABI's lib is missing so a stale checkout can't silently ship the PCM fallback.
# ★ CACHE, like SDR_KIT_ROOT, so VibeServer Lite can point at its API-21 build (lite/native) without
#   touching this one. The main app never sets it and gets exactly the path below.
set(OPUS_A "${CMAKE_CURRENT_SOURCE_DIR}/opus/lib/${ANDROID_ABI}/libopus.a" CACHE FILEPATH "libopus static lib")
if (NOT EXISTS "${OPUS_A}")
    message(FATAL_ERROR "libopus missing for ABI '${ANDROID_ABI}' at ${OPUS_A} — run cpp/tools/build_opus_android.sh")
endif()
target_include_directories(vibelocalsdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/opus/include")
# ★★★ THE SERVER VERSION, DERIVED — NOT DUPLICATED. A phone hosting VibeServer runs the SAME
#     shared core as the Pi and the Mac, but this build never defined VIBESERVER_VERSION_STR, so
#     the phone advertised no version at all and the directory could not say what it was running.
#  ★★ READ OUT OF vibeserver/CMakeLists.txt rather than written again here. That file's project()
#     line is where everyone already bumps the version (and where forgetting to makes the install a
#     silent no-op), so deriving it means the two CANNOT disagree — a second literal would sit
#     wrong for months and nothing would complain.
#   ★ Hard failure if the pattern ever stops matching: an EMPTY version string is worse than none,
#     because a client is told "" instead of being told nothing and correctly saying "unknown".
# ★★★ AND RE-CONFIGURE WHEN THAT FILE CHANGES. The version is read HERE, at configure time, and then baked
#     into the library — so a cached configure keeps handing out an old number however many times the C++ is
#     rebuilt. On 2026-09-20 the Sony TV took a freshly compiled Lite APK that announced itself as 5.6.22 while
#     the tree said 5.6.31: the engine was new, the version was three weeks old, and only the number a person
#     reads was wrong — which is the worst kind of wrong, because it makes a good build look like a stale one
#     (and would make a genuinely stale one look fine).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/CMakeLists.txt")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vibeserver/CMakeLists.txt" _vs_cmakelists)
string(REGEX MATCH "project\\(vibeserver VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)" _vs_unused "${_vs_cmakelists}")
set(VIBESERVER_VERSION "${CMAKE_MATCH_1}")
if(NOT VIBESERVER_VERSION)
  message(FATAL_ERROR "could not read the version from vibeserver/CMakeLists.txt — see the note above")
endif()
# ★ The pre-release label (e.g. b1 → 11.0.0~b1) lives on its own line there; read it the same way.
string(REGEX MATCH "set\\(VIBESERVER_PRERELEASE \"([A-Za-z0-9]*)\"\\)" _vs_unused "${_vs_cmakelists}")
if(CMAKE_MATCH_1)
  set(VIBESERVER_VERSION "${VIBESERVER_VERSION}~${CMAKE_MATCH_1}")
endif()
# ★ Set only by lite/android/app/build.gradle — see the flavour report in local_sdr_shim.cpp.
if (VIBE_LITE_APP)
  target_compile_definitions(vibelocalsdr PRIVATE VIBE_LITE_APP=1)
endif()
# ★★★ V12 PAGING — every build since b104 (Stuart 12-13: paging comes to VibeServers): the app's own radio as before, and
#     VibeServer Lite for its signed-in owner (or everybody, the owner's choice) — vibe_paging_gate.h has who may start it.
target_compile_definitions(vibelocalsdr PRIVATE VIBE_PAGING=1)
target_compile_definitions(vibelocalsdr PRIVATE VIBESERVER_VERSION_STR="${VIBESERVER_VERSION}"
    VIBE_DAB_PFFFT=1)   # ★ the DAB OFDM transform uses the PFFFT this target already links — see vibe_dab_fft.h
message(STATUS "VibeServer core version: ${VIBESERVER_VERSION}")

target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_OPUS)

# ★ VIBE_AIRSPYHF_HAS_FD says this libairspyhf is the patched one. AirspyHfSource::openFd()
# refuses cleanly without it rather than pretending — a desktop linking Homebrew's stock build
# genuinely has no such entry point.
target_include_directories(vibelocalsdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libairspyhf")
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_AIRSPYHF VIBE_AIRSPYHF_HAS_FD)
# ★ hackrf.c includes <libusb.h> unqualified and the NDK's libusb lives in libusb-1.0/, the same
#   wrinkle libairspyhf has. VIBE_HAS_HACKRF is what compiles hackrf_source.cpp's real body.
target_include_directories(vibelocalsdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libhackrf")
# ★ libairspy: same unqualified <libusb.h> include as its siblings — see the note above.
target_include_directories(vibelocalsdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libairspy")
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_AIRSPY)
# ★ VIBE_HACKRF_HAS_FD says this libhackrf is the PATCHED one, so HackRfSource::openFd() can call
#   hackrf_open_fd(). A desktop build links a stock libhackrf and must not — see the #ifndef there.
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAS_HACKRF VIBE_HACKRF_HAS_FD)
# ★★★ THE SDRplay RSP (2026-10-22): OpenRSP's own API headers (GPLv3, ABI-identical to API 3.15), so
#     sdrplay_source.cpp compiles its real body. The LIBRARY is not linked here — it needs API 26 and this target
#     builds at the app's minSdk — it is built by openrsp.gradle and dlopen()ed on API ≥ 26 only.
target_include_directories(vibelocalsdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../vendor/openrsp/include")
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_SDRPLAY)
# ★★★ ICOM (see the source list above). icom_transport.cpp includes <libusb.h> unqualified — the sdr-kit include dir,
#     the same one libairspyhf/libhackrf/libairspy find it in.
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_ICOM)
# ★★ b104 the TEF6686 (tef_source.cpp above). ★ Every `#if VIBE_HAVE_TEF` in local_sdr_shim.cpp now compiles here too —
#    b103's Android break was a TEF-guarded declaration used OUTSIDE its guard; this is the other side of each guard.
target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_TEF)

target_link_libraries(vibelocalsdr PRIVATE
    vibedsp
    "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librtlsdr.so"
    # libairspyhf needs libusb directly — the same one librtlsdr already uses, so the two
    # drivers share a single libusb rather than each dragging in a copy.
    "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/libusb1.0.so"
    "${OPUS_A}"
    # ★★★ THE PLATFORM'S OWN AAC DECODER, for DAB+ — see vibe_dab_aacdec.h. libmediandk is part of
    #     Android, not something we bundle, which is what keeps "VibeServer links no AAC decoder"
    #     true: we call the OS's decoder exactly as we used to call the browser's.
    mediandk
    log)

# ★★ V12 DRM — FAAD2's DRM build for the ON-DEVICE SERVER (the app's own server screen and VibeServer Lite). GPL-2.0+,
#    and this .so ships in the Android app (Play and the GitHub APK) — GPL like the app; it is NEVER in the App Store
#    (iOS) binary, which build_ios.sh checks. sdr-kit/build-faad2.sh makes the prebuilts (with VibeSDR's FAAD2 patch
#    series, as the Linux and Mac servers): sdr-kit/<ABI>/lib/libfaad_drm.a for the app and lite/native/kit/armeabi-v7a
#    for Lite (its own SDR_KIT_ROOT); with the file present it is linked.
# ★★ OUTSIDE the `if (NOT VIBE_LITE_APP)` below (2026-10-29): it used to sit inside it, so VibeServer Lite — a server —
#    never linked FAAD2 and played DRM AAC as silence even with a prebuilt in place.
option(VIBE_DRM_FAAD2 "DRM AAC via FAAD2 on the on-device server (GPL-2.0+)" ON)
if(VIBE_DRM_FAAD2 AND EXISTS "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/libfaad_drm.a")
  target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_FAAD2)
  target_link_libraries(vibelocalsdr PRIVATE "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/libfaad_drm.a")
  message(STATUS "FAAD2 (DRM) for ${ANDROID_ABI}: linked (${SDR_KIT_ROOT})")
elseif(VIBE_DRM_FAAD2)
  message(WARNING "FAAD2 (DRM) for ${ANDROID_ABI}: no ${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/libfaad_drm.a — DRM AAC will be silent on this build (run sdr-kit/build-faad2.sh)")
endif()

# ★★ V12 FreeDV RADE V1 (2026-11-20, docs/v12/FREEDV.md "RADE") — FreeDV's rade_c + Opus 1.6.1's DNN code and FARGAN
#    vocoder + freedv-backend's reliable text, all BSD, STATIC as on the Linux and Mac servers (VIBE_HAVE_RADE). Built by
#    sdr-kit/build-rade-android.sh with the servers' own builder (vibeserver/linux/build-rade.sh) and pins: sdr-kit/<ABI>/lib
#    for the app, lite/native/kit/armeabi-v7a for Lite (its own SDR_KIT_ROOT). Only vrade_* is global in either archive, so
#    their private Opus code never meets the app's libopus.a (1.5.2, the audio codec).
# ★★ The TRANSMITTER (librade_vibe_tx.a, VIBE_HAVE_RADE_TX) is linked too, BEFORE the receiver it takes its end-of-over
#    bits from — exactly as vibeserver/CMakeLists.txt does: the benchmark's dec_rade row decodes a real RADE over made by
#    it, and that row's verdict sets the owner's "rade" switch off by default on a phone that cannot carry RADE (never
#    hidden). Nothing else calls it; its weights are never paged in unless the benchmark runs.
# ★ OUTSIDE `if (NOT VIBE_LITE_APP)`: Lite is a server, and FreeDV is a server's mode.
option(VIBE_RADE "FreeDV RADE V1 receive on the on-device server (rade_c + Opus FARGAN, BSD)" ON)
if(VIBE_RADE AND EXISTS "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librade_vibe.a")
  target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_RADE)
  target_include_directories(vibelocalsdr PRIVATE "${SDR_KIT_ROOT}/${ANDROID_ABI}/include")
  if(EXISTS "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librade_vibe_tx.a")
    target_compile_definitions(vibelocalsdr PRIVATE VIBE_HAVE_RADE_TX)
    target_link_libraries(vibelocalsdr PRIVATE "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librade_vibe_tx.a")
  endif()
  target_link_libraries(vibelocalsdr PRIVATE "${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librade_vibe.a")
  message(STATUS "RADE V1 for ${ANDROID_ABI}: linked (${SDR_KIT_ROOT})")
elseif(VIBE_RADE)
  message(WARNING "RADE V1 for ${ANDROID_ABI}: no ${SDR_KIT_ROOT}/${ANDROID_ABI}/lib/librade_vibe.a — FreeDV here is 700D/700E/1600 only (run sdr-kit/build-rade-android.sh)")
endif()

# --- vibespectrum: the native spectrum engine (docs/NATIVE-SPECTRUM-ENGINE.md) -------------------------------
# ★ Its own small library, loaded by VibeSpectrum.kt when the SDR screen installs it — NOT part of vibelocalsdr,
#   which loads only when a USB radio is used. Links JSI (it is a host object) and react-native-skia's prefab
#   (the vibe_rnskia exports our patch adds: Skia's own symbols are hidden inside librnskia).
# ★★ NOT IN VIBESERVER LITE (2026-10-13, the RC42 Lite build failed: "Could not find … ReactAndroid"). Lite is the
#    server alone — no React Native, no SDR screen — and shares this file, so the engine is the main app's only.
if (NOT VIBE_LITE_APP)
find_package(ReactAndroid REQUIRED CONFIG)
find_package(shopify_react-native-skia REQUIRED CONFIG)
add_library(vibespectrum SHARED spectrum/spectrum_jsi.cpp spectrum/spectrum_engine.cpp spectrum/spec_decoder.cpp spectrum/spec_socket.cpp spectrum/meter_core.cpp
    # ★★★ 12-17 the per-frame AUTO SQUELCH + BINAURAL TUNING trackers, native (parity-tested against the TS bit for bit:
    #     scripts/parity_trackers_dump.ts) + the sink that hands binaural's calls to the audio engine's BinauralTuning.
    spectrum/auto_squelch.cpp spectrum/binaural_tracker.cpp spectrum/binaural_sink.cpp
    # …the meter core's auto-squelch hook (A + B, sends queued for JS) and binaural per socket frame
    spectrum/auto_squelch_hook.cpp spectrum/binaural_live.cpp
    # ★★★ 12-18 the native GPU renderer, OpenGL ES 3.0 (the twin of modules/vibe-spectrum/VibeGpuWaterfall.mm)
    spectrum/gles_renderer.cpp
    spectrum/gles_meters.cpp)
# ★★★ NEVER -ffp-contract=fast on the meter or the trackers (it overrides their `#pragma clang fp contract(off)`): fused
#     multiply-adds change the last bit and the parity with the JS goes (measured 12-17: ~15-19k of ~500k values differ).
set_source_files_properties(spectrum/auto_squelch.cpp spectrum/binaural_tracker.cpp spectrum/meter_core.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
target_include_directories(vibespectrum PRIVATE vibedsp spectrum)
set_target_properties(vibespectrum PROPERTIES CXX_STANDARD 20)
target_link_libraries(vibespectrum PRIVATE vibedsp ReactAndroid::jsi shopify_react-native-skia::rnskia z log EGL GLESv3 android)
# ★ 12-21 the JS profiler build only (build.gradle -PvibeJsProfile=true): Hermes's root API (enableSamplingProfiler)
if(VIBE_JS_PROFILE_ANDROID)
    find_package(hermes-engine REQUIRED CONFIG)
    target_link_libraries(vibespectrum PRIVATE hermes-engine::hermesvm)
    target_compile_definitions(vibespectrum PRIVATE VIBE_JS_PROFILE_ANDROID=1)
endif()
# ★★ 103-2 (APK 638, 12-07): Gradle can hand this build skia's HEADER-ONLY prefab package (an INTERFACE target, no
#    library), and the link then fails on every vibe_rnskia:: symbol though librnskia.so exports them. When that
#    happens, link skia's own built library (the same file the full prefab package points at) directly.
get_target_property(_vibeRnskiaType shopify_react-native-skia::rnskia TYPE)
if (_vibeRnskiaType STREQUAL "INTERFACE_LIBRARY")
  set(_vibeRnskiaSo "${CMAKE_CURRENT_LIST_DIR}/../../../../../node_modules/@shopify/react-native-skia/android/build/intermediates/prefab_package/release/prefab/modules/rnskia/libs/android.${ANDROID_ABI}/librnskia.so")
  if (EXISTS "${_vibeRnskiaSo}")
    message(STATUS "vibespectrum: skia prefab is header-only here — linking ${_vibeRnskiaSo}")
    target_link_libraries(vibespectrum PRIVATE "${_vibeRnskiaSo}")
  else()
    message(WARNING "vibespectrum: skia prefab is header-only and ${_vibeRnskiaSo} is missing — the link will fail")
  endif()
endif()
endif()
