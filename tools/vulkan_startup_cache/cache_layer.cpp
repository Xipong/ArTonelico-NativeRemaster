// Private qualification only. Documented Vulkan explicit layer interface v2.
#define VK_NO_PROTOTYPES
#include <vulkan/vk_layer.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#define LAYER_EXPORT extern "C" // explicit PE export in cache_layer.def
#else
#include <unistd.h>
#define LAYER_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t BlobMax = 32 * 1024 * 1024;
constexpr size_t WriteMax = 256 * 1024 * 1024;
constexpr unsigned CaptureMax = 192;
constexpr unsigned TraceMax = 128;
constexpr size_t PathMax = 960;
enum class Mode { Pass, Capture, Replay };
struct InstanceState {
    void* key = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    uint32_t api = VK_API_VERSION_1_0;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_GetPhysicalDeviceProcAddr gpdpa = nullptr;
    InstanceState* next = nullptr;
};
struct DeviceState {
    VkDevice device = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkCreateGraphicsPipelines graphics = nullptr;
    PFN_vkCreateComputePipelines compute = nullptr;
    PFN_vkCreateShaderModule shader = nullptr;
    PFN_vkDestroyPipelineCache destroy_cache = nullptr;
    PFN_vkGetPipelineCacheData get_cache = nullptr;
    VkPhysicalDeviceProperties props{};
    VkPipelineCache cache = VK_NULL_HANDLE;
    Mode mode = Mode::Pass;
    bool trace = false;
    bool capture_claim = false;
    char path[PathMax]{};
    // Capture-only lock. Replay uses the driver's internally synchronized cache.
    std::mutex capture_lock;
    size_t written_bytes = 0;
    unsigned checkpoints = 0;
    std::atomic<unsigned> events{0}, injected{0}, explicit_cache{0};
    DeviceState* next = nullptr;
};
std::mutex state_lock;
std::atomic<bool> capture_owned{false};
InstanceState* instances = nullptr;
DeviceState* devices = nullptr;

// The loader/layer dispatch key is the first pointer in dispatchable handles.
// VkPhysicalDevice and VkInstance from the same loader chain use the same key.
void* dispatch_key(const void* handle) {
    void* key = nullptr;
    if (handle) std::memcpy(&key, handle, sizeof(key));
    return key;
}
InstanceState* instance_for(const void* handle) {
    const auto key = dispatch_key(handle);
    std::lock_guard lock(state_lock);
    for (auto s = instances; s; s = s->next) if (s->key == key) return s;
    return nullptr;
}
DeviceState* device_for(VkDevice device) {
    std::lock_guard lock(state_lock);
    for (auto s = devices; s; s = s->next) if (s->device == device) return s;
    return nullptr;
}

