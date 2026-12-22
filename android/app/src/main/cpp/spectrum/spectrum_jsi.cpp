// VibeSDR — the SpectrumEngine as a JSI host object (docs/NATIVE-SPECTRUM-ENGINE.md, stage 1).
//
// ONE object, reachable from BOTH runtimes: WaterfallView creates it on the JS thread
// (global.__vibeSpectrumCreate()) and a worklet captures it, so the same C++ engine is called from JS (push, state)
// and from the UI thread (poll). Every method makes its jsi values in the runtime that called it.
// ★ Images and paths come from the vibe_rnskia exports of the patched react-native-skia: made on the engine thread,
//   wrapped here on the UI runtime WITHOUT external memory pressure (cheap dispose — the worklet disposes the
//   previous one itself).
#include "spectrum_engine.h"
#include "spec_socket.h"
#include "meter_core.h"
#include "meter_state.h"
#include "auto_squelch_hook.h"
#include "av_playout_hook.h"
#include "binaural_live.h"
#include "label_layout.h"
#include <deque>
#include <map>
#include <mutex>
#include <jsi/jsi.h>
#include <algorithm>
#if __has_include(<jsi/instrumentation.h>)
#  include <jsi/instrumentation.h>   // ★ 12-17 the heap snapshot (dev/heap)
#endif
#include <react-native-skia/VibeExport.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#if defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
/* ★★ 12-18 THE GARBAGE COLLECTOR's PRIORITY (Stuart: "make sure the priority fix for the js/garbage is in"). Hermes's
 *  concurrent collector runs on its own thread, "hades", created with the JS thread's class (USER_INTERACTIVE), which
 *  macOS puts on an M5's S-cores; it was 0.39 s of every 10 s on the SDR screen. There is no public call that sets
 *  ANOTHER thread's class, so: the kernel's THREAD_QOS_POLICY (flavour 9 — public call, the struct is xnu's) and, if
 *  that is refused, the public latency + throughput tiers. Returns what was done, read back, for vibesdr://dev/qos. */
namespace {
struct VibeThreadQos { integer_t qos_tier; integer_t tier_importance; };
constexpr thread_policy_flavor_t kVibeThreadQosPolicy = 9;
std::string vibeSetNamedThreadQos(const char* want, int tier) {   // tier: 3 UTILITY, 4 LEGACY, 5 USER_INITIATED, 6 USER_INTERACTIVE
    thread_act_array_t th = nullptr; mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &th, &n) != KERN_SUCCESS) return "task_threads failed";
    std::string out;
    for (mach_msg_type_number_t i = 0; i < n; i++) {
        pthread_t pt = pthread_from_mach_thread_np(th[i]);
        char nm[64] = {0};
        if (pt) pthread_getname_np(pt, nm, sizeof nm);
        if (pt && std::strcmp(nm, want) == 0) {
            VibeThreadQos q{tier, 0};
            kern_return_t kr = thread_policy_set(th[i], kVibeThreadQosPolicy, (thread_policy_t)&q, 2);
            VibeThreadQos rb{-1, -1}; mach_msg_type_number_t cnt = 2; boolean_t def = false;
            kern_return_t kg = thread_policy_get(th[i], kVibeThreadQosPolicy, (thread_policy_t)&rb, &cnt, &def);
            out += std::string(want) + ": qos kr=" + std::to_string(kr) + " now=" + (kg == KERN_SUCCESS ? std::to_string(rb.qos_tier) : "?");
            if (kr != KERN_SUCCESS) {   // the public tiers: 1 = most responsive … 5; utility-like = 3
                const int lt = tier >= 6 ? 1 : tier >= 5 ? 2 : 3;
                thread_latency_qos_policy_data_t l{ lt };
                thread_throughput_qos_policy_data_t t{ lt };
                const kern_return_t k1 = thread_policy_set(th[i], THREAD_LATENCY_QOS_POLICY, (thread_policy_t)&l, THREAD_LATENCY_QOS_POLICY_COUNT);
                const kern_return_t k2 = thread_policy_set(th[i], THREAD_THROUGHPUT_QOS_POLICY, (thread_policy_t)&t, THREAD_THROUGHPUT_QOS_POLICY_COUNT);
                out += " tiers kr=" + std::to_string(k1) + "/" + std::to_string(k2);
            }
            out += "; ";
        }
    }
    for (mach_msg_type_number_t i = 0; i < n; i++) mach_port_deallocate(mach_task_self(), th[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)th, n * sizeof(thread_act_t));
    return out.empty() ? std::string("no thread named ") + want : out;
}
}  // namespace
#endif
#endif
// ★ 12-17 TEST: Hermes's sampling profiler, which a release Hermes does not offer to JS (HermesInternal has no
//   enableSamplingProfiler there) — reached through its root API. Apple only; used by the lsv_dev_jsprofile hook.
#if defined(__APPLE__) && __has_include(<hermes/hermes.h>)
#  include <hermes/hermes.h>
#  define VIBE_JS_PROFILE 1
#elif defined(__APPLE__) && __has_include(<hermes-engine/hermes/hermes.h>)
#  include <hermes-engine/hermes/hermes.h>
#  define VIBE_JS_PROFILE 1
#elif defined(__ANDROID__) && defined(VIBE_JS_PROFILE_ANDROID) && __has_include(<hermes/hermes.h>)
#  include <hermes/hermes.h>   // ★ 12-21 the profiler build only (CMake VIBE_JS_PROFILE_ANDROID): libhermesvm linked
#  define VIBE_JS_PROFILE 1
#endif
#if defined(__ANDROID__)
#include <jni.h>
#endif

namespace jsi = facebook::jsi;
using vibespec::SpectrumEngine;

namespace {

void* mkImage(const uint8_t* px, int w, int h, size_t rb) { return vibe_rnskia::makeGray8Image(px, w, h, rb); }
void* mkPath(const float* xy, int n, bool close) { return vibe_rnskia::makePolyPath(xy, n, close); }
void rlImage(void* p) { vibe_rnskia::releaseImage(p); }
void rlPath(void* p) { vibe_rnskia::releasePath(p); }

double num(jsi::Runtime& rt, const jsi::Object& o, const char* k, double dflt) {
    const jsi::Value v = o.getProperty(rt, k);
    return v.isNumber() ? v.asNumber() : dflt;
}
bool flag(jsi::Runtime& rt, const jsi::Object& o, const char* k, bool dflt) {
    const jsi::Value v = o.getProperty(rt, k);
    return v.isBool() ? v.getBool() : dflt;
}

// ── The native spectrum sockets (spec_socket.h), by the id VibeSpecSocket.kt gives each ──────────────────────
std::mutex gSinkMx;
std::map<int, std::shared_ptr<vibespec::SpecSocketSink>> gSinks;
std::shared_ptr<vibespec::SpecSocketSink> sinkFor(int id) {
    std::lock_guard<std::mutex> lk(gSinkMx);
    auto it = gSinks.find(id);
    return it == gSinks.end() ? nullptr : it->second;
}

/** A JS ArrayBuffer that owns its bytes (no copy back to JS land beyond this one). */
class VecBuffer : public jsi::MutableBuffer {
public:
    explicit VecBuffer(std::vector<uint8_t>&& v) : v_(std::move(v)) {}
    size_t size() const override { return v_.size(); }
    uint8_t* data() override { return v_.data(); }
private:
    std::vector<uint8_t> v_;
};

class SpectrumHost : public jsi::HostObject {
public:
    // ★★★ 12-17 gpu = the native GPU renderer draws (docs/v12/NATIVE-GPU-RENDERER.md): no Skia image or path is made.
    explicit SpectrumHost(bool gpu = false)
        : engine_(gpu ? std::make_shared<SpectrumEngine>(SpectrumEngine::gpuMakeImage, SpectrumEngine::gpuMakePath,
                                                         SpectrumEngine::gpuReleaseImage, SpectrumEngine::gpuReleasePath)
                      : std::make_shared<SpectrumEngine>(mkImage, mkPath, rlImage, rlPath)) {
        if (gpu) engine_->setGpu(true);
        vibespec::setCurrentEngine(engine_);   // the native spectrum socket feeds the SDR screen's engine
    }
    ~SpectrumHost() override { vibespec::clearCurrentEngine(engine_.get()); }

