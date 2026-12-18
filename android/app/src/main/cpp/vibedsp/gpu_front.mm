#include <unistd.h>
#include <string>
// vibedsp/gpu_front.mm — PROTOTYPE: the RX888 front end on the Apple GPU (Metal). See gpu_front.h for the what and why.
// Kernels lifted from the feasibility bench (docs/v12/RX888-GPU-PLAN.md §3: −129 dB against the CPU path on the M1 Air).
// Hand-written FFT, not MPSGraph: the bench measured MPSGraph's encode at 3.5× the CPU.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "gpu_front.h"
#include "../vibe_rx888_dsp.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <vector>

#if !__has_feature(objc_arc)
#  error "gpu_front.mm needs ARC (-fobjc-arc)"
#endif

namespace vibedsp {
namespace gpufront {

static const char* kSrc = R"MSL(
#include <metal_stdlib>
using namespace metal;

// ── the RX888 half-band (exactly vibe_rx888_dsp.h's arithmetic: derand → ×(±1/32768) fs/4 sign → symmetric FIR) ──
struct R2CP { uint nOut; uint L; uint D; uint hist; uint pair0par; uint rnd; };
inline short derand(short x){ ushort u=as_type<ushort>(x); return as_type<short>((u&1u)?(ushort)(u^0xFFFEu):u); }
inline float ev(device const short* in, uint j, uint par, uint rnd){ short a=in[2*j]; if(rnd) a=derand(a); float s=((par+j)&1)?-1.0f/32768.0f:1.0f/32768.0f; return (float)a*s; }
inline float od(device const short* in, uint j, uint par, uint rnd){ short b=in[2*j+1]; if(rnd) b=derand(b); float s=((par+j)&1)?-1.0f/32768.0f:1.0f/32768.0f; return (float)b*-s; }
// output m = local pair P = hist + m:  I = Σ_k g[k]·(e(P−L+1+k) + e(P−k)), k ascending;  Q = o(P−D)
kernel void r2c(device const short* in [[buffer(0)]], constant float* g [[buffer(1)]], device float2* out [[buffer(2)]],
                constant R2CP& p [[buffer(3)]], uint m [[thread_position_in_grid]]) {
  if (m >= p.nOut) return;
  const uint P = p.hist + m; const uint H = p.L/2;
  float acc = 0.0f;
  for (uint k=0;k<H;++k){ const float s = ev(in,P-p.L+1+k,p.pair0par,p.rnd) + ev(in,P-k,p.pair0par,p.rnd); const float t = g[k]*s; acc = acc + t; }
  out[m] = float2(acc, od(in,P-p.D,p.pair0par,p.rnd));
}
// ── ★★★ 12-18 the USRP's sc16 → fc32 (UHD's own scale, 1/32768) — exact: every int16 is a float, the scale a power of two ──
kernel void s16f(device const short2* in [[buffer(0)]], device float2* out [[buffer(1)]], constant uint& n [[buffer(2)]],
                 uint i [[thread_position_in_grid]]) {
  if (i >= n) return;
  out[i] = float2(in[i]) * (1.0f / 32768.0f);
}
// ── the gain loop's Stats: one partial per thread (`per` pairs each), summed on the CPU — exact integers ──
struct StP { uint nPairs; uint hist; uint rnd; uint per; };
struct Part { long sum; ulong sq; uint clips; int peak; };
kernel void stats(device const short* in [[buffer(0)]], device Part* out [[buffer(1)]], constant StP& p [[buffer(2)]],
                  uint t [[thread_position_in_grid]]) {
  const uint p0 = t * p.per; if (p0 >= p.nPairs) return;
  const uint p1 = min(p0 + p.per, p.nPairs);
  long sm = 0; ulong sq = 0; uint cl = 0; int pk = 0;
  for (uint j = 2*(p.hist + p0); j < 2*(p.hist + p1); ++j) {
    short a = in[j]; if (p.rnd) a = derand(a);
    const int x = (int)a;
    cl += (x > 32766 || x < -32767) ? 1u : 0u;
    pk = max(pk, abs(x));
    sm += (long)x; sq += (ulong)(x*x);
  }
  out[t].sum = sm; out[t].sq = sq; out[t].clips = cl; out[t].peak = pk;
}

// ── four-step FFT N = N1·N2, radix-2 in threadgroup memory, precise twiddle table W_N^j ──
struct F4P { uint N; uint N1; uint N2; uint log1; uint log2; uint hop; uint B; };
inline uint brev(uint x, uint bits){ return reverse_bits(x) >> (32-bits); }
inline float2 cmul(float2 a, float2 b){ return float2(a.x*b.x - a.y*b.y, a.x*b.y + a.y*b.x); }
inline void tgfft(threadgroup float2* s, uint R, uint t, device const float2* tw, uint N){
  for (uint len=2; len<=R; len<<=1){ uint h=len>>1; uint grp=t/h, pos=t%h; uint i=grp*len+pos, j=i+h;
    float2 w = tw[pos*(N/len)];
    float2 u=s[i], v=cmul(s[j],w); s[i]=u+v; s[j]=u-v; threadgroup_barrier(mem_flags::mem_threadgroup); }
}
// pass 1: threadgroup (n2, block b); the overlap-save window is read straight from lin (block b starts at b·hop)
kernel void f4a(device const float2* lin [[buffer(0)]], device float2* tmp [[buffer(1)]], device const float2* tw [[buffer(2)]],
                constant F4P& p [[buffer(3)]], uint2 tg [[threadgroup_position_in_grid]], uint t [[thread_index_in_threadgroup]]) {
  threadgroup float2 s[1024];
  const uint n2 = tg.x, b = tg.y;
  for (uint e=t; e<p.N1; e+=p.N1/2) s[brev(e,p.log1)] = lin[b*p.hop + p.N2*e + n2];
  threadgroup_barrier(mem_flags::mem_threadgroup);
  tgfft(s, p.N1, t, tw, p.N);
  for (uint k1=t; k1<p.N1; k1+=p.N1/2) tmp[b*p.N + k1*p.N2 + n2] = cmul(s[k1], tw[(n2*k1) & (p.N-1)]);
}
kernel void f4b(device const float2* tmp [[buffer(0)]], device float2* spec [[buffer(1)]], device const float2* tw [[buffer(2)]],
                constant F4P& p [[buffer(3)]], uint2 tg [[threadgroup_position_in_grid]], uint t [[thread_index_in_threadgroup]]) {
  threadgroup float2 s[1024];
  const uint k1 = tg.x, b = tg.y;
  for (uint e=t; e<p.N2; e+=p.N2/2) s[brev(e,p.log2)] = tmp[b*p.N + k1*p.N2 + e];
  threadgroup_barrier(mem_flags::mem_threadgroup);
  tgfft(s, p.N2, t, tw, p.N);
  for (uint k2=t; k2<p.N2; k2+=p.N2/2) spec[b*p.N + k1 + p.N1*k2] = s[k2];
}
// ── ★★ 12-16 the WIDE ROW of every block: 4-term Blackman-Harris in frequency (vibe_wide_window.h bhPower, the same taps
//    and order), |Y|²·scale → dB + cal, written FFTSHIFTED (out index (k + N/2) mod N). N is a power of two. ──
struct BhP { uint N; uint B; float scale; float cal; };
kernel void bhdb(device const float2* spec [[buffer(0)]], device float* db [[buffer(1)]], constant BhP& p [[buffer(2)]],
                 uint2 g [[thread_position_in_grid]]) {
  const uint k = g.x, b = g.y; if (k >= p.N || b >= p.B) return;
  const uint M = p.N - 1; device const float2* x = spec + b * p.N;
  const float c0 = 0.35875f, c1 = -0.48829f * 0.5f, c2 = 0.14128f * 0.5f, c3 = -0.01168f * 0.5f;
  const float2 y = c0 * x[k] + c1 * (x[(k - 1u) & M] + x[(k + 1u) & M])
                 + c2 * (x[(k - 2u) & M] + x[(k + 2u) & M]) + c3 * (x[(k - 3u) & M] + x[(k + 3u) & M]);
  db[b * p.N + ((k + p.N / 2u) & M)] = 10.0f * log10(dot(y, y) * p.scale + 1e-30f) + p.cal;
}
)MSL";

struct R2CP { uint32_t nOut, L, D, hist, pair0par, rnd; };
struct StP { uint32_t nPairs, hist, rnd, per; };
struct Part { int64_t sum; uint64_t sq; uint32_t clips; int32_t peak; };
struct F4P { uint32_t N, N1, N2, log1, log2, hop, B; };
struct BhP { uint32_t N, B; float scale, cal; };
static_assert(sizeof(Part) == 24, "Part layout must match the MSL struct");

// ── shared Metal state ───────────────────────────────────────────────────────────────────────────────────────────
static std::atomic<bool> g_failed{false};
static std::once_flag g_initOnce;
static bool g_ready = false;
static id<MTLDevice> g_dev;
static id<MTLCommandQueue> g_q;
static id<MTLComputePipelineState> g_pR2c, g_pStats, g_pF4a, g_pF4b, g_pBhdb, g_pS16;

#define GLOG(...) do { std::fprintf(stderr, "[gpu-front] "); std::fprintf(stderr, __VA_ARGS__); std::fputc('\n', stderr); } while (0)

static bool envOn() {
    static const bool on = [] {
        const char* e = std::getenv("VIBE_GPU_FRONT");
        if (e) return std::atoi(e) == 1;                       // the env wins either way (0 = off)
        /* ★★★ 12-16 ON BY DEFAULT — "Mac is always GPU" (Stuart: we support M-series only, and his M1 Air's 7-core GPU is
         *  the weakest of them, where this was proved — rx888_gpu_frontend_verdict). The escape hatch is a file beside the
         *  config, gpu-front.off (an app launched from the Dock/login gets no shell env; `launchctl setenv` from ssh never
         *  reaches the GUI session, 12-10). A GPU fault still drops to the CPU by itself (fail()). */
        const char* h = std::getenv("HOME");
        if (!h) return true;
        std::string f = std::string(h) + "/Library/Application Support/VibeServer/gpu-front.off";
        return ::access(f.c_str(), F_OK) != 0;
    }();
    return on;
}
bool enabled() { return envOn() && !g_failed.load(std::memory_order_relaxed); }
void fail(const char* why) {
    bool was = false;
    if (!g_failed.compare_exchange_strong(was, true)) return;
    GLOG("FAILED (%s) — the CPU path from now on, for the half-band and the FFT", why);
    /* ★ 12-10 and beside the config too: the log ring rolls over in ~2 h, and the Air's 07:30–14:40 fallback left no
     *  trace by the time anyone looked. gpu-front.failed = when and why, overwritten each run that fails. */
    if (const char* h = std::getenv("HOME")) {
        std::string f = std::string(h) + "/Library/Application Support/VibeServer/gpu-front.failed";
        if (FILE* fp = std::fopen(f.c_str(), "w")) {
            const time_t t = ::time(nullptr); char ts[32]; std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
            std::fprintf(fp, "%s %s\n", ts, why); std::fclose(fp);
        }
    }
}

static bool init() {
    if (!envOn() || g_failed.load()) return false;
    std::call_once(g_initOnce, [] { @autoreleasepool {
        g_dev = MTLCreateSystemDefaultDevice();
        if (!g_dev) { fail("no Metal device"); return; }
        MTLCompileOptions* co = [MTLCompileOptions new];
        if (@available(macOS 15.0, *)) co.mathMode = MTLMathModeSafe;
        else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            co.fastMathEnabled = NO;
#pragma clang diagnostic pop
        }
        NSError* err = nil;
        id<MTLLibrary> lib = [g_dev newLibraryWithSource:@(kSrc) options:co error:&err];
        if (!lib) { GLOG("compile: %s", err.description.UTF8String); fail("shader compile"); return; }
        auto pso = [&](const char* n) -> id<MTLComputePipelineState> {
            id<MTLFunction> f = [lib newFunctionWithName:@(n)];
            if (!f) return nil;
            NSError* e2 = nil;
            id<MTLComputePipelineState> p = [g_dev newComputePipelineStateWithFunction:f error:&e2];
            if (!p) GLOG("pipeline %s: %s", n, e2.description.UTF8String);
            return p;
        };
        g_pR2c = pso("r2c"); g_pStats = pso("stats"); g_pF4a = pso("f4a"); g_pF4b = pso("f4b");
        g_pS16 = pso("s16f");   // ★★★ 12-18 optional: nil = a USRP converts on the CPU (makeS16 returns nullptr)
        g_pBhdb = pso("bhdb");   // ★★ 12-16 optional: nil = the wide row stays on the CPU (BatchFftImpl::rowDb)
        if (!g_pR2c || !g_pStats || !g_pF4a || !g_pF4b) { fail("pipeline"); return; }
        if (g_pF4a.maxTotalThreadsPerThreadgroup < 512 || g_pF4b.maxTotalThreadsPerThreadgroup < 512) { fail("threadgroup too small"); return; }
        g_q = [g_dev newCommandQueue];
        if (!g_q) { fail("no command queue"); return; }
        g_ready = true;
        GLOG("ON: %s — RX888 half-band + channelizer forward FFT on the GPU (VIBE_GPU_FRONT=1)", g_dev.name.UTF8String);
        if (const char* h = std::getenv("HOME")) ::unlink((std::string(h) + "/Library/Application Support/VibeServer/gpu-front.failed").c_str());   // a fresh run: last run's failure no longer applies
    } });
    return g_ready && !g_failed.load();
}