template<class T, class Chain> T* link_info(const Chain* top, VkStructureType type) {
    for (auto p = static_cast<const VkBaseInStructure*>(top->pNext); p; p = p->pNext) {
        if (p->sType == type) {
            auto x = reinterpret_cast<T*>(const_cast<VkBaseInStructure*>(p));
            if (x->function == VK_LAYER_LINK_INFO) return x;
        }
    }
    return nullptr;
}
uint32_t le32(const unsigned char* b) {
    return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
}
bool valid_header(const DeviceState& s, const unsigned char* b, size_t n) {
    return n >= 32 && le32(b) == 32 && le32(b+4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
        le32(b+8) == s.props.vendorID && le32(b+12) == s.props.deviceID &&
        std::memcmp(b+16, s.props.pipelineCacheUUID, VK_UUID_SIZE) == 0;
}
bool absolute_private_base(const char* p) {
    if (!p || !*p || std::strlen(p) > PathMax - 160) return false;
#ifdef _WIN32
    const auto n = std::strlen(p);
    if (!((n >= 3 && p[1] == ':' && (p[2] == '/' || p[2] == '\\')) ||
        (n >= 3 && p[0] == '\\' && p[1] == '\\'))) return false;
#else
    if (*p != '/') return false;
#endif
    // Fixture uses a short ASCII path; do not reinterpret wide/locale-dependent input.
    for (; *p; ++p) if (static_cast<unsigned char>(*p) < 32 || static_cast<unsigned char>(*p) > 126) return false;
    return true;
}
#ifdef _WIN32
// Private installer-owned Vulkan cache envelope. The ICD never sees this
// wrapper. Refuse both oversize expansions and mismatched output lengths;
// vendor/device/UUID binding is still verified on the unpacked Vulkan header.
std::unique_ptr<unsigned char[]> unpack_blob(unsigned char* bytes, size_t n, size_t& out_size) {
    if (n <= 12 || std::memcmp(bytes, "AT1VKCZ1", 8) != 0) return {};
    const auto expected = le32(bytes + 8);
    if (expected < 32 || expected > BlobMax) return {};
    std::unique_ptr<unsigned char[]> output(new (std::nothrow) unsigned char[expected]);
    if (!output) return {};
    DECOMPRESSOR_HANDLE handle = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &handle)) return {};
    SIZE_T actual = 0;
    const auto ok = Decompress(handle, bytes + 12, n - 12, output.get(), expected, &actual);
    CloseDecompressor(handle);
    if (!ok || actual != expected) return {};
    out_size = actual;
    return output;
}
#endif
unsigned char* read_blob(const DeviceState& s, size_t& size) {
    const auto read_begin = Clock::now();
    FILE* f = std::fopen(s.path, "rb");
    if (!f) { std::fprintf(stderr, "[at1-vk-cache] replay-no-file %s\n", s.path); return nullptr; }
    std::unique_ptr<unsigned char[]> b;
    size_t nread = 0;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        const long n = std::ftell(f);
        if (n >= 32 && static_cast<size_t>(n) <= BlobMax && std::fseek(f, 0, SEEK_SET) == 0) {
            b.reset(new (std::nothrow) unsigned char[n]);
            if (b && std::fread(b.get(), 1, n, f) == static_cast<size_t>(n)) nread = n;
        }
    }
    std::fclose(f);
    const auto read_us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-read_begin).count();
    const auto file_size = nread;
#ifdef _WIN32
    if (nread >= 32 && std::memcmp(b.get(), "AT1VKCZ1", 8) == 0) {
        size_t expanded = 0;
        auto unpacked = unpack_blob(b.get(), nread, expanded);
        b = std::move(unpacked);
        nread = expanded;
    }
