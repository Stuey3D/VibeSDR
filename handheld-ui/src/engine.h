// engine.h — vibe-hhui's link to the handheld engine: the supervisor's /handheld/* endpoints and the radio's two
// WebSockets (spectrum + audio), speaking the same protocol as every VibeSDR client (docs/PROTOCOL.md, proto 1).
//
// ★★★ THE SHARED-DIAL CONTRACT (memory: shared_dial_contract): the server sends the FULL state, the client has no vote,
//     and the client sends only what the person did. So the UI's frequency, mode and view are whatever the last
//     `config` said; a press sends a message and the screen follows the answer (with a local prediction only where
//     the app predicts too — the readout moves at once on a tune).
// ★ Audio: the /ws/audio socket carries `speaker=1` — the ENGINE plays the sound on the R36S speaker
//   (vibe_local_speaker.h) and sends this socket nothing. It must stay open for the session, uncompressed.
// ★ Threads: one worker owns connecting / reconnecting and the 5 s ping; the sockets' readers queue messages; the UI
//   thread calls pump() once a frame and gets everything on its own thread. Nothing here touches GL.
#pragma once
#include "http.h"
#include "json.h"
#include "freedv.h"
#include "m17.h"
#include "dvsig.h"
#include "ws.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace hh {

/** The per-mode passband the server applies on a mode change (web/client/src/spectrum.ts MODE_BANDWIDTHS). FreeDV's
 *  side follows the dial (`hz`, freedv.h: LSB below 10 MHz) until the server's report says otherwise. */
inline bool modePassband(const std::string& m, int& lo, int& hi, double hz = 0) {
    if (m == "freedv") { freedvPassband(freedvSidebandAt(hz), lo, hi); return true; }
    if (m == "m17") { m17Passband(lo, hi); return true; }   // ★ V12 M17: its 9 kHz channel (the server keeps its own 12.5)
    if (m == "dvsig") { dvsigPassband(lo, hi); return true; }   // ★ V12 DV ID: the 12.5 kHz channel the server keeps
    struct E { const char* m; int lo, hi; };
    static const E t[] = {
        {"usb", 50, 2700}, {"lsb", -2700, -50}, {"am", -5000, 5000}, {"sam", -5000, 5000},
        {"cwu", -200, 200}, {"cwl", -200, 200}, {"fm", -6000, 6000}, {"nfm", -5000, 5000},
        {"wfm", -100000, 100000}, {"drm", -5000, 5000},
        // src/services/amSync.ts AM_SYNC_PASSBAND
        {"sau", -5000, 5000}, {"sal", -5000, 5000}, {"amst", -5000, 5000}, {"dsb", -5000, 5000}, {"ecssu", 50, 4500}, {"ecssl", -4500, -50},
    };
    for (auto& e : t) if (m == e.m) { lo = e.lo; hi = e.hi; return true; }
    return false;
}

struct RadioState {
    // the supervisor
    std::string session = "unknown";     // none | starting | running | unknown (supervisor not answering)
    std::string radioName, radioDriver, radioSerial;
    std::string hwDriver;                // hwinfo radio.driver: rtl · sdrplay · airspyhf · airspy · hackrf · usrp · icom
    // config (this listener's view)
    double viewCentreHz = 0, spanHz = 0, maxSpanHz = 0, binBwHz = 0, vfoHz = 0;
    int binCount = 0;
    std::string mode;
    bool locked = false, shared = false;
    int bwLow = 0, bwHigh = 0;            // ★ the client's mirror (the server never reports it back)
    // hwinfo
    std::vector<int> gains;              // tenth dB
    int gainNow = 0;
    bool agc = false;
    std::vector<double> rates;
    double rateNow = 0;
    std::vector<std::string> blockedModes;
    std::vector<std::pair<double, double>> ranges;   // hwinfo radio.allowed (the owner's) else radio.ranges — what the dial may reach
    // live
    double chanDb = -200, floorDb = -200;
    double calDb = 0;   // ★ b101 `sig.cal` — the meter calibration, for the S TEXT only (0 = none); never the squelch
    double ovlDbfs = NAN;      // ★ b101 `sig.ovlDbfs` — the bar's RAW overload edge (NaN = none sent → ui.h's fixed edge)
    double adcOvlAt = -1e9;    // ★ b101 nowSec() of the last `sig.adcOvl` (the converter overloaded) — the bar goes red
    double snrPkDb = NAN;   // ★★★ b101 `sig.snrPk` — the DISPLAY SNR (peak over floor in 100 Hz); NaN = not sent
    std::string rdsPs, rdsRt;
    bool rdsStereo = false;
    bool connected = false;              // the spectrum socket is up
    uint64_t configSeq = 0;              // bumps on every config (the UI re-reads)
    // ★ the LAST message of every type, whole (config, hwinfo, sig, rds, rspstat, ahfstat …) — the menu sections read
    //   their own fields from these, so a new row never needs a new field here
    std::map<std::string, Json> last;
    std::map<std::string, uint64_t> seq;   // ★ an arrival counter per message type (a repeated identical message still counts)
    Json memory;                           // ★ the plugged radio's saved settings at plug-in (/handheld/session.memory)
    const Json& msg(const std::string& type) const { static const Json none; auto it = last.find(type); return it == last.end() ? none : it->second; }
    /** hwinfo `radio.<k>` (most capabilities live there), else top-level hwinfo `<k>`. */
    const Json& hw(const std::string& k) const { const Json& h = msg("hwinfo"); return h["radio"].has(k) ? h["radio"][k] : h[k]; }
};

