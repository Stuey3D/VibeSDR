// VibeSDR V4 — local-SDR shim JNI.
//
// Stage 1 proved the SDR++ Brown core + RTL-SDR driver build/link into the APK.
// Stage 2 opens an RTL-SDR over a USB file descriptor handed down from Kotlin
// (which owns the Android USB permission flow) and probes it via librtlsdr's
// rtlsdr_open_sys_dev(fd). Later stages add the real localhost UberSDR shim
// (IQ → FFT/SPEC → Opus audio).

#include <jni.h>
#include <climits>
#include <android/log.h>
#include <string>
#include <thread>
#include <vector>
#include <rtl-sdr.h>
#include <cmath>
#include "vibe_airspyhf_fw.h"   // ★ b100 the HF+ R6 rate from the benchmark
#include "decoders/cw_callbook.h"   // ★★ b100 the CW skimmers' known calls
#include "vibe_spot_report.h"   // ★ V12 beta90 PSK Reporter (gridOf, the status line)
#include "vibe_port_names.h"
#include "local_sdr_shim.h"
#include "sdrplay_source.h"   // ★ the RSP's Android USB hand-off
#if VIBE_HAVE_ICOM
#include "icom_audio.h"       // ★★★ the Icom's radio audio, pushed in from AudioRecord (plan Phase 4)
#endif
#include "vibe_usb_recovery.h"   // ★ the gone-radio rules Kotlin reads — see nativeGiveUpOnGoneRadio
#include "vibe_benchmark_dab.h"   // ★ the server benchmark — see nativeRunBenchmark
#include "vibe_benchmark_adsb.h"  // ★ …and its ADS-B rows (CPU only)
#include "vibe_radio_caps.h"      // ★★ V12 what a radio can do — see nativeRadioCapsFor
/* ★★ vibemap::setDir — where this server keeps its map pack. Android has no directory next to the
 *  executable and no /usr, which is what vibe_mapdata.h searches, so the path is set explicitly
 *  from the data dir down in nativeSetAdminPaths.
 *  ✗ I ADDED THAT CALL AND NOT THIS LINE, and the iOS lib build did not catch it because
 *    build_ios.sh does not compile this JNI file at all — so a clean compile there proved nothing
 *    about this one. The Android build is the only thing that compiles it. */
#include "vibe_mapdata.h"
// ★★★ The GPU map (/mapgl/) — the bundle + data dirs and the JNI downloader, wired below.
#include "vibe_mapgl.h"
#include "vibe_adsb_data_update.h"   // V12 ADS-B aircraft data — the weekly update (transport below)
#include <functional>
// ★ The daemon's own country/network lookup, compiled in here too — see the CMakeLists note.
#include "../../../../../vibeserver/geoip.h"
#include "../../../../../vibeserver/asndb.h"
#include "../../../../../vibeserver/radiodns.h"
#include "../../../../../vibeserver/satcat.h"   // ★★ V12 satellite data: the Linux server's own sync policy (transport below)
#include "vibe_sat_engine.h"                     // its validator (parseSats)
#include <atomic>
#include <ctime>
#include <random>
#include "vibe_bands.h"   // the server's own band list, shared with the limiter
#include "vibe_dab_channels.h"   // ★ Band III, for the DAB landing station's block list
#include <cstdio>
#include <cstdlib>
#include <mutex>

#define LOG_TAG "VibeLocalSDR"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ── RadioDNS: the transport the daemon gets from curl, and Android gets from Kotlin ─────────
//
// ★★★ THE WHOLE FEATURE WAS ABSENT HERE, not broken. radiodns.cpp fetches through popen()+curl,
//     which does not exist on Android, so it was compiled into the DAEMON only — and with nothing
//     registering a station-logo handler, /vibeserver/stationlogo answered {} on every phone. The
//     client then fell back to matching on the eight-character RDS name, which is the guessing
//     game RadioDNS exists to replace (Stuart, 2026-08-22).
// ★★ Only the TRANSPORT crosses to Kotlin. The ECC-candidate logic — the part that makes this
//    work for the many stations that never transmit a country — stays in radiodns.cpp, once.
static JavaVM*   g_vm = nullptr;
/** ★★★ CACHED FROM A JAVA THREAD, AND THAT IS THE WHOLE POINT — see jniHttpGet. */
static jclass    g_httpCls = nullptr;
static jmethodID g_httpGet = nullptr;
static jmethodID g_httpStats = nullptr;   // ★★ 12-10 VibeHttp.getStats (PSK Reporter's own totals, streamed)

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    return JNI_VERSION_1_6;
}

/**
 * ★ Called from a NATIVE thread, which the JVM has never seen — so it must attach, and detach
 *   again or the thread leaks a JNI frame for its lifetime.
 *
 * ★★★ AND IT MUST NOT CALL FindClass. A thread attached from native code gets the SYSTEM class
 *     loader, which can see java.* and nothing of ours — so FindClass("com/vibesdr/app/VibeHttp")
 *     threw ClassNotFoundException on every lookup, silently, and RadioDNS returned {} on Android
 *     exactly as it had before the feature was added. Caught by putting the phone on adb and
 *     reading the log during a live query (2026-08-23); nothing about the symptom distinguished it
 *     from "this station is not in RadioDNS".
 *  ★★ THE CODE ARGUED FOR THE BUG IN A COMMENT. The old note here reasoned that looking the class
 *     up per call was better than caching a global ref that might go stale. That trade does not
 *     exist: the class must be resolved on a thread that HAS the app's loader — which is the Java
 *     call into nativeInitRadioDns — and held as a global ref for the native threads that follow.
 */
static std::string jniHttpGet(const std::string& url, const std::string& accept) {
    if (!g_vm) return {};
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return {};
        attached = true;
    }
    std::string out;
    if (g_httpCls && g_httpGet) {
        jstring ju = env->NewStringUTF(url.c_str());
        jstring ja = env->NewStringUTF(accept.c_str());
        if (auto r = (jstring)env->CallStaticObjectMethod(g_httpCls, g_httpGet, ju, ja)) {
            if (const char* c = env->GetStringUTFChars(r, nullptr)) {
                out = c;
                env->ReleaseStringUTFChars(r, c);
            }
            env->DeleteLocalRef(r);
        }
        env->DeleteLocalRef(ju);
        env->DeleteLocalRef(ja);
    }
    // ★★ An exception left pending here would be thrown into whatever Java frame this native
    //    thread next touches — miles from the cause. VibeHttp.get catches its own, so this is a
    //    guard against the next edit rather than a live fault.
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    if (attached) g_vm->DetachCurrentThread();
    return out;
}

// ── GPU map: the High Detail downloader, which is Kotlin because Android has no curl ─────────
//
// ★★★ SAME RULES AS jniHttpGet ABOVE, for the same reasons: the server calls this from its own
//     worker thread, which the JVM has never seen (attach, and detach again), and which carries
//     the SYSTEM class loader (so no FindClass here — the class is cached as a global ref by
//     nativeInit, which is called FROM Kotlin and is handed the class directly).
// ★ The progress function lives on THIS stack frame for the whole blocking call; Kotlin gets its
//   address as an opaque jlong and hands it back through nativeProgress, on this same thread.
static jclass    g_mapglCls = nullptr;
static jmethodID g_mapglDownload = nullptr;

static bool jniMapglDownload(const std::string& url, const std::string& dest,
                             std::function<void(int64_t, int64_t)> progress) {
    if (!g_vm || !g_mapglCls || !g_mapglDownload) {
        LOGE("mapgl download: the JNI downloader was never initialised");
        return false;
    }
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
            LOGE("mapgl download: could not attach the worker thread to the JVM");
            return false;
        }
        attached = true;
    }
    jstring ju = env->NewStringUTF(url.c_str());
    jstring jd = env->NewStringUTF(dest.c_str());
    const jlong handle = (jlong)(intptr_t)&progress;
    jboolean ok = env->CallStaticBooleanMethod(g_mapglCls, g_mapglDownload, ju, jd, handle);
    if (env->ExceptionCheck()) {
        // ★ VibeMapGL.download catches its own; this is the guard against the next edit.
        env->ExceptionDescribe(); env->ExceptionClear();
        LOGE("mapgl download: Java exception — treated as a failed download");
        ok = JNI_FALSE;
    }
    env->DeleteLocalRef(ju);
    env->DeleteLocalRef(jd);
    if (attached) g_vm->DetachCurrentThread();
    return ok == JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeProgress(JNIEnv*, jclass, jlong handle, jlong written, jlong total) {
    auto* fn = reinterpret_cast<std::function<void(int64_t, int64_t)>*>((intptr_t)handle);
    if (fn && *fn) (*fn)((int64_t)written, (int64_t)total);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeInit(JNIEnv* env, jclass cls, jstring jData) {
    if (!g_mapglCls) {
        g_mapglCls = (jclass)env->NewGlobalRef(cls);
        g_mapglDownload = env->GetStaticMethodID(cls, "download", "(Ljava/lang/String;Ljava/lang/String;J)Z");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_mapglDownload = nullptr; }
    }
    const char* d = jData ? env->GetStringUTFChars(jData, nullptr) : nullptr;
    if (d) { vibemapgl::setDataDir(d); env->ReleaseStringUTFChars(jData, d); }
    if (g_mapglDownload) {
        vibemapgl::setDownloader(jniMapglDownload);
        LOGI("mapgl: data dir set, JNI downloader installed");
        // ★★ Lite is a server too: an older installed High Detail pack is replaced by itself, once per process.
        static bool refreshed = false;
        if (!refreshed) { refreshed = true; vibemapgl::refreshOutdated(); }
    } else {
        // ★ No downloader → statusJson reports available:false and the admin page says so
        //   instead of offering a button that cannot work.
        LOGE("mapgl: VibeMapGL.download not found — High Detail download unavailable");
    }
}

// ── ★★ V12 ADS-B aircraft data: the weekly conditional download, through Kotlin (Android has no curl) ─────
// ★ Same JNI rules as jniMapglDownload: the updater's own thread is attached and detached here, and the class is the
//   global ref nativeInit cached (no FindClass on a native thread — it carries the system class loader).
static jmethodID g_adsbFetchIf = nullptr;
static std::string g_adsbUa;

static vibeadsbdata::FetchResult jniAdsbFetch(const std::string& url, const std::string& dest,
                                              const std::string& inm, const std::string& ims) {
    vibeadsbdata::FetchResult r;
    if (!g_vm || !g_mapglCls || !g_adsbFetchIf) { r.error = "no downloader"; return r; }
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { r.error = "could not attach to the JVM"; return r; }
        attached = true;
    }
    jstring a = env->NewStringUTF(url.c_str()), b = env->NewStringUTF(dest.c_str()), c = env->NewStringUTF(inm.c_str()),
            d = env->NewStringUTF(ims.c_str()), e = env->NewStringUTF(g_adsbUa.c_str());
    jstring res = (jstring)env->CallStaticObjectMethod(g_mapglCls, g_adsbFetchIf, a, b, c, d, e);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); res = nullptr; r.error = "Java exception"; }
    if (res) {
        const char* s = env->GetStringUTFChars(res, nullptr);
        std::string line = s ? s : "";
        if (s) env->ReleaseStringUTFChars(res, s);
        env->DeleteLocalRef(res);
        std::vector<std::string> f; size_t o = 0;
        while (f.size() < 3) { const size_t t = line.find('\t', o); if (t == std::string::npos) break; f.push_back(line.substr(o, t - o)); o = t + 1; }
        f.push_back(line.substr(o));
        if (f.size() == 4) { r.status = std::atoi(f[0].c_str()); r.etag = f[1]; r.lastModified = f[2]; r.error = f[3]; }
    }
    env->DeleteLocalRef(a); env->DeleteLocalRef(b); env->DeleteLocalRef(c); env->DeleteLocalRef(d); env->DeleteLocalRef(e);
    if (attached) g_vm->DetachCurrentThread();
    return r;
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeInitAdsb(JNIEnv* env, jclass cls, jstring jData, jstring jImages, jstring jUa) {
    if (!g_mapglCls) g_mapglCls = (jclass)env->NewGlobalRef(cls);
    if (!g_adsbFetchIf) {
        g_adsbFetchIf = env->GetStaticMethodID(cls, "fetchIf",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_adsbFetchIf = nullptr; }
    }
    auto str = [&](jstring j) { std::string o; if (j) { const char* c = env->GetStringUTFChars(j, nullptr); if (c) { o = c; env->ReleaseStringUTFChars(j, c); } } return o; };
    const std::string data = str(jData), images = str(jImages);
    g_adsbUa = str(jUa);
    vibeadsbdata::Updater::get().setDir(data);
    vibeadsbdata::Db::images().setDir(images);
    vibeadsbdata::Updater::get().setUserAgent(g_adsbUa);
    if (g_adsbFetchIf) vibeadsbdata::Updater::get().setFetcher(jniAdsbFetch);
    else LOGE("adsb data: VibeMapGL.fetchIf not found — the weekly aircraft-data update is unavailable");
    vibeadsbdata::Updater::get().start();
    // ★ V12 balloons: Horus payload names beside the aircraft data, fetched the same way (vibe_horus_names.h)
    { const size_t sl = data.find_last_of('/'); vibe::LocalSdrShim::setHorusNamesDir((sl == std::string::npos ? data : data.substr(0, sl)) + "/horus"); }
    LOGI("adsb data: %s (images %s)", data.c_str(), images.c_str());
}

// ── ★★ V12 SATELLITE DATA: vibesdr.net's sats.json for the phone's own server (and Lite) ─────────────────────────────
// ★★★ THE LINUX SERVER'S OWN POLICY, NOT A COPY: vibeserver/satcat.cpp (daily, jittered, conditional, the ≥ 15-min holds,
//     one fetch per machine, the copy kept on disk so a restart does not refetch, THE ON-OPEN FETCH of SATELLITE MODE
//     item 9). Only the transport crosses to Kotlin (Android has no curl): VibeMapGL.fetchSats, the class cached as
//     a global ref by nativeInitAdsb / nativeInit (same JNI rules as jniAdsbFetch above). Never CelesTrak.
static jmethodID g_satFetch = nullptr;
static std::string g_satUa;