    jsi::Value get(jsi::Runtime& rt, const jsi::PropNameID& nameId) override {
        const std::string name = nameId.utf8(rt);
        auto e = engine_;
        auto fn = [&](int argc, auto body) {
            return jsi::Function::createFromHostFunction(rt, nameId, argc,
                [e, body](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
                    return body(r, *e, a, c);
                });
        };
        // ── JS thread ──
        if (name == "push") return fn(6, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            // push(bins: Float32Array, centerHz, bwHz, trueCenterHz | undefined, lastInteractAt, trueBwHz | undefined)
            if (c < 3 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object arr = a[0].asObject(r);
            const jsi::ArrayBuffer buf = arr.getProperty(r, "buffer").asObject(r).getArrayBuffer(r);
            const size_t off = (size_t)arr.getProperty(r, "byteOffset").asNumber();
            const size_t len = (size_t)arr.getProperty(r, "length").asNumber();
            if (off + len * sizeof(float) > buf.size(r)) return jsi::Value::undefined();
            const float* bins = reinterpret_cast<const float*>(buf.data(r) + off);
            const double tc = (c > 3 && a[3].isNumber()) ? a[3].asNumber() : NAN;
            if (c > 4 && a[4].isNumber()) en.setLastInteractAt(a[4].asNumber());   // read at arrival, as enqueueFrame did
            const double tb = (c > 5 && a[5].isNumber()) ? a[5].asNumber() : NAN;
            en.pushFrame(bins, (int)len, a[1].asNumber(), a[2].asNumber(), tc, tb);
            return jsi::Value::undefined();
        });
        if (name == "pushWide") return fn(1, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            // pushWide(frame: Uint8Array) — ★ V12 an SPWB full-capture row the JS socket received (wf_wide.h)
            if (c < 1 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object arr = a[0].asObject(r);
            const jsi::ArrayBuffer buf = arr.getProperty(r, "buffer").asObject(r).getArrayBuffer(r);
            const size_t off = (size_t)arr.getProperty(r, "byteOffset").asNumber();
            const size_t len = (size_t)arr.getProperty(r, "length").asNumber();
            if (off + len > buf.size(r)) return jsi::Value::undefined();
            en.pushWide(buf.data(r) + off, len);
            return jsi::Value::undefined();
        });
        if (name == "setView") return fn(2, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 2) en.setView(a[0].asNumber(), a[1].asNumber());
            return jsi::Value::undefined();
        });
        if (name == "setConfig") return fn(1, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object o = a[0].asObject(r);
            vibespec::EngineConfig k;
            k.width = num(r, o, "width", 0); k.wfTop = num(r, o, "wfTop", 0); k.specH = num(r, o, "specH", 0);
            k.specShow = flag(r, o, "specShow", true); k.peakHold = flag(r, o, "peakHold", true);
            k.smoothTune = flag(r, o, "smoothTune", true); k.boost = flag(r, o, "boost", true); k.targetRows = (int)num(r, o, "targetRows", 0);
            k.displayCapHz = (int)num(r, o, "displayCapHz", 0);
            k.panelHz = (int)num(r, o, "panelHz", 0);
            k.stampViewRows = (int)num(r, o, "stampViewRows", 0);       // ★★ the scale stamps (wf_stamps.h)
            k.stampMinGapRows = (int)num(r, o, "stampMinGapRows", 0);
            k.ringRows = (int)num(r, o, "ringRows", 0);                 // ★★ the ring depth to grow to (wf_ring_grow.h)
            en.setConfig(k);
            return jsi::Value::undefined();
        });
        if (name == "setSettings") return fn(1, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object o = a[0].asObject(r);
            vibedsp::SpectrumProcessorSettings s;
            s.autoContrast = num(r, o, "autoContrast", 5); s.minRangeDb = num(r, o, "minRangeDb", 30);
            s.manual = flag(r, o, "manual", false); s.manualMinDb = num(r, o, "manualMinDb", -120);
            s.manualMaxDb = num(r, o, "manualMaxDb", -20); s.specFloor = num(r, o, "specFloor", 0);
            s.specPeakScale = num(r, o, "specPeakScale", 10); s.smoothingFrames = num(r, o, "smoothingFrames", 5);
            s.avgFrames = num(r, o, "avgFrames", 0); s.spatialSmooth = flag(r, o, "spatialSmooth", true);
            s.peakHold = flag(r, o, "peakHold", true); s.wfBrightness = num(r, o, "wfBrightness", vibedsp::WF_BRIGHT_BASE);
            s.wfContrast = num(r, o, "wfContrast", 0); s.wfSharpness = num(r, o, "wfSharpness", 0);
            {   // ★ An Icom's clipped floor (signalProcessor.ts clipFloorDb): a number, or absent/null = no test.
                const jsi::Value cf = o.getProperty(r, "clipFloorDb");
                s.hasClipFloor = cf.isNumber(); s.clipFloorDb = cf.isNumber() ? cf.asNumber() : 0;
            }
            en.setSettings(s);
            return jsi::Value::undefined();
        });
        if (name == "setInteractAt") return fn(1, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 1 && a[0].isNumber()) en.setLastInteractAt(a[0].asNumber());
            return jsi::Value::undefined();
        });
        if (name == "setBackground") return fn(1, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 1) en.setBackground(a[0].isBool() && a[0].getBool());
            return jsi::Value::undefined();
        });
        // ★★ V12 2026-10-30 the audio's playout delay, ms (−1 = unknown) — the clock waits for the sound (wf_av_sync.h).
        if (name == "rowGeom") return fn(1, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            double lo = 0, span = 0;   // ★★ a tap on an old row tunes by its own scale (#57)
            if (c < 1 || !a[0].isNumber() || !en.rowGeom(a[0].asNumber(), lo, span)) return jsi::Value::null();
            jsi::Array arr(r, 2); arr.setValueAtIndex(r, 0, lo); arr.setValueAtIndex(r, 1, span);
            return arr;
        });
        // ★ 12-17 true = the engine reads the audio delay itself (av_playout_hook.h): WaterfallView skips its 250 ms poll.
        if (name == "nativePlayout") return fn(0, [](jsi::Runtime&, SpectrumEngine&, const jsi::Value*, size_t) -> jsi::Value {
            return jsi::Value(vibespec::playoutProvided());
        });
        // ★ 12-17 true = the engine NOTIFIES when texReady / stamps / the dB window change (event "vibeSpecSocket" type
        //   "engineUi") — WaterfallView then polls on that instead of every 200/250 ms.
        if (name == "uiNotify") return fn(0, [](jsi::Runtime&, SpectrumEngine&, const jsi::Value*, size_t) -> jsi::Value {
            return jsi::Value(vibespec::uiNotifierSet());
        });
        if (name == "setAudioDelay") return fn(1, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            en.setAudioDelay(c >= 1 && a[0].isNumber() ? a[0].asNumber() : -1);
            return jsi::Value::undefined();
        });
        if (name == "setCovered") return fn(1, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 1) en.setCovered(a[0].isBool() && a[0].getBool());
            return jsi::Value::undefined();
        });
        if (name == "liveRange") return fn(0, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value*, size_t) -> jsi::Value {
            int mn, mx;
            if (!en.liveRange(mn, mx)) return jsi::Value::null();   // unchanged since the last read
            jsi::Array out(r, 2);
            out.setValueAtIndex(r, 0, mn); out.setValueAtIndex(r, 1, mx);
            return out;
        });
        // ── UI thread ──
        if (name == "gpuShown") return fn(0, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value*, size_t) -> jsi::Value {
            double v[4]; en.gpuShown(v);
            jsi::Array a(r, 4);
            for (size_t i = 0; i < 4; i++) a.setValueAtIndex(r, i, v[i]);
            return a;
        });
        if (name == "isGpu") return fn(0, [](jsi::Runtime&, SpectrumEngine& en, const jsi::Value*, size_t) -> jsi::Value {
            return jsi::Value(en.gpu());
        });
        if (name == "poll") return fn(0, [](jsi::Runtime& r, SpectrumEngine& en, const jsi::Value*, size_t) -> jsi::Value {
            vibespec::UiUpdate u;
            if (!en.pollUi(u)) return jsi::Value::null();
            jsi::Object o(r);
            if (u.image) o.setProperty(r, "image", vibe_rnskia::wrapImage(r, u.image));   // adopts the handle
            o.setProperty(r, "head", u.head);
            o.setProperty(r, "texReady", u.texReady);
            o.setProperty(r, "quant", u.quant);
            o.setProperty(r, "avgMs", u.avgFrameMs);
            o.setProperty(r, "rowRate", u.rowRate);   // ★ V12 the fixed output clock's rate (0 = NATIVE / actual rows)
            o.setProperty(r, "scrollGen", (double)u.scrollGen);
            o.setProperty(r, "glide", u.glide);
            o.setProperty(r, "glideDur", u.glideDur);
            if (u.image) {                                   // ride with the image (WaterfallView enginePoll)
                o.setProperty(r, "moLo", u.moLo); o.setProperty(r, "moHi", u.moHi);
                o.setProperty(r, "fanK", u.fanK); o.setProperty(r, "fanC", u.fanC);
                o.setProperty(r, "ringRows", u.ringRows);    // ★★ the depth of THIS image (the shader's uRows)
            }
            o.setProperty(r, "specGen", (double)u.specGen);
            o.setProperty(r, "specHidden", u.specHidden);
            if (!u.specTarget.empty()) {
                jsi::Array arr(r, u.specTarget.size());
                for (size_t i = 0; i < u.specTarget.size(); i++) arr.setValueAtIndex(r, i, (double)u.specTarget[i]);
                o.setProperty(r, "spec", arr);
            }
            o.setProperty(r, "stampGen", (double)u.stampGen);   // ★★ the scale stamps (wf_stamps.h), when they changed
            if (u.stampsNew) {
                jsi::Array arr(r, u.stamps.size());
                for (size_t i = 0; i < u.stamps.size(); i++) {
                    const auto& st = u.stamps[i];
                    jsi::Object so(r);
                    so.setProperty(r, "id", (double)st.id); so.setProperty(r, "frame", st.frame);
                    so.setProperty(r, "lo", st.lo); so.setProperty(r, "span", st.span); so.setProperty(r, "born", st.born);
                    arr.setValueAtIndex(r, i, so);
                }
                o.setProperty(r, "stamps", arr);
            }
            o.setProperty(r, "peakGen", (double)u.peakGen);
            if (u.peakPath) o.setProperty(r, "peak", vibe_rnskia::wrapPath(r, u.peakPath));   // adopts the handle
            return o;
        });
        return jsi::Value::undefined();
    }

