// vibe_thread.h — naming and prioritising the threads that must keep real time.
//
// ★★★ ONE DEFINITION, BECAUSE THERE ARE NOW THREE READERS. This lived inside local_sdr_shim.cpp,
//     so the DAB decoder in vibe_dab_service.h — a 64-state Viterbi over every CIF, four times per
//     96 ms frame, and the single heaviest consumer in the product — could not reach it and ran
//     nameless at default priority. A comment in the shim asserted the opposite ("every consumer
//     (vibe-dsp x2, vibe-dab) already runs at -19 via vibeAudioThread"); there was no vibe-dab.
//     That is the one-rule-two-readers shape this project keeps paying for, so the rule gets a
//     home of its own rather than a second copy.
//
// ★★★ AND IT WAS ANDROID-ONLY, WHICH IS WHY THE PI NEVER HAD ANY OF IT. The guard was
//     `#if defined(__ANDROID__)`. prctl(PR_SET_NAME) and setpriority() are plain Linux APIs;
//     Android has them because Android IS Linux. Every apt server, every Pi and the amd64 box got
//     neither a thread name nor audio priority, silently.
//
// ★★ THE PRIORITY IS NOT FREE ON A SYSTEMD BOX AND THE CODE MUST NOT PRETEND IT IS. A unit running
//    as User=vibeserver cannot renice itself downward without CAP_SYS_NICE, so setpriority()
//    returns -1 and the thread stays at the default. Measured on the Pi 2026-09-08: nice 0,
//    SCHED_OTHER, no capabilities. vibeserver@.service now asks for the capability; when it is
//    refused anyway this says so ONCE, because a silent failure here is indistinguishable from
//    having the priority.
//
// ★ WHAT GETS -19 AND WHAT DOES NOT. Only the real-time chain — the source reader, the DSP, the
//   DAB decoder and each listener's encode — takes audio priority. The accept loop, the hand-off
//   threads and the housekeeping tick keep the default, so raising the chain actually separates it
//   from the rest instead of moving everything up together. A thread that merely must not be
//   forgotten gets a NAME and nothing else.
#pragma once
// ★★ EVERY ROLE THAT RUNS DSP ALSO FLUSHES DENORMALS (2026-10-18) — audio, spectrum, decoder and the
//    IQ input, on every platform. One call at the top of the thread, folded in here because these are
//    already the one place each real-time thread announces itself. Why: vibedsp/vibe_denormals.h.
//    Network, bulk and plain named threads do no DSP and are left alone.
#include "vibedsp/vibe_denormals.h"