static void jniSatFetch(const vssat::Request& rq, vssat::Response& rs) {
    rs = vssat::Response{};
    if (!g_vm || !g_mapglCls || !g_satFetch) { rs.msg = "no downloader"; return; }
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { rs.msg = "could not attach to the JVM"; return; }
        attached = true;
    }
    jstring a = env->NewStringUTF(rq.url.c_str()), b = env->NewStringUTF(rq.dest.c_str()), c = env->NewStringUTF(rq.ifNoneMatch.c_str()),
            d = env->NewStringUTF(rq.ifModifiedSince.c_str()), e = env->NewStringUTF(g_satUa.c_str());
    jstring res = (jstring)env->CallStaticObjectMethod(g_mapglCls, g_satFetch, a, b, c, d, e);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); res = nullptr; rs.msg = "Java exception"; }
    if (res) {
        const char* s = env->GetStringUTFChars(res, nullptr);
        std::string line = s ? s : "";
        if (s) env->ReleaseStringUTFChars(res, s);
        env->DeleteLocalRef(res);
        // "status\tetag\tlast-modified\tretry-after\terror"
        std::vector<std::string> f; size_t o = 0;
        while (f.size() < 4) { const size_t t = line.find('\t', o); if (t == std::string::npos) break; f.push_back(line.substr(o, t - o)); o = t + 1; }
        f.push_back(line.substr(o));
        if (f.size() == 5) {
            rs.code = std::atoi(f[0].c_str()); rs.etag = f[1]; rs.lastModified = f[2];
            rs.retryAfter = vssat::parseRetryAfter(f[3], std::time(nullptr)); rs.msg = f[4];
        }
    }
    env->DeleteLocalRef(a); env->DeleteLocalRef(b); env->DeleteLocalRef(c); env->DeleteLocalRef(d); env->DeleteLocalRef(e);
    if (attached) g_vm->DetachCurrentThread();
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeInitSats(JNIEnv* env, jclass cls, jstring jDir, jstring jUa) {
    if (!g_mapglCls) g_mapglCls = (jclass)env->NewGlobalRef(cls);
    if (!g_satFetch) {
        g_satFetch = env->GetStaticMethodID(cls, "fetchSats",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_satFetch = nullptr; }
    }
    auto str = [&](jstring j) { std::string o; if (j) { const char* c = env->GetStringUTFChars(j, nullptr); if (c) { o = c; env->ReleaseStringUTFChars(j, c); } } return o; };
    const std::string dir = str(jDir);
    g_satUa = str(jUa);
    if (dir.empty() || !g_satFetch) { LOGE("satellite data: no %s — this server gets no orbit data", dir.empty() ? "data dir" : "VibeMapGL.fetchSats"); return; }
    vssat::setDir(dir);
    vssat::setFetcher(jniSatFetch);
    vssat::setPublisher([](const std::string& json) { vibe::LocalSdrShim::satLoadSats(json); });
    vssat::setValidator([](const std::string& body, std::string& err) {
        std::vector<vibe::sat::SatDef> d; std::vector<vibe::sat::Elements> e; std::vector<bool> h; vibe::sat::SatsMeta m;
        return vibe::sat::parseSats(body, d, e, h, m, err);
    });
    // ★ once per process: the copy published at once (any age — the engine shows how old), then the runner
    static std::atomic<bool> loaded{false};
    if (!loaded.exchange(true) && vssat::loadFromCache() > 0) LOGI("satellite data: from this phone's copy");
    vibe::LocalSdrShim::setSatSupplyNote(vssat::listenerNote());
    vibe::LocalSdrShim::setSatSupplyHooks([] { return vssat::lastSynced(); }, [] { return vssat::fetching(); }, [] { return vssat::kick(); });
    // ★★ b101 a phone server with no internet takes the same sats.json from a listener on its home network
    vibe::LocalSdrShim::setSatGivenHook([](const std::string& b, std::string& why) { return vssat::acceptFromListener(b, why); });
    vssat::RunnerHooks h;
    h.wanted = [] { return vibe::LocalSdrShim::satWanted(); };
    h.note = [](const std::string& n) { vibe::LocalSdrShim::setSatSupplyNote(n); };
    h.log = [](const std::string& l) { LOGI("%s", l.c_str()); };
    // ★ 30–330 s first (a fleet of phones restarted by an update does not ask together) — or at once on SATELLITE's open
    vssat::startDaily(std::move(h), 30 + (int)(std::random_device{}() % 300));
    LOGI("satellite data: %s/sat (vibesdr.net, daily + on open)", dir.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeSetBundleDir(JNIEnv* env, jclass, jstring jDir) {
    const char* d = jDir ? env->GetStringUTFChars(jDir, nullptr) : nullptr;
    if (!d) return;
    vibemapgl::setBundleDir(d);
    LOGI("mapgl: bundle dir %s", d);
    env->ReleaseStringUTFChars(jDir, d);
}

/* ★★★ beta96: a big pack served straight out of the APK (vibe_mapgl.h setBundleSlice) — VibeMapGL.kt passes the APK
 *  file and the stored entry's offset/length (AssetFileDescriptor). Returns "" when accepted, else why not (the
 *  caller then unpacks that file as before). */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeMapGL_nativeSetBundleSlice(JNIEnv* env, jclass, jstring jRel, jstring jPath,
                                                   jlong offset, jlong length) {
    auto str = [env](jstring j) {
        std::string s;
        if (!j) return s;
        const char* c = env->GetStringUTFChars(j, nullptr);
        if (c) { s = c; env->ReleaseStringUTFChars(j, c); }
        return s;
    };
    const std::string rel = str(jRel), path = str(jPath);
    std::string why;
    if (vibemapgl::setBundleSlice(rel, path, (int64_t)offset, (int64_t)length, &why)) {
        LOGI("mapgl: %s served from %s @%lld+%lld", rel.c_str(), path.c_str(), (long long)offset, (long long)length);
        why.clear();
    } else {
        LOGE("mapgl: %s cannot be served from the APK — %s", rel.c_str(), why.c_str());
        if (why.empty()) why = "refused";
    }
    return env->NewStringUTF(why.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeInitRadioDns(JNIEnv* env, jobject /*thiz*/,
                                                    jstring jDir, jstring jIso) {
    const char* d = jDir ? env->GetStringUTFChars(jDir, nullptr) : nullptr;
    const char* i = jIso ? env->GetStringUTFChars(jIso, nullptr) : nullptr;
    const std::string dir = d ? d : "";
    const std::string iso = i ? i : "";
    if (d) env->ReleaseStringUTFChars(jDir, d);
    if (i) env->ReleaseStringUTFChars(jIso, i);

    if (!dir.empty()) vsradiodns::setDir(dir);

    // ★★★ RESOLVE THE TRANSPORT CLASS HERE, ON A JAVA THREAD. This call came FROM Kotlin, so the
    //     app's class loader is on the stack and FindClass can see our classes. Held as a global
    //     ref for the native threads that do the actual lookups, which cannot resolve it at all.
    //  ★ A failure is reported rather than swallowed: without this the lookup silently returns
    //    nothing for ever, and "no logo" is indistinguishable from "not in RadioDNS".
    if (!g_httpCls) {
        if (jclass cls = env->FindClass("com/vibesdr/app/VibeHttp")) {
            g_httpCls = (jclass)env->NewGlobalRef(cls);
            g_httpGet = env->GetStaticMethodID(
                cls, "get", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
            g_httpStats = env->GetStaticMethodID(cls, "getStats", "(Ljava/lang/String;I)Ljava/lang/String;");
            env->DeleteLocalRef(cls);
        }
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    }
    if (!g_httpCls || !g_httpGet) {
        LOGE("RadioDNS NOT started — VibeHttp could not be resolved; station logos stay off");
        return;
    }
    vsradiodns::setFetcher(jniHttpGet);
    // ★★ THE SAME CALL THE DAEMON MAKES, deliberately — logoForAuto, not logoFor. Depending on a
    //    configured country outright is what made this silently do nothing on a server that had
    //    none; the country is a hint, tried first, with the other candidates behind it.
    vibe::LocalSdrShim::setStationLogoHandler(
        [iso](const std::string& pi, const std::string& ecc, double hz) -> std::string {
            return vsradiodns::logoForAuto(pi, ecc, hz, iso);
        });
    /* ★ And the DAB form — by ECC/EId/SId/SCIdS. Without this the phone answered {} to every
     *  /vibeserver/dablogo and the web client fell back to name-search artwork while the Pi,
     *  which registers both in main.cpp, showed the broadcaster's own (Stuart, 2026-09-07). */
    vibe::LocalSdrShim::setDabLogoHandler(
        [](const std::string& ecc, const std::string& eid, const std::string& sid, int scids) -> std::string {
            return vsradiodns::logoForDab(ecc, eid, sid, scids);
        });
    LOGI("RadioDNS ready (station logos from the broadcaster; country hint '%s')",
         iso.empty() ? "none" : iso.c_str());
}

static const char* tunerName(enum rtlsdr_tuner t) {
    switch (t) {
        case RTLSDR_TUNER_E4000:  return "E4000";
        case RTLSDR_TUNER_FC0012: return "FC0012";
        case RTLSDR_TUNER_FC0013: return "FC0013";
        case RTLSDR_TUNER_FC2580: return "FC2580";
        case RTLSDR_TUNER_R820T:  return "R820T";
        case RTLSDR_TUNER_R828D:  return "R828D";
        default:                  return "unknown";
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeHello(JNIEnv* env, jobject /*thiz*/) {
    LOGI("native shim loaded (SDR++ Brown core + librtlsdr linked)");
    return env->NewStringUTF("VibeSDR local-SDR shim: SDR++ Brown core + rtl_sdr linked");
}

// Open an RTL-SDR from a USB fd (owned by the Kotlin UsbDeviceConnection) and
// return a human-readable description. Returns a string starting with "ERROR:"
// on failure. The fd stays owned by Kotlin; we close only the rtlsdr handle.
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeProbeRtl(JNIEnv* env, jobject /*thiz*/,
                                                 jint fd, jint vid, jint pid) {
    LOGI("probing RTL-SDR: fd=%d vid=0x%04x pid=0x%04x", fd, vid, pid);

    rtlsdr_dev_t* dev = nullptr;
    int ret = rtlsdr_open_sys_dev(&dev, (intptr_t)fd);
    if (ret != 0 || dev == nullptr) {
        LOGE("rtlsdr_open_sys_dev failed: %d", ret);
        std::string err = "ERROR: rtlsdr_open_sys_dev failed (" + std::to_string(ret) + ")";
        return env->NewStringUTF(err.c_str());
    }

    enum rtlsdr_tuner tuner = rtlsdr_get_tuner_type(dev);

    char manufact[256] = {0}, product[256] = {0}, serial[256] = {0};
    rtlsdr_get_usb_strings(dev, manufact, product, serial);

    std::string desc = std::string("RTL-SDR opened: ")
        + (manufact[0] ? manufact : "?") + " "
        + (product[0]  ? product  : "?")
        + " [sn:" + (serial[0] ? serial : "?") + "]"
        + " tuner=" + tunerName(tuner);
    LOGI("%s", desc.c_str());

    rtlsdr_close(dev);
    return env->NewStringUTF(desc.c_str());
}

// ── ★★★ REMOTE ACCESS TO SERVER SETTINGS (beta88) — the /setup page for the phone's server ─────────────────────────
// The owner's switch (VibeRemoteSetup.kt). On: the shim's GET/POST /vibeserver/config get handlers — the SAME route,
// admin gate, lockout and nonce + HMAC challenge the Linux /setup page uses — and /setup is served. Off: no handlers (the
// route answers 501 as it always has on a phone) and /setup is not served. The handlers only TRANSLATE (vibe_android_setup.h);
// the settings themselves live in Kotlin, in the server's process, reached by the two static upcalls cached here.
// ★ Same JNI rules as the downloaders above: the class is cached from a Java thread (this call), never FindClass'd on the
//   shim's HTTP thread, and that thread attaches and detaches around each upcall.
#include "vibe_android_setup.h"
static jclass    g_rsCls = nullptr;
static jmethodID g_rsGet = nullptr;
static jmethodID g_rsSet = nullptr;
static std::atomic<bool> g_remoteSetupOn{false};

static std::string jniRemoteGet() {
    if (!g_vm || !g_rsCls || !g_rsGet) return {};
    JNIEnv* env = nullptr; bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return {};
        attached = true;
    }
    std::string out;
    if (auto r = (jstring)env->CallStaticObjectMethod(g_rsCls, g_rsGet)) {
        if (const char* c = env->GetStringUTFChars(r, nullptr)) { out = c; env->ReleaseStringUTFChars(r, c); }
        env->DeleteLocalRef(r);
    }
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); out.clear(); }
    if (attached) g_vm->DetachCurrentThread();
    return out;
}

static std::string jniRemoteSet(const std::string& patch, bool restart) {
    if (!g_vm || !g_rsCls || !g_rsSet) return "the phone is not ready to take settings";
    JNIEnv* env = nullptr; bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return "could not attach to the JVM";
        attached = true;
    }
    std::string out = "the settings could not be saved";
    jstring jp = env->NewStringUTF(patch.c_str());
    if (auto r = (jstring)env->CallStaticObjectMethod(g_rsCls, g_rsSet, jp, restart ? JNI_TRUE : JNI_FALSE)) {
        if (const char* c = env->GetStringUTFChars(r, nullptr)) { out = c; env->ReleaseStringUTFChars(r, c); }
        env->DeleteLocalRef(r);
    }
    env->DeleteLocalRef(jp);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); out = "the phone could not save the settings"; }
    if (attached) g_vm->DetachCurrentThread();
    return out;
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeRemoteSetup_nativeEnable(JNIEnv* env, jclass cls, jboolean on) {
    if (!g_rsCls) {
        g_rsCls = (jclass)env->NewGlobalRef(cls);
        g_rsGet = env->GetStaticMethodID(cls, "configGetRaw", "()Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_rsGet = nullptr; }
        g_rsSet = env->GetStaticMethodID(cls, "configSetPatch", "(Ljava/lang/String;Z)Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_rsSet = nullptr; }
    }
    const bool want = on == JNI_TRUE && g_rsGet && g_rsSet;
    g_remoteSetupOn.store(want);
    if (want) {
        vibe::LocalSdrShim::setConfigHandlers(
            []() -> std::string {
                std::string page = vibe::androidsetup::pageConfig(jniRemoteGet());
                // ★★ V12 beta90 the PSK Reporter status line (this one process's), as the Linux page gets it
                if (const auto at = page.rfind('}'); !page.empty() && at != std::string::npos)
                    page.insert(at, ",\"spotReportStatus\":" + vibe::spotreport::Reporter::shared().statusJson());
                return page.empty() ? std::string("{\"configured\":true,\"host\":\"android\",\"radios\":[]}") : page;
            },
            [](const std::string& body, std::string& err) -> bool {
                std::string patch; bool restart = false;
                // ★ The current settings + device + radio: the patch reads only the controls THIS phone and radio offer.
                if (!vibe::androidsetup::settingsPatch(body, jniRemoteGet(), patch, restart, err)) return false;
                const std::string why = jniRemoteSet(patch, restart);
                if (!why.empty()) { err = why; return false; }
                return true;
            });
        vibe::LocalSdrShim::setNativeSetup(false);   // ★ /setup is served while the switch is on
        LOGI("remote access to server settings: ON (/setup and /vibeserver/config, admin password required)");
    } else {
        vibe::LocalSdrShim::setConfigHandlers(nullptr, nullptr);
        vibe::LocalSdrShim::setNativeSetup(true);
        LOGI("remote access to server settings: off");
    }
}

// ── ★★★ beta96 "SET UP ON ANOTHER DEVICE" — FIRST-TIME SETUP ONLY (vibe_setup_code.h) ─────────────────────────────
// The screen showing the code reaches these through VibeServerOps ("setupCode.*"); the page's "set the first admin
// password" reaches Kotlin through the handler registered here (VibeRemoteSetup.setupPasswordSet — stores it, puts it in
// force, and switches remote access to /setup ON, which is the point of it).
static jmethodID g_rsPw = nullptr;
static jmethodID g_rsFin = nullptr;
static jclass    g_rsPwCls = nullptr;
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeRemoteSetup_nativeSetupInit(JNIEnv* env, jclass cls) {
    if (!g_rsPwCls) {
        g_rsPwCls = (jclass)env->NewGlobalRef(cls);
        g_rsPw = env->GetStaticMethodID(cls, "setupPasswordSet", "(Ljava/lang/String;)Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_rsPw = nullptr; }
        g_rsFin = env->GetStaticMethodID(cls, "setupFinish", "(Z)Ljava/lang/String;");
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); g_rsFin = nullptr; }
    }
    if (g_rsFin) vibe::LocalSdrShim::setSetupFinishHandler([](bool remote) -> std::string {
        if (!g_vm || !g_rsPwCls || !g_rsFin) return "";
        JNIEnv* e = nullptr; bool attached = false;
        if (g_vm->GetEnv((void**)&e, JNI_VERSION_1_6) != JNI_OK) {
            if (g_vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return "";
            attached = true;
        }
        std::string out;
        if (auto r = (jstring)e->CallStaticObjectMethod(g_rsPwCls, g_rsFin, remote ? JNI_TRUE : JNI_FALSE)) {
            if (const char* c = e->GetStringUTFChars(r, nullptr)) { out = c; e->ReleaseStringUTFChars(r, c); }
            e->DeleteLocalRef(r);
        }
        if (e->ExceptionCheck()) { e->ExceptionClear(); out.clear(); }
        if (attached) g_vm->DetachCurrentThread();
        for (auto& ch : out) if (ch == '"' || ch == '\\') ch = '\'';
        return out;
    });
    if (!g_rsPw) return;
    vibe::LocalSdrShim::setSetupPasswordHandler([](const std::string& pw) -> std::string {
        if (!g_vm || !g_rsPwCls || !g_rsPw) return "the phone is not ready";
        JNIEnv* e = nullptr; bool attached = false;
        if (g_vm->GetEnv((void**)&e, JNI_VERSION_1_6) != JNI_OK) {
            if (g_vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return "could not attach to the JVM";
            attached = true;
        }
        std::string out = "the password could not be stored";
        jstring jp = e->NewStringUTF(pw.c_str());
        if (auto r = (jstring)e->CallStaticObjectMethod(g_rsPwCls, g_rsPw, jp)) {
            if (const char* c = e->GetStringUTFChars(r, nullptr)) { out = c; e->ReleaseStringUTFChars(r, c); }
            e->DeleteLocalRef(r);
        }
        e->DeleteLocalRef(jp);
        if (e->ExceptionCheck()) { e->ExceptionClear(); out = "the phone could not store the password"; }
        if (attached) g_vm->DetachCurrentThread();
        return out;
    });
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetupCodeIssue(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::setupCodeIssue().c_str());
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetupCodeCancel(JNIEnv*, jobject) { vibe::LocalSdrShim::setupCodeCancel(); }
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetupCodeState(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::setupCodeState().c_str());
}

// Start the local-SDR spectrum pipeline + localhost UberSDR server.
// Returns the bound TCP port (>0), or -1 on failure (check logcat).
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartSpectrum(
        JNIEnv* env, jobject /*thiz*/, jint fd, jint vid, jint pid,
        jdouble centerFreq, jdouble sampleRate, jint gainTenthDb,
        jint fftSize, jdouble fftRate, jstring mode) {
    const char* modeC = mode ? env->GetStringUTFChars(mode, nullptr) : "";
    std::string modeS = modeC ? modeC : "";
    if (mode && modeC) env->ReleaseStringUTFChars(mode, modeC);
    // ★★★ ANDROID CONFIGURES ITSELF IN THE APP, so it must never serve the first-run WIZARD. The
    //     flag for exactly this has existed since the wizard was written and was NEVER WIRED UP
    //     here — so `configured` stayed false for ever on a phone and GET / answered with the
    //     setup page instead of the receiver. A browser could not reach the client at all
    //     (Stuart, 2026-08-17, on the Moto).
    // ★★ Set on the START path rather than at load: it is a statement about how THIS server was
    //    configured, and the phone's server is always configured by the screen that starts it.
    // ★ setConfigured too, so /vibeserver.json tells the truth about itself — the daemon sets both
    //   from its config file, and a phone had no equivalent.
    // ★★ beta88: …unless the owner switched on remote access to the server's settings, which serves /setup (see above).
    vibe::LocalSdrShim::setNativeSetup(!g_remoteSetupOn.load());
    vibe::LocalSdrShim::setConfigured(true);
    std::string err;
    int port = vibe::LocalSdrShim::instance().start(
        fd, vid, pid, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, modeS, err);
    if (port < 0) LOGE("startSpectrum failed: %s", err.c_str());
    return port;
}

// RTL-TCP: IQ from an rtl_tcp server (host:port) instead of a USB fd. Same return
// contract as nativeStartSpectrum (bound localhost port, or -1).
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartTcp(
        JNIEnv* env, jobject /*thiz*/, jstring host, jint port,
        jdouble centerFreq, jdouble sampleRate, jint gainTenthDb,
        jint fftSize, jdouble fftRate, jstring mode) {
    // ★ Same as nativeStartSpectrum: a phone is always configured by the app that starts it, so
    //   the first-run wizard must never be served here either. See the note there.
    vibe::LocalSdrShim::setNativeSetup(true);
    vibe::LocalSdrShim::setConfigured(true);
    const char* hostC = host ? env->GetStringUTFChars(host, nullptr) : "";
    std::string hostS = hostC ? hostC : "";
    if (host && hostC) env->ReleaseStringUTFChars(host, hostC);
    const char* modeC = mode ? env->GetStringUTFChars(mode, nullptr) : "";
    std::string modeS = modeC ? modeC : "";
    if (mode && modeC) env->ReleaseStringUTFChars(mode, modeC);
    std::string err;
    int bound = vibe::LocalSdrShim::instance().startTcp(
        hostS, port, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, modeS, err);
    if (bound < 0) LOGE("startTcp failed: %s", err.c_str());
    return bound;
}

// SpyServer: IQ from a SpyServer-compatible server. Same return contract as
// nativeStartTcp (bound localhost port, or -1).
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartSpyServer(
        JNIEnv* env, jobject /*thiz*/, jstring host, jint port,
        jdouble centerFreq, jdouble sampleRate, jint gainTenthDb,
        jint fftSize, jdouble fftRate, jstring mode) {
    // ★ Same as nativeStartSpectrum: a phone is always configured by the app that starts it, so
    //   the first-run wizard must never be served here either. See the note there.
    vibe::LocalSdrShim::setNativeSetup(true);
    vibe::LocalSdrShim::setConfigured(true);
    const char* hostC = host ? env->GetStringUTFChars(host, nullptr) : "";
    std::string hostS = hostC ? hostC : "";
    if (host && hostC) env->ReleaseStringUTFChars(host, hostC);
    const char* modeC = mode ? env->GetStringUTFChars(mode, nullptr) : "";
    std::string modeS = modeC ? modeC : "";
    if (mode && modeC) env->ReleaseStringUTFChars(mode, modeC);
    std::string err;
    int bound = vibe::LocalSdrShim::instance().startSpyServer(
        hostS, port, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, modeS, err);
    if (bound < 0) LOGE("startSpyServer failed: %s", err.c_str());
    return bound;
}

// VibeServer: bind the shim's WS server to the LAN. Must be called BEFORE
// nativeStartSpectrum. Off by default — it exposes a tuning-control channel.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetServeOnLan(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setServeOnLan(on);
}

// VibeServer PIN. Empty secret = open access (no PIN). Call BEFORE start().
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerAuth(JNIEnv* env, jobject, jstring secret) {
    const char* s = secret ? env->GetStringUTFChars(secret, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerAuth(s ? s : "");
    if (secret && s) env->ReleaseStringUTFChars(secret, s);
}

// ★ ADMIN PASSWORD — a second secret, gating CONTROL rather than ACCESS. The PIN decides who
// may LISTEN; this decides who may touch bias-T, direct sampling and calibration. Independent
// of the PIN on purpose: a public receiver can be open to every listener and still refuse a
// visitor putting DC on the feedline. Empty = nothing is protected.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerAdminSecret(JNIEnv* env, jobject, jstring secret) {
    const char* s = secret ? env->GetStringUTFChars(secret, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerAdminSecret(s ? s : "");
    if (secret && s) env->ReleaseStringUTFChars(secret, s);
}

// Uncompressed audio policy: 0 = off, 1 = listener's choice, 2 = compatibility fallback only.
// ★ Loopback is outside this setting entirely — it rations the owner's UPLINK, and 127.0.0.1
// does not touch it.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerUncompressedAudio(JNIEnv*, jobject, jint mode) {
    vibe::LocalSdrShim::setVibeServerUncompressedAudio((int)mode);
}

// Per-listener time limit, minutes. 0 = unlimited. Loopback and admin sessions exempt.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerSessionLimit(JNIEnv*, jobject, jint minutes) {
    vibe::LocalSdrShim::setVibeServerSessionLimit((int)minutes);
}

// ★★★ THE ANDROID SERVER IS THE SAME SERVER, ONE RADIO AT A TIME (Stuart, 2026-08-19:
//     "functionally identical to the main server app just with only one radio at a time and the
//     setup done on the phone rather than a web gui/tui"). Everything below already existed on the
//     shim and was reachable ONLY from vibeserver/main.cpp — so the engine on the phone supported
//     it and nothing could ask for it. These are the bindings that close that gap.
// ★ Not bound as setters here: the SDRplay controls (rfNotch, dabNotch, IF gain reduction, LNA state).
//   Since 2026-10-22 an RSP IS driven from a phone (OpenRSP embedded, below), and those controls reach it the
//   way they reach every RSP server: the listener's `rsp_control` over the server's own socket, gated by the
//   radio's hwinfo — not a second, phone-only path.

// ★★★ THE SDRplay RSP ON ANDROID (OpenRSP embedded; docs/OPENRSP-BUNDLE-PLAN.md §5.3). The app owns the USB
//     device and hands the fd on; OpenRSP's in-process service uploads the firmware and claims the receiver.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRspSetFirmwareDir(JNIEnv* env, jobject, jstring dir) {
    const char* c = env->GetStringUTFChars(dir, nullptr);
    vibe::SdrplaySource::androidSetFirmwareDir(c ? c : "");
    if (c) env->ReleaseStringUTFChars(dir, c);
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRspSupported(JNIEnv*, jobject) {
    return vibe::SdrplaySource::androidSupported() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRspAttach(JNIEnv* env, jobject, jint fd, jstring name) {
    const char* c = env->GetStringUTFChars(name, nullptr);
    const int r = vibe::SdrplaySource::androidAttach((int)fd, c ? c : "");
    if (c) env->ReleaseStringUTFChars(name, c);
    return (jint)r;
}
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRspDetach(JNIEnv* env, jobject, jstring name) {
    const char* c = env->GetStringUTFChars(name, nullptr);
    const int r = vibe::SdrplaySource::androidDetach(c ? c : "");
    if (c) env->ReleaseStringUTFChars(name, c);
    return (jint)r;
}

// The limit is a GUARANTEE rather than a deadline — kept past its time until somebody waits.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerSessionLimitSoft(JNIEnv*, jobject, jboolean soft) {
    vibe::LocalSdrShim::instance().setSessionLimitSoft(soft == JNI_TRUE);
}

// ★★ Ask before tuning on a shared dial — see vibe_tune_etiquette.h.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerAskBeforeTuning(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setAskBeforeTuning(on == JNI_TRUE);
}

// Minutes of asking for nothing before a listener is prompted and then released. 0 = off.
// ★ The shim clamps to its 15-minute floor; this passes what the owner typed.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerIdleKick(JNIEnv*, jobject, jint minutes) {
    vibe::LocalSdrShim::instance().setIdleKickMinutes((int)minutes);
}

// What is bolted to this radio, and the owner's standing message for the landing screen.
// ★ One call for all four: they are set together at start-up and a half-applied set (an aerial
//   with no message, a link with no label) is a state nothing wants to reason about.
/* ★★★ THE EXTERNAL ANTENNA SWITCH (2026-10-09) — Lite and the app's server mode reach the same shim code the Linux daemon
 *  uses: the switch (JSON), the per-band aerial list (names) and the owner's lock; and the LAN search for the screen. */
static std::string jstr(JNIEnv* env, jstring j) {
    if (!j) return std::string();
    const char* c = env->GetStringUTFChars(j, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(j, c);
    return out;
}

// ★★★ ICOM, RECEIVE ONLY, ON ANDROID (docs/ICOM-SUPPORT-PLAN.md Phase 4). The app owns the radio's USB device and its
//     audio: it sets the owner's Icom settings here, then calls the ordinary nativeStartSpectrum with the CP210x's fd
//     (start() routes it to startIcom), and pushes AudioRecord's blocks in through nativeIcomPushPcm.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetIcomNext(JNIEnv* env, jobject, jint baud, jint civAddr, jboolean ownerLock,
                                                   jboolean rfOpen, jint scopeSpeed, jstring serial, jboolean powerOn,
                                                   jboolean autoOff, jint offDelayMin) {
    vibe::LocalSdrShim::IcomStart o;
    o.baud = baud > 0 ? (int)baud : 115200;
    o.civAddr = civAddr > 0 && civAddr < 0xE0 ? (int)civAddr : 0;
    o.ownerLock = ownerLock == JNI_TRUE;
    o.rfOpen = rfOpen == JNI_TRUE;
    o.powerOn = powerOn == JNI_TRUE;   // ★ "Power on the radio over CI-V" — the same option as Linux's icomPowerOn
    o.autoOff = autoOff == JNI_TRUE;   // ★ "Automatically power off the radio when not in use" (icomAutoOff)
    o.offDelayMin = (int)offDelayMin;  // ★ "How long after the last user leaves" (icomOffDelayMin) — validated by startIcom
    o.scopeSpeed = scopeSpeed >= 0 && scopeSpeed <= 2 ? (int)scopeSpeed : 0;
    o.modelHint = jstr(env, serial);
    vibe::LocalSdrShim::setIcomNext(o);
}
/** ★ One AudioRecord block (interleaved int16 at `rate`) — dropped unless an Icom's push source is live. Called on
 *  the app's capture thread at audio priority; a direct ByteBuffer, so nothing is copied on the way in. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeIcomPushPcm(JNIEnv* env, jobject, jobject buf, jint frames, jint channels, jint rate) {
#if VIBE_HAVE_ICOM
    auto* p = buf ? (const int16_t*)env->GetDirectBufferAddress(buf) : nullptr;
    const jlong cap = buf ? env->GetDirectBufferCapacity(buf) : 0;
    if (!p || frames <= 0 || channels < 1 || (jlong)frames * channels * 2 > cap) return;
    icom::pushPcm(p, (int)frames, (int)channels, (int)rate);
#else
    (void)env; (void)buf; (void)frames; (void)channels; (void)rate;
#endif
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeIcomAudioState(JNIEnv* env, jobject, jstring describe, jstring problem) {
#if VIBE_HAVE_ICOM
    icom::setPushState(jstr(env, describe), jstr(env, problem));
#else
    (void)env; (void)describe; (void)problem;
#endif
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeIcomAudioWanted(JNIEnv*, jobject) {
#if VIBE_HAVE_ICOM
    return icom::pushWanted() ? JNI_TRUE : JNI_FALSE;
#else
    return JNI_FALSE;
#endif
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeIcomFacts(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::instance().icomFactsJson().c_str());
}

// ★★ b104 A TEF6686 ON ANDROID (tef_source.h): the owner's TEF settings for the next nativeStartSpectrum of the TEF's
//    USB serial chip (start() routes CH340/CH9102/ESP32-USB ids to startTef). Its line-in arrives through the SAME push
//    source as an Icom's audio (nativeIcomPushPcm — stereo here), so nothing else is new on this side.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetTefNext(JNIEnv*, jobject, jint deemphUs, jint agc, jboolean ownerLock) {
    vibe::LocalSdrShim::TefStart o;
    o.deemphUs = deemphUs == 75 ? 75 : deemphUs == 0 ? 0 : 50;
    o.agc = agc >= 0 && agc <= 3 ? (int)agc : -1;
    o.ownerLock = ownerLock == JNI_TRUE;
    vibe::LocalSdrShim::setTefNext(o);
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeTefFacts(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::instance().tefFactsJson().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAntennaSwitch(JNIEnv* env, jobject, jstring json, jstring map, jboolean locked) {
    vibe::LocalSdrShim::instance().setRspAntennaMap(jstr(env, map));
    vibe::LocalSdrShim::instance().setAntennaLocked(locked == JNI_TRUE);
    vibe::LocalSdrShim::instance().setAntennaSwitch(jstr(env, json));
}
/* ★ What the aerial covers and which filters are fitted (2026-10-09) — Android never called setAntennaBands, so Lite and
 *  the app's server mode could not tell a listener "FM band-stop filter fitted". */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAntennaBands(JNIEnv* env, jobject, jstring ranges, jstring filters) {
    vibe::LocalSdrShim::instance().setAntennaBands(jstr(env, ranges), jstr(env, filters));
}
/* ★ V12 the owner's names for the radio's own antenna PORTS (vibe_port_names.h) — Lite and the app's server mode, the same
 *  setter main.cpp calls; cleaned and bounded inside it, and every listener's selector re-reads hwinfo. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAntennaPortNames(JNIEnv* env, jobject, jstring json) {
    vibe::LocalSdrShim::instance().setAntennaPortNames(jstr(env, json));
}
/* ★ b101 each port's coverage + preference + "Switch aerial automatically by band" (vibe_antenna_ports.h) — the same setter
 *  main.cpp calls; normalised inside it. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAntennaPorts(JNIEnv* env, jobject, jstring json) {
    vibe::LocalSdrShim::instance().setAntennaPorts(jstr(env, json));
}
/** ★ V12 the running radio's hwinfo `radio` object (radioCapsJson) — "" when nothing is served. The server screen reads
 *  its `antennas` (the ports to name) from here: the app knows no radio's ports of its own. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRadioCaps(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::instance().radioCapsJson().c_str());
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeAntSwitchSearch(JNIEnv* env, jobject, jstring host, jint port) {
    const std::string j = vibe::LocalSdrShim::antSwitchSearch(jstr(env, host), int(port), 3000);
    return env->NewStringUTF(j.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLandingInfo(JNIEnv* env, jobject,
        jstring antenna, jstring icon, jstring message, jstring linkUrl, jstring linkLabel) {
    auto str = [&](jstring j) -> std::string {
        if (!j) return std::string();
        const char* c = env->GetStringUTFChars(j, nullptr);
        std::string out = c ? c : "";
        if (c) env->ReleaseStringUTFChars(j, c);
        return out;
    };
    const std::string ant = str(antenna);
    vibe::LocalSdrShim::instance().setAntennaIcon(str(icon));
    // ★ The URL is scheme-checked inside setLandingInfo — the shim keeps its own copy of that test
    //   precisely because this path exists and cannot reach vsconfig. See vsSafeLinkUrl.
    vibe::LocalSdrShim::instance().setLandingInfo(ant, str(message), str(linkUrl), str(linkLabel));
}

// ★★ THE CAPTURED WINDOW, which is what makes shared listening possible at all: every listener
//    gets a slice of ONE window, so the centre must not move. On the phone the centre has always
//    been wherever the landing frequency was — fine for one listener who retunes the radio itself,
//    and meaningless the moment several people share it.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLockedCentre(JNIEnv*, jobject, jdouble hz) {
    vibe::LocalSdrShim::setVibeServerLockedCentre((double)hz);
}

// Real bins at deep zoom instead of interpolation — without it a shared, locked receiver goes
// blocky the moment anybody zooms in, which is the whole point of the mode.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerZoomSpectrum(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerZoomSpectrum(on == JNI_TRUE);
}

// Does this radio draw the landing page's 24-hour spectrogram?
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerSpectrogram(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setProvidesSpectrogram(on == JNI_TRUE);
}

// ★★★ POWER DOWN WHEN NOBODY IS LISTENING, WITHOUT LETTING THE RADIO GO. Seconds after the last
//     listener before the capture parks. The device stays CLAIMED so it can start again instantly.
// ★★ AND NOT releaseWhenIdle, deliberately, which is the Linux behaviour of handing the dongle to
//    another program: Android's permission model means nothing else can pick it up anyway (Stuart,
//    2026-08-19), so releasing would cost the restart and buy nothing.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerIdleGrace(JNIEnv*, jobject, jdouble sec) {
    vibe::LocalSdrShim::setVibeServerIdleGrace((double)sec);
}

// ★★★ b101 ALWAYS ON: never park with nobody listening (the spectrogram radio's never-idle path). The grace above keeps
//     its other meanings (the mode-leave wait, the held session).
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerAlwaysOn(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerAlwaysOn(on == JNI_TRUE);
}

// VibeServer compatibility limits. <=0 = no cap / server default. BEFORE start().
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLimits(JNIEnv*, jobject,
                                                            jdouble maxBwHz, jdouble maxFftRate) {
    vibe::LocalSdrShim::setVibeServerLimits(maxBwHz, maxFftRate);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerCompressAudio(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerCompressAudio(on);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerWebEnabled(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerWebEnabled(on);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLanOnly(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerLanOnly(on);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLockedRate(JNIEnv*, jobject, jdouble rate) {
    vibe::LocalSdrShim::setVibeServerLockedRate(rate);
}

// Learned RDS station bookmarks. The shim LEARNS them (it is the only place that sees
// both the tuned frequency and the decoded name); the app PERSISTS them.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBookmarksJson(JNIEnv* env, jobject, jstring json) {
    const char* c = env->GetStringUTFChars(json, nullptr);
    vibe::LocalSdrShim::setBookmarksJson(c ? c : "");
    if (c) env->ReleaseStringUTFChars(json, c);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetBookmarksJson(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::getBookmarksJson().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeClearBookmarks(JNIEnv*, jobject) {
    vibe::LocalSdrShim::clearBookmarks();
}

// The shim OWNS the bookmarks, so it persists them itself. The app's JS could not: it is
// backgrounded whenever the server is actually serving, and its timers are suspended
// there, so an import lived in memory and died at the next restart.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBookmarksPath(JNIEnv* env, jobject, jstring path) {
    const char* c = env->GetStringUTFChars(path, nullptr);
    vibe::LocalSdrShim::setBookmarksPath(c ? c : "");
    /* ★★★ AND THE PER-COUNTRY DAB TRANSMITTER LISTS, WHICH ANDROID NEVER LOADED. The UK table is
     *  compiled in; every other country comes from <data>/dab-tii-<ecc>.csv — and only
     *  vibeserver/main.cpp ever called the loader, so on a PHONE those files were never read even
     *  if one was sitting there. One rule, two readers, and the reader abroad was the broken one.
     *  ★ Here rather than in a new Kotlin call: setBookmarksPath is already "the shim has been
     *    given its data directory", which is exactly the fact the loader needs, and both callers
     *    on the Android side already make it. A second entry point would be a second thing to
     *    forget. */
    if (c) {
        std::string dir(c);
        const size_t slash = dir.find_last_of('/');
        vibe::LocalSdrShim::loadDabTransmitterLists(
            slash == std::string::npos ? std::string(".") : dir.substr(0, slash));
        // ★★ b100 …and the CW skimmers' known calls (decoders/cw_callbook.h) beside them — the same "data dir is known" fact
        vibe::cw::CallBook::shared().setFile((slash == std::string::npos ? std::string(".") : dir.substr(0, slash)) + "/cw-known-calls.txt");
    }
    if (c) env->ReleaseStringUTFChars(path, c);
}

