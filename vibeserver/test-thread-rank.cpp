// ★★★ THE THREAD LADDER, READ BACK (vibe_thread.h, 2026-10-20) — Network > Audio > Spectrum > Decoders.
//
// Each role is taken on its own thread exactly as the server takes it, and the rank the kernel actually holds is
// read back — never the value we asked for:
//   Linux/Android: getpriority(PRIO_PROCESS, tid) AND field 19 of /proc/self/task/<tid>/stat (the number `top` and
//                  today's Pi 500 measurement read), so a helper that "succeeds" without moving the thread fails here.
//   macOS:         pthread_get_qos_class_np on the thread itself.
// The order that must hold: audio send ≥ audio chain (DSP) > waterfall send ≥ spectrum > default > decoders > bulk.
// ★★ The bug this guards (Pi 500, 2026-10-20 finding): one radio process's DSP at -19 outranking another radio's
//    socket writer — on a multi-radio server nice is compared across processes, so the writer's rung is absolute.
// ★ WITHOUT THE PRIVILEGE (Linux, no CAP_SYS_NICE — a developer's shell, a container): a negative nice is refused,
//   so those rungs are reported NOT RUN (exit 77 = ctest SKIPPED, never a pass) and the rest of the ladder — the parts any user may take —
//   is still checked, along with "a refused send rung did not leave the thread ABOVE the audio chain".
#include "vibe_thread.h"
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#if defined(__linux__) || defined(__ANDROID__)
  #include <sys/syscall.h>
  #include <unistd.h>
#endif

static int fails = 0;
static void ok(bool c, const std::string& w) {
    std::printf("  %s %s\n", c ? "\033[32mok\033[0m  " : "\033[31mFAIL\033[0m", w.c_str()); if (!c) fails++;
}
static void skip(const std::string& w) { std::printf("  \033[2mNOT RUN\033[0m %s\n", w.c_str()); }

#if defined(__linux__) || defined(__ANDROID__)
struct Rank { int nice = 999; int procNice = 999; std::string comm; };

static int procStatNice(long tid) {
    char path[64]; std::snprintf(path, sizeof path, "/proc/self/task/%ld/stat", tid);
    FILE* f = std::fopen(path, "r"); if (!f) return 999;
    char buf[1024]; size_t n = std::fread(buf, 1, sizeof buf - 1, f); std::fclose(f); buf[n] = 0;
    const char* p = std::strrchr(buf, ')');          // comm may hold spaces; fields restart after the last ')'
    if (!p) return 999;
    int field = 2, nice = 999;
    for (const char* q = p + 1; *q; q++) {
        if (*q == ' ') { field++; if (field == 19) { nice = std::atoi(q + 1); break; } }
    }
    return nice;
}
static std::string procComm(long tid) {
    char path[64]; std::snprintf(path, sizeof path, "/proc/self/task/%ld/comm", tid);
    FILE* f = std::fopen(path, "r"); if (!f) return "";
    char buf[32] = {0}; if (!std::fgets(buf, sizeof buf, f)) buf[0] = 0; std::fclose(f);
    std::string s(buf); while (!s.empty() && (s.back() == '\n')) s.pop_back(); return s;
}
/** Run `take` on a fresh thread (which starts at the process's nice, as a server thread does) and read its rank. */
static Rank on(const std::function<void()>& take) {
    Rank r;
    std::thread([&] {
        take();
        const long tid = (long)syscall(SYS_gettid);
        errno = 0;
        r.nice = getpriority(PRIO_PROCESS, (id_t)tid);
        r.procNice = procStatNice(tid);
        r.comm = procComm(tid);
    }).join();
    return r;
}