#if defined(__ANDROID__) || defined(__linux__)
  #include <sys/resource.h>   // setpriority
  #include <sys/prctl.h>      // PR_SET_NAME
  #include <pthread.h>        // pthread_setschedparam (vibeIdleThread)
  #include <sched.h>          // SCHED_IDLE
  #include <atomic>
  #include <cerrno>
  #include <cstdio>
  #include <cstring>

  namespace vibeprio {
      constexpr int kNet       = -20;   // the audio socket's send, and the IQ input
      constexpr int kAudio     = -19;   // the real-time chain (= THREAD_PRIORITY_URGENT_AUDIO)
      constexpr int kAudioDecode = -17; // an audio codec on its own thread, fed by the chain (vibe-faad2)
      constexpr int kSendWf    = -10;   // the waterfall/control/decoder socket's send
      constexpr int kSpectrum  = -5;
      constexpr int kDecoder   = 10;
      constexpr int kDecoderLag = 12;  // a decoder's later stage that may lag its own first stage (vibe-ism2, vibe-ism3)
      constexpr int kBulk      = 15;
      constexpr int kBackgroundFront = 16; // background decoding's FRONT END (vibe-bgdsp) — above its own decoders (b97)
      constexpr int kBackground = 19;  // the owner's BACKGROUND decoding — nobody is waiting on it (vibeBackgroundThread)
  }

  inline void vibeThreadName(const char* name) { prctl(PR_SET_NAME, name); }

  inline void vibeAudioThread(const char* name) {
      prctl(PR_SET_NAME, name);
      vibe::vibeFlushDenormals();
      errno = 0;
      // = Android's Process.THREAD_PRIORITY_URGENT_AUDIO.
      if (setpriority(PRIO_PROCESS, 0, vibeprio::kAudio) != 0 && errno != 0) {
          static std::atomic<bool> warned{false};
          if (!warned.exchange(true))
              std::fprintf(stderr,
                  "[VibeLocalSDR] ★ '%s' could not take audio priority (%s) — the real-time "
                  "threads run at the default. Grant it in the unit with "
                  "AmbientCapabilities=CAP_SYS_NICE, or set Nice=-10 for a blunter version.\n",
                  name, std::strerror(errno));
      }
  }
  /* ★★★ THE PRIORITY ORDER (Stuart, 2026-09-19): NETWORK > AUDIO > SPECTRUM > DECODERS.
   *  Audio that is decoded but never sent is silence, so the send threads sit one step ABOVE audio;
   *  a spectrum frame late is a slower waterfall; a decoder behind loses text, never sound.
   *  Raising a nice value needs no privilege, lowering one needs CAP_SYS_NICE (the unit grants it). */
  inline void vibeNiceThread_(const char* name, int nice) {
      prctl(PR_SET_NAME, name);
      errno = 0;
      (void)setpriority(PRIO_PROCESS, 0, nice);   // ★ best effort — vibeAudioThread warns for all
  }
  /* ★★★ THE LADDER, IN ONE PLACE (2026-10-20). Network sends sit at the top, the waterfall's send
   *  one rung BELOW the audio chain and one ABOVE the spectrum work that feeds it:
   *     audio send -20  ≥  IQ input -20  >  audio chain (DSP, demod, DAB, encode) -19
   *     >  waterfall/control send -10  >  spectrum -5  >  default 0  >  decoders 10  >  a decoder's later stages 12
   *     >  bulk HTTP 15  >  background decoding 19 (vibeBackgroundThread, beta92)
   *  ★★ WHY THE WATERFALL'S SEND STEPS DOWN: on a multi-radio server every radio is its own process,
   *     and nice is compared across all of them. One radio's DSP must not lose to another radio's
   *     waterfall — but it must never beat another radio's AUDIO send either, which is the rule
   *     (Network > Audio > Spectrum > Decoders) read across processes. A send thread spends its life
   *     asleep in send() or on its queue, so the rung costs nothing while idle. */
  /* ★★ A REFUSED -20 FALLS BACK TO -19, as the IQ input already did: without the fallback a box that
   *  allows -19 but not -20 (an RLIMIT_NICE of 39) would leave the send thread at 0 under a -19 DSP —
   *  the exact inversion this ladder exists to prevent. vibeAudioThread warns, once, if that fails too. */
  inline void vibeNetThread(const char* name) {
      prctl(PR_SET_NAME, name);
      errno = 0;
      if (setpriority(PRIO_PROCESS, 0, vibeprio::kNet) != 0 && errno != 0) vibeAudioThread(name);
  }
  /* ★★★ A SEND THREAD LEARNS WHAT IT CARRIES AFTER IT STARTS. The outbox writer starts at the network
   *  rung (the handshake and a refusal go out there), and re-ranks itself once acceptWs has said which
   *  socket it serves: audio stays at the top, anything else steps down to kSendWf. Renamed too, so a
   *  look at /proc tells the two apart (vibeTx-audio / vibeTx-wf, both under 16 bytes).
   *  ★ Stepping DOWN needs no privilege; stepping up from -10 to -20 does, and a writer only ever goes
   *    one way (it is classified once). */
  inline void vibeSendRank(bool audio) {
      if (audio) { vibeNetThread("vibeTx-audio"); return; }
      vibeNiceThread_("vibeTx-wf", vibeprio::kSendWf);
  }
  inline void vibeSpectrumThread(const char* name) { vibe::vibeFlushDenormals(); vibeNiceThread_(name, vibeprio::kSpectrum); }
  inline void vibeDecoderThread(const char* name)  { vibe::vibeFlushDenormals(); vibeNiceThread_(name, vibeprio::kDecoder); }
  /* ★★ A DECODER IN STAGES (2026-10-31, ISM on the Pi 2: vibe_ism_service.h). When a decoder is a pipeline, only its
   *  first stage must keep real time — ISM's detector, which decides where every burst is. The stages after it (the
   *  channel mixer, the slicer and protocol decoders) work from a bounded queue and may lag, then drop with a counter.
   *  So they sit one notch BELOW the decoders' rung: on a single core, or a box the DSP already fills, the scheduler
   *  gives the first stage its time first (CFS weight 110 at nice 10 against 70 at 12), and what gives way is the
   *  stage built to give way. Still above bulk HTTP (15). */
  inline void vibeDecoderLagThread(const char* name) { vibe::vibeFlushDenormals(); vibeNiceThread_(name, vibeprio::kDecoderLag); }
  /* ★★ AN AUDIO CODEC OFF THE CHAIN'S OWN THREADS (V12, 2026-10-26 — DAB+ through FAAD2, vibe-faad2). It IS the audio
   *  path, so it sits far above spectrum and decoders — but one rung BELOW the chain that feeds it (-19: the IQ reader,
   *  the DAB OFDM/Viterbi, the DSP): a unit that never leaves the demodulator cannot be decoded at all, and a codec a
   *  few ms late is absorbed by the PCM buffer (~2 s) where a late demodulator loses samples for good. CFS weights:
   *  -17 weighs 0.64x of -19 and ~15x of spectrum's -5 — on a busy Pi 2 it still gets its time, just after the chain's. */
  inline void vibeAudioDecodeThread(const char* name) {
      prctl(PR_SET_NAME, name);
      vibe::vibeFlushDenormals();
      errno = 0;
      if (setpriority(PRIO_PROCESS, 0, vibeprio::kAudioDecode) != 0 && errno != 0) vibeAudioThread(name);   // ★ warns once
  }
  /* ★★★ BULK HTTP — BELOW THE WHOLE ORDER. Map tiles, the map data, the web client's scripts:
   *  bytes somebody is waiting for, but nobody HEARS late. A zoom-out on the GPU map fires dozens of
   *  PMTiles range reads at once, each on its own connection thread, and those threads sat at nice
   *  0 beside a Pi 2 whose WFM chain already needs most of a core ("zooming out of the map caused a
   *  tiny stutter", Stuart, 2026-10-01). Called by a CONNECTION thread once it knows the request is
   *  a plain file and will hold no radio lock; the thread ends with the request (Connection:
   *  close), so nothing has to put the priority back.
   *  ★★ NOT for the admin API or anything that takes clientMtx/modeMtx: a low-priority thread that
   *     holds a lock the DSP needs is priority inversion, which is worse than the contention. */
  inline void vibeBulkThread(const char* name)     { vibeNiceThread_(name, vibeprio::kBulk); }
  /* ★★★ BACKGROUND DECODING — THE BACK SEAT (beta92, 2026-11-23, the Pi 500's V4L). The owner's background profiles
   *  (vibe_bgdecode.h) decode for NOBODY who is here: their channeliser (vibe-bgdsp), each VFO's demodulator (vibe-bgdemod
   *  — an RxPipeline worker, which used to take workerInit's AUDIO rung, -19, level with the listener's own DSP) and
   *  each VFO's decoder (vibe-bgdec) sit BELOW everything a person is waiting for, listener decoders and bulk HTTP
   *  included: nice 19, the lowest CFS weight there is (15 against the DSP's ~70 000). They drop when behind (their
   *  queues are bounded, oldest out, counted) — a decoder behind loses a message, never a listener's sound or IQ.
   *  ★★ NOT SCHED_IDLE (unlike vibeIdleThread): these threads take locks a listener's threads also take — the gallery,
   *     the spot log, the decoder slots — and a SCHED_IDLE holder on a busy box can be left off the CPU indefinitely
   *     with the lock held. nice 19 still runs, just last; the DSP thread itself never waits on them at all (it
   *     try-locks their queue and drops — BgRunner::feedIq). */
  inline void vibeBackgroundThread(const char* name) { vibe::vibeFlushDenormals(); vibeNiceThread_(name, vibeprio::kBackground); }
  /* ★★★ BACKGROUND DECODING'S FRONT END — ONE NOTCH ABOVE ITS OWN DECODERS (b97-cpu-budget, 2026-11-28, the Pi 500).
   *  The channeliser (vibe-bgdsp) feeds EVERY background VFO of its radio; IQ it fails to take is lost for all of them at
   *  once — every band, every mode, every depth. At the same nice as the decoders it feeds, CFS gives each nice-19 thread
   *  the same share whatever it needs: on the Pi 500 (four radios, load 20) the RSP1B's 8 MS/s channeliser got the same
   *  ~28 % of a core as a 2.4 MS/s V4L's, needed ~3x that, and dropped 30-43 s of IQ a MINUTE from 11-26 14:09 (when the
   *  20 m and 17 m profiles were added on two V4Ls) while its decoders sat "light" and the load ladder put depth back to
   *  full. Nice 16 (CFS weight 36 against 15) lets the front end take the CPU first, so what gives way is a DECODER, which
   *  reports itself behind and drops DEPTH (digi_load_ladder.h), then modes — Stuart's order (11-25: depth before bands).
   *  Still below bulk HTTP (15) and every listener decoder (10): nobody waiting outranks it any less than before. */
  inline void vibeBackgroundFrontThread(const char* name) { vibe::vibeFlushDenormals(); vibeNiceThread_(name, vibeprio::kBackgroundFront); }
  /* ★★ IDLE — BELOW THE WHOLE ORDER, BELOW BULK HTTP (2026-11-20, the NAVTEX warm-up, vibe_navtex_warm.h). Work that
   *  nobody waits for at all — an index kept built in case somebody opens a map — runs only on a core nobody else wants:
   *  SCHED_IDLE for this thread (no privilege needed to step down to it), nice 19 as well (Android, or a kernel that
   *  refuses SCHED_IDLE, still gets the lowest CFS weight there is). Best effort, silent: it costs nothing to fail. */
  inline void vibeIdleThread(const char* name) {
      prctl(PR_SET_NAME, name);
      errno = 0;
      (void)setpriority(PRIO_PROCESS, 0, 19);
  #ifdef SCHED_IDLE
      struct sched_param sp{}; sp.sched_priority = 0;
      (void)pthread_setschedparam(pthread_self(), SCHED_IDLE, &sp);
  #endif
  }
  /* ★★★ THE IQ INPUT SITS ABOVE THE WHOLE ORDER — Network > Audio > Spectrum > Decoders all
   *  consume what it delivers, and a sample it fails to collect is lost for every one of them
   *  (never late: GONE — a radio library drops the buffer). So it takes the top nice, level with
   *  the send threads, falling back to audio priority where -20 is refused.
   *  ★★ WHY IT EXISTS (2026-09-30): the Airspy libraries' own USB and consumer threads ran at nice 0
   *     under a dozen of our -19 threads — a CFS weight of 1024 against ~70 000 each — so on a
   *     loaded Pi they were starved past their ring and dropped IQ, and the listener's RDS block
   *     errors tracked the load (~25 % full, ~1.5 % idle). The dongle's reader was already at -19
   *     and read 0-4 % on the same box at the same time. It does little work, so ranking it first
   *     costs the rest nothing. */
  inline void vibeIqThread(const char* name) {
      prctl(PR_SET_NAME, name);
      vibe::vibeFlushDenormals();
      errno = 0;
      if (setpriority(PRIO_PROCESS, 0, vibeprio::kNet) != 0 && errno != 0) vibeAudioThread(name);
  }
