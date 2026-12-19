// vibedsp/gpu_front_vk.cpp — ★★★ 12-19 THE GPU FRONT END ON VULKAN (Linux): the same four jobs as gpu_front.mm (Metal, the
// Mac) — the USRP's int16 → float ingest, the RX888 half-band + its gain-loop Stats, the channelizer's overlap-save forward
// FFTs, and the wide row's dB — on any GPU with a Vulkan 1.1 compute queue (Intel/AMD via Mesa, NVIDIA's driver).
// Stuart 12-16: "If Vulkan can do it then yes … that way it is GPU agnostic" — Metal stays the Mac's bespoke path.
//
// ★★ The kernels are gpu_front.mm's, line for line, in GLSL (vibedsp/gpu_front_vk/*.comp → SPIR-V, committed in
//    gpu_front_vk_spv.h by scripts/gen-gpu-front-spv.sh), so the build needs no shader compiler.
// ★★ No link-time Vulkan dependency: libvulkan.so.1 is dlopen()ed. No loader / no device / anything odd = the CPU path,
//    exactly as before (the callers already handle nullptr from make*()).
// ★★ Memory: on a GPU that shares the CPU's memory (Intel/AMD integrated: a HOST_VISIBLE + DEVICE_LOCAL type) every buffer
//    is ONE mapping both sides use — no copies, as on the Mac. On a discrete card (NVIDIA) the CPU's side is mapped system
//    memory and the GPU works in its own VRAM; each submission copies in, computes, copies out, in one command buffer.
// ★★ Trust: each kind of work is checked against the CPU's arithmetic on its first use (S16 bit for bit, the FFT against a
//    direct DFT of probe bins); a wrong GPU is never used. A driver that CRASHES the process while starting is caught by a
//    marker file: the next start finds it and stays on the CPU (no restart loop).
#include "gpu_front.h"

#if defined(VIBE_GPU_FRONT_BUILD) && !defined(__APPLE__)

#define VK_NO_PROTOTYPES
#include "third_party/vulkan/vulkan/vulkan_core.h"
#include "gpu_front_vk_spv.h"
#include "../vibe_rx888_dsp.h"

#include <dlfcn.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

namespace vibedsp {
namespace gpufront {

#define GLOG(...) do { std::fprintf(stderr, "[gpu-front] "); std::fprintf(stderr, __VA_ARGS__); std::fputc('\n', stderr); } while (0)

// ── the Vulkan entry points we use, loaded by hand (no loader link) ─────────────────────────────────────────────────
#define VK_INSTANCE_FNS(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr)
#define VK_DEVICE_FNS(X) \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) \
    X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateShaderModule) X(vkCreateDescriptorSetLayout) \
    X(vkCreatePipelineLayout) X(vkCreateComputePipelines) X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) \
    X(vkUpdateDescriptorSets) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) \
    X(vkCmdDispatch) X(vkCmdPipelineBarrier) X(vkCmdCopyBuffer) X(vkCreateFence) X(vkResetFences) X(vkWaitForFences) \
    X(vkQueueSubmit)

struct Fns {
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance vkCreateInstance = nullptr;
    PFN_vkEnumerateInstanceVersion vkEnumerateInstanceVersion = nullptr;
#define X(n) PFN_##n n = nullptr;
    VK_INSTANCE_FNS(X) VK_DEVICE_FNS(X)
#undef X
};
static Fns vk;

// ── shared state ─────────────────────────────────────────────────────────────────────────────────────────────────
static std::atomic<bool> g_failed{false};
static std::once_flag g_initOnce;
static bool g_ready = false;
static VkInstance g_inst = VK_NULL_HANDLE;
static VkPhysicalDevice g_pd = VK_NULL_HANDLE;
static VkDevice g_dev = VK_NULL_HANDLE;
static VkQueue g_q = VK_NULL_HANDLE;
static uint32_t g_qf = 0;
static VkPhysicalDeviceProperties g_props{};
static VkPhysicalDeviceMemoryProperties g_mem{};
static bool g_uma = false;             // one memory both sides use (integrated GPU) → no copies
static bool g_splitAll = false;        // ★ VIBE_GPU_SPLIT=1: copies even on a shared-memory GPU (A/B: bulk copies vs snooped access)
static std::mutex g_qm;                // vkQueueSubmit on one queue from several threads must be serialised

static std::string stateFile(const char* name) {
    // ★ systemd's StateDirectory= sets $STATE_DIRECTORY (/var/lib/vibeserver); a hand-run server has none → no file
    const char* d = std::getenv("STATE_DIRECTORY");
    if (!d || !*d) return std::string();
    std::string s(d); const size_t c = s.find(':'); if (c != std::string::npos) s.resize(c);
    return s + "/" + name;
}
static bool fileExists(const std::string& p) { return !p.empty() && ::access(p.c_str(), F_OK) == 0; }

static bool envOn() {
    static const bool on = [] {
        if (const char* e = std::getenv("VIBE_GPU_FRONT")) return std::atoi(e) == 1;   // the env wins either way (0 = off)
        /* ★★ The owner's switch without a shell: /etc/vibeserver/gpu-front.off (or .on). Default: ON on x86-64, where a
         *  GPU is usually a real one (Intel/AMD integrated, or a discrete card); OFF on ARM until it is measured there
         *  (a Pi's V3D is not obviously faster than its CPU for this). */
        if (::access("/etc/vibeserver/gpu-front.off", F_OK) == 0) return false;
        if (::access("/etc/vibeserver/gpu-front.on", F_OK) == 0) return true;
#if defined(__x86_64__)
        return true;
#else
        return false;
#endif
    }();
    return on;
}
bool enabled() { return envOn() && !g_failed.load(std::memory_order_relaxed); }

void fail(const char* why) {
    bool was = false;
    if (!g_failed.compare_exchange_strong(was, true)) return;
    GLOG("FAILED (%s) — the CPU path from now on", why);
    const std::string f = stateFile("gpu-front.failed");
    if (!f.empty()) if (FILE* fp = std::fopen(f.c_str(), "w")) {
        const time_t t = ::time(nullptr); char ts[32]; std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        std::fprintf(fp, "%s %s\n", ts, why); std::fclose(fp);
    }
}