private:
    std::shared_ptr<SpectrumEngine> engine_;
};

}  // namespace

/** Installs global.__vibeSpectrumCreate(), __vibeSpecSockDrain(id) and __vibeSpecSockMirror(...). JS thread. */
// ── ★★★ 12-14 THE SIGNAL-LABEL LAYOUT, NATIVE (label_layout.h — Stuart: "why are we still using javascript?") ──
// JS registers a label list ONCE when it changes (__vibeLabelList(list) → id) and asks for a layout in one call
// (__vibeLabelLayout(id, …) → the placed boxes, or undefined when the id is gone: register again). Called on the JS thread
// only. The last few lists are kept (a list being replaced may still be laid out once).
std::mutex gLabelMx;
std::deque<std::pair<int, std::shared_ptr<const std::vector<vibespec::LabelSig>>>> gLabelLists;
int gLabelNextId = 1;
constexpr size_t kLabelListsKept = 6;

std::string jsStr(jsi::Runtime& r, const jsi::Value& v) { return v.isString() ? v.getString(r).utf8(r) : std::string(); }

void vibeSpectrumInstall(jsi::Runtime& rt) {
    rt.global().setProperty(rt, "__vibeLabelList", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeLabelList"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isObject() || !a[0].getObject(r).isArray(r)) return jsi::Value(0);
            jsi::Array arr = a[0].getObject(r).getArray(r);
            const size_t n = arr.size(r);
            auto list = std::make_shared<std::vector<vibespec::LabelSig>>(n);
            for (size_t i = 0; i < n; ++i) {
                jsi::Value v = arr.getValueAtIndex(r, i);
                if (!v.isObject()) continue;
                jsi::Object o = v.getObject(r);
                auto& s = (*list)[i];
                s.hz = num(r, o, "hz", 0);
                s.prio = num(r, o, "prio", 0);
                const jsi::Value ism = o.getProperty(r, "ism");
                s.ism = !ism.isUndefined() && !ism.isNull() && !(ism.isBool() && !ism.getBool());
                s.label = jsStr(r, o.getProperty(r, "label"));
                const jsi::Value alts = o.getProperty(r, "alts");
                if (alts.isObject() && alts.getObject(r).isArray(r)) {
                    s.altsField = true;
                    jsi::Array aa = alts.getObject(r).getArray(r);
                    const size_t m = aa.size(r);
                    for (size_t k = 0; k < m; ++k) s.alts.push_back(jsStr(r, aa.getValueAtIndex(r, k)));
                }
            }
            std::lock_guard<std::mutex> lk(gLabelMx);
            const int id = gLabelNextId++;
            gLabelLists.emplace_back(id, std::move(list));
            while (gLabelLists.size() > kLabelListsKept) gLabelLists.pop_front();
            return jsi::Value(id);
        }));
    // __vibeLabelLayout(id, lo, span, width, dialHz, blocked: number[] (row,x0,x1)…, rows, gap, max, fontSize, padX, k,
    //                   skip?: number[] — indices laid out as if filtered out)
    //   → [{i, x, lx, w, row, line?}] in the order placed (i = index into the registered list), or undefined
    rt.global().setProperty(rt, "__vibeLabelLayout", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeLabelLayout"), 12,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 12 || !a[0].isNumber()) return jsi::Value::undefined();
            std::shared_ptr<const std::vector<vibespec::LabelSig>> list;
            {
                std::lock_guard<std::mutex> lk(gLabelMx);
                const int id = (int)a[0].asNumber();
                for (auto& e : gLabelLists) if (e.first == id) list = e.second;
            }
            if (!list) return jsi::Value::undefined();
            auto d = [&](size_t i) { return a[i].isNumber() ? a[i].asNumber() : NAN; };
            std::vector<vibespec::LabelBlocked> blocked;
            if (a[5].isObject() && a[5].getObject(r).isArray(r)) {
                jsi::Array b = a[5].getObject(r).getArray(r);
                const size_t m = b.size(r);
                for (size_t k = 0; k + 2 < m; k += 3)
                    blocked.push_back({(int)b.getValueAtIndex(r, k).asNumber(), b.getValueAtIndex(r, k + 1).asNumber(),
                                       b.getValueAtIndex(r, k + 2).asNumber()});
            }
            std::vector<char> skip;
            if (c >= 13 && a[12].isObject() && a[12].getObject(r).isArray(r)) {
                jsi::Array sk = a[12].getObject(r).getArray(r);
                const size_t m = sk.size(r);
                if (m) skip.assign(list->size(), 0);
                for (size_t k = 0; k < m; ++k) {
                    const double i = sk.getValueAtIndex(r, k).asNumber();
                    if (i >= 0 && i < (double)list->size()) skip[(size_t)i] = 1;
                }
            }
            const auto out = vibespec::labelLayout(*list, d(1), d(2), d(3), vibespec::LabelMeasure{d(9), d(10), d(11)}, d(4),
                                                   blocked, (int)d(6), d(7), (int)d(8), skip);
            jsi::Array res(r, out.size());
            for (size_t k = 0; k < out.size(); ++k) {
                const auto& p = out[k];
                jsi::Object o(r);
                o.setProperty(r, "i", p.idx);
                o.setProperty(r, "x", p.x);
                o.setProperty(r, "lx", p.lx);
                o.setProperty(r, "w", p.w);
                o.setProperty(r, "row", p.row);
                if (p.hasLines) o.setProperty(r, "line", jsi::String::createFromUtf8(r, p.line));
                res.setValueAtIndex(r, k, o);
            }
            return res;
        }));
    // Drain everything the native socket received, IN ORDER: [{k:0,text}|{k:1,data:ArrayBuffer}|{k:2,bins:Float32Array,freq,bytes}]
    rt.global().setProperty(rt, "__vibeSpecSockDrain", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockDrain"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            auto sink = c >= 1 && a[0].isNumber() ? sinkFor((int)a[0].asNumber()) : nullptr;
            if (!sink) return jsi::Array(r, 0);
            auto items = sink->drain();
            jsi::Array out(r, items.size());
            // ★★★ 12-17 a frame's bins are STASHED, not handed over as a new Float32Array: the JS fetches each into one
            //   array it keeps (__vibeSpecSockBinsInto) — a new 4–16 KB buffer per frame was the GC's steady diet.
            //   (Optional 2nd arg false = the old shape, for a caller that wants arrays.)
            const bool stashMode = !(c >= 2 && a[1].isBool() && !a[1].getBool());
            sink->stash.clear();
            jsi::Function f32 = r.global().getPropertyAsFunction(r, "Float32Array");
            size_t i = 0;
            for (auto& it : items) {
                jsi::Object o(r);
                o.setProperty(r, "k", (int)it.kind);
                if (it.kind == vibespec::SockItem::kText) {
                    o.setProperty(r, "text", jsi::String::createFromUtf8(r, it.text));
                } else if (it.kind == vibespec::SockItem::kBinary) {
                    o.setProperty(r, "data", jsi::ArrayBuffer(r, std::make_shared<VecBuffer>(std::move(it.bytes))));
                } else {
                    o.setProperty(r, "n", it.binCount);   // ★ 12-17 always — `bins` is absent when the JS did not ask (setWantBins)
                    if (!it.bins.empty() && stashMode) {
                        o.setProperty(r, "seq", (int)sink->stash.size());
                        sink->stash.push_back(std::move(it.bins));
                    } else if (!it.bins.empty()) {
                        std::vector<uint8_t> raw(it.bins.size() * sizeof(float));
                        std::memcpy(raw.data(), it.bins.data(), raw.size());
                        jsi::ArrayBuffer ab(r, std::make_shared<VecBuffer>(std::move(raw)));
                        o.setProperty(r, "bins", f32.callAsConstructor(r, ab));
                    }
                    o.setProperty(r, "freq", it.frequency);
                    o.setProperty(r, "binHz", it.binHz);   // ★ V12 beta83 the span stamp (0 = none)
                    o.setProperty(r, "bytes", (double)it.wireBytes);
                    o.setProperty(r, "at", it.atMs);
                }
                out.setValueAtIndex(r, i++, o);
            }
            return out;
        }));
    // __vibeSpecSockBinsInto(id, seq, f32) → bool — ★ 12-17 copy a stashed frame's bins into the JS's own Float32Array
    rt.global().setProperty(rt, "__vibeSpecSockBinsInto", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockBinsInto"), 3,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 3 || !a[0].isNumber() || !a[1].isNumber() || !a[2].isObject()) return false;
            auto sink = sinkFor((int)a[0].asNumber());
            const int seq = (int)a[1].asNumber();
            if (!sink || seq < 0 || seq >= (int)sink->stash.size()) return false;
            const auto& src = sink->stash[(size_t)seq];
            const jsi::Object arr = a[2].asObject(r);
            const jsi::ArrayBuffer buf = arr.getProperty(r, "buffer").asObject(r).getArrayBuffer(r);
            const size_t off = (size_t)arr.getProperty(r, "byteOffset").asNumber();
            const size_t len = (size_t)arr.getProperty(r, "length").asNumber();
            if (len != src.size() || off + len * sizeof(float) > buf.size(r)) return false;
            std::memcpy(buf.data(r) + off, src.data(), len * sizeof(float));
            return true;
        }));
    // __vibeSpecSockWantBins(id, want) — ★ 12-17 whether drained frames carry their bins (SpecSocketSink::setWantBins)
    rt.global().setProperty(rt, "__vibeSpecSockWantBins", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockWantBins"), 2,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 2 || !a[0].isNumber()) return jsi::Value::undefined();
            if (auto sink = sinkFor((int)a[0].asNumber())) sink->setWantBins(a[1].isBool() && a[1].getBool());
            return jsi::Value::undefined();
        }));
    // __vibeSpecSockMirror(id, inFlight, viewCenterHz, viewBinBw, sharedDial) — the client's view state
    rt.global().setProperty(rt, "__vibeSpecSockMirror", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockMirror"), 5,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 5 || !a[0].isNumber()) return jsi::Value::undefined();
            auto sink = sinkFor((int)a[0].asNumber());
            if (sink) sink->setViewMirror(a[1].isBool() && a[1].getBool(), a[2].isNumber() ? a[2].asNumber() : 0,
                                          a[3].isNumber() ? a[3].asNumber() : 0, a[4].isBool() && a[4].getBool());
            return jsi::Value::undefined();
        }));
    // __vibeSpecSockCounts(id) → {frames, bytes, ms}: the link meter's counts since the last call (SpecSocketSink::takeCounts)
    rt.global().setProperty(rt, "__vibeSpecSockCounts", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockCounts"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            auto sink = c >= 1 && a[0].isNumber() ? sinkFor((int)a[0].asNumber()) : nullptr;
            if (!sink) return jsi::Value::undefined();
            uint32_t frames; uint64_t bytes; double ms;
            sink->takeCounts(frames, bytes, ms);
            jsi::Object o(r);
            o.setProperty(r, "frames", (double)frames);
            o.setProperty(r, "bytes", (double)bytes);
            o.setProperty(r, "ms", ms);
            return o;
        }));
    // ★★★ 12-17 __vibeSpecSockGate(id, on): frames reach JS only when it has work with them (SpecSocketSink::setGate)
    rt.global().setProperty(rt, "__vibeSpecSockGate", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockGate"), 2,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 2 || !a[0].isNumber()) return jsi::Value::undefined();
            if (auto sink = sinkFor((int)a[0].asNumber())) sink->setGate(a[1].isBool() && a[1].getBool());
            return jsi::Value::undefined();
        }));
    // __vibeSpecSockLink(id) → {lastAt, frames, med, stalls, n}: the link meter's gap statistics, by arrival
    rt.global().setProperty(rt, "__vibeSpecSockLink", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockLink"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            auto sink = c >= 1 && a[0].isNumber() ? sinkFor((int)a[0].asNumber()) : nullptr;
            if (!sink) return jsi::Value::undefined();
            if (c >= 2 && a[1].isBool() && a[1].getBool()) { sink->clearGaps(); return jsi::Value::undefined(); }   // (id, true) = clear
            const auto s = sink->linkStats();
            jsi::Object o(r);
            o.setProperty(r, "lastAt", s.lastAtMs); o.setProperty(r, "frames", (double)s.frames);
            o.setProperty(r, "med", s.medGap); o.setProperty(r, "stalls", s.stalls); o.setProperty(r, "n", s.n);
            return o;
        }));
    // __vibeSpecGateStats(reset?) — why spectrum frames crossed into JS since the last reset (spec_socket.cpp gateCount):
    //   {want, inFlight, changed, startup, heartbeat, held}. vibesdr://dev/gate?s=N writes them to Documents/gate.json.
    rt.global().setProperty(rt, "__vibeSpecGateStats", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecGateStats"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            uint32_t v[11];
            vibespec::gateStats(v, c >= 1 && a[0].isBool() && a[0].getBool());
            static const char* kN[] = {"want", "inFlight", "changed", "startup", "heartbeat", "held",
                                       "rxText", "rxGzip", "rxWide", "rxSpectrum", "rxOther"};
            jsi::Object o(r);
            for (int i = 0; i < 11; i++) o.setProperty(r, kN[i], (double)v[i]);
            return o;
        }));
    // ── ★★★ 12-17 THE NATIVE SIGNAL METER (meter_core.h) — JS pushes settings when the USER changes something, never per frame ──
    // __vibeSpecSockForwardSig(id, forward) — whether `sig` text is still queued for JS (true until the JS meter is retired)
    rt.global().setProperty(rt, "__vibeSpecSockForwardSig", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpecSockForwardSig"), 2,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 2 || !a[0].isNumber()) return jsi::Value::undefined();
            if (auto sink = sinkFor((int)a[0].asNumber())) sink->setForwardSig(a[1].isBool() && a[1].getBool());
            return jsi::Value::undefined();
        }));
    // __vibeMeterConfig({…}) — any subset of MeterConfig's keys (flat; absent = unchanged): isLocal isKiwi isOwrx icom,
    //   signalMode ('snr'|'smeter'|'dbfs'), visualGain, hwSquelch kiwiSq owrxSq snrSq, sqlDragging sqlAuto sqlBAuto
    //   autoMargin, abOn abActiveB squelchB abOtherValid abOtherFreq abOtherMode abOtherLo abOtherHi, appActive,
    //   hwNrLevel hwNrAuto serverNrOn hwClientNr nrRouteClient, noBar, chanFreq chanMode chanLo chanHi, sinkId;
    //   reset: true = a new connection (every smoothing state back to its mount value, the feeds cleared).
    rt.global().setProperty(rt, "__vibeMeterConfig", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeMeterConfig"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object o = a[0].getObject(r);
            vibespec::MeterHub& h = vibespec::meterHub();
            std::lock_guard<std::mutex> lk(h.mx);
            if (flag(r, o, "reset", false)) h.core.reset();
            vibespec::MeterConfig k = h.core.cfg;
            auto b = [&](const char* n, bool& v) { v = flag(r, o, n, v); };
            auto d = [&](const char* n, double& v) { v = num(r, o, n, v); };
            auto s = [&](const char* n, char* dst, size_t cap) {
                const jsi::Value v = o.getProperty(r, n);
                if (v.isString()) std::snprintf(dst, cap, "%s", v.getString(r).utf8(r).c_str());
            };
            b("isLocal", k.isLocal); b("isKiwi", k.isKiwi); b("isOwrx", k.isOwrx); b("icom", k.icom);
            { const jsi::Value m = o.getProperty(r, "signalMode");
              if (m.isString()) { const std::string ms = m.getString(r).utf8(r);
                k.signalMode = ms == "smeter" ? vibespec::kModeSmeter : ms == "dbfs" ? vibespec::kModeDbfs : vibespec::kModeSnr; } }
            d("visualGain", k.visualGain); d("hwSquelch", k.hwSquelch); d("kiwiSq", k.kiwiSq); d("owrxSq", k.owrxSq); d("snrSq", k.snrSq);
            b("sqlDragging", k.sqlDragging); b("sqlAuto", k.sqlAuto); b("sqlBAuto", k.sqlBAuto); d("autoMargin", k.autoMargin);
            b("abOn", k.abOn); b("abActiveB", k.abActiveB); d("squelchB", k.squelchB); b("abOtherValid", k.abOtherValid);
            d("abOtherFreq", k.abOther.frequency); d("abOtherLo", k.abOther.lo); d("abOtherHi", k.abOther.hi);
            s("abOtherMode", k.abOther.mode, sizeof k.abOther.mode);
            b("appActive", k.appActive); d("hwNrLevel", k.hwNrLevel); b("hwNrAuto", k.hwNrAuto); b("serverNrOn", k.serverNrOn);
            b("hwClientNr", k.hwClientNr); b("nrRouteClient", k.nrRouteClient); b("noBar", k.noBar);
            d("chanFreq", k.chan.frequency); d("chanLo", k.chan.lo); d("chanHi", k.chan.hi); s("chanMode", k.chan.mode, sizeof k.chan.mode);
            { double sid = k.sinkId; d("sinkId", sid); k.sinkId = (int)sid; }
            h.core.setConfig(k);
            return jsi::Value::undefined();
        }));
    // __vibeMeterExternal(kind, a, b) — a level that arrives in JS (Kiwi / OWRX S-meter 'smeter', an Icom 'icom', the
    //   `watch` meter 'meterDb' / B's 'vfoBLvl', the phone's NR 'clientNr', 'link' / 'rate' / 'busEmit', 'uber', 'reset').
    //   meter_core.cpp MeterHub::external lists them.
    rt.global().setProperty(rt, "__vibeMeterExternal", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeMeterExternal"), 3,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isString()) return jsi::Value::undefined();
            const double x = c >= 2 && a[1].isNumber() ? a[1].asNumber() : NAN;
            const double y = c >= 3 && a[2].isNumber() ? a[2].asNumber() : NAN;
            vibespec::meterHub().external(a[0].getString(r).utf8(r), x, y, vibespec::meterNowMs());
            return jsi::Value::undefined();
        }));
    // __vibeMeterStep(bins: Float32Array | null, centerHz, bwHz, binCount, trueCenterHz?, trueBwHz?) — ONE frame for a
    //   backend whose spectrum arrives in JS (Kiwi, OpenWebRX): onSpectrum's (newBins, s), bins in display order, read in
    //   place (no copy, no allocation). Returns whether the meter emitted.
    rt.global().setProperty(rt, "__vibeMeterStep", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeMeterStep"), 6,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            vibespec::MeterFrameIn f;
            if (c >= 1 && a[0].isObject()) {
                const jsi::Object arr = a[0].getObject(r);
                const jsi::Value bufV = arr.getProperty(r, "buffer");
                if (bufV.isObject() && bufV.getObject(r).isArrayBuffer(r)) {
                    jsi::ArrayBuffer buf = bufV.getObject(r).getArrayBuffer(r);
                    const size_t off = (size_t)arr.getProperty(r, "byteOffset").asNumber();
                    const size_t len = (size_t)arr.getProperty(r, "length").asNumber();
                    if (off + len * sizeof(float) <= buf.size(r)) {
                        f.bins = reinterpret_cast<const float*>(buf.data(r) + off);
                        f.n = (int)len;
                    }
                }
            }
            auto n = [&](size_t i, double dflt) { return c > i && a[i].isNumber() ? a[i].asNumber() : dflt; };
            f.centerHz = n(1, 0); f.bwHz = n(2, 0); f.binCount = (int)n(3, f.n);
            f.trueCenterHz = n(4, NAN); f.trueBwHz = n(5, NAN);
            f.nowMs = vibespec::meterNowMs();
            vibespec::MeterHub& h = vibespec::meterHub();
            h.stepFrame(-2, f);
            // ★ 12-17 binaural on the same frame (Kiwi / OpenWebRX frames arrive in JS): SDRScreen L10741–10754
            if (f.bins && f.n > 0)
                vibespec::binauralLiveFrame(f.bins, (size_t)f.n, std::isfinite(f.trueCenterHz) ? f.trueCenterHz : f.centerHz,
                                            std::isfinite(f.trueBwHz) ? f.trueBwHz : f.bwHz, f.nowMs);
            std::lock_guard<std::mutex> lk(h.mx);
            return jsi::Value(h.core.last().emitted);
        }));
    // ★★★ 12-17 AUTO SQUELCH natively (auto_squelch_hook.h): the meter core runs A's and B's trackers; their SENDS queue
    //   here for the JS's senders. __vibeSqlSendsDrain() → [{vfo: 'A'|'B', backend: 'vibe'|'kiwi'|'owrx'|'icom'|'ubersdr',
    //   open: bool, db: number}] oldest first — A: open → sqlApplyRef(backend, null), else sqlApplyRef(backend, db);
    //   B: client.setSquelchVfo('B', db). Called when "vibeSpecSocket" {id: -1, type: 'sqlSend'} arrives.
    vibespec::installAutoSqlHook();
    rt.global().setProperty(rt, "__vibeSqlSendsDrain", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSqlSendsDrain"), 0,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
            std::vector<vibespec::SqlSendEvent> ev;
            vibespec::sqlSendsDrain(ev);
            jsi::Array arr(r, ev.size());
            for (size_t i = 0; i < ev.size(); i++) {
                jsi::Object o(r);
                o.setProperty(r, "vfo", jsi::String::createFromAscii(r, ev[i].vfo == 'B' ? "B" : "A"));
                o.setProperty(r, "backend", jsi::String::createFromAscii(r, vibespec::backendName(ev[i].backend)));
                o.setProperty(r, "open", ev[i].open);
                o.setProperty(r, "db", ev[i].db);
                arr.setValueAtIndex(r, i, o);
            }
            return arr;
        }));
    // __vibeAutoSqlReset('A' | 'B') — auto switched ON: A = setSquelchAuto(true) (SDRScreen L13144), B = setSquelchAutoB(true) (L4744)
    rt.global().setProperty(rt, "__vibeAutoSqlReset", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeAutoSqlReset"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            const bool b = c >= 1 && a[0].isString() && a[0].getString(r).utf8(r) == "B";
            vibespec::autoSqlReset(b ? 'B' : 'A');
            return jsi::Value::undefined();
        }));
    // ★★★ 12-17 BINAURAL TUNING per frame natively (binaural_live.h). __vibeBinauralConfig({live, serverLive, serverIq, dabOn,
    //   mode, statusMode, dialHz, lo, hi}) — any subset (absent = unchanged), pushed on change. live true→false states the
    //   off position (source 0/15/300, spread 0/50/2700); any live change resets the tracker and gate.
    rt.global().setProperty(rt, "__vibeBinauralConfig", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeBinauralConfig"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c < 1 || !a[0].isObject()) return jsi::Value::undefined();
            const jsi::Object o = a[0].getObject(r);
            vibespec::BinauralLiveConfig k = vibespec::binauralLiveConfigNow();
            k.live = flag(r, o, "live", k.live); k.serverLive = flag(r, o, "serverLive", k.serverLive);
            k.serverIq = flag(r, o, "serverIq", k.serverIq); k.dabOn = flag(r, o, "dabOn", k.dabOn);
            k.dialHz = num(r, o, "dialHz", k.dialHz); k.lo = num(r, o, "lo", k.lo); k.hi = num(r, o, "hi", k.hi);
            const jsi::Value m = o.getProperty(r, "mode");
            if (m.isString()) k.mode = m.getString(r).utf8(r);
            const jsi::Value sm = o.getProperty(r, "statusMode");
            if (sm.isString()) k.statusMode = sm.getString(r).utf8(r); else if (m.isString()) k.statusMode = k.mode;
            vibespec::binauralLiveConfig(k);
            return jsi::Value::undefined();
        }));
    // __vibeBinauralReset() — SDRScreen L4875–4876 (gate + tracker); __vibeBinauralStereo(hint) — tracker.setStereo(hint)
    rt.global().setProperty(rt, "__vibeBinauralReset", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeBinauralReset"), 0,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
            vibespec::binauralLiveReset();
            return jsi::Value::undefined();
        }));
    rt.global().setProperty(rt, "__vibeBinauralStereo", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeBinauralStereo"), 1,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 1 && a[0].isNumber()) vibespec::binauralLiveStereo((int)a[0].asNumber());
            return jsi::Value::undefined();
        }));
    // __vibeMeterRead() → { barMap, cal, vg, floorEma, sqlN, sqlAutoOk, sqlVal, level } — what a DRAG reads back (the JS's
    //   meterMapRef / meterCalRef / floorEmaRef / sqlNormRef): on a user action only, never per frame.
    rt.global().setProperty(rt, "__vibeMeterRead", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeMeterRead"), 0,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
            vibespec::MeterHub& h = vibespec::meterHub();
            std::lock_guard<std::mutex> lk(h.mx);
            const vibespec::MeterOut& m = h.core.last();
            static const char* kMaps[] = {"level", "snr", "snrpk", "dbf"};
            jsi::Object o(r);
            o.setProperty(r, "barMap", jsi::String::createFromAscii(r, kMaps[m.mapNow & 3]));
            o.setProperty(r, "cal", m.cal); o.setProperty(r, "vg", m.vg); o.setProperty(r, "floorEma", m.floorEma);
            o.setProperty(r, "sqlN", m.sqlN); o.setProperty(r, "sqlAutoOk", m.sqlAutoOk);
            o.setProperty(r, "sqlVal", m.sqlVal); o.setProperty(r, "level", m.level);
            // ★ 12-17 the watch's and the scanner's numbers (they run on frames JS still gets while they are on)
            o.setProperty(r, "peak", m.peak); o.setProperty(r, "snrDb", m.snrDb); o.setProperty(r, "snrShowDb", m.snrShowDb);
            o.setProperty(r, "levelDbm", m.levelDbm); o.setProperty(r, "active", m.active);
            o.setProperty(r, "nrLive", m.nrLive);
            o.setProperty(r, "text", jsi::String::createFromUtf8(r, m.text));
            return o;
        }));
    // __vibeMeterBoard(lastSeq?) — the published MeterState as a MeterValues-shaped object (ControlsBar MeterValues), for
    //   the few JS readers that are open only briefly (AudioSheet's squelch rows while the sheet is up, the watch).
    //   Returns null while the meter is dark, or `lastSeq` when nothing changed since that seq (no object made).
    rt.global().setProperty(rt, "__vibeMeterBoard", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeMeterBoard"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            vibespec::MeterState st;
            if (!vibespec::meterBoard().read(st)) return jsi::Value::undefined();
            if (c >= 1 && a[0].isNumber() && (uint32_t)a[0].asNumber() == st.seq) return jsi::Value((double)st.seq);
            if (!st.on) return jsi::Value::null();
            static const char* kMaps[] = {"level", "snr", "snrpk", "dbf"};
            jsi::Object o(r);
            o.setProperty(r, "seq", (double)st.seq);
            o.setProperty(r, "level", st.level); o.setProperty(r, "raw", st.raw); o.setProperty(r, "peak", st.peak);
            o.setProperty(r, "snr", st.snr); o.setProperty(r, "dbfs", st.dbfs); o.setProperty(r, "active", st.active);
            o.setProperty(r, "link", (double)st.link); o.setProperty(r, "sql", st.sql);
            if (std::isfinite(st.sqlVal)) o.setProperty(r, "sqlVal", st.sqlVal);
            if (st.gate >= 0) o.setProperty(r, "gate", st.gate == 1);
            o.setProperty(r, "barMap", jsi::String::createFromAscii(r, kMaps[st.barMap & 3]));
            if (std::isfinite(st.ovlEdge)) o.setProperty(r, "ovlEdge", st.ovlEdge);
            o.setProperty(r, "adcOvl", st.adcOvl);
            if (st.abOn) {
                jsi::Object ab(r);
                ab.setProperty(r, "aLevel", st.a.level); ab.setProperty(r, "aRaw", st.a.raw);
                ab.setProperty(r, "aSql", st.a.sql); ab.setProperty(r, "aGate", st.a.gate);
                ab.setProperty(r, "bLevel", st.b.level); ab.setProperty(r, "bRaw", st.b.raw);
                ab.setProperty(r, "bSql", st.b.sql); ab.setProperty(r, "bGate", st.b.gate);
                o.setProperty(r, "ab", ab);
            }
            o.setProperty(r, "reading", jsi::String::createFromUtf8(r, st.reading));
            o.setProperty(r, "kbps", st.kbps); o.setProperty(r, "fps", st.fps);
            return o;
        }));