#elif defined(__APPLE__)
  #include <pthread.h>
  #include <pthread/qos.h>
  // ★ macOS names the CALLING thread and takes no handle.
  inline void vibeThreadName(const char* name) { pthread_setname_np(name); }
  // ★★ 12-10 the IQ work group (defined at the end of this file): the AUDIO CHAIN joins it too — see vibeAudioThread
  inline bool vibeJoinIqWorkgroup();
  inline void vibeLeaveIqWorkgroup();
  #include <mach/mach.h>
  #include <mach/mach_time.h>
  #include <mach/thread_policy.h>
  #include <cstdlib>
  #include <cstring>
  /* ★★★ 103-2 REAL-TIME FOR THE AUDIO PATH ON A MAC (Stuart 12-07, the M1 Air RX888 with 285 decoders: "the cpu rules are
   *  needed it seems with realtime audio" — an ssh login or one extra listener was an audible stutter). QoS alone is a
   *  HINT: USER_INTERACTIVE still shares the timeshare queue with every other runnable thread, and 285 decoders waking
   *  every few ms are a lot of them. THREAD_TIME_CONSTRAINT_POLICY is what Core Audio's own I/O threads use: the thread
   *  is scheduled ahead of all timeshare work whenever it is runnable, up to `computation` of CPU before it must yield.
   *  ★ APERIODIC (period 0): these threads wake on data (a queue, a socket, a USB transfer), not on a fixed clock.
   *  ★ GENEROUS BUDGET, PREEMPTIBLE: 10 ms of work within 20 ms. A thread that overruns is not killed — the kernel drops
   *    it back to timeshare until it blocks (its fail-safe), which is no worse than the QoS-only behaviour it replaces.
   *  ★ ONLY the audio chain, the IQ reader and the AUDIO send (vibeSendRank(true)) — the threads whose lateness is heard. Spectrum and
   *    decoders stay on QoS: they may run late by design (NETWORK > AUDIO > SPECTRUM > DECODERS).
   *  ★ VIBE_MAC_RT=0 in the environment turns it off (the A/B, and the way back if a machine disagrees). */
  #include <TargetConditionals.h>
  inline void vibeMacRealtime() {
#if !TARGET_OS_OSX
      return;   // ★ the server on a Mac only — the iOS app keeps its QoS behaviour
#endif
      static const bool off = [] { const char* e = std::getenv("VIBE_MAC_RT"); return e && std::strcmp(e, "0") == 0; }();
      if (off) return;
      mach_timebase_info_data_t tb{};
      if (mach_timebase_info(&tb) != KERN_SUCCESS || tb.numer == 0) return;
      const auto abs = [&](double ms) { return uint32_t(ms * 1e6 * double(tb.denom) / double(tb.numer)); };
      thread_time_constraint_policy_data_t p{};
      p.period = 0;
      p.computation = abs(10.0);
      p.constraint = abs(20.0);
      p.preemptible = TRUE;
      (void)thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                              (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
  }
  /** ★ Back to ordinary scheduling — a send thread re-ranked from audio to the waterfall (vibeSendRank(false)). Only when it
   *  IS real-time: the standard policy clears the QoS class for good (macOS refuses a QoS class after it), so a thread that
   *  never was real-time must not be touched. */
  inline void vibeMacRealtimeOff() {
#if TARGET_OS_OSX
      thread_time_constraint_policy_data_t cur{}; mach_msg_type_number_t n = THREAD_TIME_CONSTRAINT_POLICY_COUNT; boolean_t def = TRUE;
      if (thread_policy_get(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&cur, &n, &def)
          != KERN_SUCCESS || def) return;
      thread_standard_policy_data_t sp{};
      (void)thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_STANDARD_POLICY,
                              (thread_policy_t)&sp, THREAD_STANDARD_POLICY_COUNT);
#endif
  }
  /* ★★★ THE MAC BUILD IS A SERVER TOO, and this used to do nothing but name the thread. "The Mac
   *  build is a desktop receiver, not a loaded shared server" was the comment here — and then the
   *  notarised Mac VibeServer shipped (V5), with DAB, serving the same tunnel the Pi does. Its
   *  20 ms audio clock, its USB reader and its DSP loop were all running at the default QoS,
   *  which macOS is free to throttle behind a Safari tab.
   *  ★ QOS_CLASS_USER_INTERACTIVE is the highest class a process may ask for without entitlements
   *    and is what CoreAudio's own render threads sit near; it is the honest equivalent of the
   *    nice -19 the Linux and Android builds take. A time-constraint policy would be stronger and
   *    is deliberately not used: it needs the thread's period and computation declared, and a
   *    wrong declaration is worse than a good QoS. */
  inline void vibeAudioThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
      vibeMacRealtime();   // ★★★ 103-2
      /* ★★ 12-10 RIDE THE STORM, part 2: the audio chain (the shared DSP and its channelizer workers, each listener's DSP,
       *  DAB's) in the IQ work group with the radio's reader — the reboot burst kept the P-cores at ~30 % while the
       *  E-cores ran 77–92 %; the group is what the performance controller places on P. VIBE_MAC_WG=0 off. */
      vibeJoinIqWorkgroup();
  }
  // ★ macOS has no finer class above USER_INTERACTIVE; network shares it, the rest step down.
  inline void vibeNetThread(const char* name) {
      pthread_setname_np(name);
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  }
  // ★★ The send thread's re-rank (see the Linux note): audio level with the DSP, the waterfall's send
  //    level with the spectrum work — macOS has no class between USER_INTERACTIVE and USER_INITIATED.
  inline void vibeSendRank(bool audio) {
      pthread_setname_np(audio ? "vibeTx-audio" : "vibeTx-wf");
      if (!audio) vibeMacRealtimeOff();   // ★★★ 103-2 leave real-time FIRST: the standard policy clears the QoS class
      pthread_set_qos_class_self_np(audio ? QOS_CLASS_USER_INTERACTIVE : QOS_CLASS_USER_INITIATED, 0);
      if (audio) vibeMacRealtime();   // ★★★ 103-2 the audio send only
      if (audio) vibeJoinIqWorkgroup(); else vibeLeaveIqWorkgroup();   // ★★ 12-10 the audio send with the audio chain
  }
  inline void vibeSpectrumThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
  }
  /* ★★★ 12-08 DECODERS MAY USE THE P-CORES (Stuart, the M1 Air: "the decoders don't seem to realise the P cores are not
   *  really doing much"). UTILITY is the class macOS keeps on the E-cores first: with mediaanalysisd filling them (E 80 %,
   *  P 30 %) Band decoding fell behind and the depth ladder dropped Dig deeper while the P-cluster idled. So every decoder
   *  role is now USER_INITIATED — P-core eligible — and the ORDER is kept by macOS's relative priority inside the class:
   *      spectrum 0 · listener decoders −3 · their later stage −5 · bulk HTTP −7 · FT8/FT4 slot worker −9 (ft8_decoder.cpp)
   *      · background front −11 · background decoders −15
   *  Audio, network and the IQ input stay above all of it (USER_INTERACTIVE + real-time); Idle stays BACKGROUND. */
  inline void vibeDecoderThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, -3);
  }
  // ★ A decoder's later stage (see the Linux note): the decoders' class, a step below the first stage within it.
  inline void vibeDecoderLagThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, -5);
  }
  // ★ The audio codec's own thread (see the Linux note): the audio class, one step below the chain within it.
  inline void vibeAudioDecodeThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, -2);
  }
  // ★ Bulk HTTP (see the Linux note): the lowest class that still makes steady progress.
  inline void vibeBulkThread(const char* name) {
      pthread_setname_np(name);
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, -7);
  }
  // ★ Background decoding (see the Linux note): the decoders' class at its lowest relative priority — below every
  //   listener decoder and bulk HTTP, but not BACKGROUND (that class also throttles I/O and parks on the slowest cores).
  inline void vibeBackgroundThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, -15);
  }
  // ★ Background decoding's front end (see the Linux note): a step above its own decoders within the same class.
  inline void vibeBackgroundFrontThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, -11);
  }
  // ★ Idle (see the Linux note): BACKGROUND, the class macOS runs only when nothing else wants the core.
  inline void vibeIdleThread(const char* name) {
      pthread_setname_np(name);
      pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0);
  }
  // ★ The IQ input — see the Linux note. macOS has nothing above USER_INTERACTIVE to give it.
  inline void vibeIqThread(const char* name) {
      pthread_setname_np(name);
      vibe::vibeFlushDenormals();
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
      vibeMacRealtime();   // ★★★ 103-2
  }