// ── pipelines ────────────────────────────────────────────────────────────────────────────────────────────────────
struct Pipe { VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE; VkPipeline p = VK_NULL_HANDLE; int nb = 0; };
static Pipe g_pS16, g_pR2c, g_pStats, g_pBhdb;
static VkShaderModule g_mF4a = VK_NULL_HANDLE, g_mF4b = VK_NULL_HANDLE;
static VkPipelineLayout g_plFft = VK_NULL_HANDLE; static VkDescriptorSetLayout g_dslFft = VK_NULL_HANDLE;
static constexpr uint32_t kPushBytes = 32;

static VkShaderModule module(const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes; ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    return vk.vkCreateShaderModule(g_dev, &ci, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}
static bool layout(int nb, VkDescriptorSetLayout& dsl, VkPipelineLayout& pl) {
    std::vector<VkDescriptorSetLayoutBinding> b((size_t)nb);
    for (int i = 0; i < nb; ++i) b[(size_t)i] = {(uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = (uint32_t)nb; dci.pBindings = b.data();
    if (vk.vkCreateDescriptorSetLayout(g_dev, &dci, nullptr, &dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, kPushBytes};
    VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1; pci.pSetLayouts = &dsl; pci.pushConstantRangeCount = 1; pci.pPushConstantRanges = &pr;
    return vk.vkCreatePipelineLayout(g_dev, &pci, nullptr, &pl) == VK_SUCCESS;
}
static VkPipeline pipeline(VkShaderModule m, VkPipelineLayout pl, const uint32_t* spec /* {local size, C}, or null */) {
    VkSpecializationMapEntry me[2] = {{0, 0, 4}, {1, 4, 4}};
    VkSpecializationInfo si{2, me, 8, spec};
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", spec ? &si : nullptr};
    ci.layout = pl;
    VkPipeline p = VK_NULL_HANDLE;
    return vk.vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
}
static bool simple(Pipe& P, const uint32_t* code, size_t bytes, int nb) {
    VkShaderModule m = module(code, bytes);
    if (!m || !layout(nb, P.dsl, P.pl)) return false;
    P.p = pipeline(m, P.pl, nullptr); P.nb = nb;
    return P.p != VK_NULL_HANDLE;
}

// ── device choice ────────────────────────────────────────────────────────────────────────────────────────────────
static const char* typeName(VkPhysicalDeviceType t) {
    switch (t) { case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated"; case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
                 case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual"; case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu"; default: return "other"; }
}
static std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }

static bool initVulkan() {
    const char* libs[] = {"libvulkan.so.1", "libvulkan.so"};
    void* lib = nullptr;
    for (const char* l : libs) if ((lib = ::dlopen(l, RTLD_NOW | RTLD_LOCAL))) break;
    if (!lib) { GLOG("no Vulkan loader (libvulkan.so.1) — the CPU path"); return false; }
    vk.vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)::dlsym(lib, "vkGetInstanceProcAddr");
    if (!vk.vkGetInstanceProcAddr) { GLOG("libvulkan has no vkGetInstanceProcAddr"); return false; }
    vk.vkCreateInstance = (PFN_vkCreateInstance)vk.vkGetInstanceProcAddr(nullptr, "vkCreateInstance");
    vk.vkEnumerateInstanceVersion = (PFN_vkEnumerateInstanceVersion)vk.vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion");
    uint32_t iv = VK_API_VERSION_1_0;
    if (!vk.vkCreateInstance || !vk.vkEnumerateInstanceVersion || vk.vkEnumerateInstanceVersion(&iv) != VK_SUCCESS || iv < VK_API_VERSION_1_1) {
        GLOG("Vulkan 1.1 not available — the CPU path"); return false;
    }
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "vibeserver"; ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    if (vk.vkCreateInstance(&ici, nullptr, &g_inst) != VK_SUCCESS) { GLOG("vkCreateInstance failed"); return false; }
#define X(n) vk.n = (PFN_##n)vk.vkGetInstanceProcAddr(g_inst, #n); if (!vk.n) { GLOG("missing %s", #n); return false; }
    VK_INSTANCE_FNS(X)
#undef X
    uint32_t n = 0; vk.vkEnumeratePhysicalDevices(g_inst, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n); if (n) vk.vkEnumeratePhysicalDevices(g_inst, &n, pds.data());
    /* ★ Which GPU: VIBE_GPU_DEVICE = part of its name ("intel", "nvidia"), or "integrated" / "discrete". Default: an
     *  integrated GPU first (it shares the CPU's memory — nothing to copy, and the lowest power), then a discrete one.
     *  Never the CPU (llvmpipe) — that is the CPU path with extra steps. */
    const char* want = std::getenv("VIBE_GPU_DEVICE");
    const std::string w = want ? lower(want) : std::string();
    int best = -1, bestScore = -1;
    for (uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceProperties p{}; vk.vkGetPhysicalDeviceProperties(pds[i], &p);
        uint32_t qn = 0; vk.vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn); vk.vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &qn, qs.data());
        bool compute = false; for (auto& q : qs) if (q.queueFlags & VK_QUEUE_COMPUTE_BIT) compute = true;
        const auto& L = p.limits;
        const bool fit = compute && p.apiVersion >= VK_API_VERSION_1_1 && L.maxComputeWorkGroupSize[0] >= 512
                      && L.maxComputeWorkGroupInvocations >= 512 && L.maxComputeSharedMemorySize >= 8192
                      && L.maxPushConstantsSize >= kPushBytes && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
        int score = !fit ? -1 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
        if (fit && !w.empty()) {
            const bool match = lower(p.deviceName).find(w) != std::string::npos || w == typeName(p.deviceType);
            score = match ? 10 : 0;
        }
        GLOG("device %u: %s (%s, Vulkan %u.%u)%s", i, p.deviceName, typeName(p.deviceType), VK_API_VERSION_MAJOR(p.apiVersion),
             VK_API_VERSION_MINOR(p.apiVersion), fit ? "" : " — not usable for this");
        if (score > bestScore) { bestScore = score; best = (int)i; }
    }
    if (best < 0 || bestScore <= 0) { GLOG("no usable GPU (%u Vulkan devices) — the CPU path", n); return false; }
    g_pd = pds[(size_t)best];
    vk.vkGetPhysicalDeviceProperties(g_pd, &g_props);
    vk.vkGetPhysicalDeviceMemoryProperties(g_pd, &g_mem);
    uint32_t qn = 0; vk.vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qs(qn); vk.vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qn, qs.data());
    // ★ a compute-only family if there is one (an NVIDIA "async compute" queue: never behind a display's graphics work)
    int qf = -1;
    for (uint32_t i = 0; i < qn; ++i) if ((qs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(qs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { qf = (int)i; break; }
    if (qf < 0) for (uint32_t i = 0; i < qn; ++i) if (qs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { qf = (int)i; break; }
    g_qf = (uint32_t)qf;
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = g_qf; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    if (vk.vkCreateDevice(g_pd, &dci, nullptr, &g_dev) != VK_SUCCESS) { GLOG("vkCreateDevice failed"); return false; }
#define X(n) vk.n = (PFN_##n)vk.vkGetDeviceProcAddr(g_dev, #n); if (!vk.n) { GLOG("missing %s", #n); return false; }
    VK_DEVICE_FNS(X)
#undef X
    vk.vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    // ★ UMA = a memory type that is device-local AND host-visible+coherent on the device's own (largest) heap
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; ++i) {
        const auto f = g_mem.memoryTypes[i].propertyFlags;
        const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if ((f & need) == need && g_props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) g_uma = true;
    }
    if (const char* e = std::getenv("VIBE_GPU_SPLIT")) g_splitAll = std::atoi(e) == 1;
    if (!simple(g_pS16, spv::s16f, sizeof spv::s16f, 2) || !simple(g_pR2c, spv::r2c, sizeof spv::r2c, 3)
        || !simple(g_pStats, spv::stats, sizeof spv::stats, 2) || !simple(g_pBhdb, spv::bhdb, sizeof spv::bhdb, 2)) {
        GLOG("pipeline creation failed"); return false;
    }
    g_mF4a = module(spv::f4a, sizeof spv::f4a); g_mF4b = module(spv::f4b, sizeof spv::f4b);
    if (!g_mF4a || !g_mF4b || !layout(3, g_dslFft, g_plFft)) { GLOG("FFT pipeline layout failed"); return false; }
    GLOG("ON: %s (%s, %s memory, driver %u.%u) — ingest + channelizer FFT + wide row on the GPU", g_props.deviceName,
         typeName(g_props.deviceType), g_uma ? "shared" : "own (copies over PCIe)", VK_API_VERSION_MAJOR(g_props.driverVersion),
         VK_API_VERSION_MINOR(g_props.driverVersion));
    return true;
}

static bool init() {
    if (!envOn() || g_failed.load()) return false;
    std::call_once(g_initOnce, [] {
        /* ★★★ A DRIVER THAT KILLS THE PROCESS WHILE STARTING must not become a restart loop: a marker is written before
         *  the first Vulkan call and removed once the device is up. Found at the next start = that start died in here. */
        const std::string mark = stateFile("gpu-front.probing");
        if (fileExists(mark)) {
            fail("the last start died while starting the GPU (gpu-front.probing found) — delete gpu-front.failed + restart to retry");
            ::unlink(mark.c_str());
            return;
        }
        if (!mark.empty()) if (FILE* fp = std::fopen(mark.c_str(), "w")) std::fclose(fp);
        const bool ok = initVulkan();
        if (!mark.empty()) ::unlink(mark.c_str());
        if (!ok) { fail("Vulkan start-up"); return; }
        g_ready = true;
        const std::string f = stateFile("gpu-front.failed"); if (!f.empty()) ::unlink(f.c_str());
    });
    return g_ready && !g_failed.load();
}

// ── buffers ──────────────────────────────────────────────────────────────────────────────────────────────────────
struct Buf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; void* p = nullptr; VkDeviceSize n = 0;
    void release() { if (b) vk.vkDestroyBuffer(g_dev, b, nullptr); if (m) vk.vkFreeMemory(g_dev, m, nullptr); b = VK_NULL_HANDLE; m = VK_NULL_HANDLE; p = nullptr; n = 0; } };

static int memType(uint32_t bits, VkMemoryPropertyFlags need, VkMemoryPropertyFlags prefer) {
    int any = -1;
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; ++i) {
        if (!(bits & (1u << i))) continue;
        const auto f = g_mem.memoryTypes[i].propertyFlags;
        if ((f & need) != need) continue;
        if ((f & prefer) == prefer) return (int)i;
        if (any < 0) any = (int)i;
    }
    return any;
}
/** host = the CPU maps it (coherent; cached if possible, device-local too on a shared-memory GPU); else VRAM only. */
static bool mkBuf(Buf& B, VkDeviceSize n, bool host) {
    B.release();
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = std::max<VkDeviceSize>(n, 16);
    ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk.vkCreateBuffer(g_dev, &ci, nullptr, &B.b) != VK_SUCCESS) return false;
    VkMemoryRequirements r{}; vk.vkGetBufferMemoryRequirements(g_dev, B.b, &r);
    const VkMemoryPropertyFlags need = host ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    const VkMemoryPropertyFlags prefer = host ? (need | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | (g_uma ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : 0)) : need;
    const int t = memType(r.memoryTypeBits, need, prefer);
    if (t < 0) { B.release(); return false; }
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size; ai.memoryTypeIndex = (uint32_t)t;
    if (vk.vkAllocateMemory(g_dev, &ai, nullptr, &B.m) != VK_SUCCESS) { B.m = VK_NULL_HANDLE; B.release(); return false; }
    if (vk.vkBindBufferMemory(g_dev, B.b, B.m, 0) != VK_SUCCESS) { B.release(); return false; }
    if (host && vk.vkMapMemory(g_dev, B.m, 0, VK_WHOLE_SIZE, 0, &B.p) != VK_SUCCESS) { B.release(); return false; }
    B.n = n;
    return true;
}
/** A buffer both sides use: one mapping on a shared-memory GPU; a mapped CPU copy + a VRAM copy on a discrete one. */
struct Dual {
    Buf h, d; bool split = false;
    /** cpuSide false = the GPU's own scratch: VRAM / un-snooped device memory, never mapped (faster on an integrated GPU
     *  too — CPU-coherent memory is snooped through the CPU's cache on every GPU access). forceSplit = a CPU copy AND a
     *  device copy even on a shared-memory GPU (data uploaded once, read often: the twiddles, the taps). */
    bool make(VkDeviceSize n, bool cpuSide = true, bool forceSplit = false) {
        split = !g_uma || !cpuSide || forceSplit || g_splitAll;
        if (!split) return mkBuf(h, n, true);
        return (!cpuSide || mkBuf(h, n, true)) && mkBuf(d, n, false);
    }
    VkBuffer gpu() const { return split ? d.b : h.b; }
    void* cpu() const { return h.p; }
    void release() { h.release(); d.release(); }
};