/** Hardware-service events relayed by the supervisor (/handheld/events). */
struct DeviceEvent { std::string kind; Json body; };

class Engine {
public:
    explicit Engine(int port = 48000) : port_(port) { sid_ = uuid(); bid_ = loadBid(); }
    ~Engine() { stop(); }

    void start() {
        run_ = true;
        worker_ = std::thread([this] { linkLoop(); });
        events_ = std::thread([this] { eventLoop(); });
    }
    void stop() {
        if (!run_.exchange(false)) return;
        cv_.notify_all();
        spec_.close(); audio_.close();
        if (worker_.joinable()) worker_.join();
        if (events_.joinable()) events_.detach();     // ★ a long poll in flight ends by itself (≤ 35 s); never block quit
    }

    /** UI thread, once a frame. `onSpec(binsLowToHigh, n, viewCentreHz, tSec)` for every SPEC frame, oldest first. */
    void pump(const std::function<void(const uint8_t*, int, double, double)>& onSpec,
              std::vector<DeviceEvent>& deviceEvents,
              const std::function<void(const uint8_t*, size_t)>& onWide = {}) {
        std::vector<WsMessage> msgs;
        spec_.drain(msgs);
        st_.connected = spec_.alive();
        if (tunePending_ && std::chrono::steady_clock::now() - tuneSentAt_ >= std::chrono::duration<double>(kTuneGapS))
            sendTune(tunePendingHz_, std::chrono::steady_clock::now());
        for (auto& m : msgs) {
            if (!m.text) {
                // ★ SPWB (the full-capture layer, wide=1) first: an unknown magic must never reach the SPEC parse
                const std::string& d = m.data;
                if (d.size() >= 4 && d[0] == 'S' && d[1] == 'P' && d[2] == 'W' && d[3] == 'B') { if (onWide) onWide((const uint8_t*)d.data(), d.size()); continue; }
                specFrame(m.data, onSpec);
                continue;
            }
            onText(m.data);
        }
        std::vector<WsMessage> amsgs;
        audio_.drain(amsgs);                          // ★ speaker mode: nothing, unless the recording tap is on
        if (onAudio) for (auto& m : amsgs) onAudio(m.text, m.data);
        { std::lock_guard<std::mutex> lk(sm_); if (sessionDirty_) { st_.session = sessState_; st_.radioName = sessName_;
              st_.radioDriver = sessDriver_; st_.radioSerial = sessSerial_; st_.memory = sessMemory_; sessionDirty_ = false; } }
        { std::lock_guard<std::mutex> lk(em_); for (auto& e : evq_) deviceEvents.push_back(std::move(e)); evq_.clear(); }
    }

    const RadioState& state() const { return st_; }
    static constexpr double kTuneGapS = 0.04, kEchoHoldS = 0.8;