#elif defined(_WIN32)
  /* ★★★ WINDOWS (2026-10-26, the port's Milestone 1): THE SAME LADDER IN WINDOWS' SEVEN LEVELS.
   *  Network > Audio > Spectrum > Decoders, read the same way:
   *     IQ input: MMCSS "Pro Audio" (the multimedia scheduler — the v6 lesson was USB INPUT starvation,
   *               and a sample the reader fails to collect is gone for everyone), HIGHEST if refused
   *     audio send / network: HIGHEST   ·   audio chain (DSP, demod, DAB, encode): ABOVE_NORMAL
   *     waterfall send, spectrum: NORMAL ·   decoders: BELOW_NORMAL   ·   bulk HTTP: LOWEST
   *  ★★ Windows has too few rungs to keep the waterfall's send strictly above the spectrum work; both
   *     sit at NORMAL, below every audio rung, which is the half of the rule that is heard.
   *  ★ No privilege is needed for any of these (TIME_CRITICAL is deliberately not used: a busy loop at
   *    that level starves the USB stack it depends on). Names via SetThreadDescription, which a debugger,
   *    Process Explorer and a crash dump all show. */
  inline void vibeWinName_(const char* name) {
      wchar_t w[64];
      if (MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 64) > 0) SetThreadDescription(GetCurrentThread(), w);
  }
  inline void vibeWinPrio_(const char* name, int prio) {
      vibeWinName_(name);
      SetThreadPriority(GetCurrentThread(), prio);
  }
  inline void vibeThreadName(const char* name) { vibeWinName_(name); }
  inline void vibeAudioThread(const char* name) {
      vibe::vibeFlushDenormals();
      vibeWinPrio_(name, THREAD_PRIORITY_ABOVE_NORMAL);
  }
  inline void vibeNetThread(const char* name) { vibeWinPrio_(name, THREAD_PRIORITY_HIGHEST); }
  inline void vibeSendRank(bool audio) {
      if (audio) { vibeNetThread("vibeTx-audio"); return; }
      vibeWinPrio_("vibeTx-wf", THREAD_PRIORITY_NORMAL);
  }
  inline void vibeSpectrumThread(const char* name) { vibe::vibeFlushDenormals(); vibeWinPrio_(name, THREAD_PRIORITY_NORMAL); }
  inline void vibeDecoderThread(const char* name)  { vibe::vibeFlushDenormals(); vibeWinPrio_(name, THREAD_PRIORITY_BELOW_NORMAL); }
  inline void vibeBulkThread(const char* name)     { vibeWinPrio_(name, THREAD_PRIORITY_LOWEST); }
  inline void vibeIdleThread(const char* name)     { vibeWinPrio_(name, THREAD_PRIORITY_IDLE); }
  inline void vibeBackgroundThread(const char* name) { vibe::vibeFlushDenormals(); vibeWinPrio_(name, THREAD_PRIORITY_LOWEST); }
  // ★ Windows has no rung between the decoders (BELOW_NORMAL) and LOWEST: the front end shares background's.
  inline void vibeBackgroundFrontThread(const char* name) { vibe::vibeFlushDenormals(); vibeWinPrio_(name, THREAD_PRIORITY_LOWEST); }
  inline void vibeIqThread(const char* name) {
      vibe::vibeFlushDenormals();
      vibeWinName_(name);
      // ★ avrt.dll is part of every Windows since Vista; loaded by name so nothing extra is linked.
      typedef HANDLE (WINAPI *AvSet_t)(LPCWSTR, LPDWORD);
      static AvSet_t avSet = (AvSet_t)(void*)GetProcAddress(LoadLibraryW(L"avrt.dll"), "AvSetMmThreadCharacteristicsW");
      DWORD task = 0;
      if (!avSet || !avSet(L"Pro Audio", &task)) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  }