#ifdef VIBE_JS_PROFILE
    /* __vibeJsProfile("start") / __vibeJsProfile("dump", path): Hermes's sampling profiler (100 Hz). */
    rt.global().setProperty(rt, "__vibeJsProfile", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeJsProfile"), 2,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            auto* root = facebook::hermes::makeHermesRootAPI();
            auto* api = root ? static_cast<facebook::hermes::IHermesRootAPI*>(root->castInterface(facebook::hermes::IHermesRootAPI::uuid)) : nullptr;
            if (!api || c < 1 || !a[0].isString()) return jsi::Value(false);
            const std::string cmd = a[0].asString(r).utf8(r);
            if (cmd == "start") { api->enableSamplingProfiler(100); return jsi::Value(true); }
            if (cmd == "dump" && c >= 2 && a[1].isString()) {
                api->dumpSampledTraceToFile(a[1].asString(r).utf8(r));
                api->disableSamplingProfiler();
                return jsi::Value(true);
            }
            // ★ 12-17 the Air & Sea + SNAP heap creep: a HEAP SNAPSHOT (Chrome .heapsnapshot) — what JS is holding, by name
            if (cmd == "heap" && c >= 2 && a[1].isString()) {
                try { r.instrumentation().collectGarbage("vibe heap snapshot"); r.instrumentation().createSnapshotToFile(a[1].asString(r).utf8(r)); }
                catch (...) { return jsi::Value(false); }
                return jsi::Value(true);
            }
            if (cmd == "alloc") {   // ★ 12-17 Hermes's running total of bytes allocated (allocProbe.ts)
                const auto h = r.instrumentation().getHeapInfo(false);
                const auto it = h.find("hermes_totalAllocatedBytes");
                return it == h.end() ? jsi::Value(-1) : jsi::Value((double)it->second);
            }
            if (cmd == "stats") {   // the heap's own figures (bytes) — cheap, no file
                return jsi::String::createFromUtf8(r, r.instrumentation().getRecordedGCStats() + "\n" + [&] {
                    std::string o; for (auto& kv : r.instrumentation().getHeapInfo(false)) o += kv.first + "=" + std::to_string(kv.second) + "\n"; return o; }());
            }
            return jsi::Value(false);
        }));