    // ── what the person did ──
    void tune(double hz) {
        // ★ V12 FreeDV: crossing 10 MHz flips the side at once (the server does the same and reports it)
        if (st_.mode == "freedv") {
            FreeDvState fs; const std::string sel = parseFreeDv(st_.msg("freedv"), fs) ? fs.sbSel : std::string("auto");   // ★ a chosen side stays put
            if (std::string(freedvSidebandAt(hz, sel)) != freedvSidebandAt(st_.vfoHz, sel)) freedvPassband(freedvSidebandAt(hz, sel), st_.bwLow, st_.bwHigh);
        }
        st_.vfoHz = hz;                                // ★ the readout moves at once (the app predicts the same)
        /* ★★★ AT MOST ONE TUNE EVERY kTuneGapS, ALWAYS THE LATEST (Stuart, 2026-11-14, handheld74: spinning the stick
         *  "bounce[d] up and down the band and keep bouncing about for a few seconds after I stopped"). A tune a frame
         *  was a backlog the engine worked through after the stick stopped; now a tune within the gap is HELD and the
         *  newest one goes when the gap is up (pump). */
        const auto now = std::chrono::steady_clock::now();
        if (now - tuneSentAt_ < std::chrono::duration<double>(kTuneGapS)) { tunePending_ = true; tunePendingHz_ = hz; return; }
        sendTune(hz, now);
    }
    void sendTune(double hz, std::chrono::steady_clock::time_point now) {
        tunePending_ = false; tuneSentHz_ = hz; tuneSentAt_ = now;
        char b[256];
        std::snprintf(b, sizeof b, "{\"type\":\"tune\",\"frequency\":%.0f,\"mode\":%s,\"bandwidthLow\":%d,\"bandwidthHigh\":%d}",
                      hz, jsonQuote(st_.mode).c_str(), st_.bwLow, st_.bwHigh);
        spec_.sendText(b);
    }
    void setMode(const std::string& m) {
        int lo, hi;
        if (!modePassband(m, lo, hi, st_.vfoHz)) return;
        st_.mode = m; st_.bwLow = lo; st_.bwHigh = hi;
        char b[256];
        // ★ two messages, as the web client: the server ignores bandwidth on a tune that changes mode
        std::snprintf(b, sizeof b, "{\"type\":\"tune\",\"frequency\":%.0f,\"mode\":%s,\"modeSet\":1}", st_.vfoHz, jsonQuote(m).c_str());
        spec_.sendText(b);
        setBandwidth(lo, hi);
        if (m == "freedv") spec_.sendText(freedvSubMessage(""));   // ★ V12 FreeDV: ask for the current report (sub, side, sync)
        if (m == "m17") spec_.sendText(m17StatusMessage());       // ★ V12 M17 likewise
        if (m == "dvsig") spec_.sendText(dvsigStatusMessage());   // ★ V12 DV ID likewise
    }
    void setBandwidth(int lo, int hi) {
        st_.bwLow = lo; st_.bwHigh = hi;
        char b[160];
        std::snprintf(b, sizeof b, "{\"type\":\"bandwidth\",\"bandwidthLow\":%d,\"bandwidthHigh\":%d}", lo, hi);
        spec_.sendText(b);
    }
    /** View of `spanHz` centred on `centreHz` (the server clamps it and answers with config). */
    void zoom(double centreHz, double spanHz, bool free = false) {
        if (st_.binCount <= 0) return;
        char b[200];
        std::snprintf(b, sizeof b, "{\"type\":\"zoom\",\"frequency\":%.0f,\"binBandwidth\":%.6f%s}", centreHz,
                      spanHz / st_.binCount, free ? ",\"free\":1" : "");
        spec_.sendText(b);
    }
    /** Every message on the AUDIO socket (UI thread, from pump): with {"type":"speaker","tap":1} sent, the engine also
     *  streams this socket its PCM frames (the recording tap) — see docs/v12/R36S-NATIVE-MENU-INVENTORY.md §3.6. */
    std::function<void(bool text, const std::string& data)> onAudio;
    void sendAudio(const std::string& json) { audio_.sendText(json); }
    /** Any control message, as the web page sends it on the spectrum socket ({"type":…}). */
    void send(const std::string& json) { spec_.sendText(json); }
    void zoomReset() { spec_.sendText("{\"type\":\"reset\"}"); }
    void fftRate(int fps) { spec_.sendText("{\"type\":\"fftRate\",\"value\":" + std::to_string(fps) + "}"); }
    void speakerLevel(double v) { char b[80]; std::snprintf(b, sizeof b, "{\"type\":\"speaker\",\"level\":%.3f}", v); spec_.sendText(b); }
    void gain(int tenthDb) { spec_.sendText("{\"type\":\"gain\",\"value\":" + std::to_string(tenthDb) + "}"); }
    void agc(bool on) { spec_.sendText(std::string("{\"type\":\"agc\",\"on\":") + (on ? "true" : "false") + "}"); }

