// test-gain-worker.cpp — ★★★ b101 A GAIN WRITE NEVER STALLS THE SAMPLE PATH, ON ANY RADIO (2026-12-04).
//
// Stuart: "we need to make sure all VibeAGC's do the same for all SDR's". The RX888's gain steps had been written on its
// converter thread and stalled it into IQ holes (f39ec3e11); the RTL's moved to a writer thread long ago (startHwWriter).
// The Airspy HF+, the Airspy R2 / Mini, the HackRF and the USRP wrote on whoever asked — holding the shim's modeMtx,
// which the DSP thread takes once per buffer — so every control transfer was DSP time lost with the 8-buffer IQ queue
// filling behind it (IQ_QUEUE_MAX). vibe_gain_worker.h gives each of them a gain worker; this proves it.
//
//   1. GainWorker itself: latest wins per key, order kept, the landed callback, stop, inline after stop.
//   2. THE REAL SOURCE CLASSES (AirspyHfSource, HackRfSource, AirspySource) against STUB libraries whose gain calls
//      SLEEP 50–200 ms — a sick USB bus, a Pi under load. A simulated radio pushes a buffer every 1 ms into the shim's
//      8-deep drop-oldest queue; a simulated DSP takes "modeMtx" per buffer, as the shim's does; a control thread drags
//      the gain under "modeMtx" (VIBE_HW_LOCK) through the real setters. Must show: NO buffer dropped, the lock held for
//      under 10 ms per move, no write on the caller's thread, the radio left where the LAST move asked, fewer writes
//      than moves (superseded ones skipped), the order inside a move kept (HF+ AGC off before the attenuator; HackRF LNA
//      before VGA), and the landed hook once per write.
//   3. THE CONTROL: the same harness with the write made in line under the lock (the old code) DOES drop — so (2)
//      passing means something.
//
//   4. ★ b101 (12-05) THE SDRplay RSP: the real SdrplaySource against a stub sdrplay_api (VIBE_SDRPLAY_STUB_API binds
//      the test's functions instead of dlopen) whose gain Updates sleep 50–200 ms. VibeAGC's take-over + pair writes and
//      a listener's LNA slider under modeMtx: no drop, every Update on the worker, the getters answer what was ASKED at
//      once (VibeAGC's "set from elsewhere?" check must not trip on a write still in flight). AGC on/off and restarts
//      are EVENTS — never superseded, written in order (gRdB only with the AGC off; re-enable seeds 59 first). Refusals
//      still counted (VibeAGC trips on three); close() drops what is waiting. Its control (VIBE_GAIN_WORKER=0) drops.
//
// RTL-SDR (the shim's hardware writer), RX888 (its own vibe-rx888-gain, now the owner's steps too) and USRP (UHD — not on
// this Mac) are not driven here: their source/shim cannot be linked against a stub. Their threading is the same
// contract, exercised by (1) and (2).
//
//   c++ -std=c++17 -O1 -DVIBE_HAVE_AIRSPYHF -DVIBE_AIRSPYHF_HAS_FD -DVIBE_HAS_HACKRF -DVIBE_HACKRF_HAS_FD \
//       -DVIBE_HAVE_AIRSPY -DVIBE_HAVE_SDRPLAY -DVIBE_SDRPLAY_STUB_API -I android/app/src/main/cpp \
//       -I android/app/src/main/cpp/libairspyhf -I android/app/src/main/cpp/libairspy -I vendor/openrsp/include \
//       -I /opt/homebrew/include vibeserver/test-gain-worker.cpp \
//       android/app/src/main/cpp/airspyhf_source.cpp android/app/src/main/cpp/hackrf_source.cpp \
//       android/app/src/main/cpp/airspy_source.cpp android/app/src/main/cpp/sdrplay_source.cpp -o /tmp/t -lpthread && /tmp/t
#include "vibe_gain_worker.h"
#include "airspyhf_source.h"
#include "hackrf_source.h"
#include "airspy_source.h"
#include "airspyhf.h"
#include <libhackrf/hackrf.h>
#include "airspy.h"
#include "sdrplay_source.h"
#include <sdrplay_api.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); ++fails; } \
                           else { std::printf("   ok   " __VA_ARGS__); std::printf("\n"); } } while (0)

static double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ── The stub libraries' shared log, and the sick bus ──────────────────────────────────────────────────────────────────
struct Call { std::string what; int v; std::thread::id tid; double at; };
static std::mutex g_mx;
static std::vector<Call> g_calls;
static std::atomic<bool> g_sick{false};      // gain calls sleep 50–200 ms while set
static uint32_t g_lcg = 12345;
static void gainCall(const std::string& what, int v) {
    int ms = 0;
    if (g_sick.load()) { std::lock_guard<std::mutex> lk(g_mx); g_lcg = g_lcg * 1103515245u + 12345u; ms = 50 + (int)((g_lcg >> 16) % 151); }
    if (ms) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    std::lock_guard<std::mutex> lk(g_mx);
    g_calls.push_back(Call{what, v, std::this_thread::get_id(), nowS()});
}
static std::vector<Call> takeCalls() { std::lock_guard<std::mutex> lk(g_mx); auto v = g_calls; g_calls.clear(); return v; }
static int lastIndex(const std::vector<Call>& c, const std::string& what) {
    for (int i = (int)c.size() - 1; i >= 0; --i) if (c[(size_t)i].what == what) return i;
    return -1;
}
static int countOf(const std::vector<Call>& c, const std::string& what) {
    int n = 0; for (auto& x : c) if (x.what == what) ++n; return n;
}