// mDNS hostname responder: "vibesdr.local" in a browser. NsdManager publishes a SERVICE
// (what the app's Discovered list uses) but cannot publish a hostname A record, which is
// what resolving a name in a browser actually needs.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartMdns(JNIEnv* env, jobject, jstring host, jstring ip) {
    const char* h = env->GetStringUTFChars(host, nullptr);
    const char* i = env->GetStringUTFChars(ip, nullptr);
    vibe::LocalSdrShim::startMdns(h ? h : "", i ? i : "");
    if (h) env->ReleaseStringUTFChars(host, h);
    if (i) env->ReleaseStringUTFChars(ip, i);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStopMdns(JNIEnv*, jobject) {
    vibe::LocalSdrShim::stopMdns();
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeMdnsHostname(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::mdnsHostname().c_str());
}

// Station list (JSON array) for the web client's search, served at GET /stations.
// The APP supplies it because it already downloads + caches EiBi — and a browser
// cannot fetch eibispace.de itself (no CORS headers), unlike React Native.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetStationsJson(JNIEnv* env, jobject, jstring json) {
    const char* s = json ? env->GetStringUTFChars(json, nullptr) : nullptr;
    vibe::LocalSdrShim::setStationsJson(s ? s : "");
    if (json && s) env->ReleaseStringUTFChars(json, s);
}

