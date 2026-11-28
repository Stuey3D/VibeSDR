// bench-gpufft.cpp — can the box's GPU carry VibeServer's FFTs? (b98-gpu-fft exploration, 2026-11-28)
//
// Standalone: no radio, no server, nothing replaced. Builds the FFT batches the server's FFT-heavy paths would hand a
// GPU and runs them two ways — VkFFT on Vulkan compute (MIT, github.com/DTolm/VkFFT, header-only; compiles its GLSL at
// plan time through glslang) and PFFFT on one CPU core (what vibedsp runs today) — then reports, per batch:
//   gpu     the GPU's own time (timestamp queries)          wall   submit → fence signalled, as the caller sees it
//   cpuSub  CPU time the SUBMITTING thread burns (record-free: the command buffer is recorded once and resubmitted)
//   in/out  memcpy into / out of the mapped buffer (the "shared-memory copy" — on a Pi the GPU reads the same DRAM)
//   pffft   the same batch on one CPU core (ordered output, as ComplexFFT::forward gives it)
//   err     relative L2 error GPU vs PFFFT over the whole batch (float tolerance ≈ 1e-6 · log2 N)
// and the real-time shares: GPU busy % and CPU core % at the rate the server needs that batch.
//
// Scenarios (sizes + rates from the server, 2026-11-28):
//   rsp   the RSP1B's shared 32k overlap-save forward FFT at 8 MS/s, hop 3/4 (24576) → 325.5 FFTs/s
//   four  rsp + three RTLs' spectrum FFTs (16384 at 30 fps each — pipeline.cpp frames one FFT per fftRate, the rest
//         of each frame's samples are skipped, so an RTL's spectrum FFT is small; its DDCs are not FFTs)
//   lora  the LoRa search: one 2^SF FFT per window per dechirp direction (up + down), SF7–SF12, 13 channels at 125 kHz
//   ft8   an FT8/FT4 candidate-search batch: 3840-point real FFTs (12 kHz, 2× time and frequency oversampling),
//         hop 960, a 15 s cycle × 20 bands = 3740 FFTs handed over at the cycle's end
//   sweep the 32k batch at 1/2/4/8/16/32 per submit — the latency / per-submit-overhead trade
//
//   build (on the target, VkFFT + glslang headers/static libs in a user dir — nothing installed system-wide):
//     g++ -O3 -std=c++17 -DVKFFT_BACKEND=0 -I$S/usr/include -I$S/usr/include/glslang/Include -I$V/vkFFT \
//         -I android/app/src/main/cpp vibeserver/bench-gpufft.cpp android/app/src/main/cpp/vibedsp/third_party/pffft/pffft.c \
//         -L$S/usr/lib/aarch64-linux-gnu -lglslang -lMachineIndependent -lOSDependent -lGenericCodeGen \
//         -lglslang-default-resource-limits -lSPIRV -lSPIRV-Tools-opt -lSPIRV-Tools -lvulkan -lpthread -o bench-gpufft
//     (S = the glslang-dev + libvulkan-dev + spirv-tools debs unpacked with dpkg -x, V = a VkFFT v1.3.4 checkout)
//   run:  nice -n 19 ./bench-gpufft                 every scenario once (seconds; silent)
//         nice -n 19 ./bench-gpufft --paced <rsp|four|lora|q<k>|r<k>|idle> <cpu|gpu> <seconds>
//                                                   the scenario in REAL TIME (one tick per batch period, sleeping in
//                                                   between) — prints this process's CPU %, for the power runs
//
// ★★ MEASURED, Pi 500 (V3D 7.1 / Mesa 26.2.7 v3dv, Vulkan 1.3; A76 2.2 GHz; the box LIVE at load ≈ 4.5–5.9, so CPU rows
//    are contended — the --paced rows are the honest sustained numbers), 2026-11-28:
//    • ONE memory type: DEVICE_LOCAL|HOST_VISIBLE|COHERENT, NOT cached → reading bins back runs at ~0.45 GB/s.
//    • 32k C2C: GPU ≈ 0.90–0.97 ms per FFT whatever the batch (1–32), PFFFT ≈ 0.27–0.33 ms best slice. The V3D is
//      ~3× SLOWER than one A76 core at 32k; it wins only past the CPU's cache cliff (≥ 64k).
//    • --paced rsp (32k @ 8 MS/s): CPU path 20.5–21.3 % of a core, GPU path 13.9–14.1 % (the copies), PMIC total
//      3.37–3.58 W vs 3.68–3.84 W — the GPU path DRAWS MORE (+0.1–0.5 W), V3D at 960 MHz throughout.
//    • --paced q128 (128k @ 8 MS/s, 61 Hz bins): CPU 90 % and FALLS BEHIND (16.7 of 20.3 ticks/s); GPU keeps up at
//      14 % CPU, 4.0–4.24 W vs 4.30–4.31 W.
//    • --paced r32 (a continuous 32k bank at an RTL's 2.4 MS/s, 73 Hz bins): CPU 6.6 %, GPU 4.7 %. r128 (18 Hz bins):
//      CPU 16.7 %, GPU 4.5 % (3.57 W vs 3.82 W).
//    • VkFFT vs PFFFT relative L2 error 2.4e-7 … 3.6e-7 at every size: float-exact for a waterfall or a decoder.
#include "vkFFT.h"
#include "vibedsp/third_party/pffft/pffft.h"