#else
  inline void vibeThreadName(const char*) {}
  inline void vibeAudioThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeNetThread(const char*) {}
  inline void vibeSendRank(bool) {}
  inline void vibeSpectrumThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeDecoderThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeDecoderLagThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeAudioDecodeThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeBulkThread(const char*) {}
  inline void vibeIdleThread(const char*) {}
  inline void vibeBackgroundThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeBackgroundFrontThread(const char*) { vibe::vibeFlushDenormals(); }
  inline void vibeIqThread(const char*) { vibe::vibeFlushDenormals(); }
#endif

/* ★★★ 12-10 THE IQ WORK GROUP — REAL-TIME *AND* ON THE P-CORES (Stuart, the M1 Air: "its when background shit ramps up
 *  that then fight for the E cores whilst leaving the P cores starved"). Measured the same night: real-time threads are not
 *  steered to the P-cluster — making MORE threads real-time moved work onto the E-cores (macmon E/P 35/27 → 56/35, reverted),
 *  so during the post-boot burst (XProtect, mediaanalysisd, siriactionsd on the E-cores) our real-time work waited there
 *  while the P-cores idled. Core Audio's answer for "realtime threads that operate asynchronously" (AudioWorkInterval.h) is
 *  a WORK INTERVAL: the threads join one workgroup, and one of them marks each cycle's start and deadline, so the
 *  performance controller sees work with a deadline and places/clocks it to make it.
 *  ★ The cycle is a radio input buffer (the RX888: one USB transfer, ~4 ms at 64.8 MS/s): its converter is the master
 *    (VibeIqInterval around each buffer), its slice workers join. Mac server only; a no-op everywhere else.
 *  ★ VIBE_MAC_WG=0 turns it off (the A/B). */