    /** The hardware service, through the supervisor (POST /handheld/device). Off the UI thread. */
    void device(const std::string& bodyJson) {
        std::thread([p = port_, bodyJson] { httpRequest(p, "POST", "/handheld/device", bodyJson, 5); }).detach();
    }

    int port() const { return port_; }
    const std::string& sessionId() const { return sid_; }

private:
    int port_;
    std::string sid_, bid_;
    std::atomic<bool> run_{false};
    std::thread worker_, events_;
    std::mutex cvm_;
    std::condition_variable cv_;
    WsClient spec_, audio_;
    RadioState st_;
    // ★ the stick's tunes: the last sent (and when), and the newest one held for the gap — see tune()
    std::chrono::steady_clock::time_point tuneSentAt_{};
    double tuneSentHz_ = 0, tunePendingHz_ = 0;
    bool tunePending_ = false;
    // session (written by the link worker, read by pump)
    std::mutex sm_;
    bool sessionDirty_ = false;
    std::string sessState_ = "unknown", sessName_, sessDriver_, sessSerial_;
    Json sessMemory_;
    // device events
    std::mutex em_;
    std::vector<DeviceEvent> evq_;

    static std::string uuid() {
        std::random_device rd;
        std::mt19937_64 g(((uint64_t)rd() << 32) ^ rd());
        uint8_t b[16];
        for (auto& x : b) x = (uint8_t)g();
        b[6] = (b[6] & 0x0F) | 0x40; b[8] = (b[8] & 0x3F) | 0x80;
        char s[40];
        std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                      b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
        return s;
    }
    /** ★ One per DEVICE (the web client's per-browser id): kept in $HOME, made once. */
    static std::string loadBid() {
        const char* home = std::getenv("HOME");
        const std::string path = std::string(home && *home ? home : "/tmp") + "/.vibe-hhui-bid";
        if (FILE* f = std::fopen(path.c_str(), "r")) {
            char b[64] = {0};
            const bool ok = std::fgets(b, sizeof b, f) != nullptr;
            std::fclose(f);
            std::string s(b);
            while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
            if (ok && s.size() == 36) return s;
        }
        const std::string id = uuid();
        if (FILE* f = std::fopen(path.c_str(), "w")) { std::fputs(id.c_str(), f); std::fclose(f); }
        return id;
    }

    void sleepFor(int ms) { std::unique_lock<std::mutex> lk(cvm_); cv_.wait_for(lk, std::chrono::milliseconds(ms), [this] { return !run_.load(); }); }

    void pollSession() {
        const HttpResult r = httpRequest(port_, "GET", "/handheld/session", "", 4);
        std::string st = "unknown", name, drv, ser;
        Json mem;
        if (r.status == 200) {
            const Json j = Json::parse(r.body);
            if (j["handheld"].boolean()) {
                st = j["state"].str();
                name = j["radio"]["name"].str(); drv = j["radio"]["driver"].str(); ser = j["radio"]["serial"].str();
                mem = j["memory"];   // ★ this radio's saved settings (POST /handheld/memory), or null
            }
        }
        std::lock_guard<std::mutex> lk(sm_);
        if (st != sessState_ || name != sessName_ || ser != sessSerial_) {
            sessState_ = st; sessName_ = name; sessDriver_ = drv; sessSerial_ = ser; sessMemory_ = mem; sessionDirty_ = true;
        }
    }