#endif
#if defined(__APPLE__)
    /* ★ 12-17 S-CORE EXPERIMENT: __vibeQos("js" | "eng", "ui" | "in" | "ut" | "def") — the QoS class of the JS thread
     * (this one: it is the thread JS runs on) or of the spectrum engine's thread. macOS sends USER_INTERACTIVE work to
     * the fastest cores (an M5's S-cores); UTILITY prefers the others. Returns the JS thread's class now in force. */
    rt.global().setProperty(rt, "__vibeQos", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeQos"), 2,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            if (c >= 2 && a[0].isString() && a[1].isString()) {
                const std::string w = a[0].asString(r).utf8(r), k = a[1].asString(r).utf8(r);
                const qos_class_t q = k == "ui" ? QOS_CLASS_USER_INTERACTIVE : k == "in" ? QOS_CLASS_USER_INITIATED
                                    : k == "ut" ? QOS_CLASS_UTILITY : QOS_CLASS_UNSPECIFIED;
                if (w == "js") pthread_set_qos_class_self_np(q == QOS_CLASS_UNSPECIFIED ? QOS_CLASS_USER_INTERACTIVE : q, 0);
                else if (w == "eng") vibespec::gEngineQosWant.store((int)q);
                // ★★ 12-18 the garbage collector's thread ("hades") — see vibeSetNamedThreadQos; answers what it did
                else if (w == "gc") return jsi::String::createFromUtf8(r, vibeSetNamedThreadQos("hades",
                    q == QOS_CLASS_UTILITY ? 3 : q == QOS_CLASS_USER_INITIATED ? 5 : 6));
            }
            return jsi::Value((double)qos_class_self());
        }));