// ── Stub libairspyhf ──────────────────────────────────────────────────────────────────────────────────────────────────
struct airspyhf_device { int fd; };
extern "C" {
void airspyhf_set_thread_hook(void (*)(int)) {}
int airspyhf_list_devices(uint64_t*, int) { return 0; }
int airspyhf_open_sn(airspyhf_device_t**, uint64_t) { return AIRSPYHF_ERROR; }
int airspyhf_open_fd(airspyhf_device_t** d, int fd) { *d = new airspyhf_device{fd}; return AIRSPYHF_SUCCESS; }
int airspyhf_close(airspyhf_device_t* d) { delete d; return AIRSPYHF_SUCCESS; }
int airspyhf_get_samplerates(airspyhf_device_t*, uint32_t* buf, const uint32_t len) {
    if (len == 0) { *buf = 1; return AIRSPYHF_SUCCESS; }
    buf[0] = 912000; return AIRSPYHF_SUCCESS;
}
int airspyhf_version_string_read(airspyhf_device_t*, char* v, uint8_t n) { std::snprintf(v, n, "R5.0.1-CD"); return AIRSPYHF_SUCCESS; }
int airspyhf_set_lib_dsp(airspyhf_device_t*, const uint8_t) { return AIRSPYHF_SUCCESS; }
int airspyhf_set_iq_correction(airspyhf_device_t*, const uint8_t) { return AIRSPYHF_SUCCESS; }
int airspyhf_get_samplerate_architecture(airspyhf_device_t*, uint32_t i) { return i < 1 ? 0 : -1; }
int airspyhf_iq_balancer_configure(airspyhf_device_t*, int, int, int, int) { return AIRSPYHF_SUCCESS; }
int airspyhf_set_samplerate(airspyhf_device_t*, uint32_t) { return AIRSPYHF_SUCCESS; }
int airspyhf_is_low_if(airspyhf_device_t*) { return 0; }
int airspyhf_start(airspyhf_device_t*, airspyhf_sample_block_cb_fn, void*) { return AIRSPYHF_SUCCESS; }
int airspyhf_stop(airspyhf_device_t*) { return AIRSPYHF_SUCCESS; }
int airspyhf_set_freq(airspyhf_device_t*, const uint32_t) { return AIRSPYHF_SUCCESS; }
int airspyhf_set_hf_agc(airspyhf_device_t*, uint8_t f) { gainCall("ahf agc", f); return AIRSPYHF_SUCCESS; }
int airspyhf_set_hf_agc_threshold(airspyhf_device_t*, uint8_t f) { gainCall("ahf thr", f); return AIRSPYHF_SUCCESS; }
int airspyhf_set_hf_att(airspyhf_device_t*, uint8_t v) { gainCall("ahf att", v); return AIRSPYHF_SUCCESS; }
int airspyhf_set_hf_lna(airspyhf_device_t*, uint8_t f) { gainCall("ahf lna", f); return AIRSPYHF_SUCCESS; }
int airspyhf_set_calibration(airspyhf_device_t*, int32_t) { return AIRSPYHF_SUCCESS; }
}

// ── Stub libhackrf ────────────────────────────────────────────────────────────────────────────────────────────────────
struct hackrf_device { int fd; };
extern "C" {
int hackrf_init() { return HACKRF_SUCCESS; }
hackrf_device_list_t* hackrf_device_list() { return new hackrf_device_list_t{}; }
void hackrf_device_list_free(hackrf_device_list_t* l) { delete l; }
int hackrf_device_list_open(hackrf_device_list_t*, int, hackrf_device** d) { *d = new hackrf_device{-1}; return HACKRF_SUCCESS; }
int hackrf_open_fd(hackrf_device** d, int fd) { *d = new hackrf_device{fd}; return HACKRF_SUCCESS; }
int hackrf_close(hackrf_device* d) { delete d; return HACKRF_SUCCESS; }
int hackrf_start_rx(hackrf_device*, hackrf_sample_block_cb_fn, void*) { return HACKRF_SUCCESS; }
int hackrf_stop_rx(hackrf_device*) { return HACKRF_SUCCESS; }
int hackrf_set_freq(hackrf_device*, const uint64_t) { return HACKRF_SUCCESS; }
int hackrf_set_sample_rate(hackrf_device*, const double) { return HACKRF_SUCCESS; }
uint32_t hackrf_compute_baseband_filter_bw_round_down_lt(const uint32_t bw) { return bw; }
int hackrf_set_baseband_filter_bandwidth(hackrf_device*, const uint32_t) { return HACKRF_SUCCESS; }
int hackrf_set_amp_enable(hackrf_device*, const uint8_t v) { gainCall("hrf amp", v); return HACKRF_SUCCESS; }
int hackrf_set_lna_gain(hackrf_device*, uint32_t v) { gainCall("hrf lna", (int)v); return HACKRF_SUCCESS; }
int hackrf_set_vga_gain(hackrf_device*, uint32_t v) { gainCall("hrf vga", (int)v); return HACKRF_SUCCESS; }
int hackrf_set_antenna_enable(hackrf_device*, const uint8_t) { return HACKRF_SUCCESS; }
}