#include <sys/resource.h>
#include <time.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "%s failed: %d (line %d)\n", #x, (int)r_, __LINE__); std::exit(1); } } while (0)

static double nowUs() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double threadCpuUs() { timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static double procCpuUs() { rusage u; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e6 + u.ru_utime.tv_usec + u.ru_stime.tv_usec; }

// ---------------------------------------------------------------------------------------------------------- Vulkan
struct Gpu {
    VkInstance inst{}; VkPhysicalDevice pd{}; VkDevice dev{}; VkQueue q{}; uint32_t qf = 0;
    VkCommandPool pool{}; VkFence fence{}; VkQueryPool qp{}; float tsPeriodNs = 1; bool ts = false;
    VkPhysicalDeviceMemoryProperties mp{}; std::string name;
};

static void gpuInit(Gpu& g) {
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "bench-gpufft"; ai.apiVersion = VK_API_VERSION_1_1;   // ★ the 1.1 baseline: a Mali-G31 / old phone must pass too
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &ai;
    VK(vkCreateInstance(&ici, nullptr, &g.inst));
    uint32_t n = 0; vkEnumeratePhysicalDevices(g.inst, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n); vkEnumeratePhysicalDevices(g.inst, &n, pds.data());
    const bool allowCpu = std::getenv("GPUFFT_ALLOW_CPU") != nullptr;   // llvmpipe only on request: it IS the CPU
    for (auto p : pds) {
        VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(p, &pr);
        if (pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !allowCpu) continue;
        g.pd = p; g.name = pr.deviceName; g.tsPeriodNs = pr.limits.timestampPeriod; break;
    }
    if (!g.pd) { std::fprintf(stderr, "no Vulkan GPU\n"); std::exit(2); }
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(g.pd, &pr);
    std::printf("GPU: %s  Vulkan %u.%u.%u  sharedMem %u B  maxInvocations %u  timestampPeriod %.2f ns\n", pr.deviceName,
                VK_VERSION_MAJOR(pr.apiVersion), VK_VERSION_MINOR(pr.apiVersion), VK_VERSION_PATCH(pr.apiVersion),
                pr.limits.maxComputeSharedMemorySize, pr.limits.maxComputeWorkGroupInvocations, pr.limits.timestampPeriod);
    uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(g.pd, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qn); vkGetPhysicalDeviceQueueFamilyProperties(g.pd, &qn, qfs.data());
    for (uint32_t i = 0; i < qn; ++i) if (qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
        g.qf = i; g.ts = qfs[i].timestampValidBits > 0 && pr.limits.timestampComputeAndGraphics; break;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qci.queueFamilyIndex = g.qf; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    VK(vkCreateDevice(g.pd, &dci, nullptr, &g.dev));
    vkGetDeviceQueue(g.dev, g.qf, 0, &g.q);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pci.queueFamilyIndex = g.qf;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VK(vkCreateCommandPool(g.dev, &pci, nullptr, &g.pool));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VK(vkCreateFence(g.dev, &fci, nullptr, &g.fence));
    if (g.ts) {
        VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qpi.queryType = VK_QUERY_TYPE_TIMESTAMP; qpi.queryCount = 2;
        VK(vkCreateQueryPool(g.dev, &qpi, nullptr, &g.qp));
    }
    vkGetPhysicalDeviceMemoryProperties(g.pd, &g.mp);
    for (uint32_t i = 0; i < g.mp.memoryTypeCount; ++i) {
        const auto f = g.mp.memoryTypes[i].propertyFlags;
        std::printf("  memType %u: %s%s%s%s heap %u\n", i, f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? "DEVICE_LOCAL " : "",
                    f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ? "HOST_VISIBLE " : "", f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ? "COHERENT " : "",
                    f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT ? "CACHED " : "", g.mp.memoryTypes[i].heapIndex);
    }
}

struct Buf { VkBuffer b{}; VkDeviceMemory m{}; void* map = nullptr; uint64_t size = 0; bool cached = false; };

/** A host-mapped storage buffer. ★ CACHED preferred: the decoders READ the bins back, and an uncached (write-combined)
 *  mapping reads at a fraction of DRAM speed. The env GPUFFT_UNCACHED=1 forces the uncached type to show the gap. */
static Buf mkBuf(Gpu& g, uint64_t size) {
    Buf b; b.size = size;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateBuffer(g.dev, &bi, nullptr, &b.b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g.dev, b.b, &mr);
    const bool forceUncached = std::getenv("GPUFFT_UNCACHED") != nullptr;
    int pick = -1;
    const VkMemoryPropertyFlags want[2] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    for (int w = forceUncached ? 1 : 0; w < 2 && pick < 0; ++w)
        for (uint32_t i = 0; i < g.mp.memoryTypeCount; ++i)
            if ((mr.memoryTypeBits & (1u << i)) && (g.mp.memoryTypes[i].propertyFlags & want[w]) == want[w] &&
                (!forceUncached || !(g.mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT))) { pick = (int)i; break; }
    if (pick < 0) { std::fprintf(stderr, "no host-visible memory type\n"); std::exit(3); }
    b.cached = g.mp.memoryTypes[pick].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mai.allocationSize = mr.size; mai.memoryTypeIndex = (uint32_t)pick;
    VK(vkAllocateMemory(g.dev, &mai, nullptr, &b.m));
    VK(vkBindBufferMemory(g.dev, b.b, b.m, 0));
    VK(vkMapMemory(g.dev, b.m, 0, size, 0, &b.map));
    return b;
}
static void freeBuf(Gpu& g, Buf& b) { vkUnmapMemory(g.dev, b.m); vkDestroyBuffer(g.dev, b.b, nullptr); vkFreeMemory(g.dev, b.m, nullptr); }

// ---------------------------------------------------------------------------------------------------------- plans
struct Plan {
    std::string label; int n = 0, batch = 0; bool r2c = false; double fftsPerSec = 0;   // the real-time need
    VkFFTApplication app{}; Buf io, in;                // io = the complex result (and the C2C input, in place)
    std::vector<float> host, ref, out;                 // the caller's samples, PFFFT's answer, the GPU's copied out
    PFFFT_Setup* ps = nullptr; float* pin = nullptr; float* pout = nullptr; float* pwork = nullptr;
    double initMs = 0;
    size_t inFloats() const { return (size_t)batch * (r2c ? n : 2 * n); }
    size_t outFloats() const { return (size_t)batch * (r2c ? 2 * (n / 2 + 1) : 2 * n); }
};

static void planInit(Gpu& g, Plan& p) {
    p.io = mkBuf(g, p.outFloats() * 4);
    if (p.r2c) p.in = mkBuf(g, p.inFloats() * 4);
    VkFFTConfiguration c{};
    c.FFTdim = 1; c.size[0] = (pfUINT)p.n; c.numberBatches = (pfUINT)p.batch;
    c.physicalDevice = &g.pd; c.device = &g.dev; c.queue = &g.q; c.commandPool = &g.pool; c.fence = &g.fence;
    c.isCompilerInitialized = 1;
    c.buffer = &p.io.b; c.bufferSize = &p.io.size;
    if (p.r2c) {
        c.performR2C = 1; c.isInputFormatted = 1; c.inputBuffer = &p.in.b; c.inputBufferSize = &p.in.size;
        c.inputBufferStride[0] = (pfUINT)p.n; c.bufferStride[0] = (pfUINT)(p.n / 2 + 1);
    }
    const double t0 = nowUs();
    const VkFFTResult r = initializeVkFFT(&p.app, c);
    p.initMs = (nowUs() - t0) / 1000.0;
    if (r != VKFFT_SUCCESS) { std::fprintf(stderr, "initializeVkFFT(%s) = %d\n", p.label.c_str(), (int)r); std::exit(4); }
    // the caller's samples: noise + a few tones (a waterfall's content), the PFFFT reference
    std::mt19937 rng(1234 + p.n + p.batch); std::normal_distribution<float> nd(0.0f, 0.1f);
    p.host.resize(p.inFloats());
    for (size_t i = 0; i < p.host.size(); ++i) p.host[i] = nd(rng) + 0.5f * std::sin(0.0137f * (float)i) + 0.2f * std::cos(0.61f * (float)i);
    p.ref.resize(p.outFloats()); p.out.resize(p.outFloats());
    p.ps = pffft_new_setup(p.n, p.r2c ? PFFFT_REAL : PFFFT_COMPLEX);
    if (!p.ps) { std::fprintf(stderr, "pffft cannot do %d\n", p.n); std::exit(5); }
    const size_t fl = p.r2c ? p.n : 2 * p.n;
    p.pin = (float*)pffft_aligned_malloc(fl * 4); p.pout = (float*)pffft_aligned_malloc(fl * 4); p.pwork = (float*)pffft_aligned_malloc(fl * 4);
}

/** PFFFT over the whole batch, ordered; also fills ref (VkFFT's layout: R2C → n/2+1 complex bins per row). */
static void cpuBatch(Plan& p, bool keep) {
    const size_t fl = p.r2c ? p.n : 2 * p.n, ol = p.r2c ? 2 * (p.n / 2 + 1) : 2 * p.n;
    for (int b = 0; b < p.batch; ++b) {
        std::memcpy(p.pin, p.host.data() + b * fl, fl * 4);
        pffft_transform_ordered(p.ps, p.pin, p.pout, p.pwork, PFFFT_FORWARD);
        if (!keep) continue;
        float* r = p.ref.data() + b * ol;
        if (p.r2c) {   // PFFFT real ordered: [DC, Nyquist, re1, im1, ...]
            r[0] = p.pout[0]; r[1] = 0; r[2 * (p.n / 2)] = p.pout[1]; r[2 * (p.n / 2) + 1] = 0;
            std::memcpy(r + 2, p.pout + 2, (size_t)(p.n - 2) * 4);
        } else std::memcpy(r, p.pout, ol * 4);
    }
}

struct Run { VkCommandBuffer cb{}; std::vector<Plan*> plans; };

static void record(Gpu& g, Run& run) {
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; cai.commandPool = g.pool; cai.commandBufferCount = 1;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    VK(vkAllocateCommandBuffers(g.dev, &cai, &run.cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(vkBeginCommandBuffer(run.cb, &bi));
    if (g.ts) { vkCmdResetQueryPool(run.cb, g.qp, 0, 2); vkCmdWriteTimestamp(run.cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.qp, 0); }
    for (Plan* p : run.plans) {
        VkFFTLaunchParams lp{}; lp.commandBuffer = &run.cb;
        const VkFFTResult r = VkFFTAppend(&p->app, -1, &lp);
        if (r != VKFFT_SUCCESS) { std::fprintf(stderr, "VkFFTAppend(%s) = %d\n", p->label.c_str(), (int)r); std::exit(6); }
    }
    if (g.ts) vkCmdWriteTimestamp(run.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.qp, 1);
    VK(vkEndCommandBuffer(run.cb));
}

struct Shot { double gpuUs = 0, wallUs = 0, cpuSubUs = 0, inUs = 0, outUs = 0; };

static Shot gpuShot(Gpu& g, Run& run) {
    Shot s;
    double t = nowUs();
    for (Plan* p : run.plans) std::memcpy(p->r2c ? p->in.map : p->io.map, p->host.data(), p->inFloats() * 4);
    s.inUs = nowUs() - t;
    const double c0 = threadCpuUs(); t = nowUs();
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &run.cb;
    VK(vkQueueSubmit(g.q, 1, &si, g.fence));
    VK(vkWaitForFences(g.dev, 1, &g.fence, VK_TRUE, UINT64_MAX));
    s.wallUs = nowUs() - t; s.cpuSubUs = threadCpuUs() - c0;
    VK(vkResetFences(g.dev, 1, &g.fence));
    t = nowUs();
    for (Plan* p : run.plans) std::memcpy(p->out.data(), p->io.map, p->outFloats() * 4);
    s.outUs = nowUs() - t;
    if (g.ts) {
        uint64_t q[2] = {0, 0};
        vkGetQueryPoolResults(g.dev, g.qp, 0, 2, sizeof q, q, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        s.gpuUs = (double)(q[1] - q[0]) * g.tsPeriodNs / 1000.0;
    }
    return s;
}

static double relErr(const Plan& p) {
    double num = 0, den = 0;
    for (size_t i = 0; i < p.ref.size(); ++i) { const double d = (double)p.out[i] - p.ref[i]; num += d * d; den += (double)p.ref[i] * p.ref[i]; }
    return std::sqrt(num / std::max(den, 1e-30));
}

/** One scenario: correctness, then the median of `reps` shots, then PFFFT's time for the same batch. `tickPerSec` =
 *  how many such batches the server needs each second (the real-time share). */
static void scenario(Gpu& g, const char* name, std::vector<Plan*> plans, double tickPerSec, int reps) {
    double initMs = 0; for (Plan* p : plans) { planInit(g, *p); initMs += p->initMs; }
    Run run; run.plans = plans; record(g, run);
    gpuShot(g, run);   // first (cold) shot
    double maxErr = 0;
    for (Plan* p : plans) { cpuBatch(*p, true); maxErr = std::max(maxErr, relErr(*p)); }
    for (int i = 0; i < 3; ++i) gpuShot(g, run);
    std::vector<Shot> sh; for (int i = 0; i < reps; ++i) sh.push_back(gpuShot(g, run));
    auto med = [&](double Shot::*f) { std::vector<double> v; for (auto& s : sh) v.push_back(s.*f); std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
    const Shot m{med(&Shot::gpuUs), med(&Shot::wallUs), med(&Shot::cpuSubUs), med(&Shot::inUs), med(&Shot::outUs)};
    // PFFFT, best of 5 rounds (the CPU path's best case)
    double cpuUs = 1e30;
    for (int r = 0; r < 5; ++r) { const double t = nowUs(); for (Plan* p : plans) cpuBatch(*p, false); cpuUs = std::min(cpuUs, nowUs() - t); }
    long ffts = 0; for (Plan* p : plans) ffts += p->batch;
    double bytes = 0; for (Plan* p : plans) bytes += (p->inFloats() + p->outFloats()) * 4.0;
    std::printf("\n== %s  (%ld FFTs per batch, %.1f batches/s needed, init/compile %.0f ms, buffers %s, %.1f MB)\n", name, ffts,
                tickPerSec, initMs, plans[0]->io.cached ? "CACHED" : "UNCACHED", bytes / 1e6);
    for (Plan* p : plans) std::printf("   %-28s n=%-6d batch=%-5d %s\n", p->label.c_str(), p->n, p->batch, p->r2c ? "R2C" : "C2C");
    std::printf("   per batch:  gpu %8.0f us  wall %8.0f us  cpuSub %6.0f us  copyIn %6.0f us  copyOut %6.0f us  |  pffft %8.0f us   err %.2e\n",
                m.gpuUs, m.wallUs, m.cpuSubUs, m.inUs, m.outUs, cpuUs, maxErr);
    const double gpuBusy = m.gpuUs * tickPerSec / 1e4, wallBusy = m.wallUs * tickPerSec / 1e4;
    const double cpuGpuPath = (m.cpuSubUs + m.inUs + m.outUs) * tickPerSec / 1e4, cpuPath = cpuUs * tickPerSec / 1e4;
    std::printf("   real time:  GPU busy %5.1f %% (wall %5.1f %%)   CPU core: GPU path %5.1f %%  vs  PFFFT %5.1f %%   → freed %5.1f %% of a core   latency %.1f ms\n",
                gpuBusy, wallBusy, cpuGpuPath, cpuPath, cpuPath - cpuGpuPath, m.wallUs / 1000.0);
    vkFreeCommandBuffers(g.dev, g.pool, 1, &run.cb);
    for (Plan* p : plans) { deleteVkFFT(&p->app); freeBuf(g, p->io); if (p->r2c) freeBuf(g, p->in);
        pffft_destroy_setup(p->ps); pffft_aligned_free(p->pin); pffft_aligned_free(p->pout); pffft_aligned_free(p->pwork); }
}

// ---------------------------------------------------------------------------------------------------------- scenarios
static const double kRspRate = 8e6, kHop = 24576;          // 32k, 3/4 hop
static std::vector<Plan> makeScenario(const std::string& s, double& tickPerSec) {
    std::vector<Plan> v;
    tickPerSec = 10;                                        // "idle": no work at all — the power baseline for --paced
    if (s == "rsp" || s == "four") {
        tickPerSec = 40;                                    // a 25 ms tick: 8.14 FFTs of 32k per tick → 8
        Plan p; p.label = "RSP 32k @ 8 MS/s"; p.n = 32768; p.batch = (int)std::lround(kRspRate / kHop / tickPerSec); v.push_back(p);
        if (s == "four") for (int i = 0; i < 3; ++i) {      // 30 fps → 0.75 per tick: rounded UP to 1 (40 fps — a bit generous)
            Plan r; r.label = "RTL" + std::to_string(i + 1) + " spectrum 16k @ 30 fps"; r.n = 16384; r.batch = 1; v.push_back(r);
        }
    } else if (s == "lora") {
        tickPerSec = 10;                                    // a 100 ms tick (SF12 at 125 kHz: a 32.8 ms window)
        for (int sf = 7; sf <= 12; ++sf) {
            Plan p; p.label = "LoRa SF" + std::to_string(sf) + " ×13 ch up+down"; p.n = 1 << sf;
            p.batch = (int)std::lround(13.0 * 2.0 * 125e3 / p.n / tickPerSec); v.push_back(p);
        }
    } else if (s.size() > 1 && (s[0] == 'q' || s[0] == 'r') && std::isdigit((unsigned char)s[1])) {
        // q<k> / r<k>: a continuous <k>k forward FFT at 8 MS/s (q, the RSP) or 2.4 MS/s (r, an RTL), hop 3/4, ~50 ms ticks
        const int n = std::atoi(s.c_str() + 1) * 1024; const double rate = s[0] == 'q' ? kRspRate : 2.4e6, fps = rate / (0.75 * n);
        Plan p; p.n = n; p.batch = std::max(1, (int)std::lround(fps * 0.05)); p.label = s; tickPerSec = fps / p.batch; v.push_back(p);
    } else if (s == "ft8") {
        tickPerSec = 1.0 / 15.0;
        Plan p; p.label = "FT8 3840 real ×20 bands×187"; p.n = 3840; p.batch = 20 * 187; p.r2c = true; v.push_back(p);
    }
    return v;
}

static int paced(Gpu& g, const std::string& s, bool gpu, double seconds) {
    double tick = 0; std::vector<Plan> v = makeScenario(s, tick);
    std::vector<Plan*> ps; for (auto& p : v) { planInit(g, p); ps.push_back(&p); }
    Run run; run.plans = ps; record(g, run);
    const double periodUs = 1e6 / tick, c0 = procCpuUs(), t0 = nowUs();
    long ticks = 0; double worst = 0;
    while (nowUs() - t0 < seconds * 1e6) {
        const double ts = nowUs();
        if (gpu) gpuShot(g, run); else for (Plan* p : ps) cpuBatch(*p, false);
        worst = std::max(worst, nowUs() - ts);
        ++ticks;
        const double next = t0 + ticks * periodUs, w = next - nowUs();
        if (w > 0) std::this_thread::sleep_for(std::chrono::microseconds((long)w));
    }
    const double el = nowUs() - t0, cpu = procCpuUs() - c0;
    std::printf("paced %s %s: %.1f s, %ld ticks (%.1f/s needed %.1f), process CPU %.1f %% of a core, worst tick %.1f ms\n", s.c_str(),
                gpu ? "GPU" : "CPU", el / 1e6, ticks, ticks / (el / 1e6), tick, cpu / el * 100.0, worst / 1000.0);
    return 0;
}

int main(int argc, char** argv) {
    glslang_initialize_process();
    Gpu g; gpuInit(g);
    if (argc >= 5 && std::string(argv[1]) == "--paced") return paced(g, argv[2], std::string(argv[3]) == "gpu", std::atof(argv[4]));
    const std::string only = argc >= 2 ? argv[1] : "";
    for (const char* s : {"rsp", "four", "lora", "ft8"}) {
        if (!only.empty() && only != s) continue;
        double tick = 0; std::vector<Plan> v = makeScenario(s, tick);
        std::vector<Plan*> ps; for (auto& p : v) ps.push_back(&p);
        scenario(g, s, ps, tick, s == std::string("ft8") ? 5 : 30);
    }
    if (only.empty() || only == "sweep")
        for (int b : {1, 2, 4, 8, 16, 32}) {
            Plan p; p.label = "RSP 32k batch " + std::to_string(b); p.n = 32768; p.batch = b;
            std::vector<Plan*> ps{&p};
            scenario(g, ("sweep b=" + std::to_string(b)).c_str(), ps, kRspRate / kHop / b, 30);
        }
    // ★ THE QUALITY SIDE (Stuart 11-28: "or a sharper waterfall for the same CPU"): bigger forward FFTs at the RSP's
    //    8 MS/s and an RTL's 2.4 MS/s, at the 3/4 hop and a 1/2 hop (more overlap = more averaging per frame), each
    //    batched to ~50 ms. A continuous every-sample transform — the overlap-save bank's shape, the costliest case.
    if (only.empty() || only == "quality")
        for (double rate : {8e6, 2.4e6})
            for (int n : {16384, 32768, 65536, 131072, 262144})
                for (double hopFrac : {0.75, 0.5}) {
                    if (rate < 3e6 && n < 32768 && hopFrac < 0.6) continue;
                    const double fps = rate / (n * hopFrac);
                    Plan p; p.n = n; p.batch = std::max(1, (int)std::lround(fps * 0.05));
                    char lab[96]; std::snprintf(lab, sizeof lab, "%.1f MS/s %dk hop %.2f (%.0f Hz bins)", rate / 1e6, n / 1024, hopFrac, rate / n);
                    p.label = lab;
                    std::vector<Plan*> ps{&p};
                    scenario(g, ("quality " + std::string(lab)).c_str(), ps, fps / p.batch, 20);
                }
    glslang_finalize_process();
    return 0;
}