#endif
    if (!nread || !valid_header(s, b.get(), nread)) {
        std::fprintf(stderr, "[at1-vk-cache] replay-rejected size/header/I/O %s\n", s.path);
        return nullptr;
    }
    size = nread;
    std::fprintf(stderr, "[at1-vk-cache] replay-read file_bytes=%zu unpacked_bytes=%zu read_us=%lld\n",
        file_size, size, static_cast<long long>(read_us));
    return b.release();
}
void make_cache(DeviceState& s, const InstanceState& inst, VkPhysicalDevice physical) {
    const char* m = std::getenv("AT1_VK_CACHE_MODE");
    const char* t = std::getenv("AT1_VK_CACHE_TRACE");
    s.trace = t && std::strcmp(t, "1") == 0;
    if (m && std::strcmp(m, "capture") == 0) s.mode = Mode::Capture;
    else if (m && std::strcmp(m, "replay") == 0) s.mode = Mode::Replay;
    const auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(inst.gipa(inst.instance, "vkGetPhysicalDeviceProperties"));
    if (!props) return;
    props(physical, &s.props);
    unsigned driver = 0;
    if (inst.api >= VK_API_VERSION_1_1 && s.props.apiVersion >= VK_API_VERSION_1_2) {
        const auto props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(inst.gipa(inst.instance, "vkGetPhysicalDeviceProperties2"));
        if (props2) {
            VkPhysicalDeviceDriverProperties dp{};
            dp.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
            VkPhysicalDeviceProperties2 pp{};
            pp.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            pp.pNext = &dp;
            props2(physical, &pp);
            driver = static_cast<unsigned>(dp.driverID);
        }
    }
    char uuid[2*VK_UUID_SIZE+1]{};
    for (unsigned i = 0; i < VK_UUID_SIZE; ++i) std::snprintf(uuid+2*i, 3, "%02x", unsigned(s.props.pipelineCacheUUID[i]));
    const char* label = s.mode == Mode::Capture ? "capture" : s.mode == Mode::Replay ? "replay" : "pass";
    std::fprintf(stderr, "[at1-vk-cache] device mode=%s name=%.160s vendor=%04x device=%04x driverID=%u driverVersion=%08x uuid=%s\n",
        label, s.props.deviceName, s.props.vendorID, s.props.deviceID, driver, s.props.driverVersion, uuid);
    if (s.mode == Mode::Pass) return;
    const char* base = std::getenv("AT1_VK_CACHE_BASE");
    if (!absolute_private_base(base) || !driver) {
        std::fprintf(stderr, "[at1-vk-cache] disabled: need absolute ASCII private cache base and known VkDriverId\n");
        return;
    }
    std::snprintf(s.path, sizeof(s.path), "%s-%u-%04x-%04x-%u-%08x-%s.bin", base,
        unsigned(8*sizeof(void*)), s.props.vendorID, s.props.deviceID, driver, s.props.driverVersion, uuid);
    if (s.mode == Mode::Capture) {
        bool expected = false;
        if (!capture_owned.compare_exchange_strong(expected, true)) {
            std::fprintf(stderr, "[at1-vk-cache] disabled: only one capture device per process\n");
            return;
        }
        s.capture_claim = true;
    }
    auto create_cache = reinterpret_cast<PFN_vkCreatePipelineCache>(s.gdpa(s.device, "vkCreatePipelineCache"));
    if (!create_cache || !s.destroy_cache || !s.get_cache) return;
    const auto start = Clock::now();
    size_t size = 0;
    unsigned char* b = s.mode == Mode::Replay ? read_blob(s, size) : nullptr;
    if (s.mode == Mode::Replay && !b) return;
    VkPipelineCacheCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    ci.initialDataSize = size;
    ci.pInitialData = b;
    VkPipelineCache cache = VK_NULL_HANDLE;
    const VkResult r = create_cache(s.device, &ci, nullptr, &cache);
    delete[] b;
    if (r == VK_SUCCESS) s.cache = cache;
    const auto usec = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
    std::fprintf(stderr, "[at1-vk-cache] %s bytes=%zu result=%d us=%lld path=%s\n", s.mode == Mode::Capture ? "create-empty" : "import-submitted",
        size, int(r), static_cast<long long>(usec), s.path);
}