// ── one submission context per user (each used from one thread) ─────────────────────────────────────────────────
static double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/* ★★★ 12-19 THE GPU MUST KEEP UP, OR STEP ASIDE (the Lenovo's first live run: the Iris Xe, ingest + FFT on one engine at
 *  a low clock, kept the B210's DSP thread waiting ~117 % of real time — "IQ overrun", ~30 % of the IQ dropped). Each
 *  stage watches the share of real time its thread spends waiting on the GPU in 10-s windows: over kBusyMax two windows
 *  running = this GPU is too slow for this radio → fail() → the CPU path (the channelizer brings its workers back). */
constexpr double kBusyMax = 0.60;
struct Meter {
    const char* name; int n = 0; double wallMs = 0, wallMax = 0, t0 = 0;
    double wWall = 0, wT0 = 0; int wOver = 0;
    void add(double wall) {
        ++n; wallMs += wall; wallMax = std::max(wallMax, wall);
        const double now = nowMs() / 1e3;
        if (t0 == 0) t0 = now;
        if (wT0 == 0) wT0 = now;
        wWall += wall;
        if (now - wT0 >= 10.0) {
            const double busy = wWall / 1e3 / (now - wT0);
            wOver = busy > kBusyMax ? wOver + 1 : 0;
            if (wOver >= 2) {
                char m[128]; std::snprintf(m, sizeof m, "%s: waiting on the GPU %.0f %% of real time (over %.0f %% twice) — too slow for this radio",
                                           name, 100.0 * busy, 100.0 * kBusyMax);
                fail(m);
            }
            wWall = 0; wT0 = now;
        }
        if (now - t0 >= 60.0) {
            GLOG("%s: %d submissions in %.0f s, submit→done mean %.2f ms max %.2f ms (%.1f %% of the time waiting on the GPU)",
                 name, n, now - t0, wallMs / n, wallMax, 100.0 * wallMs / 1e3 / (now - t0));
            n = 0; wallMs = wallMax = 0; t0 = now;
        }
    }
};