int main() {
    std::printf("── the thread ladder (Linux/Android: nice, read back) ──\n");
    const int base = getpriority(PRIO_PROCESS, 0);
    const Rank net   = on([] { vibeNetThread("vibeTx"); });
    const Rank sendA = on([] { vibeNetThread("vibeTx"); vibeSendRank(true); });
    const Rank sendW = on([] { vibeNetThread("vibeTx"); vibeSendRank(false); });
    const Rank audio = on([] { vibeAudioThread("vibe-dsp"); });
    const Rank iq    = on([] { vibeIqThread("vibe-rtl"); });
    const Rank spec  = on([] { vibeSpectrumThread("vibe-spec"); });
    const Rank dec   = on([] { vibeDecoderThread("vibe-decode"); });
    const Rank lag   = on([] { vibeDecoderLagThread("vibe-ism2"); });
    const Rank bulk  = on([] { vibeBulkThread("vibe-bulk"); });
    const Rank bgd   = on([] { vibeBackgroundThread("vibe-bgdemod"); });   // ★ beta92: background decoding
    std::printf("  process nice %d · vibeTx %d · vibeTx-audio %d · vibeTx-wf %d · vibe-dsp %d · vibe-rtl %d · vibe-spec %d"
                " · vibe-decode %d · vibe-bulk %d\n",
                base, net.nice, sendA.nice, sendW.nice, audio.nice, iq.nice, spec.nice, dec.nice, bulk.nice);

    for (const Rank* r : { &net, &sendA, &sendW, &audio, &iq, &spec, &dec, &lag, &bulk })
        ok(r->nice == r->procNice, "getpriority and /proc/<tid>/stat agree for " + r->comm + " (" + std::to_string(r->nice)
           + " / " + std::to_string(r->procNice) + ") — what we read is what top shows");
    ok(sendA.comm == "vibeTx-audio" && sendW.comm == "vibeTx-wf",
       "a classified writer says what it carries in /proc (" + sendA.comm + ", " + sendW.comm + ")");

    // ★ The rungs any user may take: raising nice never needs a privilege.
    ok(dec.nice == std::max(base, vibeprio::kDecoder), "decoders at nice " + std::to_string(vibeprio::kDecoder) + " (" + std::to_string(dec.nice) + ")");
    ok(lag.nice == std::max(base, vibeprio::kDecoderLag), "a decoder's later stage at nice " + std::to_string(vibeprio::kDecoderLag) + " (" + std::to_string(lag.nice) + ")");
    ok(lag.nice >= dec.nice && bulk.nice >= lag.nice, "decoders not below their later stages, those not below bulk");
    ok(bulk.nice == std::max(base, vibeprio::kBulk), "bulk HTTP at nice " + std::to_string(vibeprio::kBulk) + " (" + std::to_string(bulk.nice) + ")");
    // ★★★ beta92: background decoding (vibe-bgdsp, vibe-bgdemod, vibe-bgdec) is the bottom of the ladder — below the
    //     listeners' decoders and bulk HTTP. Raising nice needs no privilege, so this holds on every box.
    ok(bgd.nice == std::max(base, vibeprio::kBackground) && bgd.nice == bgd.procNice,
       "★★★ background decoding at nice " + std::to_string(vibeprio::kBackground) + " (" + std::to_string(bgd.nice) + ")");
    ok(bgd.nice >= bulk.nice && bgd.nice >= dec.nice, "background decoding not above bulk HTTP or the listeners' decoders");
    // ★ Started niced (`nice ctest`, base 10), spectrum and decoders both sit AT the base, so only the order that can
    //   still differ is checked — a niced runner is not a fault in the ladder.
    if (base < vibeprio::kDecoder) ok(dec.nice > spec.nice && bulk.nice > dec.nice, "bulk below decoders below spectrum");
    else ok(bulk.nice >= dec.nice && dec.nice >= spec.nice, "bulk not above decoders not above spectrum (started at nice " + std::to_string(base) + ")");

    const bool privileged = audio.nice == vibeprio::kAudio;
    if (!privileged) {
        skip("the negative rungs — this process may not lower nice (no CAP_SYS_NICE / RLIMIT_NICE): vibe-dsp stayed at "
             + std::to_string(audio.nice) + ". Run as the unit does (AmbientCapabilities=CAP_SYS_NICE) to check them.");
        // ★★ Even refused, nothing may end up ABOVE the audio chain that belongs below it, nor the audio send below it.
        ok(sendA.nice <= audio.nice, "refused: the audio send is still not below the audio chain");
        ok(sendW.nice >= audio.nice, "refused: the waterfall send is still not above the audio chain");
    } else {
        ok(net.nice == vibeprio::kNet, "a fresh writer at the network rung, " + std::to_string(vibeprio::kNet) + " (" + std::to_string(net.nice) + ")");
        ok(sendA.nice == vibeprio::kNet, "★★★ the AUDIO send at " + std::to_string(vibeprio::kNet) + " (" + std::to_string(sendA.nice) + ")");
        ok(audio.nice == vibeprio::kAudio, "the audio chain (DSP) at " + std::to_string(vibeprio::kAudio));
        ok(iq.nice == vibeprio::kNet, "the IQ input at " + std::to_string(vibeprio::kNet) + " (" + std::to_string(iq.nice) + ")");
        ok(sendW.nice == vibeprio::kSendWf, "the waterfall send stepped down to " + std::to_string(vibeprio::kSendWf) + " (" + std::to_string(sendW.nice) + ")");
        ok(spec.nice == vibeprio::kSpectrum, "spectrum at " + std::to_string(vibeprio::kSpectrum) + " (" + std::to_string(spec.nice) + ")");
        ok(sendA.nice <= audio.nice, "★★★ audio send ≥ DSP — no radio's DSP outranks another radio's audio writer");
        ok(audio.nice < sendW.nice, "★★ DSP > waterfall send");
        ok(sendW.nice <= spec.nice, "waterfall send ≥ the spectrum work feeding it");
        ok(spec.nice < 0 && 0 < dec.nice, "spectrum > default > decoders");
    }
    // ★ Unprivileged: the checks that could run passed, but the ladder's point was not checked — ctest says SKIPPED
    //   (77, SKIP_RETURN_CODE), never Passed.
    std::printf("\n%s (%d failed)\n", fails ? "FAILED" : privileged ? "all ok" : "partly NOT RUN", fails);
    return fails ? 1 : privileged ? 0 : 77;
}

