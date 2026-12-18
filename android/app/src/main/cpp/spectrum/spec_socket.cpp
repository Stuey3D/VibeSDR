// VibeSDR — SpecSocketSink. See spec_socket.h.
#include "spec_socket.h"
#include <algorithm>
#include "spectrum_engine.h"
#include "meter_core.h"
#include "binaural_live.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

namespace vibespec {

namespace {
std::mutex gEngMx;
std::weak_ptr<SpectrumEngine> gEngine;

// Inflate a gzip control frame, capped like boundedInflate (8 MB). Empty on any error.
std::string gunzip(const uint8_t* p, size_t len) {
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return {};
    std::string out;
    char buf[16384];
    zs.next_in = const_cast<Bytef*>(p);
    zs.avail_in = (uInt)len;
    int r;
    do {
        zs.next_out = (Bytef*)buf; zs.avail_out = sizeof buf;
        r = inflate(&zs, Z_NO_FLUSH);
        if (r != Z_OK && r != Z_STREAM_END) { inflateEnd(&zs); return {}; }
        out.append(buf, sizeof buf - zs.avail_out);
        if (out.size() > 8u * 1024 * 1024) { inflateEnd(&zs); return {}; }
    } while (r != Z_STREAM_END && zs.avail_in > 0);
    inflateEnd(&zs);
    return r == Z_STREAM_END ? out : std::string();
}

// The number after "key": in a flat JSON object, or NAN. (Config is a flat object; nothing else is read here.)
double jsonNumber(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\"";
    size_t at = s.find(k);
    if (at == std::string::npos) return NAN;
    at = s.find(':', at + k.size());
    if (at == std::string::npos) return NAN;
    const char* c = s.c_str() + at + 1;
    while (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') c++;
    char* end = nullptr;
    const double v = std::strtod(c, &end);
    return end == c ? NAN : v;
}
bool isConfig(const std::string& s) {
    size_t at = s.find("\"type\"");
    if (at == std::string::npos) return false;
    at = s.find(':', at);
    if (at == std::string::npos) return false;
    at = s.find('"', at);
    return at != std::string::npos && s.compare(at, 8, "\"config\"") == 0;
}
}  // namespace

void setCurrentEngine(const std::shared_ptr<SpectrumEngine>& e) { std::lock_guard<std::mutex> lk(gEngMx); gEngine = e; }
std::shared_ptr<SpectrumEngine> currentEngine() { std::lock_guard<std::mutex> lk(gEngMx); return gEngine.lock(); }
void clearCurrentEngine(const SpectrumEngine* e) {
    std::lock_guard<std::mutex> lk(gEngMx);
    if (gEngine.lock().get() == e) gEngine.reset();
}

bool SpecSocketSink::push(SockItem&& it) {
    std::lock_guard<std::mutex> lk(mx_);
    const bool wasEmpty = q_.empty();
    q_.push_back(std::move(it));
    return wasEmpty;
}

std::deque<SockItem> SpecSocketSink::drain() {
    std::lock_guard<std::mutex> lk(mx_);
    std::deque<SockItem> out;
    out.swap(q_);
    return out;
}

void SpecSocketSink::takeCounts(uint32_t& frames, uint64_t& bytes, double& ms) {
    const auto t = std::chrono::steady_clock::now();
    frames = nFrames_.exchange(0, std::memory_order_relaxed);
    bytes = nBytes_.exchange(0, std::memory_order_relaxed);
    ms = std::chrono::duration<double, std::milli>(t - countFrom_).count();
    countFrom_ = t;
}

void SpecSocketSink::setViewMirror(bool inFlight, double c, double bb, bool shared) {
    std::lock_guard<std::mutex> lk(mx_);
    inFlight_ = inFlight; viewCenter_ = c; viewBinBw_ = bb; sharedDial_ = shared;
}

void SpecSocketSink::readConfig(const std::string& json) {
    if (!isConfig(json)) return;
    const double bc = jsonNumber(json, "binCount");
    const double bb = jsonNumber(json, "binBandwidth");
    if (std::isfinite(bc) && bc > 0) dec_.setBinCount((int)bc);   // as the JS: a different count reallocates now
    if (std::isfinite(bb) && bb > 0) statusBinBw_ = bb;
}

bool SpecSocketSink::onText(const char* utf8, size_t len) {
    gateCount(6);
    // ★★★ 12-17 the meter's `sig`, parsed on this thread (VibeServerWsClient._handleSpectrumMessage's twin, meter_core)
    if (vibe_) {
        SigMsg m;
        if (parseSigJson(utf8, len, m)) {
            {
                MeterHub& h = meterHub();
                std::lock_guard<std::mutex> lk(h.mx);
                if (h.core.cfg.sinkId == -1 || h.core.cfg.sinkId == id_) h.core.onSig(m, meterNowMs());
            }
            if (!forwardSig_.load(std::memory_order_relaxed)) return false;
        }
    }
    SockItem it;
    it.kind = SockItem::kText;
    it.text.assign(utf8, len);
    readConfig(it.text);
    return push(std::move(it));
}

bool SpecSocketSink::onBinary(const uint8_t* p, size_t len) {
    nBytes_.fetch_add(len, std::memory_order_relaxed);
    if (SpecDecoder::isGzip(p, len)) {
        gateCount(7);
        readConfig(gunzip(p, len));
        SockItem it; it.kind = SockItem::kBinary; it.bytes.assign(p, p + len);   // the JS still parses and handles it
        return push(std::move(it));
    }
    double freq = 0;
    const SpecDecoder::Result r = dec_.feed(p, len, freq);
    if (r == SpecDecoder::kWide) {
        gateCount(8);
        // ★★ V12 the full-capture row: straight to the engine's layer (wf_wide.h), on this thread, at its arrival. NOT queued
        //    for JS — the JS path would hand it to the engine again; its bytes are already in the link meter's count.
        std::shared_ptr<SpectrumEngine> e;
        { std::lock_guard<std::mutex> lk(gEngMx); e = gEngine.lock(); }
        if (e) e->pushWideNative(p, len);
        return false;
    }
    if (r == SpecDecoder::kSpectrum) {
        gateCount(9);
        const bool deviant = feedEngine(dec_.bins(), freq);
        nFrames_.fetch_add(1, std::memory_order_relaxed);
        const double arr = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        bool forward = true;
        {   // ★ 12-17 the link's gap history, by ARRIVAL (as _emitSpectrum's gapHist with nativeFrameAt), and the gate
            std::lock_guard<std::mutex> lk(mx_);
            if (lastArr_ > 0) { gaps_[gapAt_] = arr - lastArr_; gapAt_ = (gapAt_ + 1) % 40; if (gapN_ < 40) gapN_++; }
            lastArr_ = arr; sockFrames_++;
            const double stamp = dec_.binHz();
            if (gate_.load(std::memory_order_relaxed)) {
                /* ★★★ 12-17 (b700: frames still reached JS 10 a second) — a frame goes to JS when its geometry differs from
                 *  the LAST ONE JS WAS GIVEN, not from the view or the status message: those can differ for as long as the
                 *  listener stays put (a display zoomed inside a wider frame, a status bin width a hair off the frame's), and
                 *  then every frame looked new. JS's own tolerance: centre within 2 Hz (SDRScreen setStatus's epsilon —
                 *  radiod's stamps jitter ±1 Hz), bin width within 1e-4. Tuning / zooming still pass at once. */
                const bool changed = std::fabs(freq - lastFwdFreq_) > 2.0
                                  || (stamp > 0 && std::fabs(stamp - lastFwdStamp_) > stamp * 1e-4);
                const bool want = wantBins_.load(std::memory_order_relaxed);
                const bool startup = sockFrames_ <= 3, beat = arr - lastFwd_ >= 1000;
                forward = want || deviant || changed || startup || beat;
                gateCount(want ? 0 : deviant ? 1 : changed ? 2 : startup ? 3 : beat ? 4 : 5);
            }
            if (forward) { lastFwd_ = arr; lastFwdFreq_ = freq; lastFwdStamp_ = stamp; }
        }
        if (!forward) return false;   // the engine and the meter have it; JS sleeps
        SockItem it; it.kind = SockItem::kSpec; it.frequency = freq; it.wireBytes = len;
        it.binCount = (int)dec_.bins().size();
        if (wantBins_.load(std::memory_order_relaxed)) it.bins = dec_.bins();   // ★ 12-17 only when the JS reads them
        it.binHz = dec_.binHz();
        it.atMs = arr;
        return push(std::move(it));
    }
    gateCount(10);
    // A fault or an ignored frame: give the JS the raw bytes so it counts (or ignores) it exactly as before.
    SockItem it; it.kind = SockItem::kBinary; it.bytes.assign(p, p + len);
    return push(std::move(it));
}

// The engine gets the frame NOW, with the geometry _emitSpectrum would give it (spec §4, steps 4-7) — and ★★★ 12-17 the
// signal meter steps on it (meter_core), with the same geometry onSpectrum's `s` carries, once per frame as it arrives.
bool SpecSocketSink::feedEngine(const std::vector<float>& bins, double freq) {
    std::shared_ptr<SpectrumEngine> e;
    { std::lock_guard<std::mutex> lk(gEngMx); e = gEngine.lock(); }
    bool inFlight, shared; double vC, vBB;
    { std::lock_guard<std::mutex> lk(mx_); inFlight = inFlight_; shared = sharedDial_; vC = viewCenter_; vBB = viewBinBw_; }
    const int n = (int)bins.size();
    if (n == 0) return true;
    const double bc = n;
    double centerHz = freq;
    double bwHz = statusBinBw_ * bc;
    const bool deviates = std::fabs(freq - vC) > 1 || std::fabs(statusBinBw_ - vBB) > vBB * 1e-6;
    if (inFlight && vBB > 0) { centerHz = vC; bwHz = vBB * bc; }
    else if (vibe_ && shared && vBB > 0 && deviates) { /* the JS adopts the frame's geometry */ }
    else if (vBB > 0 && deviates) { centerHz = vC; bwHz = vBB * bc; }
    // Half-swap into display order — the JS's `unwrapped` (an odd last element keeps its old value).
    if ((int)display_.size() != n) display_.assign(n, 0.f);
    const int half = n >> 1;
    std::memcpy(display_.data(), bins.data() + half, sizeof(float) * half);
    std::memcpy(display_.data() + half, bins.data(), sizeof(float) * half);
    // ★ the bins' real span — the frame's own stamp when it carries one (V12 beta83), else the last config's
    const double trueBw = dec_.binHz() > 0 ? dec_.binHz() * bc : (statusBinBw_ > 0 ? statusBinBw_ * bc : NAN);
    if (e) e->pushFrameNative(display_.data(), n, centerHz, bwHz, freq, trueBw);
    // the meter: onSpectrum(newBins = the display-order bins, s = {centerHz, bwHz, binCount, trueCenterHz, trueBwHz})
    MeterFrameIn mf;
    mf.bins = display_.data(); mf.n = n; mf.binCount = n;
    mf.centerHz = centerHz; mf.bwHz = bwHz; mf.trueCenterHz = freq; mf.trueBwHz = trueBw;
    mf.nowMs = meterNowMs();
    meterHub().stepFrame(id_, mf);
    // ★★★ 12-17 BINAURAL TUNING per frame (SDRScreen L10741–10754), natively — for the sink the meter follows, while live
    {   int meterSink;
        { MeterHub& h = meterHub(); std::lock_guard<std::mutex> lk(h.mx); meterSink = h.core.cfg.sinkId; }
        if (meterSink == -1 || meterSink == id_)
            binauralLiveFrame(display_.data(), (size_t)n, freq, std::isfinite(trueBw) ? trueBw : bwHz, mf.nowMs);
    }
    (void)deviates;
    return inFlight;   // ★ 12-17 a view change in flight: the JS settles it with this frame (frame gating — geometry changes are
                       //   caught by the gate's own last-forwarded comparison, onBinary)
}

// ★ 12-17 why frames crossed into JS (process-wide, every gated socket): 0 want bins · 1 view in flight · 2 geometry changed
//   · 3 first frames · 4 the 1 s heartbeat · 5 held back (did NOT cross). vibesdr://dev/gate reads them (__vibeSpecGateStats).
static std::atomic<uint32_t> gGateWhy[11];   // + 6 text · 7 gzip · 8 wide · 9 spectrum (gate or not) · 10 other binary
void gateCount(int why) { gGateWhy[why].fetch_add(1, std::memory_order_relaxed); }
void gateStats(uint32_t out[11], bool reset) {
    for (int i = 0; i < 11; i++) out[i] = reset ? gGateWhy[i].exchange(0, std::memory_order_relaxed) : gGateWhy[i].load(std::memory_order_relaxed);
}

SpecSocketSink::LinkStats SpecSocketSink::linkStats() {
    LinkStats s;
    double h[40]; int n;
    {   std::lock_guard<std::mutex> lk(mx_);
        n = gapN_; for (int i = 0; i < n; i++) h[i] = gaps_[i];
        s.lastAtMs = lastArr_; s.frames = sockFrames_; }
    s.n = n;
    if (n >= 5) { double t[40]; std::copy(h, h + n, t); std::sort(t, t + n); s.medGap = t[n >> 1]; }
    for (int i = 0; i < n; i++) if (h[i] > s.medGap * 2.5 + 50) s.stalls++;
    return s;
}

}  // namespace vibespec