// ── Stub libairspy ────────────────────────────────────────────────────────────────────────────────────────────────────
struct airspy_device { int fd; };
extern "C" {
void airspy_set_thread_hook(void (*)(int)) {}
int airspy_list_devices(uint64_t*, int) { return 0; }
int airspy_open_sn(airspy_device**, uint64_t) { return AIRSPY_ERROR_NOT_FOUND; }
int airspy_open_fd(airspy_device** d, int fd) { *d = new airspy_device{fd}; return AIRSPY_SUCCESS; }
int airspy_close(airspy_device* d) { delete d; return AIRSPY_SUCCESS; }
int airspy_get_samplerates(airspy_device*, uint32_t* buf, const uint32_t len) {
    if (len == 0) { *buf = 2; return AIRSPY_SUCCESS; }
    buf[0] = 6000000; buf[1] = 3000000; return AIRSPY_SUCCESS;
}
int airspy_set_samplerate(airspy_device*, uint32_t) { return AIRSPY_SUCCESS; }
int airspy_start_rx(airspy_device*, airspy_sample_block_cb_fn, void*) { return AIRSPY_SUCCESS; }
int airspy_stop_rx(airspy_device*) { return AIRSPY_SUCCESS; }
int airspy_board_id_read(airspy_device*, uint8_t* v) { *v = 0; return AIRSPY_SUCCESS; }
int airspy_board_partid_serialno_read(airspy_device*, airspy_read_partid_serialno_t* p) { *p = {}; return AIRSPY_SUCCESS; }
int airspy_set_sample_type(airspy_device*, enum airspy_sample_type) { return AIRSPY_SUCCESS; }
int airspy_set_freq(airspy_device*, const uint32_t) { return AIRSPY_SUCCESS; }
int airspy_set_lna_gain(airspy_device*, uint8_t v) { gainCall("asp lna", v); return AIRSPY_SUCCESS; }
int airspy_set_mixer_gain(airspy_device*, uint8_t v) { gainCall("asp mixer", v); return AIRSPY_SUCCESS; }
int airspy_set_vga_gain(airspy_device*, uint8_t v) { gainCall("asp vga", v); return AIRSPY_SUCCESS; }
int airspy_set_lna_agc(airspy_device*, uint8_t v) { gainCall("asp lnaagc", v); return AIRSPY_SUCCESS; }
int airspy_set_mixer_agc(airspy_device*, uint8_t v) { gainCall("asp mixeragc", v); return AIRSPY_SUCCESS; }
int airspy_set_linearity_gain(airspy_device*, uint8_t v) { gainCall("asp linearity", v); return AIRSPY_SUCCESS; }
int airspy_set_sensitivity_gain(airspy_device*, uint8_t v) { gainCall("asp sensitivity", v); return AIRSPY_SUCCESS; }
int airspy_set_rf_bias(airspy_device*, uint8_t) { return AIRSPY_SUCCESS; }
int airspy_set_packing(airspy_device*, uint8_t) { return AIRSPY_SUCCESS; }
void airspy_vibe_set_adc_stats(airspy_device*, uint32_t) {}
const char* airspy_error_name(enum airspy_error) { return "stub error"; }
const char* airspy_board_id_name(enum airspy_board_id) { return "AIRSPY"; }
}