void checkpoint(DeviceState& s) {
    if (s.checkpoints >= CaptureMax || s.written_bytes >= WriteMax) return;
    const auto i = ++s.checkpoints;
    size_t size = 0;
    if (s.get_cache(s.device, s.cache, &size, nullptr) != VK_SUCCESS || size < 32 || size > BlobMax || size > WriteMax - s.written_bytes) {
        std::fprintf(stderr, "[at1-vk-cache] export-skipped checkpoint=%u bytes=%zu\n", i, size);
        s.checkpoints = CaptureMax;
        return;
    }
    auto b = new (std::nothrow) unsigned char[size];
    if (!b) return;
    const auto r = s.get_cache(s.device, s.cache, &size, b);
    bool committed = false;
    if (r == VK_SUCCESS && valid_header(s, b, size)) {
        char temp[PathMax+40]{};
#ifdef _WIN32
        const unsigned pid = GetCurrentProcessId();
#else
        const unsigned pid = static_cast<unsigned>(getpid());
#endif
        std::snprintf(temp, sizeof(temp), "%s.%u.partial", s.path, pid);
        if (FILE* f = std::fopen(temp, "wb")) {
            const bool wrote = std::fwrite(b, 1, size, f) == size;
            const bool closed = std::fclose(f) == 0;
            if (wrote && closed) {
#ifdef _WIN32
                committed = MoveFileExA(temp, s.path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
                committed = std::rename(temp, s.path) == 0;
#endif
            }
            std::remove(temp);
            s.written_bytes += size;
        }
    }
    delete[] b;
    if (!committed || i <= 4 || (i & (i-1)) == 0) {
        std::fprintf(stderr, "[at1-vk-cache] %s checkpoint=%u bytes=%zu bytes-written=%zu path=%s\n",
            committed ? "export" : "export-failed", i, size, s.written_bytes, s.path);
    }
    if (!committed) s.checkpoints = CaptureMax;
}
void event(DeviceState& s, const char* api, const char* cache_source, unsigned n, long long usec, VkResult r) {
    if (!s.trace) return;
    const unsigned i = ++s.events;
    if (i <= TraceMax) std::fprintf(stderr, "[at1-vk-cache] call=%u api=%s cache=%s count=%u us=%lld result=%d\n", i, api, cache_source, n, usec, int(r));
    if (i == TraceMax+1) std::fprintf(stderr, "[at1-vk-cache] trace limit=%u reached\n", TraceMax);
}

template<class Fn, class Info> VkResult pipelines(const char* api, Fn fn, DeviceState& s, VkPipelineCache caller,
    uint32_t count, const Info* info, const VkAllocationCallbacks* alloc, VkPipeline* out) {
    const auto cache = caller ? caller : s.cache;
    const bool own = !caller && cache;
    if (own) ++s.injected;
    if (caller) ++s.explicit_cache;
    std::unique_lock capture(s.capture_lock, std::defer_lock);
    if (own && s.mode == Mode::Capture) capture.lock();
    const auto start = Clock::now();
    const auto r = fn(s.device, cache, count, info, alloc, out);
    const auto usec = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
    event(s, api, caller ? "caller" : (own ? "layer" : "null"), count, static_cast<long long>(usec), r);
    if (capture.owns_lock() && r == VK_SUCCESS) checkpoint(s);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL LayerCreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* out) {
    auto link = link_info<VkLayerInstanceCreateInfo>(ci, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto s = new (std::nothrow) InstanceState{};
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    s->gpdpa = link->u.pLayerInfo->pfnNextGetPhysicalDeviceProcAddr;
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(s->gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const auto r = create ? create(ci, a, out) : VK_ERROR_INITIALIZATION_FAILED;
    if (r != VK_SUCCESS) { delete s; return r; }
    s->instance = *out;
    s->key = dispatch_key(*out);
    if (ci->pApplicationInfo && ci->pApplicationInfo->apiVersion) s->api = ci->pApplicationInfo->apiVersion;
    {
        std::lock_guard lock(state_lock);
        s->next = instances;
        instances = s;
    }
    std::fprintf(stderr, "[at1-vk-cache] active api=%u.%u\n", VK_API_VERSION_MAJOR(s->api), VK_API_VERSION_MINOR(s->api));
    return r;
}
VKAPI_ATTR void VKAPI_CALL LayerDestroyInstance(VkInstance instance, const VkAllocationCallbacks* a) {
    auto s = instance_for(instance);
    if (!s) return;
    const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(s->gipa(instance, "vkDestroyInstance"));
    {
        std::lock_guard lock(state_lock);
        for (auto p = &instances; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    }
    destroy(instance, a);
    delete s;
}
VKAPI_ATTR VkResult VKAPI_CALL LayerCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* a, VkDevice* out) {
    auto inst = instance_for(physical);
    auto link = link_info<VkLayerDeviceCreateInfo>(ci, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!inst || !link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto s = new (std::nothrow) DeviceState{};
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(link->u.pLayerInfo->pfnNextGetInstanceProcAddr(inst->instance, "vkCreateDevice"));
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const auto r = create ? create(physical, ci, a, out) : VK_ERROR_INITIALIZATION_FAILED;
    if (r != VK_SUCCESS) { delete s; return r; }
    s->device = *out;
    s->graphics = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(s->gdpa(*out, "vkCreateGraphicsPipelines"));
    s->compute = reinterpret_cast<PFN_vkCreateComputePipelines>(s->gdpa(*out, "vkCreateComputePipelines"));
    s->shader = reinterpret_cast<PFN_vkCreateShaderModule>(s->gdpa(*out, "vkCreateShaderModule"));
    s->destroy_cache = reinterpret_cast<PFN_vkDestroyPipelineCache>(s->gdpa(*out, "vkDestroyPipelineCache"));
    s->get_cache = reinterpret_cast<PFN_vkGetPipelineCacheData>(s->gdpa(*out, "vkGetPipelineCacheData"));
    make_cache(*s, *inst, physical);
    {
        std::lock_guard lock(state_lock);
        s->next = devices;
        devices = s;
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL LayerDestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
    auto s = device_for(d);
    if (!s) return;
    if (s->cache) s->destroy_cache(d, s->cache, nullptr);
    const auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(s->gdpa(d, "vkDestroyDevice"));
    {
        std::lock_guard lock(state_lock);
        for (auto p = &devices; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    }
    std::fprintf(stderr, "[at1-vk-cache] close injected=%u caller=%u trace-events=%u\n", s->injected.load(), s->explicit_cache.load(), s->events.load());
    destroy(d, a);
    if (s->capture_claim) capture_owned = false;
    delete s;
}
VKAPI_ATTR VkResult VKAPI_CALL LayerGraphics(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo* i, const VkAllocationCallbacks* a, VkPipeline* out) {
    auto s = device_for(d);
    return s && s->graphics ? pipelines("graphics", s->graphics, *s, c, n, i, a, out) : VK_ERROR_INITIALIZATION_FAILED;
}
VKAPI_ATTR VkResult VKAPI_CALL LayerCompute(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo* i, const VkAllocationCallbacks* a, VkPipeline* out) {
    auto s = device_for(d);
    return s && s->compute ? pipelines("compute", s->compute, *s, c, n, i, a, out) : VK_ERROR_INITIALIZATION_FAILED;
}
VKAPI_ATTR VkResult VKAPI_CALL LayerShader(VkDevice d, const VkShaderModuleCreateInfo* i, const VkAllocationCallbacks* a, VkShaderModule* out) {
    auto s = device_for(d);
    if (!s || !s->shader) return VK_ERROR_INITIALIZATION_FAILED;
    const auto start = Clock::now();
    const auto r = s->shader(d, i, a, out);
    const auto usec = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
    event(*s, "shader-module", "n/a", 1, static_cast<long long>(usec), r);
    return r;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LayerGDPA(VkDevice d, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LayerGIPA(VkInstance i, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LayerGPDPA(VkInstance i, const char* name) {
    auto s = instance_for(i);
    return s && s->gpdpa ? s->gpdpa(i, name) : nullptr;
}
#define PICK(api, impl) if (std::strcmp(name, api) == 0) return reinterpret_cast<PFN_vkVoidFunction>(impl)
PFN_vkVoidFunction device_intercept(const char* name) {
    PICK("vkGetDeviceProcAddr", LayerGDPA);
    PICK("vkDestroyDevice", LayerDestroyDevice);
    PICK("vkCreateGraphicsPipelines", LayerGraphics);
    PICK("vkCreateComputePipelines", LayerCompute);
    PICK("vkCreateShaderModule", LayerShader);
    return nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LayerGDPA(VkDevice d, const char* name) {
    if (!d) return nullptr;
    if (auto f = device_intercept(name)) return f;
    auto s = device_for(d);
    return s ? s->gdpa(d, name) : nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LayerGIPA(VkInstance i, const char* name) {
    PICK("vkGetInstanceProcAddr", LayerGIPA);
    PICK("vkCreateInstance", LayerCreateInstance);
    if (!i) return nullptr;
    PICK("vkDestroyInstance", LayerDestroyInstance);
    PICK("vkCreateDevice", LayerCreateDevice);
    if (auto f = device_intercept(name)) return f;
    auto s = instance_for(i);
    return s ? s->gipa(i, name) : nullptr;
}
#undef PICK
} // namespace

LAYER_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* x) {
    if (!x || x->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT || x->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED;
    x->loaderLayerInterfaceVersion = 2;
    x->pfnGetInstanceProcAddr = LayerGIPA;
    x->pfnGetDeviceProcAddr = LayerGDPA;
    x->pfnGetPhysicalDeviceProcAddr = LayerGPDPA;
    return VK_SUCCESS;
}