// The RECEIVER's coarse location, served at GET /location.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetLocationJson(JNIEnv* env, jobject, jstring json) {
    const char* s = json ? env->GetStringUTFChars(json, nullptr) : nullptr;
    vibe::LocalSdrShim::setLocationJson(s ? s : "");
    if (json && s) env->ReleaseStringUTFChars(json, s);
}

// ★★ beta94 Local Hardware: this device's position for the satellite engine only (never published — see the shim).
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetSatObserver(JNIEnv*, jobject, jboolean have, jdouble lat, jdouble lon) {
    vibe::LocalSdrShim::setSatObserver(have == JNI_TRUE, (double)lat, (double)lon);
}

/** ★★★ TEAR DOWN AND WAIT. The async sibling below returns before the radio is closed, and the
 *  Kotlin caller then closes the UsbDeviceConnection — pulling the FILE DESCRIPTOR OUT FROM
 *  UNDER libusb while it is still closing the device.
 *  ★ Fatal on the Airspy, whose handle is a WRAPPED fd (libusb_wrap_sys_device): libusb_close
 *  aborted with "pthread_mutex_lock called on a destroyed mutex" every time the user backed out
 *  of VibeServer (Stuart, 2026-07-27). The dongle path had the same race and had merely been
 *  getting away with it.
 *  ★ Also the right call before RESTARTING: startVibeServerNow() stops and immediately reopens
 *  the device, which with an async stop was a straight race between the old close and the new
 *  open. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStopSpectrumSync(JNIEnv*, jobject) {
    vibe::LocalSdrShim::instance().stop();
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStopSpectrum(JNIEnv* /*env*/, jobject /*thiz*/) {
    // Tear down on a detached thread so the JS/bridge caller never blocks if the
    // teardown is slow (RTL cancel + thread joins) — the app must not lock up
    // when leaving a local session. stop() is serialised internally (g_lifecycle).
    std::thread([]{ vibe::LocalSdrShim::instance().stop(); }).detach();
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGain(JNIEnv*, jobject, jint g) {
    vibe::LocalSdrShim::instance().setGain(g);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetPpm(JNIEnv*, jobject, jint ppm) {
    vibe::LocalSdrShim::instance().setPpm(ppm);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBiasTee(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setBiasTee(on);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAgc(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setAgc(on);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDirectSampling(JNIEnv*, jobject, jint mode) {
    vibe::LocalSdrShim::instance().setDirectSampling(mode);
}
/* ★ Server-mode parity with the Linux setup page (Stuart, 2026-09-17: the XCover lacked the
 *   automatic direct sampling the other servers have). The shim already had both setters; only the
 *   bridge was missing — the same "exists in native, unreachable from the phone" shape as
 *   memory/android_bridge_missing_reactmethod. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAutoDirectSampling(JNIEnv*, jobject, jboolean on, jdouble belowHz) {
    vibe::LocalSdrShim::instance().setAutoDirectSampling(on, belowHz);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBattery(JNIEnv*, jobject, jint level, jboolean charging) {
    vibe::LocalSdrShim::setBattery((int)level, charging);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBatteryPolicy(JNIEnv*, jobject, jint pauseAt, jint resumeAt) {
    vibe::LocalSdrShim::setBatteryPolicy((int)pauseAt, (int)resumeAt);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetConverter(JNIEnv*, jobject, jdouble offsetHz, jdouble inLoHz, jdouble inHiHz) {
    vibe::LocalSdrShim::instance().setConverter(offsetHz, inLoHz, inHiHz);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetSampleRate(JNIEnv*, jobject, jdouble rate) {
    vibe::LocalSdrShim::instance().setSampleRate(rate);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDeemphasis(JNIEnv*, jobject, jdouble tau) {
    vibe::LocalSdrShim::instance().setDeemphasis(tau);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetSquelch(JNIEnv*, jobject, jboolean on, jfloat db) {
    vibe::LocalSdrShim::instance().setSquelch(on, db);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetNR(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setNR(on);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetNrStrength(JNIEnv*, jobject, jfloat s) {
    vibe::LocalSdrShim::instance().setNrStrength(s);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetNotch(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setNotch(on);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetStereoEnabled(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setStereoEnabled(on);
}
extern "C" JNIEXPORT jfloat JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetNrCpu(JNIEnv*, jobject) {
    return vibe::LocalSdrShim::instance().getNrCpu();
}
// ── Decoder-only sidecar (Kiwi/OWRX): decode the backend's audio natively ────
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartDecoderService(JNIEnv* env, jobject) {
    std::string err;
    int port = vibe::LocalSdrShim::instance().startDecoderService(err);
    if (port < 0) LOGE("startDecoderService: %s", err.c_str());
    return port;
}
// PCM is base64-encoded int16 LE (same form JS already builds for pushExternalPcm).
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeFeedDecoderPcm(JNIEnv* env, jobject, jstring b64, jdouble rate) {
    if (!b64) return;
    const char* s = env->GetStringUTFChars(b64, nullptr);
    if (!s) return;
    // Inline base64 decode (RFC 4648).
    auto dval = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> bytes;
    int val = 0, bits = 0;
    for (const char* q = s; *q; q++) {
        int d = dval(*q);
        if (d < 0) continue;
        val = (val << 6) | d; bits += 6;
        if (bits >= 8) { bits -= 8; bytes.push_back((uint8_t)((val >> bits) & 0xFF)); }
    }
    (void)val;
    env->ReleaseStringUTFChars(b64, s);
    int n = (int)(bytes.size() / 2);
    if (n < 2) return;
    vibe::LocalSdrShim::instance().feedDecoderPcm((const int16_t*)bytes.data(), n, (double)rate);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDecoderFreq(JNIEnv*, jobject, jdouble hz) {
    vibe::LocalSdrShim::instance().setDecoderFreq((double)hz);
}

// ── RTL-TCP SERVER — the engine's front door (LocalSdrShim::startRtlTcpDoor) ─────────────────────────────────────
// ★★★ The librtlsdr-only server (rtl_tcp_server.cpp) is retired (Sloper, 2026-11-25): it "opened" an Airspy or an RSP
//     and sent nothing. The engine now opens the radio with its own driver, and the door serves RAW IQ OUT's stream.
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStartRtlTcpDoor(JNIEnv* env, jobject, jint port) {
    const std::string why = vibe::LocalSdrShim::instance().startRtlTcpDoor((int)port);
    if (!why.empty()) LOGE("RTL-TCP door did not start: %s", why.c_str());
    return env->NewStringUTF(why.c_str());
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeStopRtlTcpDoor(JNIEnv*, jobject) {
    vibe::LocalSdrShim::instance().stopRtlTcpDoor();
}
// Returns the door's JSON status for the UI + notification (rtlTcpDoorStatus).
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetServerStatus(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::instance().rtlTcpDoorStatus().c_str());
}

/* ★★★ THE SERVER BENCHMARK ON ANDROID (vibe_benchmark.h). What this box can carry, measured here rather than
 *  guessed from a model name — VibeServer Lite runs it at first setup and switches red features off.
 *  ★★ THE CALLER STOPS THE RADIO FIRST and does it off the main thread: this blocks for a minute or two, and
 *     measuring while capturing measures the two fighting each other.
 *  ★ `clipPath` is the DAB clip Kotlin downloaded (empty = no DAB rows, never a guessed figure) and `uplinkKBps`
 *    is the upload speed Kotlin measured, because the C++ path shells out to curl, which Android does not have. */
/** ★★ b100 THE SAVED BENCHMARK, before a radio opens (VibeLocalSDR.setBenchmarkResult): the Airspy HF+ on R6 chooses
 *  1475 / 1024 kS/s from it (vibe_airspyhf_fw.h benchFromJson). "" = no verdict = 1024. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBenchmarkResult(JNIEnv* env, jobject, jstring json) {
    std::string j;
    if (json) { const char* c = env->GetStringUTFChars(json, nullptr); if (c) { j = c; env->ReleaseStringUTFChars(json, c); } }
    const vibe::ahffw::Bench hb = vibe::ahffw::benchFromJson(j);
    vibe::ahffw::benchVerdict(&hb);
    LOGI("benchmark verdict for the Airspy HF+: %s", hb.have ? vibe::ahffw::benchWords(hb).c_str() : "none (an R6 HF+ opens at 1024 kS/s)");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRunBenchmark(JNIEnv* env, jobject, jstring clipPath, jstring adsbClipPath,
                                                     jstring decoderClipPath, jdouble uplinkKBps, jboolean ownRadio) {
    auto str = [&](jstring s) { std::string o; if (!s) return o; const char* c = env->GetStringUTFChars(s, nullptr);
                                if (c) { o = c; env->ReleaseStringUTFChars(s, c); } return o; };
    const std::string clip = str(clipPath), adsbClip = str(adsbClipPath), decoderClip = str(decoderClipPath);
    /* ★★★ EVERYTHING STOPS FOR THE RUN (Stuart, 2026-11-20: "everything should stop for benchmark runs otherwise they are
     *  invalid"). The comment above said the caller stops the radio; no caller did — ServerModeScreen measured beside a
     *  serving radio, its DX scanner and its background decoding. Now the server here holds still (benchQuiesce: idle work
     *  stopped and held off, the radio released or its capture paused), refused with words while anyone is listening,
     *  and put back afterwards whatever happens. A phone serves one radio in one process: nothing else to ask. */
    auto& shim = vibe::LocalSdrShim::instance();
    auto fail = [&](const std::string& why) {
        if (jclass ex = env->FindClass("java/lang/IllegalStateException")) env->ThrowNew(ex, why.c_str());
        return (jstring)nullptr;
    };
    if (vibe::benchProgress().running.load()) return fail("a benchmark is already running");
    /* ★★ V12 LOCAL HARDWARE (Stuart, 2026-11-20: "we should offer the benchmark to the local hardware mode too so people on
     *  weaker devices know exactly what they are getting"). There the engine is bound to loopback and its one listener IS the
     *  app asking — which has paused its waterfall for the run and resumes it after (src/services/localBenchRun.ts). So
     *  `ownRadio` skips the refusal, but only while the engine is NOT serving the network: a phone that is a server keeps
     *  the refusal in words, whoever asks. The hold below (release, measure, take back) is the same either way. */
    const bool ownLoopbackOnly = ownRadio && !vibe::LocalSdrShim::serveOnLan();
    const int listeners = shim.isRunning() && !ownLoopbackOnly ? shim.listenerCount() : 0;
    if (listeners > 0)
        return fail(std::to_string(listeners) + (listeners == 1 ? " listener is" : " listeners are")
                    + " connected \xe2\x80\x94 the radio goes off the air for the measurement. Try again when nobody is listening.");
    bool released = false;
    std::string why;
    if (!shim.benchQuiesce(released, why)) return fail("The benchmark did not start: the radio " + why + ".");
    std::string j;
    try {
        // ★ decoderClip: the decoder rows' real band (vibe_benchmark_more.h) — empty = those rows read "not measured"
        j = vibe::runBenchmark(nullptr, 6.0, (double)uplinkKBps,
                               [&] { auto r = vibe::runDabRows(clip, 6.0);
                                     for (auto& a : vibe::runAdsbRows(adsbClip, 6.0)) r.push_back(a);
                                     return r; }, 7, decoderClip);
    } catch (...) { j.clear(); }
    /* ★★ b100 THE AIRSPY HF+'s R6 RATE from this run (vibe_airspyhf_fw.h): taken at the radio's next open, this session
     *  only — the result is kept by the app, not here, so a fresh process opens at 1024 kS/s until the next run. */
    if (!j.empty()) { const vibe::ahffw::Bench hb = vibe::ahffw::benchFromJson(j); vibe::ahffw::benchVerdict(&hb); }
    // ★ Back on the air: the take-back is given time (libusb letting go — vsBenchBringBack's lesson), then the idle work.
    if (released) {
        std::string err;
        bool back = false;
        for (int i = 0; i < 10 && !back; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(i == 0 ? 500 : 2000));
            back = shim.reacquireRadio(err);
        }
        if (!back) LOGE("benchmark: the radio did not come back (%s) \xe2\x80\x94 the next listener retries", err.c_str());
    }
    shim.benchUnhold();
    return env->NewStringUTF(j.c_str());
}

// VibeServer live status: client presence + SEPARATE spectrum/audio byte rates.
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetVibeServerStatus(JNIEnv* env, jobject) {
    auto s = vibe::LocalSdrShim::instance().getVibeServerStatus();
    std::string j = "{";
    j += "\"running\":"          + std::string(s.running ? "true" : "false");
    j += ",\"client\":"          + std::string(s.clientConnected ? "true" : "false");
    j += ",\"clientAddr\":\""    + s.clientAddr + "\"";
    j += ",\"specBytesPerSec\":" + std::to_string((long long)(s.specBytesPerSec + 0.5));
    j += ",\"audioBytesPerSec\":"+ std::to_string((long long)(s.audioBytesPerSec + 0.5));
    j += ",\"compressed\":"      + std::string(s.compressed ? "true" : "false");
    j += ",\"pinEnabled\":"      + std::string(s.pinEnabled ? "true" : "false");
    j += ",\"fftRate\":"         + std::to_string((long long)(s.fftRate + 0.5));
    j += ",\"bandwidthHz\":"     + std::to_string((long long)(s.bandwidthHz + 0.5));
    j += ",\"sampleRate\":"      + std::to_string((long long)(s.sampleRate + 0.5));
    // ★★ THE COUNT, NOT JUST THE YES/NO — the same figure the admin page shows, so the two
    //    readings of one server can never disagree again. `port` is here because the screen
    //    ADOPTS a server it did not start and had no other way to learn it (it showed `ip:0`).
    j += ",\"listeners\":"       + std::to_string(s.listeners);
    j += ",\"maxUsers\":"        + std::to_string(s.maxUsers);
    j += ",\"port\":"            + std::to_string(s.port);
    /* ★★ AND WHETHER THE RADIO IS THERE, AND WHAT THE OWNER MUST DO WHEN IT IS NOT (2026-10-05). The host's
     *  own screen is the one place a phone owner looks, and a wedged HF+ that needs re-plugging was
     *  invisible there — the struct carried deviceLost and this JSON dropped it. */
    j += ",\"deviceLost\":"      + std::string(s.deviceLost ? "true" : "false");
    if (!s.radioProblem.empty()) {
        std::string e;
        for (char c : s.radioProblem) { if (c == '"' || c == '\\') e += '\\'; e += c; }
        j += ",\"radioProblem\":\"" + e + "\"";
    }
    j += "}";
    return env->NewStringUTF(j.c_str());
}

// rtl_tcp CLIENT link health (jitter buffer). JSON, like the server status above.
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetNetStatus(JNIEnv* env, jobject) {
    auto s = vibe::LocalSdrShim::instance().getNetStatus();
    std::string j = "{";
    j += "\"tcp\":"             + std::string(s.tcp ? "true" : "false");
    j += ",\"stalls\":"         + std::to_string(s.stalls);
    j += ",\"droppedSamples\":" + std::to_string(s.droppedSamples);
    j += ",\"bufferedMs\":"     + std::to_string(s.bufferedMs);
    j += ",\"spy\":"            + std::string(s.spy ? "true" : "false");
    j += ",\"canControl\":"     + std::string(s.canControl ? "true" : "false");
    j += ",\"closed\":"         + std::string(s.closed ? "true" : "false");
    j += "}";
    return env->NewStringUTF(j.c_str());
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGetTunerGains(JNIEnv* env, jobject) {
    auto gains = vibe::LocalSdrShim::instance().getTunerGains();
    jintArray arr = env->NewIntArray((jsize)gains.size());
    if (arr && !gains.empty()) env->SetIntArrayRegion(arr, 0, (jsize)gains.size(), gains.data());
    return arr;
}

// ── Opus decode, for the LOCAL AUDIO PUMP ────────────────────────────────────
//
// ★★★ WHY THIS EXISTS. The audio frame header's format byte is 0=raw PCM, 1/2=IMA-ADPCM,
// 3=Opus. The Kotlin pump handled 1 and 2 and let EVERYTHING ELSE fall through to "treat the
// payload as int16 PCM" — which was true when the only other case was raw. Opus then arrived
// as a third case and was played as though its compressed bytes were samples: a loud buzz, on
// every local radio on Android, with a perfectly normal spectrum beside it (Stuart, 2026-07-27).
// ★★ THE SAME SHAPE AS THE "else means dongle" FAMILY: a two-case test whose `else` silently
// means "the other one" mis-handles the third case rather than rejecting it.
//
// ★ iOS decodes Opus in its own audio engine (pushExternalOpus); Android had NO decoder at all,
// even though libopus is already linked into this library for the ENCODER. So this is a decode
// entry point next to an encoder we already ship, not a new dependency.
//
// ★ The decoder is STATEFUL and must persist across packets — Opus carries prediction between
// frames, so a fresh decoder per packet would produce a click at every frame boundary. It is
// rebuilt only when the rate or channel count actually changes.
#ifdef VIBE_HAVE_OPUS
#include <opus/opus.h>
#include <mutex>
namespace {
std::mutex      g_opusDecMtx;
OpusDecoder*    g_opusDec      = nullptr;
int             g_opusDecRate  = 0;
int             g_opusDecCh    = 0;
}
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecode(JNIEnv* env, jobject,
                                                   jbyteArray packet, jint rate, jint channels) {
    if (!packet || rate <= 0 || (channels != 1 && channels != 2)) return nullptr;
    const jsize n = env->GetArrayLength(packet);
    if (n <= 0) return nullptr;
    std::vector<jbyte> buf((size_t)n);
    env->GetByteArrayRegion(packet, 0, n, buf.data());

    std::lock_guard<std::mutex> lk(g_opusDecMtx);
    if (!g_opusDec || g_opusDecRate != rate || g_opusDecCh != channels) {
        if (g_opusDec) opus_decoder_destroy(g_opusDec);
        int err = OPUS_OK;
        g_opusDec = opus_decoder_create(rate, channels, &err);
        if (!g_opusDec || err != OPUS_OK) {
            g_opusDec = nullptr;
            LOGE("opus_decoder_create failed: %d", err);
            return nullptr;
        }
        g_opusDecRate = rate; g_opusDecCh = channels;
    }
    // 120 ms at 48 kHz is the largest an Opus packet can decode to — size for the worst case
    // rather than for the frame size we happen to send, so a server-side change cannot
    // silently truncate audio here.
    const int maxSamples = rate / 1000 * 120;
    std::vector<opus_int16> pcm((size_t)maxSamples * channels);
    const int got = opus_decode(g_opusDec, (const unsigned char*)buf.data(), (opus_int32)n,
                                pcm.data(), maxSamples, 0);
    // ★★★ A DECODE FAILURE MUST NOT BE SILENT AND PERMANENT. This was a bare
    // `if (got <= 0) return nullptr;`: opus_decode returns a NEGATIVE error code, an unhappy
    // decoder is usually unhappy for the NEXT packet too, and nothing here ever rebuilt it —
    // so one bad frame killed the audio for the rest of the session while spectrum, RDS and
    // the signal meter carried on over their own sockets. Measured against the Pi on
    // 2026-08-01: the server sent a flawless 250 frames per 5 s for five minutes on a noisy
    // channel while the client sat silent. The audio never stopped arriving — we stopped
    // decoding it. Same fix as VibePowerModule.pushExternalOpus on iOS.
    // ★ Destroy it here and let the block above recreate it on the next packet, so the repair
    //   costs nothing when nothing is wrong.
    if (got <= 0) {
        LOGE("opus_decode failed (%d) — rebuilding the decoder", got);
        opus_decoder_destroy(g_opusDec);
        g_opusDec = nullptr;
        g_opusDecRate = 0; g_opusDecCh = 0;
        return nullptr;
    }
    const jsize outLen = (jsize)got * channels;
    jshortArray out = env->NewShortArray(outLen);
    if (out) env->SetShortArrayRegion(out, 0, outLen, (const jshort*)pcm.data());
    return out;
}

/* ★★ V12 TWO SERVERS AT ONCE — THE SECOND SERVER'S DECODER (VibeDualAudio.kt). Its own state, its own lock: an Opus
 *  decoder predicts each packet from the last, so the other server's packets through the decoder above would corrupt
 *  BOTH streams. The same rebuild-on-failure rule as above. */
namespace {
std::mutex      g_opusAuxMtx;
OpusDecoder*    g_opusAux      = nullptr;
int             g_opusAuxRate  = 0;
int             g_opusAuxCh    = 0;
}
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecodeAux(JNIEnv* env, jobject,
                                                      jbyteArray packet, jint rate, jint channels) {
    if (!packet || rate <= 0 || (channels != 1 && channels != 2)) return nullptr;
    const jsize n = env->GetArrayLength(packet);
    if (n <= 0) return nullptr;
    std::vector<jbyte> buf((size_t)n);
    env->GetByteArrayRegion(packet, 0, n, buf.data());
    std::lock_guard<std::mutex> lk(g_opusAuxMtx);
    if (!g_opusAux || g_opusAuxRate != rate || g_opusAuxCh != channels) {
        if (g_opusAux) opus_decoder_destroy(g_opusAux);
        int err = OPUS_OK;
        g_opusAux = opus_decoder_create(rate, channels, &err);
        if (!g_opusAux || err != OPUS_OK) { g_opusAux = nullptr; LOGE("aux opus_decoder_create failed: %d", err); return nullptr; }
        g_opusAuxRate = rate; g_opusAuxCh = channels;
    }
    const int maxSamples = rate / 1000 * 120;
    std::vector<opus_int16> pcm((size_t)maxSamples * channels);
    const int got = opus_decode(g_opusAux, (const unsigned char*)buf.data(), (opus_int32)n, pcm.data(), maxSamples, 0);
    if (got <= 0) {
        LOGE("aux opus_decode failed (%d) — rebuilding the decoder", got);
        opus_decoder_destroy(g_opusAux);
        g_opusAux = nullptr; g_opusAuxRate = 0; g_opusAuxCh = 0;
        return nullptr;
    }
    const jsize outLen = (jsize)got * channels;
    jshortArray out = env->NewShortArray(outLen);
    if (out) env->SetShortArrayRegion(out, 0, outLen, (const jshort*)pcm.data());
    return out;
}
/* ★★★ V12 PER-VFO RECORDING — each VFO's own stream (format 5) on a decoder of its own (VfoTrack.kt): two slots, each with
 *  its own state and lock, the rebuild-on-failure rule above. */
namespace {
struct VfoDec { std::mutex m; OpusDecoder* d = nullptr; int rate = 0, ch = 0; };
VfoDec g_opusVfo[3];   // ★★ V12 slot 2 = EXPORT FOR ANALYSIS's clean minute (format 5 tag 2)
}
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecodeVfo(JNIEnv* env, jobject, jint vfo, jbyteArray packet, jint rate, jint channels) {
    if (vfo < 0 || vfo > 2 || !packet || rate <= 0 || (channels != 1 && channels != 2)) return nullptr;
    const jsize n = env->GetArrayLength(packet);
    if (n <= 0) return nullptr;
    std::vector<jbyte> buf((size_t)n);
    env->GetByteArrayRegion(packet, 0, n, buf.data());
    VfoDec& v = g_opusVfo[vfo];
    std::lock_guard<std::mutex> lk(v.m);
    if (!v.d || v.rate != rate || v.ch != channels) {
        if (v.d) opus_decoder_destroy(v.d);
        int err = OPUS_OK;
        v.d = opus_decoder_create(rate, channels, &err);
        if (!v.d || err != OPUS_OK) { v.d = nullptr; LOGE("vfo opus_decoder_create failed: %d", err); return nullptr; }
        v.rate = rate; v.ch = channels;
    }
    const int maxSamples = rate / 1000 * 120;
    std::vector<opus_int16> pcm((size_t)maxSamples * channels);
    const int got = opus_decode(v.d, (const unsigned char*)buf.data(), (opus_int32)n, pcm.data(), maxSamples, 0);
    if (got <= 0) { opus_decoder_destroy(v.d); v.d = nullptr; v.rate = 0; v.ch = 0; return nullptr; }
    const jsize outLen = (jsize)got * channels;
    jshortArray out = env->NewShortArray(outLen);
    if (out) env->SetShortArrayRegion(out, 0, outLen, (const jshort*)pcm.data());
    return out;
}
#else
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecodeVfo(JNIEnv*, jobject, jint, jbyteArray, jint, jint) { return nullptr; }
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecode(JNIEnv*, jobject, jbyteArray, jint, jint) {
    return nullptr;   // no encoder in this build either — the client will not ask for Opus
}
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeOpusDecodeAux(JNIEnv*, jobject, jbyteArray, jint, jint) {
    return nullptr;
}
#endif

// ─── FULL MODE: the front door, and the hand-off it routes to ────────────────────────────────
//
// ★★★ THE APP IS THE RADIO AND THE CHILD IS THE FRONT DOOR — the arrangement is INVERTED relative
//     to Linux, and that is what makes Full mode possible on Android at all. The obvious port (app
//     spawns a front door, front door forks a radio) hits the one genuinely Android-shaped
//     problem: the radio is opened by KOTLIN via UsbManager, and a child process cannot call
//     UsbManager, so the descriptor would have to cross a process boundary — which it cannot
//     (Android closes all but 0/1/2 across a spawn).
//     ▶ It never has to. THE FRONT DOOR OWNS NO RADIO. So the app process keeps the USB fd and
//       goes on serving exactly as Simple mode does today, additionally accepting handed-over
//       connections; the separate `:frontdoor` process binds the public port and owns no device,
//       no permission, no libusb. The hardest unknown is removed rather than solved.
//
// ★★ Which process calls what:
//       main (the radio)   nativeListenForHandoff(<dir>/<serial>.sock) + nativeSetPathPrefix("/r/<id>")
//       :frontdoor         nativeStartFrontDoor(port) + nativeSetHandoffRoute(<dir>, <serial>, <id>)
//    They share nothing but the socket path, which is why the front door needs no JNI callback
//    into Kotlin and cannot be blocked by the main process being killed.

// Accept connections handed over by the front door. Call AFTER the server is running: the
// listener attaches its thread to a live server, and registering it earlier fails with "server
// not running" — quietly, leaving the radio unreachable through the door while it looks healthy
// on its own port (the Pi hit exactly this on 2026-08-08).

// Our own "/r/<id>" prefix, stripped from arriving requests so every route keeps matching bare
// paths. `alt` is the serial form, still accepted so older links keep working.

// Start the front door: a server that owns NO radio. Returns the port, or -1.



// ── ★★★ ADVANCED MODE — the management surface, wired straight to the shim ────────────────────
//
// ★★★ THERE IS NO FRONT DOOR HERE AND THERE SHOULD NOT BE. Android serves ONE radio (a phone
//     cannot power three over OTG), and with one radio Simple mode already listens on exactly one
//     port — so a door would add a process Android kills at will, in front of the only thing
//     behind it. Everything Advanced mode offers is a property of THIS process, and every setter
//     below already existed in the shim and served the admin API; none of it was reachable from
//     Kotlin, which is the whole reason it looked like a missing feature (Stuart, 2026-08-12).
// ★★ WHY THE PATHS MATTER MOST. Without them the ban list and the connection log work perfectly
//    and then EVAPORATE on restart — you ban someone, it holds, and it is gone by morning. That
//    is worse than not offering banning at all.

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetPublicSharing(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setPublicSharing(on == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAdminPaths(JNIEnv* env, jobject,
                                                      jstring bans, jstring log) {
    const char* b = bans ? env->GetStringUTFChars(bans, nullptr) : nullptr;
    const char* l = log  ? env->GetStringUTFChars(log,  nullptr) : nullptr;
    if (b) vibe::LocalSdrShim::instance().setBanListPath(b);
    if (l) vibe::LocalSdrShim::instance().setConnLogPath(l);
    /* ★★★ AND THE NOTICE, WHICH WAS WIRED AT ONE END ONLY. vibeserver/main.cpp sets three paths —
     *     bans, connection log and notice — and this, the Android server's equivalent, set two.
     *     Notice::set() refuses without a path ("this server has no data directory to store a
     *     notice in"), so posting a notice on the Android VibeServer silently did nothing and the
     *     admin page honestly reported "Nothing showing." Stuart, 2026-08-25: "maintenance message
     *     not working on android vibeserver". Same family as the missing @ReactMethod bugs and as
     *     effectiveFor()'s uncopied fields: a value plumbed correctly at one end and never at the
     *     other, invisible from either side alone.
     *  ★★ DERIVED FROM THE BANS PATH RATHER THAN PASSED IN. A third JNI parameter would mean a
     *     matching change in Kotlin and one more pair of ends that can disagree — which is the
     *     bug being fixed. Sharing the directory makes it structurally impossible to wire one and
     *     forget the other: if bans persist, so does the notice. */
    if (b) {
        std::string bp(b);
        const size_t slash = bp.find_last_of('/');
        if (slash != std::string::npos) {
            const std::string dataDir = bp.substr(0, slash);
            vibe::LocalSdrShim::instance().setNoticePath(dataDir + "/notice.json");
            // ★★ 12-10 the PSK Reporter ranking's history + sent-by-band counts (the gallery's PSK REPORTER tab), derived the same way
            vibe::LocalSdrShim::setSpotReportDataDir(dataDir);
            /* ★★★ AND THE MAP DIRECTORY, FOR THE SAME REASON AND BY THE SAME DERIVATION.
             *  vibe_mapdata.h finds its data relative to the EXECUTABLE or under /usr — both of
             *  which are meaningless on Android, where the server is a library inside an APK and
             *  there is no writable directory next to it. So every Android-hosted VibeServer
             *  404'd /mapdata/v1/ and drew a black map: Stuart's Sony Bravia, his XCover, and
             *  every phone running the app on a local dongle (a local dongle IS a loopback
             *  VibeServer, so the app's own HFDL and spots maps were hit too).
             *  ★★ DERIVED, NOT PASSED. The comment above this one explains why the notice path is
             *  derived rather than given a third JNI parameter — "one more pair of ends that can
             *  disagree" — and a map directory has exactly the same shape. Kotlin unpacks the
             *  bundled tier-1 pack into <filesDir>/mapdata and this derives <filesDir>/mapdata
             *  from the bans path, so the two cannot drift apart.
             *  ★ Set unconditionally, BEFORE the unpack has necessarily finished: a directory that
             *  does not exist yet is the header's ordinary clean-404 case ("no maps is a degraded
             *  map, not a broken server"), and the files simply start answering once they land —
             *  no restart, no ordering requirement between this and the extraction. */
            /* ★★★ "/mapdata/v1", NOT "/mapdata" (fixed 2026-09-28). The comment above says Kotlin
             *  unpacks the tier-1 pack into <filesDir>/mapdata — no Kotlin ever did. The only unpack
             *  is the main app's JS (src/services/mapPack.ts), and it writes to
             *  Paths.document/mapdata/v1/<file> = <filesDir>/mapdata/v1/, while vibemap::serve
             *  opens <dir>/<file> with a FLAT name. So this pointed one directory too high and
             *  404'd every file even on a phone whose app HAD unpacked the pack.
             *  ★ Lite has no JS unpack at all (its bundle is ServerModeScreen only), so on Lite
             *    this directory stays absent and /mapdata/v1/ 404s cleanly — the GPU map at
             *    /mapgl/ (VibeMapGL.kt) is what Lite serves. */
            vibemap::setDir(dataDir + "/mapdata/v1");
        }
    }
    LOGI("admin state persisted to %s / %s", b ? b : "(none)", l ? l : "(none)");
    if (b) env->ReleaseStringUTFChars(bans, b);
    if (l) env->ReleaseStringUTFChars(log, l);
}

/** ★ Reverse proxies whose X-Forwarded-For we believe. Without this EVERY visitor through a
 *  tunnel looks like 127.0.0.1 — which reads as "the owner", exempting them from the session
 *  limit and making the ban list unable to tell anyone apart. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetTrustedProxies(JNIEnv* env, jobject, jstring csv) {
    const char* c = csv ? env->GetStringUTFChars(csv, nullptr) : nullptr;
    vibe::LocalSdrShim::setTrustedProxies(c ? c : "");
    if (c) env->ReleaseStringUTFChars(csv, c);
}

/**
 * ★★★ WHERE THE COUNTRY AND NETWORK DATA LIVES, AND WIRING IT INTO THE SHIM.
 *
 * The shim asks a HANDLER for both — it holds no data itself — and on Android nobody ever
 * registered one, which is the whole reason the admin page said "No country data yet" and every
 * listener's network read "unknown". The daemon registers exactly these two lambdas
 * (main.cpp:2392); this is the same wiring on the other platform.
 *
 * ★★ Called with the app's files directory, which is the only place an Android process may write.
 */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGeoInit(JNIEnv* env, jobject, jstring dir) {
    const char* d = dir ? env->GetStringUTFChars(dir, nullptr) : nullptr;
    if (d) {
        geoip::setDir(d);
        asndb::setDir(d);
        geoip::load();          // ★ absent on a fresh install; the app then downloads
        asndb::load();
    }
    if (d) env->ReleaseStringUTFChars(dir, d);
    vibe::LocalSdrShim::setGeoIpHandler([](const std::string& ip) { return geoip::lookup(ip); });
    vibe::LocalSdrShim::setAsnHandler([](const std::string& ip, uint32_t& asn, std::string& name) {
        return asndb::lookup(ip, asn, name);
    });
}

/** Is the cache missing or older than `days`? The app uses this to decide whether to download. */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGeoStale(JNIEnv*, jobject, jint days) {
    return (geoip::stale(days) || asndb::stale(days)) ? JNI_TRUE : JNI_FALSE;
}

/** ★ The URLs the parser expects, newline separated — so the app cannot fetch from somewhere else.
 *  First line is the ASN source (gzipped); the rest are the five registry files. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGeoSources(JNIEnv* env, jobject) {
    std::string out = asndb::source();
    for (const auto& u : geoip::sources()) out += "\n" + u;
    return env->NewStringUTF(out.c_str());
}

/** Parse what the app downloaded. `files` is newline separated, same order as nativeGeoSources. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGeoIngest(JNIEnv* env, jobject, jstring files) {
    const char* c = files ? env->GetStringUTFChars(files, nullptr) : nullptr;
    std::string all = c ? c : "";
    if (c) env->ReleaseStringUTFChars(files, c);

    std::vector<std::string> paths;
    size_t start = 0;
    while (start <= all.size()) {
        const size_t nl = all.find('\n', start);
        const std::string one = all.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!one.empty()) paths.push_back(one);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (paths.empty()) return env->NewStringUTF("nothing to ingest");

    std::string err, problems;
    // ★ ASN first (line one), then the registries — one failing must not lose the other.
    if (!asndb::ingest(paths[0], err)) problems += "asn: " + err + "; ";
    std::vector<std::string> rirs(paths.begin() + 1, paths.end());
    if (!rirs.empty() && !geoip::ingest(rirs, err)) problems += "geoip: " + err;
    return env->NewStringUTF(problems.c_str());
}

/** ★ The key the public directory issued us, so /vibeserver.json can answer its challenge and
 *  prove this address really is this receiver. Never echoed — a nonce in, an HMAC out. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDirectoryKey(JNIEnv* env, jobject, jstring k) {
    const char* c = k ? env->GetStringUTFChars(k, nullptr) : nullptr;
    vibe::LocalSdrShim::setDirectoryKey(c ? c : "");
    if (c) env->ReleaseStringUTFChars(k, c);
}

/** ★★★ HOW FAR THROUGH THE BENCHMARK IS — the same figures the Linux/web setup page draws its
 *  bar from (vibe::benchProgressJson, served there over HTTP). The app measured for two minutes
 *  behind the word "Measuring…" and nothing else, on the device LEAST able to spare the wait,
 *  while the engine had step/steps/label ready the whole time (Stuart, 2026-09-22: "no progress
 *  bar like the VibeServer Linux app either").
 *  ★ Polled rather than pushed: the benchmark runs on its own thread and a poll cannot get in its
 *    way, where an event emitted per step would cross onto the JS thread mid-measurement — which
 *    is the thing being measured. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeBenchProgress(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::benchProgressJson().c_str());
}

/** ★★★ THE AIRSPY'S CONTROLS, FOR LOCAL HARDWARE — WHICH HAD NO PATH TO THE ENGINE AT ALL.
 *
 *  The app's Airspy panel sent every control through `client.airspyControl(...)`, and that method
 *  exists only on the WebSocket client. Plugged into the phone there is no WebSocket, the call was
 *  written with optional chaining, and so every single control — gain mode, the three stages, both
 *  stage AGCs, bias-T and packing — did nothing at all, silently. The panel looked complete and was
 *  decorative.
 *  ★★★ EXACTLY THE REPORT OUR FIRST AIRSPY OWNER GAVE, twice, across two builds: "Gain control
 *      isn't working at all", "Bias-T is not working", and then the decisive one — "LNA and Mixer
 *      AGC disabled then the sliders moved and no change to the signals at all". With the AGCs off
 *      and the stages written, SOMETHING must change; nothing did, because nothing was written.
 *  ★★ The same shape as the DAB label-scan setting found hours earlier: a native function that
 *     exists, compiles, and is unreachable from the only place that would call it. `?.` is what
 *     makes it silent — see [[android_bridge_missing_reactmethod]].
 *  ★ One entry point taking (field, value) rather than seven exports: the fields are already an
 *    enumerated set on the JS side (the same names the WebSocket message uses), and a seventh
 *    export is a seventh thing to forget. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeAirspyControl(JNIEnv* env, jobject, jstring field, jint value) {
    const char* f = field ? env->GetStringUTFChars(field, nullptr) : nullptr;
    const std::string k = f ? f : "";
    if (f) env->ReleaseStringUTFChars(field, f);
    auto& sh = vibe::LocalSdrShim::instance();
    if      (k == "mode")     sh.setAirspyGainMode((int)value);
    else if (k == "curve")    sh.setAirspyCurve(value != 0);
    else if (k == "lna")      sh.setAirspyStage(0, (int)value);
    else if (k == "mixer")    sh.setAirspyStage(1, (int)value);
    else if (k == "vga")      sh.setAirspyStage(2, (int)value);
    else if (k == "lnaAgc")   sh.setAirspyLnaAgc(value != 0);
    else if (k == "mixerAgc") sh.setAirspyMixerAgc(value != 0);
    else if (k == "biast")    sh.setAirspyBiasT(value != 0);
    else if (k == "packing")  sh.setAirspyPacking(value != 0);
    else LOGI("airspy control '%s' is not one this build knows", k.c_str());
}

/** ★★★ ANDROID RE-ENUMERATION RECOVERY — see LocalSdrShim::usbNeedsFreshFd / adoptFreshUsbFd. Kotlin
 *  polls the first while a server runs and, when it is true, opens the dongle afresh through UsbManager
 *  and hands the new descriptor to the second. The engine dups it; the caller keeps its connection. */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeUsbNeedsFreshFd(JNIEnv*, jobject) {
    return vibe::LocalSdrShim::instance().usbNeedsFreshFd() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeAdoptFreshUsbFd(JNIEnv*, jobject, jint fd) {
    return vibe::LocalSdrShim::instance().adoptFreshUsbFd((int)fd) ? JNI_TRUE : JNI_FALSE;
}
/** ★★ The radio attached again — spend the fresh-fd back-off. See LocalSdrShim::usbRadioAttached. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeUsbRadioAttached(JNIEnv*, jobject) {
    vibe::LocalSdrShim::instance().usbRadioAttached();
}
/** ★★★ Keep radio alive — see LocalSdrShim::setKeepRadioAlive. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetKeepRadioAlive(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setKeepRadioAlive(on == JNI_TRUE);
}
/** ★★★ THE GONE-RADIO RULES, ONE COPY (vibe_usb_recovery.h, tested by vibeserver/test-fd-radio-recovery.cpp).
 *  VibeServerRestore keeps the departure stamp; the verdicts on it are read from here, never re-written
 *  in Kotlin — a rule written twice is a rule that will disagree with itself. */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGiveUpOnGoneRadio(JNIEnv*, jobject, jboolean stamped, jlong goneMs,
                                                          jboolean keepAlive) {
    return vibe::usbrecovery::giveUpOnGoneRadio(stamped == JNI_TRUE, (long long)goneMs, keepAlive == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeHoldCpuAwake(JNIEnv*, jobject, jboolean stamped, jlong goneMs) {
    return vibe::usbrecovery::holdCpuAwake(stamped == JNI_TRUE, (long long)goneMs) ? JNI_TRUE : JNI_FALSE;
}
/** ★★ Dead handle, whether or not a fresh fd is wanted right now — see LocalSdrShim::usbHandleDead. */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeUsbHandleDead(JNIEnv*, jobject) {
    return vibe::LocalSdrShim::instance().usbHandleDead() ? JNI_TRUE : JNI_FALSE;
}

/** ★ The name the USB descriptor gives this dongle, handed down from Kotlin because the
 *  fd-open path leaves librtlsdr with no index to look it up from. See setUsbModelName(). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetUsbModelName(JNIEnv* env, jobject, jstring k) {
    const char* c = k ? env->GetStringUTFChars(k, nullptr) : nullptr;
    vibe::LocalSdrShim::setUsbModelName(c ? c : "");
    if (c) env->ReleaseStringUTFChars(k, c);
}

/** ★★★ SEVERAL RADIOS FROM ONE ADDRESS. Default is to refuse — a single visitor once took BOTH
 *  radios of a public receiver by opening a tab on each — but an owner may allow it, and on a
 *  SHARED receiver it is the difference between a household being one listener and being three.
 *  ★ It is also what makes a phone and its watch work together: they leave by one address, so the
 *    default reads them as one visitor holding two radios (GitHub #21). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetOneRadioPerIp(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setOneRadioPerIp(on == JNI_TRUE);
}

/** ★★★ THE CAP, which the switch above is now a wrapper for. 1 = the old rule, 0 = no limit, 2 =
 *  hear one radio against another without being able to take the whole site. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetMaxRadiosPerIp(JNIEnv*, jobject, jint cap) {
    vibe::LocalSdrShim::instance().setMaxRadiosPerIp(cap < 0 ? 0 : (int)cap);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetMaxUsers(JNIEnv*, jobject, jint n) {
    vibe::LocalSdrShim::setVibeServerMaxUsers(n < 1 ? 1 : (int)n);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetTuneLimits(JNIEnv* env, jobject,
                                                      jstring allow, jstring block) {
    const char* a = allow ? env->GetStringUTFChars(allow, nullptr) : nullptr;
    const char* b = block ? env->GetStringUTFChars(block, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerTuneLimits(a ? a : "", b ? b : "");
    if (a) env->ReleaseStringUTFChars(allow, a);
    if (b) env->ReleaseStringUTFChars(block, b);
}

/* ★ DAB policy from the Android GUI: whether DAB may borrow 2.048 MS/s on a receiver
 *  configured slower, and which modes and decoders the owner has switched off. Android never
 *  serves the browser setup page (g_vsNativeSetup), so anything added there is invisible on a
 *  phone — which is exactly what happened: "none of the new settings are on the xcover". */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRawIq(JNIEnv*, jobject, jint mode, jint max, jint lanMaxHz) {
    vibe::LocalSdrShim::setVibeServerRawIq((int)mode, (int)max, (int)lanMaxHz);
}
/* ★★ 12-10 PSK Reporter's own 24 h totals through VibeHttp.getStats: Kotlin streams the ~1.6 MB answer and hands back
 *  only the two small arrays, which go to the sink (vibe_spot_report.h StatsScanner) as one chunk. */
static bool jniStatsGet(const std::string& url, const std::function<bool(const char*, size_t)>& sink, std::string& err) {
    if (!g_vm || !g_httpCls || !g_httpStats) { err = "the phone's web client is not ready yet"; return false; }
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { err = "the phone's web client is not ready yet"; return false; }
        attached = true;
    }
    std::string out;
    jstring ju = env->NewStringUTF(url.c_str());
    if (auto r = (jstring)env->CallStaticObjectMethod(g_httpCls, g_httpStats, ju, (jint)vibe::spotreport::kStatsMaxBytes)) {
        if (const char* c = env->GetStringUTFChars(r, nullptr)) { out = c; env->ReleaseStringUTFChars(r, c); }
        env->DeleteLocalRef(r);
    }
    env->DeleteLocalRef(ju);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    if (attached) g_vm->DetachCurrentThread();
    if (out == "!toobig") { err = "PSK Reporter's answer was over " + std::to_string(vibe::spotreport::kStatsMaxBytes >> 20) + " MB, so it was not read"; return false; }
    if (out.empty()) { err = "PSK Reporter could not be reached"; return false; }
    sink(out.data(), out.size());
    return true;
}
/* ★★ V12 beta90 PSK REPORTER / THE DMR ID LOOKUP (docs/v12/PSK-REPORTER.md, DMR-ID.md). The ranking and RadioID's
 *  answers come through VibeHttp (jniHttpGet — resolved by nativeInitRadioDns on a Java thread); without it they are off.
 *  The antenna: the owner's text, else the radio's one named port (antennaNames). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetSpotReporting(JNIEnv* env, jobject, jboolean on, jstring call, jdouble lat, jdouble lon,
                                                       jstring antenna, jstring antennaNames, jboolean wsprnet, jstring wsprCall,
                                                       jboolean stats) {
    const std::string grid = std::isfinite(lat) && std::isfinite(lon) ? vibe::spotreport::gridOf(lat, lon) : std::string();
    std::string ant = jstr(env, antenna);
    if (ant.empty()) { const auto n = vibe::portnames::parse(jstr(env, antennaNames)); if (n.size() == 1) ant = n[0].second; }
    // ★ jniHttpGet answers "" until VibeHttp is resolved (nativeInitRadioDns), whichever comes first
    vibe::LocalSdrShim::setSpotReportFetcher([](const std::string& u) { return jniHttpGet(u, "application/json"); });
    vibe::LocalSdrShim::setSpotReportStatsFetcher(jniStatsGet);   // ★★ 12-10 PSK Reporter's own totals (opt-in)
    vibe::LocalSdrShim::setSpotReporting(on == JNI_TRUE, jstr(env, call), grid, ant, wsprnet == JNI_TRUE, jstr(env, wsprCall), stats == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDmrIdLookup(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setDmrIdLookup(on == JNI_TRUE, [](const std::string& u) { return jniHttpGet(u, "application/json"); });
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRttySkimWorkers(JNIEnv*, jobject, jint n) {
    // ★ V12 the RTTY skimmer's search workers; 0 = this device's default (vibe::rttySkimDefaultWorkers)
    vibe::LocalSdrShim::setRttySkimWorkers(n < 0 ? 0 : (int)n);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDecoderMax(JNIEnv*, jobject, jint max) {
    // ★ One process, one radio on Android: no slot directory, so the limit is counted in-process.
    vibe::LocalSdrShim::setDecoderMax(max < 0 ? 0 : (int)max);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetNbWide(JNIEnv*, jobject, jint mode) {
    vibe::LocalSdrShim::setVibeServerNbWide((int)mode);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVfoB(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerVfoB(on == JNI_TRUE);   // ★★ V12 VFO A/B — the owner's switch
}
/* ★★ V12 BACKGROUND DECODING + THE GALLERY on the Android server (ServerModeScreen → VibeServerBoot) — the same engine
 *  calls vibeserver/main.cpp makes: the radio's profiles (RadioConfig::bgDecode's JSON), the gallery's directory, size and
 *  two switches, the radio's label on each item and the serial kept out of them. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetBackgroundDecoding(JNIEnv* env, jobject, jstring json) {
    std::string err;
    vibe::LocalSdrShim::setBackgroundDecoding(jstr(env, json), err);
    return env->NewStringUTF(err.c_str());   // ★ "" = applied; else why not (the old settings stay)
}
/* ★★★ V12 THE IDLE DX SCANNER on the Android server (ServerModeScreen → VibeServerBoot) — main.cpp's setDxScan and the
 *  radio's DX log file. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDxScan(JNIEnv* env, jobject, jstring json) {
    std::string err;
    vibe::LocalSdrShim::setDxScan(jstr(env, json), err);
    return env->NewStringUTF(err.c_str());   // ★ "" = applied; else why not (the old settings stay)
}
/* ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS on the Android server (ServerModeScreen → VibeServerBoot) — main.cpp's
 *  setAdsbFeed. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAdsbFeed(JNIEnv* env, jobject, jstring json) {
    std::string err;
    vibe::LocalSdrShim::setAdsbFeed(jstr(env, json), err);
    return env->NewStringUTF(err.c_str());   // ★ "" = applied; else why not (the old settings stay)
}
/* ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEED SOURCES on the Android server (ServerModeScreen → VibeServerBoot) — main.cpp's
 *  applyAircraftFeeds for a one-process server: the phone owns them (no front door, no loopback ingest). */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAircraftFeeds(JNIEnv* env, jobject, jstring json) {
    std::string err;
    vibe::LocalSdrShim::setAircraftFeeds(jstr(env, json), err, false);
    return env->NewStringUTF(err.c_str());   // ★ "" = applied; else why not (the running sources stay)
}
/* ★★ beta96 follow-up TEST / FIND AN AIRCRAFT FEED BEFORE SAVING (vibe_feed_test.h; docs/v12/FEED-TEST.md): {"src":{…}} or
 *  {"find":"host[:port]"} → JSON. Blocks ~5 s: the module calls it on a worker thread, never the UI or audio thread. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeFeedTest(JNIEnv* env, jobject, jstring json) {
    const std::string out = vibe::LocalSdrShim::feedTestJson(jstr(env, json));
    return env->NewStringUTF(out.c_str());
}
/* ★★ V12 beta96 the standalone AIR & SEA map's limits (vibe_airsea_viewers.h). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAirSeaViewers(JNIEnv*, jobject, jint maxViewers, jint minutes) {
    vibe::LocalSdrShim::setAirSeaViewers((int)maxViewers, (int)minutes);
}
/* ★★ b101 LIVE NOW's limit (vibe_gallery_live.h). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGalleryLiveViewers(JNIEnv*, jobject, jint maxViewers) {
    vibe::LocalSdrShim::setGalleryLiveViewers((int)maxViewers);
}
// ★★★ b101 (audit 12-05) the owner's heat rule (Server mode → DECODERS AT ONCE; the remote page's Processor card)
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetHeatRule(JNIEnv*, jobject, jboolean on, jint atC) {
    vibe::LocalSdrShim::setHeatRule(on == JNI_TRUE, (int)atC);
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeHeatSource(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::heatSource().c_str());
}
// ★★★ b101-setup-parity (Stuart 12-05: "The setup screens need full feature parity regardless if on the phone tv or web") —
//    the Setup page's controls that had no engine hook on Android (check-remote-keys NOT_ON_ANDROID): Hide DC spike, a shared
//    dial's per-listener extras, DAB own station per listener — main.cpp's setters, one process, applied by VibeServerBoot.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDcSpikeRepair(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setDcSpikeRepair(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetSharedExtras(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setVibeServerSharedExtras(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDabOwnStation(JNIEnv*, jobject, jint mode) {
    vibe::LocalSdrShim::instance().setDabOwnStation(mode < -1 ? -1 : mode > 1 ? 1 : (int)mode);
}
// ★★★ b101-setup-parity Decode everything in range's plan for the phone's own screen (drawn while the server is stopped)
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeBgPlan(JNIEnv* env, jobject, jdouble centre, jdouble rate, jstring skip, jdouble lat, jdouble lon) {
    return env->NewStringUTF(vibe::LocalSdrShim::bgPlanJson((double)centre, (double)rate, jstr(env, skip), (double)lat, (double)lon).c_str());
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDxLogFile(JNIEnv* env, jobject, jstring path) {
    vibe::LocalSdrShim::setDxLogFile(jstr(env, path));
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGallery(JNIEnv* env, jobject, jstring dir, jdouble limitMb,
                                                   jboolean publicRead, jboolean saveLive, jstring label, jstring serial) {
    const std::string s = jstr(env, serial);
    std::vector<std::string> serials;
    if (!s.empty()) serials.push_back(s);
    vibe::LocalSdrShim::setGalleryRedact(serials);   // ★★★ before the label: a serial never reaches an item
    vibe::LocalSdrShim::setGallery(jstr(env, dir), (double)limitMb, publicRead == JNI_TRUE, saveLive == JNI_TRUE);
    vibe::LocalSdrShim::setGalleryRadioLabel(jstr(env, label));
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetCommunityMap(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::setCommunityMap(on == JNI_TRUE);   // ★★ V12 beta94 the community map (vibe_community.h)
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetLandingLinks(JNIEnv* env, jobject, jstring what, jstring where) {
    vibe::LocalSdrShim::setLandingLinks(jstr(env, what), jstr(env, where));   // ★★ V12 beta98 (vibe_landing_viewers.h)
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetOtherServers(JNIEnv* env, jobject, jstring list) {
    vibe::LocalSdrShim::setOtherServers(jstr(env, list));   // ★★★ "Other servers I host" (vibe_other_servers.h)
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetCommunityModesOff(JNIEnv* env, jobject, jstring csv) {
    vibe::LocalSdrShim::setCommunityModesOff(jstr(env, csv));
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeBackgroundCaps(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::backgroundCapsJson().c_str());
}
/* ★★★ V12 WHAT THIS RADIO CAN DO (vibe_radio_caps.h) — the SAME function the Setup page's tabs and the server's `modes`
 *  offer are drawn from, so the phone's server screen can never offer a mode or a setting the Setup page hides (Stuart,
 *  2026-11-05). From the radio's facts as the screen knows them while the server is STOPPED: driver, its USB model name
 *  (a V4), direct sampling, a converter. Pure: no radio is opened. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRadioCapsFor(JNIEnv* env, jobject, jstring driver, jstring model, jboolean autoDs,
        jint directSampling, jdouble convOffsetHz, jdouble convLoHz, jdouble convHiHz) {
    const vibecaps::Facts f = vibecaps::factsFromConfig(jstr(env, driver), (double)convOffsetHz, (double)convLoHz,
                                                        (double)convHiHz, autoDs == JNI_TRUE, (int)directSampling, jstr(env, model));
    return env->NewStringUTF(vibecaps::toJson(vibecaps::compute(f)).c_str());
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeValidateBackgroundDecoding(JNIEnv* env, jobject, jstring json, jdouble rate,
        jint slotCap, jdouble lockCentre, jboolean ismOk, jboolean ndbOk, jboolean aisOk) {
    const std::string e = vibe::LocalSdrShim::validateBackgroundDecoding(jstr(env, json), (double)rate, (int)slotCap,
        (double)lockCentre, ismOk == JNI_TRUE, ndbOk == JNI_TRUE, aisOk == JNI_TRUE);
    return env->NewStringUTF(e.c_str());
}
/* ★★★ THE SDRplay CARD (the Setup page's, Stuart 2026-11-04: "since SDRPlay is now on android all the sdrplay settings
 *  need porting over") — the calls vibeserver/main.cpp makes at start-up, in its order: the two notch STARTING states,
 *  then automatic notching over them, who may toggle them, the model-only filters, DAB decimation, the RF AGC, the DAB
 *  AGC target and the IF AGC target with its lock. ★ Every value DEFINITE: the phone's process outlives a server, and
 *  these live in g_dsp, so a choice from the last run must never carry into this one. Inert on any other radio (each
 *  setter checks useSdrplay). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRspFrontEnd(JNIEnv*, jobject, jboolean rfNotch, jboolean dabNotch,
        jboolean autoNotch, jboolean userNotch, jboolean amNotch, jboolean hdr, jboolean extRef, jboolean dabDecim,
        jboolean rfAgc, jboolean dabAgcOverride, jint dabAgcTarget, jint agcSet, jboolean agcSetLock) {
    vibe::LocalSdrShim::setVibeServerRfNotch(rfNotch == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerDabNotch(dabNotch == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerAutoNotch(autoNotch == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerUserNotch(userNotch == JNI_TRUE);
    auto& s = vibe::LocalSdrShim::instance();
    s.setRspHdr(hdr == JNI_TRUE);
    s.setRspAmNotch(amNotch == JNI_TRUE);
    s.setRspExtRef(extRef == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerDabAgc(dabAgcOverride == JNI_TRUE, (int)dabAgcTarget);
    vibe::LocalSdrShim::setVibeServerRfAgc(rfAgc == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerRspDabDecim(dabDecim == JNI_TRUE);
    s.setIfAgcSetPoint((int)agcSet);
    vibe::LocalSdrShim::setVibeServerAgcSetLock(agcSetLock == JNI_TRUE);
}
/* ★★ The Airspy HF+'s calibration in parts per BILLION (RadioConfig::ppb) — main.cpp's setAhfCalibrationPpb. Inert on any
 *  other radio. Definite: 0 = none, sent as "never set" so the radio's own flash calibration stays (main.cpp skips 0). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetAhfPpb(JNIEnv*, jobject, jint ppb) {
    vibe::LocalSdrShim::instance().setAhfCalibrationPpb(ppb == 0 ? INT32_MIN : (int)ppb);
}
/* ★★ V12 VibeAGC for SDRplay — the owner's choice (0 automatic: on with the OpenRSP driver, 1 on, 2 off), RadioConfig::rspVibeAgc. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRspVibeAgc(JNIEnv*, jobject, jint choice) {
    vibe::LocalSdrShim::setVibeServerRspVibeAgc((int)choice);
}
/* ★★★ A RADIO THAT FELL OVER AT A RATE A MODE BOOSTED TO — the same guard as the daemon's (vibe_rate_guard.h), kept in
 *  the app's files dir. setRateGuardBase BEFORE setDabPolicy: a marker left by a run that died at a boosted rate turns
 *  the rate switch off there. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRateGuardBase(JNIEnv* env, jobject, jstring base) {
    const char* c = base ? env->GetStringUTFChars(base, nullptr) : nullptr;
    vibe::LocalSdrShim::setRateGuardBase(c ? c : "");
    if (c) env->ReleaseStringUTFChars(base, c);
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRateGuardJson(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::rateGuardJson().c_str());
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRateGuardClear(JNIEnv*, jobject) {
    vibe::LocalSdrShim::rateGuardClear();
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDabPolicy(JNIEnv* env, jobject,
                                                     jboolean rateBoost, jboolean adsb256, jboolean ism256, jstring blockedCsv) {
    // ★ rateBoost is the GENERAL rate switch now (DAB and ADS-B); adsb256 = ADS-B at 2.56 MS/s on an RTL, which
    //   the shim honours only with the switch on. Both set on every start, so neither outlives the config.
    vibe::LocalSdrShim::setVibeServerDabRateBoost(rateBoost == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerAdsb256(adsb256 == JNI_TRUE);
    vibe::LocalSdrShim::setVibeServerIsm256(ism256 == JNI_TRUE);   // ★ V12 ISM at 2.56 MS/s (RTL), its twin
    const char* b = blockedCsv ? env->GetStringUTFChars(blockedCsv, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerBlockedModes(b ? b : "");
    if (b) env->ReleaseStringUTFChars(blockedCsv, b);
}

/* ★★★ WHERE A NEW LISTENER STARTS — ON ANDROID TOO (2026-09-28). The daemon has always told the shim
 *  its landing (main.cpp → setVibeServerLanding); the Android boot never did, so on the phone and the
 *  TV the landing only ever reached the server as the START frequency, and a new session was never
 *  landed at all. hz <= 0 or an empty mode = no landing, which is what an app with none set sends. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLanding(JNIEnv* env, jobject, jdouble hz, jstring mode) {
    const char* m = mode ? env->GetStringUTFChars(mode, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerLanding((double)hz, m ? m : "");
    if (m) env->ReleaseStringUTFChars(mode, m);
}
/** ★★★ A DAB STATION AS THE LANDING — block index into kBandIII (-1 = none) and the service SId. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLandingDab(JNIEnv*, jobject, jint ch, jint sid) {
    vibe::LocalSdrShim::setVibeServerLandingDab((int)ch, sid > 0 ? (uint32_t)sid : 0u);
}
/** ★★ V12: ADS-B as the landing, and keep it running when nobody is connected — see LocalSdrShim::setVibeServerLandingAdsb. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerLandingAdsb(JNIEnv*, jobject, jboolean land, jboolean keep) {
    vibe::LocalSdrShim::setVibeServerLandingAdsb(land == JNI_TRUE, keep == JNI_TRUE);
}
/** ★ The radio's display name ("SDR display name"); empty = the name from the USB port. */
/** ★★ The owner's Broadcast FM defaults + REMEMBER / RETURN — the server config's JSON (its fm* keys are read, the
 *  rest ignored). See LocalSdrShim::setVibeServerFmDefaults. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetVibeServerFmDefaults(JNIEnv* env, jobject, jstring json) {
    const char* c = json ? env->GetStringUTFChars(json, nullptr) : nullptr;
    vibe::LocalSdrShim::setVibeServerFmDefaults(c ? c : "{}");
    if (c) env->ReleaseStringUTFChars(json, c);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetRadioLabel(JNIEnv* env, jobject, jstring name) {
    const char* c = name ? env->GetStringUTFChars(name, nullptr) : nullptr;
    vibe::LocalSdrShim::setRadioLabel(c ? c : "");
    if (c) env->ReleaseStringUTFChars(name, c);
}
/** ★ The Band III blocks, from the table the receiver tunes — for the app's DAB landing selector,
 *  which stores an INDEX into it. `[{"name":"5A","hz":174928000},…]` */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeDabBlocksJson(JNIEnv* env, jobject) {
    std::string j = "[";
    for (size_t i = 0; i < vibedab::kBandIIICount; ++i)
        j += std::string(i ? "," : "") + "{\"name\":\"" + vibedab::kBandIII[i].name + "\",\"hz\":"
           + std::to_string(vibedab::kBandIII[i].centreHz) + "}";
    return env->NewStringUTF((j + "]").c_str());
}

/* ★★★ THE MULTIPLEX (AND STATION) THIS RECEIVER WAS LEFT ON — SURVIVING A RESTART ON ANDROID TOO.
 *  On Linux the shim's vsPersist("{\"dabChannel\":…,\"dabSid\":…}") reaches the daemon's persist
 *  handler and lands in config.json, and main.cpp hands it back at the next start. Android registered
 *  NO handler, so every patch went nowhere and a TV left in DAB came back on WFM after the app was
 *  restarted — the exact fault Stuart reported on 2026-09-24, still open on this platform.
 *  ★★ This file is the whole of it: two numbers, "<block> <sid>", rewritten atomically whenever the
 *     shim reports them and read back here, at start, into setVibeServerDabChannel.
 *  ★ Only the DAB pair is kept. The shim also persists admin gain nudges and the like through this
 *    same handler; on Android those settings belong to the APP's own store (the server screen), so
 *    they are deliberately not written here — a second store for them would be a second truth. */
static std::mutex  g_dabMemMtx;
static std::string g_dabMemPath;
static int         g_dabMemCh = -1;
static uint32_t    g_dabMemSid = 0;
static bool dabMemNum(const std::string& patch, const char* key, long long& out) {
    const std::string k = std::string("\"") + key + "\"";
    size_t p = patch.find(k);
    if (p == std::string::npos) return false;
    p = patch.find(':', p + k.size());
    if (p == std::string::npos) return false;
    char* end = nullptr;
    const long long v = std::strtoll(patch.c_str() + p + 1, &end, 10);
    if (end == patch.c_str() + p + 1) return false;
    out = v;
    return true;
}
static void dabMemWriteLocked() {
    if (g_dabMemPath.empty()) return;
    const std::string tmp = g_dabMemPath + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) { LOGE("DAB memory: cannot write %s", tmp.c_str()); return; }
    std::fprintf(f, "%d %u\n", g_dabMemCh, (unsigned)g_dabMemSid);
    std::fclose(f);
    if (std::rename(tmp.c_str(), g_dabMemPath.c_str()) != 0)
        LOGE("DAB memory: cannot replace %s", g_dabMemPath.c_str());
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDabMemoryPath(JNIEnv* env, jobject, jstring path) {
    const char* c = path ? env->GetStringUTFChars(path, nullptr) : nullptr;
    const std::string p = c ? c : "";
    if (c) env->ReleaseStringUTFChars(path, c);
    int ch = -1; unsigned sid = 0;
    {
        std::lock_guard<std::mutex> lk(g_dabMemMtx);
        g_dabMemPath = p;
        g_dabMemCh = -1; g_dabMemSid = 0;
        if (!p.empty()) {
            if (FILE* f = std::fopen(p.c_str(), "r")) {
                if (std::fscanf(f, "%d %u", &ch, &sid) == 2 && ch >= 0) { g_dabMemCh = ch; g_dabMemSid = sid; }
                else { ch = -1; sid = 0; }
                std::fclose(f);
            }
        }
    }
    vibe::LocalSdrShim::setVibeServerDabChannel(ch, sid);
    vibe::LocalSdrShim::setConfigPersistHandler([](const std::string& patch) {
        long long v = 0;
        std::lock_guard<std::mutex> lk(g_dabMemMtx);
        bool changed = false;
        if (dabMemNum(patch, "dabChannel", v)) { g_dabMemCh = v >= 0 ? int(v) : -1; changed = true; }
        if (dabMemNum(patch, "dabSid", v))     { g_dabMemSid = v > 0 ? uint32_t(v) : 0u; changed = true; }
        if (changed) { if (g_dabMemCh < 0) g_dabMemSid = 0; dabMemWriteLocked(); }
    });
}

/* ★ DAB whole-multiplex label scan: -1 = the build's default (off on 32-bit ARM = VibeServer Lite, on
 *  elsewhere), 0 off, 1 on. Only the Lite screen offers it (Stuart, 2026-09-19). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetDabScanLabels(JNIEnv*, jobject, jint mode) {
    vibe::LocalSdrShim::instance().setDabScanLabels((int)mode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGainLimits(JNIEnv* env, jobject,
                                                      jstring csv, jint rest, jboolean agcLock,
                                                      jstring ifCsv) {
    const char* c = csv ? env->GetStringUTFChars(csv, nullptr) : nullptr;
    vibe::LocalSdrShim::setGainLimits(c ? c : "");
    if (c) env->ReleaseStringUTFChars(csv, c);
    /* ★★★ THE IF CEILINGS TRAVEL WITH THE GAIN CEILINGS, on the SAME call. They are the same
     *  kind of thing — the owner's per-band rules — and the Linux server applies them together
     *  for the same reason. A separate entry point would be one more pair of ends that can
     *  disagree, which is precisely how the notice path sat wired at one end for months. */
    const char* i = ifCsv ? env->GetStringUTFChars(ifCsv, nullptr) : nullptr;
    vibe::LocalSdrShim::setIfBwLimits(i ? i : "");
    if (i) env->ReleaseStringUTFChars(ifCsv, i);
    vibe::LocalSdrShim::setRestGain((int)rest);
    vibe::LocalSdrShim::setAgcLock(agcLock == JNI_TRUE);
}

/** ★★ THE CEILING AS A SETTING, plus the HackRF's per-band split and the sample-rate pin — the
 *  phone's half of the setup page's gain lock. SEPARATE from nativeSetGainLimits, matching the
 *  note in VibeServerBoot: these are independent settings and a combined setter is what lets one
 *  of them be forgotten on a path that sets the others.
 *  ★ The SDRplay's IF ceiling is deliberately absent — there is no SDRplay on Android, and a
 *    control with no radio to act on is the thing AGENTS.md says to remove rather than ship inert. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGainLock(JNIEnv* env, jobject,
                                                    jstring locks, jstring splits, jboolean rateLock,
                                                    jstring curves) {
    const char* l = locks ? env->GetStringUTFChars(locks, nullptr) : nullptr;
    vibe::LocalSdrShim::setGainLocks(l ? l : "");
    if (l) env->ReleaseStringUTFChars(locks, l);
    const char* c = splits ? env->GetStringUTFChars(splits, nullptr) : nullptr;
    vibe::LocalSdrShim::setGainSplits(c ? c : "");
    if (c) env->ReleaseStringUTFChars(splits, c);
    /* ★ The Airspy R2 / Mini's curve per limited band — in the same call as the locks it sits
     *  beside, for the reason given above: one screen, one apply. */
    const char* cv = curves ? env->GetStringUTFChars(curves, nullptr) : nullptr;
    vibe::LocalSdrShim::setGainCurves(cv ? cv : "");
    if (cv) env->ReleaseStringUTFChars(curves, cv);
    vibe::LocalSdrShim::setVibeServerRateLock(rateLock == JNI_TRUE);
}

/** RTL gain automation: overload protection (manual gain) and the AGC proper. See the shim. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetGainAutomation(JNIEnv*, jobject,
                                                          jboolean protect, jboolean agc) {
    vibe::LocalSdrShim::setOverloadProtect(protect == JNI_TRUE);
    vibe::LocalSdrShim::instance().setVibeAgcRtl(agc == JNI_TRUE);
}

/** What is hosting this server — see LocalSdrShim::setServerHost. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetServerHost(JNIEnv* env, jobject, jstring label) {
    const char* c = label ? env->GetStringUTFChars(label, nullptr) : nullptr;
    vibe::LocalSdrShim::setServerHost(c ? std::string(c) : std::string());
    if (c) env->ReleaseStringUTFChars(label, c);
}

/** The tuner's IF filter follows the zoom (RTL only) — the phone's half of the web setup page's
 *  "IF filter follows the zoom". See LocalSdrShim::setTunerBwAuto. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeSetTunerBwAuto(JNIEnv*, jobject, jboolean on) {
    vibe::LocalSdrShim::instance().setTunerBwAuto(on == JNI_TRUE);
}

/** ★★ THE RADIO'S REAL GAIN LADDER, so the phone's limiter slider is over steps the hardware
 *  actually has rather than a scale invented in the GUI — the same rule the setup page follows.
 *  `lnaStates` is the RSP's RF POSITION count (0 otherwise): its limit is a position, not dB. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeGainStepsJson(JNIEnv* env, jobject) {
    auto& sh = vibe::LocalSdrShim::instance();
    std::string j = "{\"gains\":[";
    const std::vector<int> g = sh.getTunerGains();
    for (size_t i = 0; i < g.size(); i++) { if (i) j += ','; j += std::to_string(g[i]); }
    j += "],\"lnaStates\":" + std::to_string(sh.rfGainPositions()) + "}";
    return env->NewStringUTF(j.c_str());
}

/** ★ V12 the region defaults of the decoder switches (vibe_decoder_reach.h) — ServerModeScreen draws the reason beside
 *  each one and keeps the owner's explicit choice ("+same" on / "same" off). `{}` = region unknown. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeRegionDefaultsJson(JNIEnv* env, jobject) {
    return env->NewStringUTF(vibe::LocalSdrShim::regionDefaultsJson().c_str());
}

/** The server's OWN band list, so the phone's band limiter cannot drift from the edges the
 *  server enforces — the same reason the setup page takes its bands from the server. */
extern "C" JNIEXPORT jstring JNICALL
Java_com_vibesdr_app_VibeLocalSDR_nativeBandsJson(JNIEnv* env, jobject) {
    std::string j = "[";
    const auto& bs = vibebands::namedBands();
    for (size_t i = 0; i < bs.size(); ++i)
        j += std::string(i ? "," : "") + "{\"id\":\"" + bs[i].id + "\",\"label\":\""
           + bs[i].label + "\",\"lo\":" + std::to_string((long long)bs[i].lo)
           + ",\"hi\":" + std::to_string((long long)bs[i].hi) + "}";
    j += "]";
    return env->NewStringUTF(j.c_str());
}