// ── Stub sdrplay_api (sdrplay_source.cpp binds these directly under VIBE_SDRPLAY_STUB_API) ───────────────────────────
// Every Update is logged with the parameter-block values it would have sent — the gain stage's LNA state, gRdB, the
// AGC switch and set point — so the tests can read the exact sequence the radio would have been given.
struct RspUpd { unsigned reason; int lna, gr, agc, sp; std::thread::id tid; double at; };
static std::mutex g_rspMx;
static std::vector<RspUpd> g_rspUpd;
static sdrplay_api_DevParamsT g_rspDev{};
static sdrplay_api_RxChannelParamsT g_rspCh{};
static sdrplay_api_DeviceParamsT g_rspParams{&g_rspDev, &g_rspCh, nullptr};
static int g_rspHandle = 0;
static std::atomic<int> g_rspFail{0};   // the next N gain Updates are refused (the API's "no")
static std::vector<RspUpd> takeRsp() { std::lock_guard<std::mutex> lk(g_rspMx); auto v = g_rspUpd; g_rspUpd.clear(); return v; }
static size_t rspCount() { std::lock_guard<std::mutex> lk(g_rspMx); return g_rspUpd.size(); }
static const unsigned kGr = sdrplay_api_Update_Tuner_Gr, kAgc = sdrplay_api_Update_Ctrl_Agc;
extern "C" {
sdrplay_api_ErrT sdrplay_api_Open(void) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_Close(void) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_ApiVersion(float* v) { *v = 3.15f; return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_LockDeviceApi(void) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_UnlockDeviceApi(void) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_GetDevices(sdrplay_api_DeviceT* d, unsigned int* n, unsigned int) {
    d[0] = sdrplay_api_DeviceT{}; std::snprintf(d[0].SerNo, sizeof d[0].SerNo, "STUB1A");
    d[0].hwVer = SDRPLAY_RSP1A_ID; d[0].tuner = sdrplay_api_Tuner_A; d[0].valid = 1; *n = 1;
    return sdrplay_api_Success;
}
sdrplay_api_ErrT sdrplay_api_SelectDevice(sdrplay_api_DeviceT* d) { d->dev = &g_rspHandle; return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_ReleaseDevice(sdrplay_api_DeviceT*) { return sdrplay_api_Success; }
const char* sdrplay_api_GetErrorString(sdrplay_api_ErrT) { return "stub error"; }
sdrplay_api_ErrT sdrplay_api_GetDeviceParams(HANDLE, sdrplay_api_DeviceParamsT** p) {
    g_rspDev = sdrplay_api_DevParamsT{}; g_rspCh = sdrplay_api_RxChannelParamsT{};
    g_rspCh.ctrlParams.agc.enable = sdrplay_api_AGC_50HZ;   // the API's own default
    g_rspCh.ctrlParams.agc.setPoint_dBfs = -60;
    g_rspCh.tunerParams.gain.gRdB = 50;
    *p = &g_rspParams; return sdrplay_api_Success;
}
sdrplay_api_ErrT sdrplay_api_Init(HANDLE, sdrplay_api_CallbackFnsT*, void*) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_Uninit(HANDLE) { return sdrplay_api_Success; }
sdrplay_api_ErrT sdrplay_api_Update(HANDLE, sdrplay_api_TunerSelectT, sdrplay_api_ReasonForUpdateT r,
                                    sdrplay_api_ReasonForUpdateExtension1T) {
    const bool gainish = (r & (kGr | kAgc | sdrplay_api_Update_Tuner_DcOffset)) != 0;
    int ms = 0;
    if (gainish && g_sick.load()) { std::lock_guard<std::mutex> lk(g_mx); g_lcg = g_lcg * 1103515245u + 12345u; ms = 50 + (int)((g_lcg >> 16) % 151); }
    if (ms) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    {
        std::lock_guard<std::mutex> lk(g_rspMx);
        const auto& g = g_rspCh.tunerParams.gain; const auto& a = g_rspCh.ctrlParams.agc;
        g_rspUpd.push_back(RspUpd{(unsigned)r, (int)g.LNAstate, (int)g.gRdB, a.enable == sdrplay_api_AGC_DISABLE ? 0 : 1,
                                  a.setPoint_dBfs, std::this_thread::get_id(), nowS()});
    }
    if (gainish && g_rspFail.load() > 0) { g_rspFail.fetch_sub(1); return sdrplay_api_Fail; }
    return sdrplay_api_Success;
}
}

// ── The shim, in miniature: a radio clock, the 8-deep drop-oldest IQ queue, a DSP taking modeMtx per buffer ──────────
struct Harness {
    static constexpr size_t kQueueMax = 8;    // the shim's IQ_QUEUE_MAX
    static constexpr double kBufS = 0.001;    // a buffer every 1 ms (an HF+ at 912 kS/s delivers ~1.1 ms ones)
    std::recursive_mutex modeMtx;             // VIBE_HW_LOCK
    std::mutex qm; std::condition_variable qcv;
    std::deque<int> q;
    std::atomic<bool> run{true};
    std::atomic<int> drops{0}, consumed{0}, produced{0};
    std::thread producer, dsp;
    std::thread::id dspId;
    void start() {
        producer = std::thread([this] {
            double next = nowS();
            int n = 0;
            while (run.load()) {
                next += kBufS;
                std::this_thread::sleep_until(std::chrono::steady_clock::time_point(
                    std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(next))));
                { std::lock_guard<std::mutex> lk(qm);
                  q.push_back(n++); produced.fetch_add(1);
                  if (q.size() > kQueueMax) { q.pop_front(); drops.fetch_add(1); } }   // ★ the USB side never waits
                qcv.notify_one();
            }
        });
        dsp = std::thread([this] {
            dspId = std::this_thread::get_id();
            while (run.load()) {
                { std::unique_lock<std::mutex> lk(qm);
                  qcv.wait_for(lk, std::chrono::milliseconds(50), [this] { return !q.empty() || !run.load(); });
                  if (q.empty()) continue; }
                std::lock_guard<std::recursive_mutex> ml(modeMtx);   // ★ once per buffer, as the shim's DSP loop
                { std::lock_guard<std::mutex> lk(qm); if (!q.empty()) q.pop_front(); }
                consumed.fetch_add(1);
            }
        });
    }
    void stopAll() { run = false; qcv.notify_all(); producer.join(); dsp.join(); }
};

/** Drag the gain `moves` times, 25 ms apart, each under modeMtx; returns the longest the lock was held (s). */
static double drag(Harness& h, int moves, const std::function<void(int)>& move) {
    double worst = 0;
    for (int i = 0; i < moves; ++i) {
        const double t0 = nowS();
        { std::lock_guard<std::recursive_mutex> ml(h.modeMtx); move(i); }
        worst = std::max(worst, nowS() - t0);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return worst;
}
static bool waitFor(const std::function<bool()>& f, double secs) {
    const double until = nowS() + secs;
    while (nowS() < until) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return f();
}
static int devFd() { return ::open("/dev/null", O_RDONLY); }

// ── 1. GainWorker ─────────────────────────────────────────────────────────────────────────────────────────────────────
static void testWorker() {
    std::printf("== GainWorker\n");
    vibe::GainWorker w("vibe-test-gain");
    w.setEnabled(true);
    std::mutex m; std::vector<std::string> ran; std::atomic<int> landed{0};
    w.setLanded([&] { landed.fetch_add(1); });
    std::mutex gate; gate.lock();   // the first job blocks until released, so the rest queue up behind it
    w.post(9, [&] { std::lock_guard<std::mutex> g(gate); std::lock_guard<std::mutex> lk(m); ran.push_back("first"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const double t0 = nowS();
    w.post(1, [&] { std::lock_guard<std::mutex> lk(m); ran.push_back("agc=off#1"); });
    w.post(2, [&] { std::lock_guard<std::mutex> lk(m); ran.push_back("att=3"); });
    w.post(2, [&] { std::lock_guard<std::mutex> lk(m); ran.push_back("att=5"); });       // supersedes att=3
    w.post(1, [&] { std::lock_guard<std::mutex> lk(m); ran.push_back("agc=off#2"); });   // supersedes #1, goes to the back
    w.post(3, [&] { std::lock_guard<std::mutex> lk(m); ran.push_back("lna=1"); });
    const double postS = nowS() - t0;
    gate.unlock();
    CHECK(w.waitIdle(2000), "the worker drains");
    std::vector<std::string> want = {"first", "att=5", "agc=off#2", "lna=1"};
    std::string got; for (auto& s : ran) got += s + " ";
    CHECK(ran == want, "latest wins per key, in the order asked: %s", got.c_str());
    CHECK(w.superseded() == 2 && w.written() == 4, "2 superseded, 4 written (%llu, %llu)",
          (unsigned long long)w.superseded(), (unsigned long long)w.written());
    CHECK(landed.load() == 4, "landed once per write (%d)", landed.load());
    CHECK(postS < 0.005, "posting behind a busy write returns at once (%.2f ms for 5)", postS * 1e3);
    std::atomic<bool> other{false};
    const auto me = std::this_thread::get_id();
    w.post(4, [&] { other = std::this_thread::get_id() != me; });
    w.waitIdle(1000);
    CHECK(other.load(), "the job runs on the worker, not the caller");
    w.stop();
    bool inl = false;
    w.post(5, [&] { inl = std::this_thread::get_id() == me; });
    CHECK(inl, "a post after stop() runs in line — never lost");
    vibe::GainWorker off("vibe-test-off"); off.setEnabled(false);
    bool inl2 = false; off.post(1, [&] { inl2 = std::this_thread::get_id() == me; });
    CHECK(inl2, "disabled (VIBE_GAIN_WORKER=0): in line, the pre-b101 behaviour");
}

// ── 2. The real sources against a sick bus ────────────────────────────────────────────────────────────────────────────
struct Verdict { int drops, produced, writes; double worstHoldS; bool offCaller; };
static Verdict runDriver(const char* name, int moves, const std::function<void(int)>& move,
                         const std::function<bool()>& landedAll) {
    Harness h; h.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    takeCalls();
    g_sick = true;
    const auto caller = std::this_thread::get_id();
    const double worst = drag(h, moves, move);
    const bool landed = waitFor(landedAll, 30.0);
    g_sick = false;
    // ★ then until the worker has gone quiet (a job mid-sleep finishes; anything behind it runs at once)
    for (size_t last = (size_t)-1;;) {
        size_t n; { std::lock_guard<std::mutex> lk(g_mx); n = g_calls.size(); }
        if (n == last) break;
        last = n; std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
    h.stopAll();
    auto calls = takeCalls();
    bool offCaller = true;
    for (auto& c : calls) if (c.tid == caller || c.tid == h.dspId) offCaller = false;
    std::printf("   %s: %d moves → %zu writes, %d of %d buffers dropped, lock held ≤ %.2f ms%s\n", name, moves,
                calls.size(), h.drops.load(), h.produced.load(), worst * 1e3, landed ? "" : " (DID NOT SETTLE)");
    return Verdict{h.drops.load(), h.produced.load(), (int)calls.size(), worst, offCaller && landed};
}

static void testAhf() {
    std::printf("== Airspy HF+ (attenuator / AGC / preamp)\n");
    vibe::AirspyHfSource s; std::string err;
    std::atomic<int> landed{0};
    s.setGainLandedHook([&] { landed.fetch_add(1); });
    CHECK(s.openFd(devFd(), 0, 7100000, 300, err), "openFd: %s", err.c_str());
    CHECK(s.start(err), "start: %s", err.c_str());
    // the open wrote in line, before the stream (no worker yet, so the hook has not run)
    auto openCalls = takeCalls();
    CHECK(countOf(openCalls, "ahf att") == 1 && landed.load() == 0, "open writes the gain in line, before the stream");
    const int moves = 24;
    // the slider dragged across 0..460 tenths, the preamp toggled every 4th move
    auto gainAt = [](int i) { return (i * 20) % 480; };
    const int finalGain = gainAt(moves - 1);
    const int finalAtt = std::max(0, std::min(8, (48 - finalGain / 10) / 6));
    const bool finalLna = ((moves - 1) / 4) % 2 == 1;
    landed = 0;
    std::vector<Call> seen;
    Verdict v = runDriver("HF+", moves, [&](int i) {
        s.setGainTenthDb(gainAt(i));
        if (i % 4 == 0) s.setLna((i / 4) % 2 == 1);
    }, [&] { return s.attenuation() == finalAtt && landed.load() > 0 &&
                    [&] { std::lock_guard<std::mutex> lk(g_mx); return lastIndex(g_calls, "ahf att") >= 0 &&
                          g_calls[(size_t)lastIndex(g_calls, "ahf att")].v == finalAtt; }(); });
    CHECK(v.drops == 0, "HF+: no capture loss with every gain call taking 50–200 ms (%d dropped)", v.drops);
    CHECK(v.worstHoldS < 0.010, "HF+: modeMtx held ≤ 10 ms per move (%.2f ms)", v.worstHoldS * 1e3);
    CHECK(v.offCaller, "HF+: every write on the gain worker, none on the caller or the DSP");
    CHECK(v.writes < moves * 2, "HF+: superseded writes skipped (%d writes for %d moves)", v.writes, moves);
    CHECK(s.attenuation() == finalAtt && !s.agc() && s.lna() == finalLna, "HF+: the getters say what was asked");
    s.close();
    // ★ order inside a move: AGC off is written before the attenuator it unlocks
    {
        vibe::AirspyHfSource o; std::string e2;
        o.openFd(devFd(), 0, 7100000, -1, e2); o.start(e2); takeCalls();
        o.setGainTenthDb(240);
        waitFor([&] { std::lock_guard<std::mutex> lk(g_mx); return lastIndex(g_calls, "ahf att") >= 0; }, 5.0);
        auto c = takeCalls();
        const int ia = lastIndex(c, "ahf agc"), it = lastIndex(c, "ahf att");
        CHECK(ia >= 0 && it > ia && c[(size_t)ia].v == 0 && c[(size_t)it].v == 4, "HF+: AGC off, THEN attenuator 4 (24 dB)");
        o.close();
    }
    CHECK(landed.load() == v.writes, "HF+: the landed hook once per write (%d / %d)", landed.load(), v.writes);
}

static void testHackRf() {
    std::printf("== HackRF (amp / LNA / VGA)\n");
    vibe::HackRfSource s; std::string err;
    std::atomic<int> landed{0};
    s.setGainLandedHook([&] { landed.fetch_add(1); });
    CHECK(s.openFd(devFd(), 2e6, 145e6, 200, err), "openFd: %s", err.c_str());
    CHECK(s.start(err), "start: %s", err.c_str());
    auto openCalls = takeCalls();
    CHECK(countOf(openCalls, "hrf lna") == 1 && countOf(openCalls, "hrf vga") == 1 && landed.load() == 0,
          "open writes the stages in line, before the stream (LNA 16, VGA 4 for 20 dB)");
    const int moves = 24;
    auto dbAt = [](int i) { return (i * 7) % 100; };
    const int finalDb = dbAt(moves - 1), fl = std::min(40, (finalDb / 8) * 8), fv = ((finalDb - fl) / 2) * 2;
    landed = 0;
    Verdict v = runDriver("HackRF", moves, [&](int i) { s.setGainTenthDb(dbAt(i) * 10); },
        [&] { std::lock_guard<std::mutex> lk(g_mx);
              const int il = lastIndex(g_calls, "hrf lna"), iv = lastIndex(g_calls, "hrf vga");
              return il >= 0 && iv >= 0 && g_calls[(size_t)il].v == fl && g_calls[(size_t)iv].v == fv; });
    CHECK(v.drops == 0, "HackRF: no capture loss with every gain call taking 50–200 ms (%d dropped)", v.drops);
    CHECK(v.worstHoldS < 0.010, "HackRF: modeMtx held ≤ 10 ms per move (%.2f ms)", v.worstHoldS * 1e3);
    CHECK(v.offCaller, "HackRF: every write on the gain worker, none on the caller or the DSP");
    CHECK(v.writes < moves * 2, "HackRF: superseded writes skipped (%d writes for %d moves)", v.writes, moves);
    CHECK(s.lnaGainDb() == fl && s.vgaGainDb() == fv, "HackRF: the getters say what was asked (LNA %d, VGA %d)", fl, fv);
    CHECK(landed.load() == v.writes, "HackRF: the landed hook once per write (%d / %d)", landed.load(), v.writes);
    {
        takeCalls();
        s.setGainTenthDb(500);   // LNA 40, VGA 10
        waitFor([&] { std::lock_guard<std::mutex> lk(g_mx); return lastIndex(g_calls, "hrf vga") >= 0; }, 5.0);
        auto c = takeCalls();
        const int il = lastIndex(c, "hrf lna"), iv = lastIndex(c, "hrf vga");
        CHECK(il >= 0 && iv > il && c[(size_t)il].v == 40 && c[(size_t)iv].v == 10, "HackRF: LNA first, THEN VGA (40 / 10)");
    }
    s.close();
}

static void testAirspy() {
    std::printf("== Airspy R2 / Mini (preset curves, Free stages, stage AGCs)\n");
    vibe::AirspySource s; std::string err;
    std::atomic<int> landed{0};
    s.setGainLandedHook([&] { landed.fetch_add(1); });
    CHECK(s.openFd(devFd(), 6e6, 100e6, 150, err), "openFd: %s", err.c_str());
    CHECK(s.start(err), "start: %s", err.c_str());
    auto openCalls = takeCalls();
    CHECK(countOf(openCalls, "asp linearity") == 1 && landed.load() == 0, "start writes the gain in line (applyAll)");
    const int moves = 24;
    landed = 0;
    Verdict v = runDriver("Airspy", moves, [&](int i) {
        if (i == 10) s.setLnaGain(7);              // a Free-mode stage in the middle of the drag…
        else s.setGainTenthDb((i % 22) * 10);      // …and the preset slider either side of it
    }, [&] { std::lock_guard<std::mutex> lk(g_mx);
             const int il = lastIndex(g_calls, "asp linearity");
             return il >= 0 && g_calls[(size_t)il].v == (moves - 1) % 22; });
    CHECK(v.drops == 0, "Airspy: no capture loss with every gain call taking 50–200 ms (%d dropped)", v.drops);
    CHECK(v.worstHoldS < 0.010, "Airspy: modeMtx held ≤ 10 ms per move (%.2f ms)", v.worstHoldS * 1e3);
    CHECK(v.offCaller, "Airspy: every write on the gain worker, none on the caller or the DSP");
    CHECK(s.gainMode() == vibe::AirspySource::GainLinear && s.gainTenthDb() == ((moves - 1) % 22) * 10,
          "Airspy: the getters say what was asked");
    CHECK(landed.load() > 0 && landed.load() < moves, "Airspy: one landing per WHOLE write, fewer than the moves (%d)", landed.load());
    s.close();
}

static void waitRspQuiet() {
    for (size_t last = (size_t)-1;;) {
        const size_t n = rspCount();
        if (n == last) break;
        last = n; std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
}
static std::string agcSeq(const std::vector<RspUpd>& u) {
    std::string out; for (auto& x : u) if (x.reason & kAgc) out += x.agc ? '1' : '0'; return out;
}

static void testRsp() {
    std::printf("== SDRplay RSP (LNA state / IF gain reduction / the pair / IF AGC on-off + restart / set point)\n");
    vibe::SdrplaySource s; std::string err;
    s.setGainWorkerEnabled(true);
    std::atomic<int> landed{0};
    s.setGainLandedHook([&] { landed.fetch_add(1); });
    const auto me = std::this_thread::get_id();
    CHECK(s.open(0, 2e6, 7.1e6, 200, err), "open: %s", err.c_str());
    {
        auto oc = takeRsp();
        bool here = !oc.empty(); for (auto& u : oc) if (u.tid != me) here = false;
        CHECK(here && landed.load() == 0 && agcSeq(oc) == "01",
              "open writes in line, before the stream (the AGC off/on after Init: %s)", agcSeq(oc).c_str());
    }
    const int n = s.lnaStateCount();
    CHECK(n == 7, "RSP1A at 7.1 MHz: 7 LNA states below 60 MHz (%d)", n);

    // ── VibeAGC's take-over and its pair writes, plus a listener's LNA slider, against a sick service ──
    const int moves = 24;
    auto lnaAt = [&](int i) { return (i / 3) % n; };
    auto grAt  = [](int i) { return 20 + (i * 7) % 40; };
    landed = 0;
    std::atomic<int> gettersWrong{0}, refused{0};
    int wantLna = -1, wantGr = -1;
    Harness h; h.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    takeRsp();
    g_sick = true;
    const double worst = drag(h, moves, [&](int i) {
        if (i == 0) s.setIfAgc(false);                                    // the take-over: the API's IF AGC off
        if (i % 6 == 5) { s.setLnaState(lnaAt(i)); wantLna = lnaAt(i); } // a listener's LNA slider mid-loop
        else { if (!s.setGainPair(lnaAt(i), grAt(i))) refused.fetch_add(1); wantLna = lnaAt(i); wantGr = grAt(i); }
        // ★ VibeAGC's very next tick asks "was the gain set from elsewhere?" — it must see what it asked, not old struct
        if (s.currentLnaState() != wantLna || s.currentIfGr() != wantGr || s.ifAgcEnabled()) gettersWrong.fetch_add(1);
    });
    CHECK(s.gainWritesPending(), "writes still pending on the worker when the drag ends (the bus is that slow)");
    g_sick = false;
    s.waitGainIdle(30000);
    waitRspQuiet();
    h.stopAll();
    auto u = takeRsp();
    bool offCaller = true; int grWrites = 0, lastGrLna = -1, lastGrGr = -1;
    for (auto& x : u) {
        if (x.tid == me || x.tid == h.dspId) offCaller = false;
        if (x.reason & kGr) { ++grWrites; lastGrLna = x.lna; lastGrGr = x.gr; }
    }
    std::printf("   RSP: %d moves → %zu Updates (%d gain-struct), %d of %d buffers dropped, lock held ≤ %.2f ms\n",
                moves, u.size(), grWrites, h.drops.load(), h.produced.load(), worst * 1e3);
    CHECK(h.drops.load() == 0, "RSP: no capture loss with every Update taking 50–200 ms (%d dropped)", h.drops.load());
    CHECK(worst < 0.010, "RSP: modeMtx held ≤ 10 ms per move (%.2f ms)", worst * 1e3);
    CHECK(offCaller, "RSP: every Update on the gain worker, none on the caller or the DSP");
    CHECK(refused.load() == 0, "RSP: no pair write refused after the take-over was ASKED (it had not landed yet)");
    CHECK(gettersWrong.load() == 0, "RSP: the getters said what was asked straight away, every move (%d wrong)", gettersWrong.load());
    CHECK(grWrites < moves, "RSP: superseded writes skipped (%d gain-struct Updates for %d moves)", grWrites, moves);
    CHECK(lastGrLna == wantLna && lastGrGr == wantGr && !s.gainWritesPending(),
          "RSP: the radio left where the LAST move asked (LNA %d gRdB %d; wanted %d / %d)", lastGrLna, lastGrGr, wantLna, wantGr);
    CHECK(!u.empty() && (u[0].reason & kAgc) && u[0].agc == 0, "RSP: the take-over's AGC OFF is the first thing written");
    CHECK(s.currentLnaState() == wantLna && s.currentIfGr() == wantGr && !s.ifAgcEnabled(),
          "RSP: landed, the getters read the parameter block and agree");
    CHECK(landed.load() > 0 && landed.load() <= moves + 1, "RSP: the landed hook once per write made (%d)", landed.load());

    // ── order and refusals across the AGC switch: the API acts on TRANSITIONS, so these are events ──
    {
        g_sick = true; takeRsp();
        s.setIfAgc(true);
        const bool r1 = s.setIfGainReduction(40);       // AGC asked ON (not landed): refused, as the radio would
        s.setIfAgc(false);
        const bool r2 = s.setIfGainReduction(40);       // asked OFF: accepted
        s.setIfAgc(true);
        const bool agcAsked = s.ifAgcEnabled();
        g_sick = false; s.waitGainIdle(30000); waitRspQuiet();
        auto o = takeRsp();
        int i40 = -1; for (int k = 0; k < (int)o.size(); ++k) if ((o[k].reason & kGr) && o[k].gr == 40) { i40 = k; break; }
        bool offBefore = false; for (int k = 0; k < i40; ++k) if ((o[k].reason & kAgc) && o[k].agc == 0) offBefore = true;
        CHECK(!r1 && r2 && agcAsked, "RSP: IF reduction refused while the AGC is ASKED on, taken once asked off");
        CHECK(i40 >= 0 && offBefore && o[(size_t)i40].agc == 0, "RSP: gRdB 40 written with the AGC off, after the switch-off");
        CHECK(agcSeq(o) == "101", "RSP: AGC on, off, on — every transition written, none superseded (%s)", agcSeq(o).c_str());
        CHECK(!o.empty() && (o.back().reason & kAgc) && o.back().agc == 1 && o[o.size() - 2].gr == 59,
              "RSP: re-enable seeds gRdB 59, then the AGC on (setIfAgc's order)");
    }
    // ── restartIfAgc (the kick's) is an event too; the set point is latest-wins ──
    {
        g_sick = true; takeRsp();
        s.restartIfAgc(45); s.restartIfAgc(47);
        for (int k = 0; k < 10; ++k) s.setIfAgcSetPoint(-20 - k);
        const bool spAsked = s.ifAgcSetPointDbfs() == -29;
        g_sick = false; s.waitGainIdle(30000); waitRspQuiet();
        auto o = takeRsp();
        int sp = 0, spLast = 0; for (auto& x : o) if (x.reason & kAgc) { spLast = x.sp; }
        for (auto& x : o) if ((x.reason & kAgc) && x.agc == 1 && x.sp <= -20 && x.sp >= -29) ++sp;
        CHECK(agcSeq(o).substr(0, 4) == "0101", "RSP: two restarts, both run whole (off, park, on — %s)", agcSeq(o).c_str());
        CHECK(spAsked && spLast == -29 && s.ifAgcSetPointDbfs() == -29, "RSP: the set point the LAST asked (%d)", spLast);
        CHECK(sp < 10, "RSP: superseded set points skipped (%d of 10 written)", sp);
    }
    // ── the API's refusals are still counted (VibeAGC trips on three) ──
    {
        s.setIfAgc(false); s.waitGainIdle(5000);
        const unsigned r0 = vibe::SdrplaySource::gainRejects();
        g_rspFail = 3;
        for (int k = 0; k < 3; ++k) { s.setGainPair(4, 30 + k); s.waitGainIdle(5000); }
        CHECK(vibe::SdrplaySource::gainRejects() - r0 == 3, "RSP: 3 refused Updates counted on the worker (%u)",
              vibe::SdrplaySource::gainRejects() - r0);
        g_rspFail = 0;
    }
    // ── close() drops what is waiting: nothing is written into the next open's parameter block ──
    {
        g_sick = true; takeRsp();
        for (int k = 0; k < 6; ++k) { s.setGainPair(k, 30 + k); s.setIfAgc(k % 2 == 0); }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        s.close();                                       // waits for the one job in flight (finished whole), no more
        const size_t atClose = rspCount();
        g_sick = false;
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        CHECK(rspCount() == atClose && atClose <= 3, "RSP: after close(), no waiting write ran (%zu Updates of the one job in flight, %zu after)",
              atClose, rspCount() - atClose);
        CHECK(!s.gainWritesPending(), "RSP: and nothing is left pending");
        std::string e2;
        CHECK(s.open(0, 2e6, 7.1e6, 200, e2) && s.ifAgcEnabled() && s.currentIfGr() == 59,
              "RSP: re-open reads its own fresh parameter block, not the dropped writes");
        s.close();
    }
}

static void testRspControl() {
    std::printf("== RSP control: VIBE_GAIN_WORKER=0 (the Update in line under modeMtx — the pre-b101 path)\n");
    vibe::SdrplaySource s; std::string err;
    s.setGainWorkerEnabled(false);
    s.open(0, 2e6, 7.1e6, 200, err);
    s.setIfAgc(false);
    Harness h; h.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    takeRsp();
    g_sick = true;
    const auto me = std::this_thread::get_id();
    drag(h, 6, [&](int i) { s.setGainPair(i % 10, 30 + i); });
    g_sick = false;
    h.stopAll();
    auto u = takeRsp();
    bool onCaller = !u.empty(); for (auto& x : u) if (x.tid != me) onCaller = false;
    std::printf("   in line: %d of %d buffers dropped\n", h.drops.load(), h.produced.load());
    CHECK(onCaller, "in line: every Update on the caller (%zu)", u.size());
    CHECK(h.drops.load() > 0, "in line: the same harness DOES lose capture (%d dropped)", h.drops.load());
    s.close();
}

// ── 3. The control: the old code, the write in line under the lock ────────────────────────────────────────────────────
static void testControl() {
    std::printf("== control: the write in line under modeMtx (the pre-b101 shape)\n");
    Harness h; h.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    g_sick = true;
    drag(h, 6, [&](int i) { gainCall("inline", i); });
    g_sick = false;
    h.stopAll(); takeCalls();
    std::printf("   in line: %d of %d buffers dropped\n", h.drops.load(), h.produced.load());
    CHECK(h.drops.load() > 0, "the same harness DOES lose capture when the write blocks under the lock (%d dropped)", h.drops.load());
}

// ── ★★ b101 PACING (the RSP's 100 ms): writes ≥ the gap apart, the newest value wins meanwhile, dropped jobs owe no gap ──
static void testPacing() {
    std::printf("\nGainWorker pacing (setMinIntervalMs)\n");
    vibe::GainWorker w("t-pace");
    w.setEnabled(true); w.setMinIntervalMs(100);
    std::mutex m; std::vector<double> at; std::vector<int> vals;
    auto job = [&](int v) { return [&, v] { std::lock_guard<std::mutex> lk(m); at.push_back(nowS()); vals.push_back(v); }; };
    for (int v = 0; v < 40; ++v) { w.post(1, job(v)); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }  // 100/s asked
    CHECK(w.waitIdle(3000), "pacing: drains");
    double minGap = 1e9; for (size_t i = 1; i < at.size(); ++i) minGap = std::min(minGap, at[i] - at[i - 1]);
    CHECK(at.size() >= 3 && at.size() <= 7 && minGap >= 0.095, "pacing: 40 asks in 0.4 s → %zu writes, closest %.0f ms apart (≥ 95)",
          at.size(), minGap * 1e3);
    CHECK(!vals.empty() && vals.back() == 39, "pacing: the last value asked is the one that lands (%d)", vals.empty() ? -1 : vals.back());
    at.clear();
    const double t0 = nowS();
    for (int k = 0; k < 5; ++k) w.post(100 + k, [&w] { w.noteNoWrite(); });   // five dropped jobs (closed device)
    CHECK(w.waitIdle(1000) && nowS() - t0 < 0.25, "pacing: dropped jobs drain at once (%.0f ms for 5)", (nowS() - t0) * 1e3);
}

int main() {
    std::printf("vibe_gain_worker.h — gain writes off the sample path, every radio\n");
    testWorker();
    testAhf();
    testHackRf();
    testAirspy();
    testRsp();
    testControl();
    testRspControl();
    testPacing();
    std::printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