/** Commit, then block (no spin) until done or kTimeoutMs. false = failed (fail() called). */
static bool commitAndWait(id<MTLCommandBuffer> cb, const char* what) {
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) { dispatch_semaphore_signal(sem); }];
    [cb commit];
    if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)kTimeoutMs * 1000000LL)) != 0) {
        /* ★★ 12-10 A LATE BUFFER IS A STRIKE, NOT A FAILURE. One late buffer (a macOS scheduling hiccup, not a GPU
         *  fault — the Air logged no GPU hang or error) used to switch the GPU off for the rest of the run: Stuart found
         *  it on the CPU at 14:40 after a perfect night. Now: keep waiting for it (its data is still good) up to
         *  kHangMs; a real hang, an error, or kStrikes late buffers inside a minute = the GPU is unusable → the CPU. */
        const double t0 = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)kHangMs * 1000000LL)) != 0) {
            char m[96]; std::snprintf(m, sizeof m, "%s: command buffer not done in %d ms (hung)", what, kTimeoutMs + kHangMs); fail(m); return false;
        }
        static std::mutex sm; static double first = 0; static int strikes = 0;
        std::lock_guard<std::mutex> lk(sm);
        if (strikes == 0 || t0 - first > 60.0) { first = t0; strikes = 0; }
        ++strikes;
        GLOG("%s: a command buffer took over %d ms — late %d of %d allowed in a minute, the GPU stays on", what, kTimeoutMs, strikes, kStrikes);
        if (strikes >= kStrikes) {
            char m[96]; std::snprintf(m, sizeof m, "%s: %d command buffers over %d ms inside a minute", what, strikes, kTimeoutMs); fail(m); return false;
        }
    }
    if (cb.status != MTLCommandBufferStatusCompleted) {
        char m[160]; std::snprintf(m, sizeof m, "%s: command buffer error %s", what, cb.error ? cb.error.description.UTF8String : "?");
        fail(m); return false;
    }
    return true;
}