class Ctx {
public:
    bool setup(int nSets) {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pci.queueFamilyIndex = g_qf;
        if (vk.vkCreateCommandPool(g_dev, &pci, nullptr, &pool_) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool_; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
        if (vk.vkAllocateCommandBuffers(g_dev, &ai, &cb_) != VK_SUCCESS) return false;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vk.vkCreateFence(g_dev, &fci, nullptr, &fence_) != VK_SUCCESS) return false;
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (uint32_t)(nSets * 4)};
        VkDescriptorPoolCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dci.maxSets = (uint32_t)nSets; dci.poolSizeCount = 1; dci.pPoolSizes = &ps;
        return vk.vkCreateDescriptorPool(g_dev, &dci, nullptr, &dpool_) == VK_SUCCESS;
    }
    VkDescriptorSet set(VkDescriptorSetLayout l) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = dpool_; ai.descriptorSetCount = 1; ai.pSetLayouts = &l;
        VkDescriptorSet s = VK_NULL_HANDLE;
        return vk.vkAllocateDescriptorSets(g_dev, &ai, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
    }
    static void bind(VkDescriptorSet s, std::initializer_list<VkBuffer> bufs) {
        std::vector<VkDescriptorBufferInfo> bi; std::vector<VkWriteDescriptorSet> w;
        bi.reserve(bufs.size()); w.reserve(bufs.size());
        uint32_t i = 0;
        for (VkBuffer b : bufs) {
            bi.push_back({b, 0, VK_WHOLE_SIZE});
            VkWriteDescriptorSet x{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            x.dstSet = s; x.dstBinding = i++; x.descriptorCount = 1; x.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; x.pBufferInfo = &bi.back();
            w.push_back(x);
        }
        vk.vkUpdateDescriptorSets(g_dev, (uint32_t)w.size(), w.data(), 0, nullptr);
    }
    VkCommandBuffer begin() {
        vk.vkResetCommandBuffer(cb_, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk.vkBeginCommandBuffer(cb_, &bi);
        return cb_;
    }
    void dispatch(const Pipe& P, VkPipelineLayout pl, VkPipeline p, VkDescriptorSet s, const void* push, uint32_t pushBytes,
                  uint32_t gx, uint32_t gy = 1) {
        (void)P;
        vk.vkCmdBindPipeline(cb_, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        vk.vkCmdBindDescriptorSets(cb_, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &s, 0, nullptr);
        if (pushBytes) vk.vkCmdPushConstants(cb_, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes, push);
        vk.vkCmdDispatch(cb_, gx, gy, 1);
    }
    /** a full memory barrier between two steps (compute/transfer → compute/transfer/host) */
    void barrier() {
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
        vk.vkCmdPipelineBarrier(cb_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                                0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    void up(const Dual& D, VkDeviceSize bytes) { if (D.split && bytes) { VkBufferCopy c{0, 0, bytes}; vk.vkCmdCopyBuffer(cb_, D.h.b, D.d.b, 1, &c); } }
    void down(const Dual& D, VkDeviceSize bytes) { if (D.split && bytes) { VkBufferCopy c{0, 0, bytes}; vk.vkCmdCopyBuffer(cb_, D.d.b, D.h.b, 1, &c); } }
    /** End, submit, block (no spin) until done. Same rules as the Metal path: late = a strike; hung / error / 5 strikes a
     *  minute = fail(). false = failed. */
    bool submitWait(const char* what, Meter& m) {
        const double t0 = nowMs();
        return submit(what) && wait(what, m, t0);
    }
    /** End and submit — returns at once (★★★ 12-19 the pipelined FFT); wait() later. */
    bool submit(const char* what) {
        vk.vkEndCommandBuffer(cb_);
        vk.vkResetFences(g_dev, 1, &fence_);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cb_;
        VkResult r;
        { std::lock_guard<std::mutex> lk(g_qm); r = vk.vkQueueSubmit(g_q, 1, &si, fence_); }
        if (r != VK_SUCCESS) { char e[96]; std::snprintf(e, sizeof e, "%s: vkQueueSubmit error %d", what, (int)r); fail(e); return false; }
        return true;
    }
    /** Block (no spin) until the last submit() is done; the meter counts from `t0` (the time this thread began waiting). */
    bool wait(const char* what, Meter& m, double t0) {
        VkResult r = vk.vkWaitForFences(g_dev, 1, &fence_, VK_TRUE, (uint64_t)kTimeoutMs * 1000000ull);
        if (r == VK_TIMEOUT) {
            r = vk.vkWaitForFences(g_dev, 1, &fence_, VK_TRUE, (uint64_t)kHangMs * 1000000ull);
            if (r == VK_TIMEOUT) { char e[96]; std::snprintf(e, sizeof e, "%s: not done in %d ms (hung)", what, kTimeoutMs + kHangMs); fail(e); return false; }
            static std::mutex sm; static double first = 0; static int strikes = 0;
            std::lock_guard<std::mutex> lk(sm);
            const double t = nowMs() / 1e3;
            if (strikes == 0 || t - first > 60.0) { first = t; strikes = 0; }
            ++strikes;
            GLOG("%s: a submission took over %d ms — late %d of %d allowed in a minute, the GPU stays on", what, kTimeoutMs, strikes, kStrikes);
            if (strikes >= kStrikes) { char e[96]; std::snprintf(e, sizeof e, "%s: %d submissions over %d ms inside a minute", what, strikes, kTimeoutMs); fail(e); return false; }
        }
        if (r != VK_SUCCESS) { char e[96]; std::snprintf(e, sizeof e, "%s: wait error %d (device lost?)", what, (int)r); fail(e); return false; }
        m.add(nowMs() - t0);
        return true;
    }
private:
    VkCommandPool pool_ = VK_NULL_HANDLE; VkCommandBuffer cb_ = VK_NULL_HANDLE; VkFence fence_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_ = VK_NULL_HANDLE;
};

// ── S16: the USRP's ingest ───────────────────────────────────────────────────────────────────────────────────────
struct S16P { uint32_t n; };
class S16Impl : public S16 {
public:
    bool setup() { return ctx_.setup(1) && (set_ = ctx_.set(g_pS16.dsl)) != VK_NULL_HANDLE; }
    int process(const int16_t* in, int n, const float** out) override {
        if (n <= 0) return 0;
        if (g_failed.load(std::memory_order_relaxed)) return -1;
        if (n > cap_ && !grow(n)) { fail("S16 buffer"); return -1; }
        std::memcpy(in_.cpu(), in, (size_t)n * 4);
        VkCommandBuffer cb = ctx_.begin(); (void)cb;
        ctx_.up(in_, (VkDeviceSize)n * 4); if (in_.split) ctx_.barrier();
        S16P p{(uint32_t)n};
        ctx_.dispatch(g_pS16, g_pS16.pl, g_pS16.p, set_, &p, sizeof p, (uint32_t)((n + 255) / 256));
        ctx_.barrier();
        ctx_.down(out_, (VkDeviceSize)n * 8); if (out_.split) ctx_.barrier();
        if (!ctx_.submitWait("usrp ingest", meter_)) return -1;
        const float* o = (const float*)out_.cpu();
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
        cap_ = n + n / 4;
        if (!in_.make((VkDeviceSize)cap_ * 4) || !out_.make((VkDeviceSize)cap_ * 8)) return false;
        Ctx::bind(set_, {in_.gpu(), out_.gpu()});
        return true;
    }
    Ctx ctx_; VkDescriptorSet set_ = VK_NULL_HANDLE;
    int cap_ = 0; bool checked_ = false;
    Dual in_, out_;
    Meter meter_{"usrp ingest"};
};
std::unique_ptr<S16> makeS16() {
    /* ★★ 12-19 NOT ON LINUX unless asked (VIBE_GPU_S16=1): int16 → float is ~0.15 ms of CPU per 5-ms hand-off (≈3 % of a
     *  core), but on the Lenovo's Iris Xe it was a 1.1–1.3 ms submission on the same engine as the FFTs, delaying them —
     *  measured cost far above its saving. The Metal path keeps it (Apple's unified memory makes it free there). */
    { const char* e = std::getenv("VIBE_GPU_S16"); if (!(e && std::atoi(e) == 1)) return nullptr; }
    if (!init()) return nullptr;
    std::unique_ptr<S16Impl> r(new S16Impl);
    if (!r->setup()) { fail("S16 setup"); return nullptr; }
    return r;
}

// ── R2C: the RX888 half-band ─────────────────────────────────────────────────────────────────────────────────────
struct R2CP { uint32_t nOut, L, D, hist, pair0par, rnd; };
struct StP { uint32_t nPairs, hist, rnd, per; };
struct Part { int32_t sum; uint32_t sqlo, sqhi, clips; int32_t peak; uint32_t pad; };
static_assert(sizeof(Part) == 24, "Part layout must match stats.comp");

class R2CImpl : public R2C {
public:
    bool setup() {
        std::vector<float> g = vibe::rx888dsp::designHalfband(vibe::rx888dsp::kTaps, vibe::rx888dsp::kBeta);
        L_ = (int)g.size();
        const int taps = 2 * L_ - 1, M = (taps - 1) / 2;
        D_ = (M + 1) / 2;
        if (L_ - 1 > kHist) return false;
        if (!ctx_.setup(2)) return false;
        sR_ = ctx_.set(g_pR2c.dsl); sS_ = ctx_.set(g_pStats.dsl);
        if (!sR_ || !sS_ || !g_.make((VkDeviceSize)g.size() * 4, true, true)) return false;
        std::memcpy(g_.cpu(), g.data(), g.size() * 4);
        if (g_.split) { ctx_.begin(); ctx_.up(g_, (VkDeviceSize)g.size() * 4); ctx_.barrier(); if (!ctx_.submitWait("half-band taps", meter_)) return false; }
        return grow(262144 / 2 + 8);
    }
    int process(const int16_t* in, int n, bool rnd, const float** out, vibe::rx888dsp::Stats& st) override {
        if (n <= 0) return 0;
        if (g_failed.load(std::memory_order_relaxed)) return -1;
        const int c = n + (haveCarry_ ? 1 : 0);
        const int np = c / 2;
        if (np > cap_ && !grow(np)) { fail("R2C buffer"); return -1; }
        int16_t* r = (int16_t*)raw_.cpu();
        int16_t* dst = r + 2 * kHist;
        if (haveCarry_) { *dst++ = carry_; }
        std::memcpy(dst, in, (size_t)(c - (haveCarry_ ? 1 : 0)) * 2);
        haveCarry_ = (c & 1) != 0;
        if (haveCarry_) carry_ = r[2 * kHist + c - 1];
        if (np == 0) return 0;
        const int per = 64, nT = (np + per - 1) / per;
        ctx_.begin();
        ctx_.up(raw_, (VkDeviceSize)(kHist + np) * 4); if (raw_.split) ctx_.barrier();
        R2CP rp{(uint32_t)np, (uint32_t)L_, (uint32_t)D_, (uint32_t)kHist, (uint32_t)((pair_ - kHist) & 1), rnd ? 1u : 0u};
        ctx_.dispatch(g_pR2c, g_pR2c.pl, g_pR2c.p, sR_, &rp, sizeof rp, (uint32_t)((np + 255) / 256));
        StP sp{(uint32_t)np, (uint32_t)kHist, rnd ? 1u : 0u, (uint32_t)per};
        ctx_.dispatch(g_pStats, g_pStats.pl, g_pStats.p, sS_, &sp, sizeof sp, (uint32_t)((nT + 63) / 64));
        ctx_.barrier();
        ctx_.down(out_, (VkDeviceSize)np * 8); ctx_.down(part_, (VkDeviceSize)nT * sizeof(Part));
        if (out_.split) ctx_.barrier();
        if (!ctx_.submitWait("half-band", meter_)) return -1;
        const Part* pp = (const Part*)part_.cpu();
        int pk = st.peak; uint64_t cl = 0, sq = 0; int64_t sm = 0;
        for (int t = 0; t < nT; ++t) { cl += pp[t].clips; sq += ((uint64_t)pp[t].sqhi << 32) | pp[t].sqlo; sm += pp[t].sum; pk = std::max(pk, (int)pp[t].peak); }
        st.peak = pk; st.clips += cl; st.samples += (uint64_t)np * 2; st.sum += sm; st.sumSq += sq;
        std::memmove(r, r + 2 * np, (size_t)kHist * 4);   // the last kHist pairs become the next call's history
        pair_ += (uint64_t)np;
        *out = (const float*)out_.cpu();
        return np;
    }
private:
    static constexpr int kHist = 128;   // pairs of int16 history (≥ L − 1 = 107)
    bool grow(int np) {
        // ★ keep the history across a grow (the Metal path zeroed it — only ever at the first call there)
        std::vector<int16_t> keep;
        if (raw_.cpu()) keep.assign((int16_t*)raw_.cpu(), (int16_t*)raw_.cpu() + 2 * kHist);
        cap_ = np;
        if (!raw_.make((VkDeviceSize)(kHist + np + 1) * 4) || !out_.make((VkDeviceSize)np * 8)
            || !part_.make((VkDeviceSize)((np + 63) / 64) * sizeof(Part))) return false;
        std::memset(raw_.cpu(), 0, (size_t)(kHist + np + 1) * 4);
        if (!keep.empty()) std::memcpy(raw_.cpu(), keep.data(), keep.size() * 2);
        Ctx::bind(sR_, {raw_.gpu(), g_.gpu(), out_.gpu()});
        Ctx::bind(sS_, {raw_.gpu(), part_.gpu()});
        return true;
    }
    Ctx ctx_; VkDescriptorSet sR_ = VK_NULL_HANDLE, sS_ = VK_NULL_HANDLE;
    int L_ = 0, D_ = 0, cap_ = 0;
    uint64_t pair_ = 0;
    bool haveCarry_ = false; int16_t carry_ = 0;
    Dual g_, raw_, out_, part_;
    Meter meter_{"half-band"};
};
std::unique_ptr<R2C> makeR2C() {
    if (!init()) return nullptr;
    std::unique_ptr<R2CImpl> r(new R2CImpl);
    if (!r->setup()) { fail("R2C setup"); return nullptr; }
    return r;
}

// ── the channelizer's batch forward FFT (+ the wide row's dB) ───────────────────────────────────────────────────
struct F4P { uint32_t N, N1, N2, log1, log2, hop, B; };
struct BhP { uint32_t N, B; float scale, cal; };

class BatchFftImpl : public Channelizer::BatchFft {
public:
    bool setup(int N) {
        N_ = N; int lg = 0; while ((1 << lg) < N) ++lg;
        if ((1 << lg) != N || lg < 10 || lg > 20) return false;
        lg1_ = lg / 2; lg2_ = lg - lg1_;
        // ★★ C columns (rows) a workgroup: C·R ≤ 1024 (the shared array), ≤ 8 (a 64-byte line), threads C·R/2 ≤ 512
        const uint32_t N1 = 1u << lg1_, N2 = 1u << lg2_;
        cA_ = std::max(1u, std::min(8u, 1024u / N1)); cB_ = std::max(1u, std::min(8u, 1024u / N2));
        if (N2 % cA_ || N1 % cB_) return false;
        const uint32_t sa[2] = {cA_ * N1 / 2, cA_}, sb[2] = {cB_ * N2 / 2, cB_};
        pA_ = pipeline(g_mF4a, g_plFft, sa); pB_ = pipeline(g_mF4b, g_plFft, sb);
        if (!pA_ || !pB_) return false;
        for (Slot& S : slot_) {
            if (!S.ctx.setup(3)) return false;
            S.sA = S.ctx.set(g_dslFft); S.sB = S.ctx.set(g_dslFft); S.sD = S.ctx.set(g_pBhdb.dsl);
            if (!S.sA || !S.sB || !S.sD) return false;
        }
        std::vector<float> tw((size_t)2 * N);
        for (int j = 0; j < N; ++j) { const double a = -2.0 * M_PI * j / N; tw[2 * j] = (float)std::cos(a); tw[2 * j + 1] = (float)std::sin(a); }
        if (!tw_.make((VkDeviceSize)tw.size() * 4, true, true)) return false;
        std::memcpy(tw_.cpu(), tw.data(), tw.size() * 4);
        Slot& S0 = slot_[0];
        S0.ctx.begin(); S0.ctx.up(tw_, (VkDeviceSize)tw.size() * 4); S0.ctx.barrier();
        if (!S0.ctx.submitWait("FFT twiddles", meter_)) return false;
        return probe();
    }
    double msPerBlock() const override { return msPerBlock_; }

    /* ★★★ 12-19 pipelined unless VIBE_GPU_PIPELINE=0 (the synchronous run() stays for the DAB bank and the probe) */
    bool pipelined() const override { static const bool on = [] { const char* e = std::getenv("VIBE_GPU_PIPELINE"); return !(e && e[0] == '0'); }(); return on; }

    cf32* lin(size_t samples) override {
        if (g_failed.load(std::memory_order_relaxed)) return nullptr;
        Slot& S = slot_[cur_];
        if (S.busy && !finish(S)) return nullptr;   // ★ never happens in the channelizer's order; safe if it does
        if (samples > S.linCap) {
            S.linCap = samples + samples / 4;
            if (!S.lin.make((VkDeviceSize)S.linCap * 8)) { fail("FFT input buffer"); return nullptr; }
            rebind(S);
        }
        return (cf32*)S.lin.cpu();
    }
    /** the synchronous form (the DAB bank, the probe): submit lin()'s slot and wait for it */
    const cf32* run(int n, int hop, int k) override {
        const int me = cur_;
        if (!submit(n, hop, k)) return nullptr;
        Slot& S = slot_[me];
        if (!finish(S)) return nullptr;
        S.taken = true;
        dbValid_ = S.dbOn; dbSlot_ = me;
        return (const cf32*)S.spec.cpu();
    }
    bool submit(int n, int hop, int k) override {
        Slot& S = slot_[cur_];
        if (g_failed.load(std::memory_order_relaxed) || n != N_ || k <= 0 || !S.lin.cpu() || S.busy) return false;
        const size_t used = (size_t)(k - 1) * (size_t)hop + (size_t)n;
        if (used > S.linCap) return false;
        if (k > S.kCap) {
            S.kCap = k;
            if (!S.tmp.make((VkDeviceSize)k * N_ * 8, false) || !S.spec.make((VkDeviceSize)k * N_ * 8)) { fail("FFT buffers"); return false; }
            S.dbOk = S.db.make((VkDeviceSize)k * N_ * 4);   // false = the CPU draws the row
            rebind(S);
        }
        const uint32_t N1 = 1u << lg1_, N2 = 1u << lg2_;
        S.ctx.begin();
        S.ctx.up(S.lin, (VkDeviceSize)used * 8); if (S.lin.split) S.ctx.barrier();
        F4P fp{(uint32_t)N_, N1, N2, (uint32_t)lg1_, (uint32_t)lg2_, (uint32_t)hop, (uint32_t)k};
        S.ctx.dispatch(g_pBhdb, g_plFft, pA_, S.sA, &fp, sizeof fp, N2 / cA_, (uint32_t)k);
        S.ctx.barrier();
        S.ctx.dispatch(g_pBhdb, g_plFft, pB_, S.sB, &fp, sizeof fp, N1 / cB_, (uint32_t)k);
        S.ctx.barrier();
        S.dbOn = dbOn_ && S.dbOk;
        if (S.dbOn) {
            BhP bp{(uint32_t)N_, (uint32_t)k, dbScale_, dbCal_};
            S.ctx.dispatch(g_pBhdb, g_pBhdb.pl, g_pBhdb.p, S.sD, &bp, sizeof bp, (uint32_t)((N_ + 255) / 256), (uint32_t)k);
            S.ctx.barrier();
        }
        S.ctx.down(S.spec, (VkDeviceSize)k * N_ * 8);
        if (S.dbOn) S.ctx.down(S.db, (VkDeviceSize)k * N_ * 4);
        if (S.spec.split) S.ctx.barrier();
        if (!S.ctx.submit("forward FFT")) return false;
        S.busy = true; S.k = k; S.taken = false;
        dbValid_ = false;
        prev_ = cur_; cur_ ^= 1; ++submitted_;
        return true;
    }
    const cf32* collect(int& k, const float*& db) override {
        k = 0; db = nullptr;
        if (submitted_ < 2) return nullptr;       // the first submission: nothing earlier to hand back yet
        Slot& S = slot_[cur_];                     // = the one before the last submit (two slots alternate)
        if (S.taken) return nullptr;
        k = S.k;
        if (!finish(S)) return nullptr;
        S.taken = true;
        db = S.dbOn ? (const float*)S.db.cpu() : nullptr;
        return (const cf32*)S.spec.cpu();
    }
    void setRowDb(bool on, float scale, float calDb) override { dbOn_ = on; dbScale_ = scale; dbCal_ = calDb; }
    const float* rowDb() const override { return dbValid_ ? (const float*)slot_[dbSlot_].db.cpu() : nullptr; }
private:
    struct Slot {
        Ctx ctx; VkDescriptorSet sA = VK_NULL_HANDLE, sB = VK_NULL_HANDLE, sD = VK_NULL_HANDLE;
        Dual lin, tmp, spec, db;
        size_t linCap = 0; int kCap = 0, k = 0;
        bool busy = false, taken = true, dbOk = false, dbOn = false, checked = false;
    };
    /** wait for a slot's submission (the meter counts only the time this thread is held up) + the first-use self-check */
    bool finish(Slot& S) {
        if (!S.busy) return true;
        if (!S.ctx.wait("forward FFT", meter_, nowMs())) return false;
        S.busy = false;
        if (!S.checked && !selfCheck(S, (const cf32*)S.lin.cpu(), (const cf32*)S.spec.cpu())) return false;
        return true;
    }
    /** ★★ 12-19 THE PROBE: 16 blocks (hop N·3/4) with the wide row on, 2 warm-up + 6 timed submissions → ms a block. The
     *  Lenovo's Iris Xe at 56 MS/s (B210): the live cost was ~74 % of real time — dropped IQ for the 20 s the watchdog
     *  took; with this the server never starts a GPU that cannot keep up (local_sdr_shim compares it with its rate). */
    bool probe() {
        const int k = 16, hop = N_ - N_ / 4;
        const bool db = dbOn_; dbOn_ = true;
        for (Slot& S : slot_) S.checked = true;
        double best = 1e9; bool ok = true;
        for (int r = 0; r < 8 && ok; ++r) {
            cf32* l = lin((size_t)(k - 1) * hop + N_);
            if (!l) { ok = false; break; }
            for (size_t i = 0; i < (size_t)(k - 1) * hop + N_; ++i) l[i] = cf32((float)(i % 97) * 1e-3f, (float)(i % 31) * 1e-3f);
            const double t0 = nowMs();
            if (!run(N_, hop, k)) ok = false;
            else if (r >= 2) best = std::min(best, nowMs() - t0);
        }
        dbOn_ = db; dbValid_ = false;
        for (Slot& S : slot_) { S.checked = false; S.taken = true; }
        submitted_ = 0;
        if (!ok) return false;
        msPerBlock_ = best / k;
        GLOG("forward FFT %d: %.3f ms a block on this GPU (%.0f blocks a second at most)%s", N_, msPerBlock_, 1000.0 / msPerBlock_,
             pipelined() ? ", pipelined" : "");
        return true;
    }
    void rebind(Slot& S) {
        if (S.lin.gpu() && S.tmp.gpu()) Ctx::bind(S.sA, {S.lin.gpu(), S.tmp.gpu(), tw_.gpu()});
        if (S.tmp.gpu() && S.spec.gpu()) Ctx::bind(S.sB, {S.tmp.gpu(), S.spec.gpu(), tw_.gpu()});
        if (S.spec.gpu() && S.dbOk) Ctx::bind(S.sD, {S.spec.gpu(), S.db.gpu()});
    }
    /** ★ once a slot: block 0's spectrum against a direct DFT (double precision) at probe bins — a wrong GPU is never used */
    bool selfCheck(Slot& S, const cf32* x, const cf32* X) {
        double e = 0; for (int i = 0; i < N_; ++i) e += (double)std::norm(std::complex<double>(x[i].real(), x[i].imag()));
        if (e <= 0) return true;   // silence proves nothing — check the next one
        S.checked = true;
        const int probes[] = {0, 1, 7, N_ / 3, N_ / 2, N_ - 1};
        double worst = 0;
        for (int k : probes) {
            std::complex<double> acc(0, 0);
            for (int i = 0; i < N_; ++i) {
                const double a = -2.0 * M_PI * (double)(((int64_t)k * i) % N_) / N_;
                acc += std::complex<double>(x[i].real(), x[i].imag()) * std::complex<double>(std::cos(a), std::sin(a));
            }
            const std::complex<double> g(X[k].real(), X[k].imag());
            worst = std::max(worst, std::norm(g - acc));
        }
        // relative to the block's mean bin energy (Parseval: Σ|X|² = N·Σ|x|², so a bin averages Σ|x|²)
        const double rel = 10.0 * std::log10(worst / e + 1e-300);
        if (rel > -60.0) { char m[96]; std::snprintf(m, sizeof m, "FFT self-check (GPU ≠ CPU by %.1f dB)", rel); fail(m); return false; }
        GLOG("forward FFT %d: self-check against a direct DFT %.0f dB (pass)", N_, rel);
        return true;
    }
    int N_ = 0, lg1_ = 0, lg2_ = 0;
    uint32_t cA_ = 1, cB_ = 1;
    VkPipeline pA_ = VK_NULL_HANDLE, pB_ = VK_NULL_HANDLE;
    Slot slot_[2];
    int cur_ = 0, prev_ = 0, dbSlot_ = 0; uint64_t submitted_ = 0;
    Dual tw_;
    bool dbOn_ = false, dbValid_ = false;
    float dbScale_ = 1.0f, dbCal_ = 0.0f;
    double msPerBlock_ = 0.0;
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

#endif  // VIBE_GPU_FRONT_BUILD && !__APPLE__
