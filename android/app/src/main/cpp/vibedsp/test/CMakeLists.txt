# VibeSDR V5 DSP — HOST test harness (dev machine only, not part of the app build).
#   cmake -S . -B build && cmake --build build && ./build/vibedsp_tests
cmake_minimum_required(VERSION 3.18)
project(vibedsp_tests CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DSP ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ★ ASan + UBSan on demand — see the long note in vibeserver/CMakeLists.txt. Host tests only.
#   cmake -S . -B build-san -DVIBE_SANITIZE=ON
option(VIBE_SANITIZE "Build these tests with AddressSanitizer + UBSan" OFF)
if(VIBE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

# ★ ONE SOURCE LIST — see vibedsp/SOURCES. Do not list .cpp files here; add them there and every
# build (app, tests, server, iOS) picks them up together.
# ★ Match only lines that LOOK LIKE FILENAMES (no spaces, ending .cpp). Comments and blanks
#   are therefore ignored WHATEVER they contain — a `;` in a comment used to split the line
#   in two (CMake lists are semicolon-separated) and the tail was read as a source file.
file(STRINGS ${DSP}/SOURCES DSP_NAMES REGEX "^[A-Za-z0-9_./-]+\\.cpp$")
set(DSP_SRC "")
foreach(f ${DSP_NAMES})
    list(APPEND DSP_SRC ${DSP}/${f})
endforeach()
list(APPEND DSP_SRC
    ${DSP}/third_party/kissfft/kiss_fft.c
    ${DSP}/third_party/kissfft/kiss_fftr.c
    ${DSP}/third_party/pffft/pffft.c)

add_executable(vibedsp_tests test_fft.cpp ${DSP_SRC})
target_include_directories(vibedsp_tests PRIVATE ${DSP})
target_compile_options(vibedsp_tests PRIVATE -O2 -Wall)

# ★★★ Fast convolution (ka9q's architecture): one forward FFT, channels by slice + inverse FFT.
# A wrong slice layout does not fail loudly — it tunes you somewhere else — so the test asserts
# the recovered tone's FREQUENCY and amplitude, not merely its presence.
# Both zoom methods must put the same tone in the same bin — that claim is what the VibeServer
# setup copy tells the operator, so a failure here means the COPY is wrong too.
# ★★★ THE FFT KERNEL AGAINST ITS REFERENCE. PFFFT replaced KissFFT as the transform (4.3x at
# N=32768, measured on the Pi) and KissFFT stayed as the reference it is checked against — the
# same discipline VIBE_FORCE_SCALAR gives the NEON kernels. A faster FFT that computes something
# slightly different is not a faster FFT; it is a new bug in every mode at once.
# ★ Includes an UNALIGNED destination, which is what the channelizer hands it when it writes a
#   channel into a slice of a larger buffer, and what segfaults if the alignment guard is wrong.
add_executable(vibedsp_cfft_kernel_tests test_cfft_kernel.cpp ${DSP_SRC})
target_include_directories(vibedsp_cfft_kernel_tests PRIVATE ${DSP})
target_compile_options(vibedsp_cfft_kernel_tests PRIVATE -O2 -Wall)

# ★★★ b101 the meter's DISPLAY SNR (SnrPeakMeter): a tone over white noise reads its C/N in 100 Hz at every input rate.
add_executable(vibedsp_snrpeak_tests test_snrpeak.cpp ${DSP_SRC})
target_include_directories(vibedsp_snrpeak_tests PRIVATE ${DSP})
target_compile_options(vibedsp_snrpeak_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_zoomspec_tests test_zoomspec.cpp ${DSP_SRC})
target_include_directories(vibedsp_zoomspec_tests PRIVATE ${DSP})
target_compile_options(vibedsp_zoomspec_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_channelizer_tests test_channelizer.cpp ${DSP_SRC})
target_include_directories(vibedsp_channelizer_tests PRIVATE ${DSP})
target_compile_options(vibedsp_channelizer_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_demod_tests test_demod.cpp ${DSP_SRC})
target_include_directories(vibedsp_demod_tests PRIVATE ${DSP})
target_compile_options(vibedsp_demod_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_cfft_tests test_cfft.cpp ${DSP_SRC})
target_include_directories(vibedsp_cfft_tests PRIVATE ${DSP})
target_compile_options(vibedsp_cfft_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_pipeline_tests test_pipeline.cpp ${DSP_SRC})
target_include_directories(vibedsp_pipeline_tests PRIVATE ${DSP})
target_compile_options(vibedsp_pipeline_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_rds_tests test_rds.cpp ${DSP_SRC})
target_include_directories(vibedsp_rds_tests PRIVATE ${DSP})
target_compile_options(vibedsp_rds_tests PRIVATE -O2 -Wall)

add_executable(vibedsp_rds_dsp_tests test_rds_dsp.cpp ${DSP_SRC})
target_include_directories(vibedsp_rds_dsp_tests PRIVATE ${DSP})
target_compile_options(vibedsp_rds_dsp_tests PRIVATE -O2 -Wall)

# Adjacent-channel / alias rejection. The DDC cascade folds anything it fails to
# attenuate straight into the audio, where no later filter can remove it. Guard it.
add_executable(vibedsp_adjacent_tests test_adjacent.cpp ${DSP_SRC})
target_include_directories(vibedsp_adjacent_tests PRIVATE ${DSP})
target_compile_options(vibedsp_adjacent_tests PRIVATE -O2 -Wall)

# SSB passband: the Weaver sideband spans 0..bw, NOT +/-bw/2. Getting this wrong
# halves the voice bandwidth and nobody notices until they A/B another receiver.
add_executable(vibedsp_passband_tests test_passband.cpp ${DSP_SRC})
target_include_directories(vibedsp_passband_tests PRIVATE ${DSP})
target_compile_options(vibedsp_passband_tests PRIVATE -O2 -Wall)

# WFM stereo CPU bench. The MPX chain is the engine's most expensive path and it
# runs on the phone (local hardware) and on VibeServer, so keep it measurable.
# Fast convolution vs per-client DDC. The multi-listener demo lives or dies on the SLOPE
# (cost per extra listener), so measure it rather than trusting the brief.
add_executable(vibedsp_bench_channelizer bench_channelizer.cpp ${DSP_SRC})
target_include_directories(vibedsp_bench_channelizer PRIVATE ${DSP})
target_compile_options(vibedsp_bench_channelizer PRIVATE -O2 -Wall)

# ★ The eye + deviation monitor through the real feed(): CPU with the panel open and closed, and
#   the deviation readout against a KNOWN composite as IQ noise rises. See bench_eye.cpp.
add_executable(vibedsp_bench_eye bench_eye.cpp ${DSP_SRC})
target_include_directories(vibedsp_bench_eye PRIVATE ${DSP})
target_compile_options(vibedsp_bench_eye PRIVATE -O2 -Wall)

add_executable(vibedsp_bench_wfm bench_wfm.cpp ${DSP_SRC})
target_include_directories(vibedsp_bench_wfm PRIVATE ${DSP})
target_compile_options(vibedsp_bench_wfm PRIVATE -O2 -Wall)

# RDS weak-signal threshold. The other RDS tests use a clean signal and only prove the
# chain works; this one finds where it STOPS working, which is what users actually hit.
add_executable(vibedsp_rds_snr_probe rds_snr_probe.cpp ${DSP_SRC})
target_include_directories(vibedsp_rds_snr_probe PRIVATE ${DSP})
target_compile_options(vibedsp_rds_snr_probe PRIVATE -O2 -Wall)

# Offline IQ probe. The app records decoded AUDIO, which cannot show anything about RDS
# (57 kHz, discarded by the 15 kHz audio filter). This runs the real pipeline over an
# rtl_sdr capture so a real station can be diagnosed repeatedly, off the air.
add_executable(vibedsp_iq_probe iq_probe.cpp ${DSP_SRC})
target_include_directories(vibedsp_iq_probe PRIVATE ${DSP})
target_compile_options(vibedsp_iq_probe PRIVATE -O2 -Wall)

add_executable(vibedsp_iqclean_tests test_iqclean.cpp ${DSP_SRC})
target_include_directories(vibedsp_iqclean_tests PRIVATE ${DSP})
target_compile_options(vibedsp_iqclean_tests PRIVATE -O2 -Wall)

# ★★★ The native spectrum engine's display mapping must draw EXACTLY what src/assets/signalProcessor.ts draws
# (docs/NATIVE-SPECTRUM-ENGINE.md). The vectors come from running the real TS: generate them first —
#   node gen_spectrum_vectors.mjs build && ./build/vibedsp_spectrum_processor_tests build
# ★ b101: run_spectrum_vectors.sh does the whole thing, plus the pre-rule baseline (the few-giants waterfall top must leave
#   every non-engaging frame byte-identical); scripts/run-tests.sh runs it.
add_executable(vibedsp_spectrum_processor_tests test_spectrum_processor.cpp ${DSP}/spectrum_processor.cpp)
target_include_directories(vibedsp_spectrum_processor_tests PRIVATE ${DSP})
target_compile_options(vibedsp_spectrum_processor_tests PRIVATE -O2 -Wall)

# ★ IQ REPLAY — a captured rtl_tcp (u8) file through the real RxPipeline in WFM, the stereo decoder's
#   state printed twice a second and the audio to a WAV. Prints; not a pass/fail test. (From v12-rsp-spur 5779e9cab.)
add_executable(vibedsp_iq_replay iq_replay.cpp ${DSP_SRC})
target_include_directories(vibedsp_iq_replay PRIVATE ${DSP})
target_compile_options(vibedsp_iq_replay PRIVATE -O2 -Wall)

# ★ ONE NaN IS A GLITCH: the pilot PLL re-locks after one, and a diverging CEQ never writes one (2026-10-30).
add_executable(vibedsp_nan_tests test_nan_recovery.cpp ${DSP_SRC})
target_include_directories(vibedsp_nan_tests PRIVATE ${DSP})
target_compile_options(vibedsp_nan_tests PRIVATE -O2 -Wall)

# ★★★ beta98 a ZOOM VIEW never shows a strong signal outside it, at any zoom, on every path (listener view, Shared, Direct) —
# the deep-zoom leak fix (ExtractCtx::causal) and the flat, placed passband (Stuart 11-28).
add_executable(vibedsp_view_channel_tests test_view_channel.cpp ${DSP_SRC})
target_include_directories(vibedsp_view_channel_tests PRIVATE ${DSP})
target_compile_options(vibedsp_view_channel_tests PRIVATE -O2 -Wall)

# ★★★ 12-11 an SDR's two-ear FM: the apps' Adaptive NR strength (VoiceNR::setFmSdr) = the web's vnr_side, per SNR — the
# web's own web/wasm/voicenr_wasm.cpp compiled for the host and driven side by side with the apps' C API path.
set(CPPROOT ${DSP}/..)
add_executable(vibedsp_fm_sdr_nr_tests test_fm_sdr_nr.cpp ${CPPROOT}/../../../../../web/wasm/voicenr_wasm.cpp
    ${CPPROOT}/decoders/auto_notch.cpp ${DSP_SRC})
target_include_directories(vibedsp_fm_sdr_nr_tests PRIVATE ${DSP} ${CPPROOT})
target_compile_options(vibedsp_fm_sdr_nr_tests PRIVATE -O2 -Wno-unknown-attributes)

# ★★★ 12-12 G in the apps (vibedsp/fm_g_nr.h, C API vibe_fmg_*) = the web's vnr_side, bit for bit — the web's own
# web/wasm/voicenr_wasm.cpp compiled for the host beside it; and, for the record, the old LINKED path against G.
add_executable(vibedsp_fm_g_nr_tests test_fm_g_nr.cpp ${CPPROOT}/../../../../../web/wasm/voicenr_wasm.cpp
    ${CPPROOT}/decoders/auto_notch.cpp ${DSP_SRC})
target_include_directories(vibedsp_fm_g_nr_tests PRIVATE ${DSP} ${CPPROOT})
target_compile_options(vibedsp_fm_g_nr_tests PRIVATE -O2 -Wno-unknown-attributes)