    void linkLoop() {
        auto lastPing = std::chrono::steady_clock::now();
        while (run_) {
            pollSession();
            std::string state;
            { std::lock_guard<std::mutex> lk(sm_); state = sessState_; }
            if (state != "running") {
                if (spec_.alive()) spec_.close();
                if (audio_.alive()) audio_.close();
                sleepFor(1000);
                continue;
            }
            if (!spec_.alive()) {
                const std::string q = "?user_session_id=" + sid_ + "&bid=" + bid_ + "&proto=1&client=vibe-hhui";
                if (spec_.open(port_, "/ws/user-spectrum" + q + "&mode=binary8&bins=1024&wide=1")) {
                    // ★ the audio socket of the same session: the engine plays it on the speaker (speaker=1)
                    audio_.close();
                    audio_.open(port_, "/ws/audio" + q + "&speaker=1");
                } else { sleepFor(1000); continue; }
            } else if (!audio_.alive()) {
                const std::string q = "?user_session_id=" + sid_ + "&bid=" + bid_ + "&proto=1&client=vibe-hhui";
                audio_.open(port_, "/ws/audio" + q + "&speaker=1");
            }
            // ★ proto ≥ 1 liveness: an application message on each socket well inside 30 s
            const auto now = std::chrono::steady_clock::now();
            if (now - lastPing > std::chrono::seconds(5)) {
                spec_.sendText("{\"type\":\"ping\"}");
                audio_.sendText("{\"type\":\"ping\"}");
                lastPing = now;
            }
            sleepFor(1000);
        }
    }

    void eventLoop() {
        long since = 0;
        while (run_) {
            const HttpResult r = httpRequest(port_, "GET", "/handheld/events?since=" + std::to_string(since), "", 35);
            if (r.status != 200) { sleepFor(1500); continue; }
            const Json j = Json::parse(r.body);
            const long seq = (long)j["seq"].num(0);
            if (seq < since) since = 0;                // ★ the engine restarted: its numbering began again
            std::vector<DeviceEvent> got;
            for (auto& e : j["events"].a) got.push_back({e["event"].str(), e});
            { std::lock_guard<std::mutex> lk(em_); for (auto& e : got) evq_.push_back(std::move(e)); }
            since = std::max(since, seq);
        }
    }

    void specFrame(const std::string& d, const std::function<void(const uint8_t*, int, double, double)>& onSpec) {
        if (d.size() < 22) return;
        const uint8_t* p = (const uint8_t*)d.data();
        if (!(p[0] == 'S' && p[1] == 'P' && p[2] == 'E' && p[3] == 'C')) return;   // SPWB etc.: not asked for (no wide=1)
        if (p[4] != 1 || p[5] != 0x03) return;
        uint64_t ts = 0, c = 0;
        for (int i = 7; i >= 0; i--) { ts = ts << 8 | p[6 + i]; c = c << 8 | p[14 + i]; }
        const int n = (int)(d.size() - 22);
        if (n <= 0) return;
        // ★ FFT order (DC first) → low to high: rotate by N/2
        thread_local std::vector<uint8_t> bins;
        bins.resize((size_t)n);
        for (int i = 0; i < n; i++) bins[(size_t)i] = p[22 + (i + n / 2) % n];
        onSpec(bins.data(), n, (double)c, (double)ts * 1e-9);
    }