#if defined(__APPLE__) && TARGET_OS_OSX
  #include <os/workgroup.h>
  #include <AudioToolbox/AudioWorkInterval.h>
  inline os_workgroup_interval_t vibeMacIqWorkgroup() {
      static os_workgroup_interval_t wg = [] {
          const char* e = std::getenv("VIBE_MAC_WG");
          if (e && std::strcmp(e, "0") == 0) return (os_workgroup_interval_t)nullptr;
          return AudioWorkIntervalCreate("VibeServer IQ", OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
      }();
      return wg;
  }
  /** Join the calling thread to the IQ work group (once; it leaves again when the thread ends — a thread must not exit
   *  inside a workgroup). False if there is none or the join was refused (e.g. already in another). */
  struct VibeIqMember_ {
      os_workgroup_t wg = nullptr; os_workgroup_join_token_s tok{};
      ~VibeIqMember_() { if (wg) os_workgroup_leave(wg, &tok); }
  };
  inline VibeIqMember_& vibeIqMember_() { thread_local VibeIqMember_ m; return m; }
  inline bool vibeJoinIqWorkgroup() {
      VibeIqMember_& m = vibeIqMember_();
      if (m.wg) return true;
      os_workgroup_interval_t wg = vibeMacIqWorkgroup();
      if (!wg) return false;
      if (os_workgroup_join((os_workgroup_t)wg, &m.tok) != 0) return false;
      m.wg = (os_workgroup_t)wg;
      return true;
  }
  /** ★★ 12-10 Leave it again — a send thread re-ranked from the audio to the waterfall's send. */
  inline void vibeLeaveIqWorkgroup() {
      VibeIqMember_& m = vibeIqMember_();
      if (m.wg) { os_workgroup_leave(m.wg, &m.tok); m.wg = nullptr; }
  }
  /** One work cycle: start() when the buffer is in hand, with the time it covers as the deadline; finish() when it has
   *  been handed downstream. Only on a thread that joined. */
  struct VibeIqInterval {
      bool on = false;
      void start(double periodSec) {
          os_workgroup_interval_t wg = vibeMacIqWorkgroup();
          if (!wg || periodSec <= 0) return;
          static const double ticksPerSec = [] { mach_timebase_info_data_t tb{}; mach_timebase_info(&tb);
                                                 return tb.numer ? 1e9 * double(tb.denom) / double(tb.numer) : 0.0; }();
          const uint64_t now = mach_absolute_time();
          on = os_workgroup_interval_start(wg, now, now + (uint64_t)(periodSec * ticksPerSec), nullptr) == 0;
      }
      void finish() {
          if (on) os_workgroup_interval_finish(vibeMacIqWorkgroup(), nullptr);
          on = false;
      }
  };
#else
  inline bool vibeJoinIqWorkgroup() { return false; }
  inline void vibeLeaveIqWorkgroup() {}
  struct VibeIqInterval { void start(double) {} void finish() {} };
#endif