/** Per-stage figures, logged once a minute by the submitting thread: how the GPU is doing, in the server's log. */
struct Meter {
    const char* name; int n = 0; double wallMs = 0, wallMax = 0, gpuMs = 0, t0 = 0;
    void add(id<MTLCommandBuffer> cb, double wall) {
        ++n; wallMs += wall; wallMax = std::max(wallMax, wall); gpuMs += (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (t0 == 0) t0 = now;
        if (now - t0 >= 60.0) {
            GLOG("%s: %d command buffers in %.0f s, submit→done mean %.2f ms max %.2f ms, GPU %.2f ms each (%.1f %% busy)",
                 name, n, now - t0, wallMs / n, wallMax, gpuMs / n, 100.0 * gpuMs / 1e3 / (now - t0));
            n = 0; wallMs = wallMax = gpuMs = 0; t0 = now;
        }
    }
};
static double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ── R2C ──────────────────────────────────────────────────────────────────────────────────────────────────────────
class R2CImpl : public R2C {
public:
    bool setup() {
        std::vector<float> g = vibe::rx888dsp::designHalfband(vibe::rx888dsp::kTaps, vibe::rx888dsp::kBeta);
        L_ = (int)g.size();
        const int taps = 2 * L_ - 1, M = (taps - 1) / 2;
        D_ = (M + 1) / 2;
        if (L_ - 1 > kHist) return false;
        gB_ = [g_dev newBufferWithBytes:g.data() length:g.size() * 4 options:MTLResourceStorageModeShared];
        return gB_ != nil && grow(262144 / 2 + 8);
    }
    int process(const int16_t* in, int n, bool rnd, const float** out, vibe::rx888dsp::Stats& st) override {
        if (n <= 0) return 0;
        if (g_failed.load(std::memory_order_relaxed)) return -1;
        const int c = n + (haveCarry_ ? 1 : 0);
        const int np = c / 2;
        if (np > cap_ && !grow(np)) { fail("R2C buffer"); return -1; }
        int16_t* r = (int16_t*)raw_.contents;
        // [kHist pairs of history][this call's pairs]: the history is the previous call's last kHist pairs
        int16_t* dst = r + 2 * kHist;
        if (haveCarry_) { *dst++ = carry_; }
        std::memcpy(dst, in, (size_t)(c - (haveCarry_ ? 1 : 0)) * 2);
        haveCarry_ = (c & 1) != 0;
        if (haveCarry_) carry_ = r[2 * kHist + c - 1];
        if (np == 0) return 0;
        const int per = 64, nT = (np + per - 1) / per;
        @autoreleasepool {
            id<MTLCommandBuffer> cb = [g_q commandBuffer];
            id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
            R2CP rp{(uint32_t)np, (uint32_t)L_, (uint32_t)D_, (uint32_t)kHist, (uint32_t)((pair_ - kHist) & 1), rnd ? 1u : 0u};
            [e setComputePipelineState:g_pR2c];
            [e setBuffer:raw_ offset:0 atIndex:0]; [e setBuffer:gB_ offset:0 atIndex:1]; [e setBuffer:out_ offset:0 atIndex:2];
            [e setBytes:&rp length:sizeof rp atIndex:3];
            [e dispatchThreads:MTLSizeMake((NSUInteger)np, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
            StP sp{(uint32_t)np, (uint32_t)kHist, rnd ? 1u : 0u, (uint32_t)per};
            [e setComputePipelineState:g_pStats];
            [e setBuffer:raw_ offset:0 atIndex:0]; [e setBuffer:part_ offset:0 atIndex:1]; [e setBytes:&sp length:sizeof sp atIndex:2];
            [e dispatchThreads:MTLSizeMake((NSUInteger)nT, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [e endEncoding];
            const double t0 = nowMs();
            if (!commitAndWait(cb, "half-band")) return -1;
            meter_.add(cb, nowMs() - t0);
        }
        const Part* pp = (const Part*)part_.contents;
        int pk = st.peak; uint64_t cl = 0, sq = 0; int64_t sm = 0;
        for (int t = 0; t < nT; ++t) { cl += pp[t].clips; sq += pp[t].sq; sm += pp[t].sum; pk = std::max(pk, (int)pp[t].peak); }
        st.peak = pk; st.clips += cl; st.samples += (uint64_t)np * 2; st.sum += sm; st.sumSq += sq;
        std::memmove(r, r + 2 * np, (size_t)kHist * 4);   // the last kHist pairs become the next call's history
        pair_ += (uint64_t)np;
        *out = (const float*)out_.contents;
        return np;
    }
private:
    static constexpr int kHist = 128;   // pairs of int16 history (≥ L − 1 = 107)
    bool grow(int np) {
        cap_ = np;
        raw_ = [g_dev newBufferWithLength:(size_t)(kHist + np + 1) * 4 options:MTLResourceStorageModeShared];
        out_ = [g_dev newBufferWithLength:(size_t)np * 8 options:MTLResourceStorageModeShared];
        part_ = [g_dev newBufferWithLength:(size_t)((np + 63) / 64) * sizeof(Part) options:MTLResourceStorageModeShared];
        if (!raw_ || !out_ || !part_) return false;
        std::memset(raw_.contents, 0, (size_t)(kHist + np + 1) * 4);   // the stream starts from zero history, as the CPU's
        return true;
    }
    int L_ = 0, D_ = 0, cap_ = 0;
    uint64_t pair_ = 0;                 // the global pair index of this call's first NEW pair (RealToComplex's pair_)
    bool haveCarry_ = false; int16_t carry_ = 0;
    id<MTLBuffer> gB_, raw_, out_, part_;
    Meter meter_{"half-band"};
};

std::unique_ptr<R2C> makeR2C() {
    if (!init()) return nullptr;
    std::unique_ptr<R2CImpl> r(new R2CImpl);
    if (!r->setup()) { fail("R2C setup"); return nullptr; }
    return r;
}

// ── ★★★ 12-18 S16: the USRP's ingest ───────────────────────────────────────────────────────────────────────────────
class S16Impl : public S16 {
public:
    int process(const int16_t* in, int n, const float** out) override {
        if (n <= 0) return 0;
        if (g_failed.load(std::memory_order_relaxed)) return -1;
        if (n > cap_ && !grow(n)) { fail("S16 buffer"); return -1; }
        std::memcpy(in_.contents, in, (size_t)n * 4);
        @autoreleasepool {
            id<MTLCommandBuffer> cb = [g_q commandBuffer];
            id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
            const uint32_t un = (uint32_t)n;
            [e setComputePipelineState:g_pS16];
            [e setBuffer:in_ offset:0 atIndex:0]; [e setBuffer:out_ offset:0 atIndex:1]; [e setBytes:&un length:4 atIndex:2];
            [e dispatchThreads:MTLSizeMake((NSUInteger)n, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
            [e endEncoding];
            const double t0 = nowMs();
            if (!commitAndWait(cb, "usrp ingest")) return -1;
            meter_.add(cb, nowMs() - t0);
        }
        const float* o = (const float*)out_.contents;
        if (!checked_) {   // ★ once: the first block against the CPU's arithmetic, bit for bit — a wrong GPU is never used
            checked_ = true;
            for (int i = 0; i < 2 * n; ++i)
                if (o[i] != (float)in[i] * (1.0f / 32768.0f)) { fail("S16 self-check (GPU ≠ CPU)"); return -1; }
            GLOG("USRP ingest: int16 → float on the GPU (self-check exact on %d samples)", n);
        }
        *out = o;
        return n;
    }
private:
    bool grow(int n) {
        cap_ = n;
        in_ = [g_dev newBufferWithLength:(size_t)n * 4 options:MTLResourceStorageModeShared];
        out_ = [g_dev newBufferWithLength:(size_t)n * 8 options:MTLResourceStorageModeShared];
        return in_ != nil && out_ != nil;
    }
    int cap_ = 0; bool checked_ = false;
    id<MTLBuffer> in_, out_;
    Meter meter_{"usrp ingest"};
};
std::unique_ptr<S16> makeS16() {
    if (!init() || !g_pS16) return nullptr;
    std::unique_ptr<S16Impl> r(new S16Impl);
    return r;
}

// ── the channelizer's batch forward FFT ─────────────────────────────────────────────────────────────────────────
class BatchFftImpl : public Channelizer::BatchFft {
public:
    bool setup(int N) {
        N_ = N; int lg = 0; while ((1 << lg) < N) ++lg;
        if ((1 << lg) != N || lg < 10 || lg > 20) return false;
        lg1_ = lg / 2; lg2_ = lg - lg1_;
        std::vector<float> tw((size_t)2 * N);
        for (int j = 0; j < N; ++j) { const double a = -2.0 * M_PI * j / N; tw[2 * j] = (float)std::cos(a); tw[2 * j + 1] = (float)std::sin(a); }
        twB_ = [g_dev newBufferWithBytes:tw.data() length:tw.size() * 4 options:MTLResourceStorageModeShared];
        return twB_ != nil;
    }
    cf32* lin(size_t samples) override {
        if (g_failed.load(std::memory_order_relaxed)) return nullptr;
        if (samples > linCap_) {
            linCap_ = samples + samples / 4;
            linB_ = [g_dev newBufferWithLength:linCap_ * 8 options:MTLResourceStorageModeShared];
            if (!linB_) { fail("FFT input buffer"); return nullptr; }
        }
        return (cf32*)linB_.contents;
    }
    const cf32* run(int n, int hop, int k) override {
        if (g_failed.load(std::memory_order_relaxed) || n != N_ || k <= 0) return nullptr;
        if (k > kCap_) {
            kCap_ = k;
            tmpB_ = [g_dev newBufferWithLength:(size_t)k * N_ * 8 options:MTLResourceStorageModeShared];
            specB_ = [g_dev newBufferWithLength:(size_t)k * N_ * 8 options:MTLResourceStorageModeShared];
            if (!tmpB_ || !specB_) { fail("FFT buffers"); return nullptr; }
            dbB_ = [g_dev newBufferWithLength:(size_t)k * N_ * 4 options:MTLResourceStorageModeShared];   // nil = CPU row
        }
        const int N1 = 1 << lg1_, N2 = 1 << lg2_;
        @autoreleasepool {
            id<MTLCommandBuffer> cb = [g_q commandBuffer];
            id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
            F4P fp{(uint32_t)N_, (uint32_t)N1, (uint32_t)N2, (uint32_t)lg1_, (uint32_t)lg2_, (uint32_t)hop, (uint32_t)k};
            [e setComputePipelineState:g_pF4a];
            [e setBuffer:linB_ offset:0 atIndex:0]; [e setBuffer:tmpB_ offset:0 atIndex:1]; [e setBuffer:twB_ offset:0 atIndex:2];
            [e setBytes:&fp length:sizeof fp atIndex:3];
            [e dispatchThreadgroups:MTLSizeMake((NSUInteger)N2, (NSUInteger)k, 1) threadsPerThreadgroup:MTLSizeMake((NSUInteger)N1 / 2, 1, 1)];
            [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
            [e setComputePipelineState:g_pF4b];
            [e setBuffer:tmpB_ offset:0 atIndex:0]; [e setBuffer:specB_ offset:0 atIndex:1];
            [e dispatchThreadgroups:MTLSizeMake((NSUInteger)N1, (NSUInteger)k, 1) threadsPerThreadgroup:MTLSizeMake((NSUInteger)N2 / 2, 1, 1)];
            dbValid_ = false;
            if (dbOn_ && g_pBhdb && dbB_) {   // ★★ 12-16 every block's wide-row dB, in the same command buffer
                [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                BhP bp{(uint32_t)N_, (uint32_t)k, dbScale_, dbCal_};
                [e setComputePipelineState:g_pBhdb];
                [e setBuffer:specB_ offset:0 atIndex:0]; [e setBuffer:dbB_ offset:0 atIndex:1];
                [e setBytes:&bp length:sizeof bp atIndex:2];
                const NSUInteger tw = std::min<NSUInteger>(256, g_pBhdb.maxTotalThreadsPerThreadgroup);
                [e dispatchThreads:MTLSizeMake((NSUInteger)N_, (NSUInteger)k, 1) threadsPerThreadgroup:MTLSizeMake(tw, 1, 1)];
                dbValid_ = true;
            }
            [e endEncoding];
            const double t0 = nowMs();
            if (!commitAndWait(cb, "forward FFT")) return nullptr;
            meter_.add(cb, nowMs() - t0);
        }
        return (const cf32*)specB_.contents;
    }
    void setRowDb(bool on, float scale, float calDb) override { dbOn_ = on; dbScale_ = scale; dbCal_ = calDb; }
    const float* rowDb() const override { return dbValid_ && dbB_ ? (const float*)dbB_.contents : nullptr; }
private:
    int N_ = 0, lg1_ = 0, lg2_ = 0, kCap_ = 0;
    size_t linCap_ = 0;
    id<MTLBuffer> twB_, linB_, tmpB_, specB_, dbB_;
    bool dbOn_ = false, dbValid_ = false;
    float dbScale_ = 1.0f, dbCal_ = 0.0f;
    Meter meter_{"forward FFT"};
};

std::unique_ptr<Channelizer::BatchFft> makeBatchFft(int fftSize) {
    if (!init()) return nullptr;
    std::unique_ptr<BatchFftImpl> b(new BatchFftImpl);
    if (!b->setup(fftSize)) { GLOG("FFT size %d not supported on the GPU — the CPU for this size", fftSize); return nullptr; }
    return b;
}

}  // namespace gpufront
}  // namespace vibedsp