#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
/* ★★★ 103-2: the audio chain, IQ reader and audio send run under THREAD_TIME_CONSTRAINT_POLICY on a Mac (vibeMacRealtime),
 *  which replaces the QoS class (it reads back UNSPECIFIED). Real-time ranks ABOVE every QoS class, so it reads as kRt. */
static const qos_class_t kRt = qos_class_t(0x7F);
static bool isRt() {
    thread_time_constraint_policy_data_t p{}; mach_msg_type_number_t n = THREAD_TIME_CONSTRAINT_POLICY_COUNT; boolean_t def = FALSE;
    return thread_policy_get(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p, &n, &def) == KERN_SUCCESS
           && !def && p.computation > 0;
}
static qos_class_t on(const std::function<void()>& take) {
    qos_class_t q = QOS_CLASS_UNSPECIFIED;
    std::thread([&] { take(); int rel = 0; pthread_get_qos_class_np(pthread_self(), &q, &rel); if (isRt()) q = kRt; }).join();
    return q;
}
static const char* nm(qos_class_t q) {
    if (q == kRt) return "REALTIME";
    switch (q) {
        case QOS_CLASS_USER_INTERACTIVE: return "USER_INTERACTIVE";
        case QOS_CLASS_USER_INITIATED:   return "USER_INITIATED";
        case QOS_CLASS_DEFAULT:          return "DEFAULT";
        case QOS_CLASS_UTILITY:          return "UTILITY";
        case QOS_CLASS_BACKGROUND:       return "BACKGROUND";
        default:                         return "UNSPECIFIED";
    }
}
int main() {
    std::printf("── the thread ladder (macOS: QoS class, read back) ──\n");
    const qos_class_t sendA = on([] { vibeNetThread("vibeTx"); vibeSendRank(true); });
    const qos_class_t sendW = on([] { vibeNetThread("vibeTx"); vibeSendRank(false); });
    const qos_class_t audio = on([] { vibeAudioThread("vibe-dsp"); });
    const qos_class_t spec  = on([] { vibeSpectrumThread("vibe-spec"); });
    const qos_class_t dec   = on([] { vibeDecoderThread("vibe-decode"); });
    const qos_class_t lag   = on([] { vibeDecoderLagThread("vibe-ism2"); });
    std::printf("  vibeTx-audio %s · vibe-dsp %s · vibeTx-wf %s · vibe-spec %s · vibe-decode %s\n",
                nm(sendA), nm(audio), nm(sendW), nm(spec), nm(dec));
    // ★ QoS classes are ordered numerically: a larger value is the higher class.
    ok(sendA == kRt || sendA == QOS_CLASS_USER_INTERACTIVE, "★★★ the AUDIO send real-time (or USER_INTERACTIVE with VIBE_MAC_RT=0)");
    ok(sendA >= audio, "★★★ audio send ≥ DSP");
    ok(audio > sendW, "★★ DSP > waterfall send (a writer CAN step down its own class)");
    ok(sendW >= spec, "waterfall send ≥ spectrum");
    /* ★★★ 12-08 DECODERS MAY USE THE P-CORES: every decoder role shares the spectrum's class (USER_INITIATED, P-core
     *  eligible — UTILITY is kept on the E-cores first) and the ORDER is held by the relative priority inside it. */
    {
        struct R { qos_class_t q; int rel; };
        auto rd = [](void (*f)()) { R r{QOS_CLASS_UNSPECIFIED, 0}; std::thread([&] { f(); pthread_get_qos_class_np(pthread_self(), &r.q, &r.rel); }).join(); return r; };
        const R lad[] = { rd([] { vibeSpectrumThread("vibe-spec"); }), rd([] { vibeDecoderThread("vibe-decode"); }),
                          rd([] { vibeDecoderLagThread("vibe-ism2"); }), rd([] { vibeBulkThread("vibe-bulk"); }),
                          rd([] { vibeBackgroundFrontThread("vibe-bgfront"); }), rd([] { vibeBackgroundThread("vibe-bgdemod"); }) };
        const char* names[] = { "spectrum", "listener decoders", "their later stage", "bulk HTTP", "background front", "background decoding" };
        for (int i = 0; i < 6; ++i) std::printf("  %-20s %s %d\n", names[i], nm(lad[i].q), lad[i].rel);
        bool same = true, down = true;
        for (int i = 0; i < 6; ++i) same = same && lad[i].q == QOS_CLASS_USER_INITIATED;
        for (int i = 1; i < 6; ++i) down = down && lad[i].rel < lad[i - 1].rel;
        ok(same, "★★★ spectrum and every decoder role in USER_INITIATED (P-core eligible)");
        ok(down, "★★★ the order held inside it: spectrum > listener decoders > later stage > bulk > background front > background");
        ok(lad[5].rel == -15, "★★ background decoding at the class's lowest relative priority (-15)");
        ok(audio > lad[0].q && sendW >= lad[0].q, "★★★ audio and the waterfall send still above every one of them");
    }
    std::printf("\n%s (%d failed)\n", fails ? "FAILED" : "all ok", fails);
    return fails ? 1 : 0;
}
#else
int main() { skip("no thread ranks on this platform"); return 0; }
#endif