    void onText(const std::string& s) {
        Json j = Json::parse(s);
        const std::string t = j["type"].str();
        if (t.empty()) return;
        st_.seq[t]++;
        if (t == "config") {
            st_.viewCentreHz = j["centerFreq"].num(st_.viewCentreHz);
            st_.binCount = (int)j["binCount"].num(st_.binCount);
            st_.binBwHz = j["binBandwidth"].num(st_.binBwHz);
            st_.spanHz = j["totalBandwidth"].num(st_.spanHz);
            st_.maxSpanHz = j["maxBandwidth"].num(st_.maxSpanHz);
            /* ★★★ OUR OWN TUNES' ECHOES DO NOT MOVE THE DIAL BACK: the engine answers each tune in turn, so while the stick
             *  turns its replies carry frequencies we have already left. Taken as the dial, the next steps were counted
             *  from them and the dial walked back and forth (handheld74). For kEchoHoldS after we sent one — or while one
             *  is held — only a reply AT our last frequency is taken; anything else is a stale echo. Somebody else's tune
             *  (a shared dial) arrives after the hold and is taken as before. */
            {
                const double v = j["vfo"].num(st_.vfoHz);
                const bool ours = tunePending_ || std::chrono::steady_clock::now() - tuneSentAt_ < std::chrono::duration<double>(kEchoHoldS);
                if (!ours || std::fabs(v - tuneSentHz_) < 0.5) st_.vfoHz = v;
            }
            st_.locked = j["locked"].boolean(); st_.shared = j["shared"].boolean();
            const std::string m = j["mode"].str();
            if (!m.empty() && m != st_.mode) { st_.mode = m; modePassband(m, st_.bwLow, st_.bwHigh, st_.vfoHz); }
            if (j.has("gainNow")) st_.gainNow = (int)j["gainNow"].num();
            if (j.has("agc")) st_.agc = j["agc"].boolean();
            st_.configSeq++;
        } else if (t == "ovl") {
            // ★★ EVERY VibeAGC STEP (Stuart, 2026-11-07: "the AGC seems a little slow to respond"). The engine says each
            //    gain it applies here; the readout followed only config / hwinfo, which come seldom — the loop was quick,
            //    the number behind it was not.
            if (j.has("gain") && j["gain"].num(-1) >= 0) st_.gainNow = (int)j["gain"].num();
            if (j.has("agc")) st_.agc = j["agc"].boolean();
        } else if (t == "hwinfo") {
            if (j.has("gains")) { st_.gains.clear(); for (auto& g : j["gains"].a) st_.gains.push_back((int)g.num()); }
            if (j.has("gainNow")) st_.gainNow = (int)j["gainNow"].num();
            if (j.has("agc")) st_.agc = j["agc"].boolean();
            if (j.has("rates")) { st_.rates.clear(); for (auto& r : j["rates"].a) st_.rates.push_back(r.num()); }
            if (j.has("rateNow")) st_.rateNow = j["rateNow"].num();
            if (j.has("blocked")) { st_.blockedModes.clear(); for (auto& b : j["blocked"].a) st_.blockedModes.push_back(b.str()); }
            if (j["radio"].has("model") && st_.radioName.empty()) st_.radioName = j["radio"]["model"].str();
            {
                const Json& rr = j["radio"].has("allowed") ? j["radio"]["allowed"] : j["radio"]["ranges"];
                if (rr.kind == Json::Arr && rr.size()) {
                    st_.ranges.clear();
                    for (auto& r : rr.a) if (r.size() == 2) st_.ranges.push_back({r[0].num(), r[1].num()});
                }
            }
            if (j["radio"].has("driver")) st_.hwDriver = j["radio"]["driver"].str();
        } else if (t == "sig") {
            st_.chanDb = j["chan"].num(st_.chanDb); st_.floorDb = j["floor"].num(st_.floorDb);
            st_.calDb = j["cal"].num(0.0);   // ★ b101 absent (older server / gain unreadable) = 0, the raw reading
            st_.ovlDbfs = j["ovlDbfs"].num(NAN);   // ★ b101 absent (older server, Icom, SpyServer) = the fixed edge
            if (j["adcOvl"].num(0.0) > 0)
                st_.adcOvlAt = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            st_.snrPkDb = j.has("snrPk") ? j["snrPk"].num(NAN) : NAN;   // ★★★ b101 the meter's SNR text, where sent
        } else if (t == "freedv") {
            // ★ V12 FreeDV: the server's side wins — the drawn passband follows its report
            if (st_.mode == "freedv" && (j["sb"].str() == "lsb" || j["sb"].str() == "usb")) freedvPassband(j["sb"].str(), st_.bwLow, st_.bwHigh);
        } else if (t == "rds") {
            st_.rdsPs = j["ps"].str(); st_.rdsRt = j["radiotext"].str(); st_.rdsStereo = j["stereo"].boolean();
        }
        if (t == "hwinfo" && st_.last.count("hwinfo")) {
            // ★ a partial hwinfo updates the fields it carries (the shim sends deltas after a control) — merge, don't replace
            Json& h = st_.last["hwinfo"];
            for (auto& kv : j.o) {
                if (kv.first == "radio" && kv.second.kind == Json::Obj && h["radio"].kind == Json::Obj) { for (auto& r : kv.second.o) h.o["radio"].o[r.first] = r.second; }
                else h.o[kv.first] = kv.second;
            }
        } else st_.last[t] = std::move(j);
    }
};

}  // namespace hh