#endif
    rt.global().setProperty(rt, "__vibeSpectrumCreate", jsi::Function::createFromHostFunction(
        rt, jsi::PropNameID::forAscii(rt, "__vibeSpectrumCreate"), 1,
        [](jsi::Runtime& r, const jsi::Value&, const jsi::Value* a, size_t c) -> jsi::Value {
            bool gpu = false;
            if (c > 0 && a[0].isObject()) gpu = flag(r, a[0].getObject(r), "gpu", false);
            return jsi::Object::createFromHostObject(r, std::make_shared<SpectrumHost>(gpu));
        }));
}

#if defined(__ANDROID__)
// ── VibeSpecSocket.kt → the sinks (OkHttp's reader thread). Each returns TRUE when JS should be told to drain. ──
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeSinkCreate(JNIEnv*, jclass, jint id, jboolean vibeServer) {
    std::lock_guard<std::mutex> lk(gSinkMx);
    gSinks[id] = std::make_shared<vibespec::SpecSocketSink>(vibeServer == JNI_TRUE, (int)id);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeSinkDestroy(JNIEnv*, jclass, jint id) {
    std::lock_guard<std::mutex> lk(gSinkMx);
    gSinks.erase(id);
}
// ★ Text arrives as real UTF-8 BYTES (Kotlin's toByteArray): GetStringUTFChars hands back Java's MODIFIED UTF-8,
//   which encodes emoji and other 4-byte characters differently — a station name or chat line would arrive garbled.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeSinkText(JNIEnv* env, jclass, jint id, jbyteArray utf8) {
    auto sink = sinkFor(id);
    if (!sink || !utf8) return JNI_FALSE;
    const jsize n = env->GetArrayLength(utf8);
    jbyte* p = env->GetByteArrayElements(utf8, nullptr);
    const bool notify = sink->onText(reinterpret_cast<const char*>(p), (size_t)n);
    env->ReleaseByteArrayElements(utf8, p, JNI_ABORT);
    return notify ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeSinkBinary(JNIEnv* env, jclass, jint id, jbyteArray data) {
    auto sink = sinkFor(id);
    if (!sink || !data) return JNI_FALSE;
    const jsize n = env->GetArrayLength(data);
    jbyte* p = env->GetByteArrayElements(data, nullptr);
    const bool notify = sink->onBinary(reinterpret_cast<const uint8_t*>(p), (size_t)n);
    env->ReleaseByteArrayElements(data, p, JNI_ABORT);
    return notify ? JNI_TRUE : JNI_FALSE;
}

// ★★★ 12-17 UberSDR's radiod signal straight from the audio service (VibeStreamService) to the meter — no JS.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeMeterUberSignal(JNIEnv*, jclass, jdouble snr, jdouble dbfs) {
    vibeMeterUberSignal(snr, dbfs);
}
// ★★★ 12-18 THE iOS NATIVE PUSH's HOOKS, ON ANDROID (VibeSpecSocket.mm / VibePowerModule.swift do these on iOS):
//   • the engine's "look again" (av_playout_hook.h, bits 1 texReady / 2 stamps / 4 dB window / 8 NR badge) and the auto
//     squelch's "sends are waiting" → VibeSpectrum.onEngineUi / onSqlSend → VibeSpecSocketModule's 'vibeSpecSocket' event
//     (id −1), so JS looks only when told instead of polling 4–9× a second;
//   • the audio's playout delay read BY THE ENGINE on its own thread (VibeSpectrum.playoutMs → VibeStreamService) instead of
//     a JS timer making a blocking native call 4× a second.
// The callbacks run on engine / socket threads: each attaches to the JVM once (as a daemon) and stays attached.
namespace {
JavaVM* gJvm = nullptr;
jclass gSpecCls = nullptr;
jmethodID gMidUi = nullptr, gMidSql = nullptr, gMidPlayout = nullptr;
JNIEnv* envHere() {
    if (!gJvm) return nullptr;
    JNIEnv* e = nullptr;
    if (gJvm->GetEnv(reinterpret_cast<void**>(&e), JNI_VERSION_1_6) == JNI_OK) return e;
    if (gJvm->AttachCurrentThreadAsDaemon(&e, nullptr) != JNI_OK) return nullptr;
    return e;
}
void jniUiNotify(int bits) {
    JNIEnv* e = envHere();
    if (!e || !gSpecCls || !gMidUi) return;
    e->CallStaticVoidMethod(gSpecCls, gMidUi, (jint)bits);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
void jniSqlNotify() {
    JNIEnv* e = envHere();
    if (!e || !gSpecCls || !gMidSql) return;
    e->CallStaticVoidMethod(gSpecCls, gMidSql);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
double jniPlayout(void*) {
    JNIEnv* e = envHere();
    if (!e || !gSpecCls || !gMidPlayout) return -1;
    const double v = e->CallStaticDoubleMethod(gSpecCls, gMidPlayout);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
    return v;
}
}  // namespace
/** VibeSpectrum.nativeSetHooks(on) — VibeSpecSocketModule registers when it is made (and clears when it goes). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeSetHooks(JNIEnv* env, jclass, jboolean on) {
    if (on) {
        if (!gJvm) env->GetJavaVM(&gJvm);
        if (!gSpecCls) {
            jclass c = env->FindClass("com/vibesdr/app/VibeSpectrum");
            if (!c) { env->ExceptionClear(); return; }
            gSpecCls = (jclass)env->NewGlobalRef(c);
            env->DeleteLocalRef(c);
            gMidUi = env->GetStaticMethodID(gSpecCls, "onEngineUi", "(I)V");
            gMidSql = env->GetStaticMethodID(gSpecCls, "onSqlSend", "()V");
            gMidPlayout = env->GetStaticMethodID(gSpecCls, "playoutMs", "()D");
            if (env->ExceptionCheck()) { env->ExceptionClear(); gMidUi = gMidSql = gMidPlayout = nullptr; return; }
        }
        vibe_spectrum_set_ui_notifier(jniUiNotify);
        vibe_autosql_set_notifier(jniSqlNotify);
        vibe_spectrum_set_playout_provider(jniPlayout, nullptr);
    } else {
        vibe_spectrum_set_ui_notifier(nullptr);
        vibe_autosql_set_notifier(nullptr);
        vibe_spectrum_set_playout_provider(nullptr, nullptr);
    }
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeSpectrum_nativeInstall(JNIEnv*, jclass, jlong runtimePtr) {
    auto* rt = reinterpret_cast<jsi::Runtime*>(runtimePtr);
    if (!rt) return JNI_FALSE;
    vibeSpectrumInstall(*rt);
    return JNI_TRUE;
}
#endif

#if !defined(__ANDROID__)
// ── ★★★ iOS / Mac (12-13, Stuart: "iOS needs a full native build like android") — the SAME sinks and install, called
//     from modules/vibe-spectrum/VibeSpecSocket.mm (NSURLSession's delegate queue) instead of JNI. Text arrives as real
//     UTF-8 bytes (NSString's UTF8String), as Kotlin's toByteArray gives Android. ──
extern "C" void vibeSpecSinkCreate(int id, bool vibeServer) {
    std::lock_guard<std::mutex> lk(gSinkMx);
    gSinks[id] = std::make_shared<vibespec::SpecSocketSink>(vibeServer, id);
}
extern "C" void vibeSpecSinkDestroy(int id) {
    std::lock_guard<std::mutex> lk(gSinkMx);
    gSinks.erase(id);
}
extern "C" bool vibeSpecSinkText(int id, const char* utf8, size_t n) {
    auto sink = sinkFor(id);
    return sink && utf8 ? sink->onText(utf8, n) : false;
}
extern "C" bool vibeSpecSinkBinary(int id, const uint8_t* data, size_t n) {
    auto sink = sinkFor(id);
    return sink && data ? sink->onBinary(data, n) : false;
}
extern "C" bool vibeSpectrumInstallRuntime(void* runtimePtr) {
    auto* rt = reinterpret_cast<jsi::Runtime*>(runtimePtr);
    if (!rt) return false;
    vibeSpectrumInstall(*rt);
    return true;
}
#endif
