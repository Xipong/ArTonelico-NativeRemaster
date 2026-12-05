#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vulkan/vk_layer.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>


namespace {
struct Instance {
    VkInstance handle;
    PFN_vkGetInstanceProcAddr get;
    PFN_GetPhysicalDeviceProcAddr get_physical;
};
struct Device {
    PFN_vkGetDeviceProcAddr get;
    PFN_vkAcquireNextImageKHR acquire;
    PFN_vkAcquireNextImage2KHR acquire2;
    PFN_vkWaitSemaphores wait_semaphores;
    PFN_vkWaitSemaphoresKHR wait_semaphores_khr;
    PFN_vkWaitForFences wait_fences;
    PFN_vkQueuePresentKHR present;
};
std::mutex state_lock;
std::unordered_map<void*, Instance> instances;
std::unordered_map<void*, Device> devices;

template<typename Handle>
void* dispatch_key(Handle handle) {
    return *reinterpret_cast<void* const*>(handle);
}

template<typename Handle>
Device device_for(Handle handle) {
    std::lock_guard lock(state_lock);
    return devices.at(dispatch_key(handle));
}

Instance instance_for(void* key) {
    std::lock_guard lock(state_lock);
    return instances.at(key);
}

long long qpc() {
    LARGE_INTEGER tick;
    QueryPerformanceCounter(&tick);
    return tick.QuadPart;
}

#if defined(AT1_TIMING_BUFFERED)
struct Receipt {
    std::int64_t begin, end;
    std::uint32_t tid;
    std::int32_t result;
    std::uint32_t detail;
    char api[44];
};

constexpr std::uint32_t receipt_capacity = 262144;
struct ReceiptFile {
    std::uint32_t magic, capacity, stride;
    volatile LONG count;
    Receipt receipts[receipt_capacity];
};
static_assert(sizeof(Receipt) == 72 && offsetof(ReceiptFile, receipts) == 16);

ReceiptFile* init_receipts() {
    const auto path = std::getenv("AT1_WSI_TIMING_LOG");
    if (!path) return nullptr;
    const auto file = CreateFileA((std::string(path) + ".bin").c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    const auto mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, sizeof(ReceiptFile), nullptr);
    CloseHandle(file);
    if (!mapping) return nullptr;
    const auto log = static_cast<ReceiptFile*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(ReceiptFile)));
    CloseHandle(mapping);
    if (log) {
        log->magic = 0x31544152;
        log->capacity = receipt_capacity;
        log->stride = sizeof(Receipt);
    }
    return log;
}

ReceiptFile* receipts() {
    static auto* log = init_receipts();
    return log;
}

void report(const char* api, long long begin, long long end, VkResult result, unsigned int detail) {
    const auto log = receipts();
    if (!log) return;
    const auto index = static_cast<std::uint32_t>(InterlockedIncrement(&log->count) - 1);
    if (index >= receipt_capacity) return;
    auto& row = log->receipts[index];
    row.begin = begin;
    row.tid = GetCurrentThreadId();
    row.result = result;
    row.detail = detail;
    std::memcpy(row.api, api, std::strlen(api) + 1);
    row.end = end;
}
#else
void report(const char* api, long long begin, long long end, VkResult result, unsigned int image) {
    static std::FILE* log = [] {
        const char* path = std::getenv("AT1_WSI_TIMING_LOG");
        auto* file = path ? std::fopen(path, "w") : nullptr;
        if (file) {
            std::fputs("api,tid,begin_qpc,end_qpc,result,image\n", file);
        }
        return file;
    }();
    if (log) {
        std::fprintf(log, "%s,%lu,%lld,%lld,%d,%u\n", api, GetCurrentThreadId(), begin, end,
                     static_cast<int>(result), image);
    }
}
#endif

VKAPI_ATTR VkResult VKAPI_CALL acquire(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                      VkSemaphore semaphore, VkFence fence, uint32_t* image) {
    const auto next = device_for(device).acquire;
    const auto begin = qpc();
    const auto result = next(device, swapchain, timeout, semaphore, fence, image);
    report("vkAcquireNextImageKHR", begin, qpc(), result, result == VK_SUCCESS ? *image : 0);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL acquire2(VkDevice device, const VkAcquireNextImageInfoKHR* info, uint32_t* image) {
    const auto next = device_for(device).acquire2;
    const auto begin = qpc();
    const auto result = next(device, info, image);
    report("vkAcquireNextImage2KHR", begin, qpc(), result, result == VK_SUCCESS ? *image : 0);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_semaphores(VkDevice device, const VkSemaphoreWaitInfo* info, uint64_t timeout) {
    const auto next = device_for(device).wait_semaphores;
    const auto begin = qpc();
    const auto result = next(device, info, timeout);
    report("vkWaitSemaphores", begin, qpc(), result, 0);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_semaphores_khr(VkDevice device, const VkSemaphoreWaitInfo* info, uint64_t timeout) {
    const auto next = device_for(device).wait_semaphores_khr;
    const auto begin = qpc();
    const auto result = next(device, info, timeout);
    report("vkWaitSemaphoresKHR", begin, qpc(), result, 0);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_fences(VkDevice device, uint32_t count, const VkFence* fences,
                                         VkBool32 all, uint64_t timeout) {
    const auto next = device_for(device).wait_fences;
    const auto begin = qpc();
    const auto result = next(device, count, fences, all, timeout);
    report("vkWaitForFences", begin, qpc(), result, 0);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue queue, const VkPresentInfoKHR* info) {
    const auto next = device_for(queue).present;
    const auto begin = qpc();
    const auto result = next(queue, info);
    report("vkQueuePresentKHR", begin, qpc(), result, info->swapchainCount ? *info->pImageIndices : 0);
    return result;
}

void report_resource(const char* api, long long begin, VkResult result, unsigned detail) {
    const auto end = qpc();
    static const auto minimum = [] {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        return frequency.QuadPart / 5000;
    }();
    if (end - begin >= minimum
#if defined(AT1_TIMING_BUFFERED)
        || !std::strcmp(api, "vkAllocateMemory") || !std::strcmp(api, "vkMapMemory")
#endif
    ) {
        report(api, begin, end, result, detail);
    }
}

template<typename Function, typename... Args>
VkResult resource_call(const char* name, VkDevice device, unsigned detail, Args... args) {
    const auto next = reinterpret_cast<Function>(device_for(device).get(device, name));
    const auto begin = qpc();
    const auto result = next(device, args...);
    report_resource(name, begin, result, detail);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL create_image(VkDevice device, const VkImageCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkImage* image) {
    return resource_call<PFN_vkCreateImage>("vkCreateImage", device, info->format, info, allocator, image);
}

VKAPI_ATTR VkResult VKAPI_CALL create_image_view(VkDevice device, const VkImageViewCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkImageView* view) {
    return resource_call<PFN_vkCreateImageView>("vkCreateImageView", device, info->format, info, allocator, view);
}

VKAPI_ATTR VkResult VKAPI_CALL create_buffer(VkDevice device, const VkBufferCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkBuffer* buffer) {
    return resource_call<PFN_vkCreateBuffer>("vkCreateBuffer", device, static_cast<unsigned>(info->size), info, allocator, buffer);
}

VKAPI_ATTR VkResult VKAPI_CALL allocate_memory(VkDevice device, const VkMemoryAllocateInfo* info,
    const VkAllocationCallbacks* allocator, VkDeviceMemory* memory) {
    return resource_call<PFN_vkAllocateMemory>("vkAllocateMemory", device, static_cast<unsigned>(info->allocationSize), info, allocator, memory);
}

VKAPI_ATTR VkResult VKAPI_CALL bind_buffer_memory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory,
    VkDeviceSize offset) {
    return resource_call<PFN_vkBindBufferMemory>("vkBindBufferMemory", device, 0, buffer, memory, offset);
}

VKAPI_ATTR VkResult VKAPI_CALL bind_image_memory(VkDevice device, VkImage image, VkDeviceMemory memory,
    VkDeviceSize offset) {
    return resource_call<PFN_vkBindImageMemory>("vkBindImageMemory", device, 0, image, memory, offset);
}

VKAPI_ATTR VkResult VKAPI_CALL bind_image_memory2(VkDevice device, uint32_t count, const VkBindImageMemoryInfo* info) {
    return resource_call<PFN_vkBindImageMemory2>("vkBindImageMemory2", device, count, count, info);
}

VKAPI_ATTR VkResult VKAPI_CALL bind_image_memory2_khr(VkDevice device, uint32_t count, const VkBindImageMemoryInfo* info) {
    return resource_call<PFN_vkBindImageMemory2KHR>("vkBindImageMemory2KHR", device, count, count, info);
}

VKAPI_ATTR VkResult VKAPI_CALL map_memory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
    VkDeviceSize size, VkMemoryMapFlags flags, void** data) {
    return resource_call<PFN_vkMapMemory>("vkMapMemory", device, static_cast<unsigned>(size), memory, offset, size, flags, data);
}

VKAPI_ATTR VkResult VKAPI_CALL create_command_pool(VkDevice device, const VkCommandPoolCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkCommandPool* pool) {
    return resource_call<PFN_vkCreateCommandPool>("vkCreateCommandPool", device, info->queueFamilyIndex, info, allocator, pool);
}

VKAPI_ATTR VkResult VKAPI_CALL allocate_command_buffers(VkDevice device, const VkCommandBufferAllocateInfo* info,
    VkCommandBuffer* buffers) {
    return resource_call<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers", device, info->commandBufferCount, info, buffers);
}

VKAPI_ATTR void VKAPI_CALL get_image_memory_requirements(VkDevice device, VkImage image, VkMemoryRequirements* info) {
    const auto next = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(device_for(device).get(device, "vkGetImageMemoryRequirements"));
    const auto begin = qpc();
    next(device, image, info);
    report_resource("vkGetImageMemoryRequirements", begin, VK_SUCCESS, static_cast<unsigned>(info->size));
}

template<typename Function>
void image_memory_requirements2(const char* name, VkDevice device, const VkImageMemoryRequirementsInfo2* image,
    VkMemoryRequirements2* info) {
    const auto next = reinterpret_cast<Function>(device_for(device).get(device, name));
    const auto begin = qpc();
    next(device, image, info);
    report_resource(name, begin, VK_SUCCESS, static_cast<unsigned>(info->memoryRequirements.size));
}

VKAPI_ATTR void VKAPI_CALL get_image_memory_requirements2(VkDevice device, const VkImageMemoryRequirementsInfo2* image,
    VkMemoryRequirements2* info) {
    image_memory_requirements2<PFN_vkGetImageMemoryRequirements2>("vkGetImageMemoryRequirements2", device, image, info);
}

VKAPI_ATTR void VKAPI_CALL get_image_memory_requirements2_khr(VkDevice device, const VkImageMemoryRequirementsInfo2* image,
    VkMemoryRequirements2* info) {
    image_memory_requirements2<PFN_vkGetImageMemoryRequirements2KHR>("vkGetImageMemoryRequirements2KHR", device, image, info);
}

template<typename Function>
void physical_memory_properties2(const char* name, VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2* properties) {
    const auto instance = instance_for(dispatch_key(physical));
    const auto next = reinterpret_cast<Function>(instance.get(instance.handle, name));
    const auto begin = qpc();
    next(physical, properties);
    report_resource(name, begin, VK_SUCCESS, properties->memoryProperties.memoryHeapCount);
}

VKAPI_ATTR void VKAPI_CALL get_physical_memory_properties2(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2* properties) {
    physical_memory_properties2<PFN_vkGetPhysicalDeviceMemoryProperties2>("vkGetPhysicalDeviceMemoryProperties2", physical, properties);
}

VKAPI_ATTR void VKAPI_CALL get_physical_memory_properties2_khr(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2* properties) {
    physical_memory_properties2<PFN_vkGetPhysicalDeviceMemoryProperties2KHR>("vkGetPhysicalDeviceMemoryProperties2KHR", physical, properties);
}

VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkInstance* instance) {
#if defined(AT1_TIMING_BUFFERED)
    receipts();
#endif
    auto* chain = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(info->pNext));
    while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO
                     || chain->function != VK_LAYER_LINK_INFO)) {
        chain = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(chain->pNext));
    }
    if (!chain) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const auto get = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto get_physical = chain->u.pLayerInfo->pfnNextGetPhysicalDeviceProcAddr;
    const auto next = reinterpret_cast<PFN_vkCreateInstance>(get(VK_NULL_HANDLE, "vkCreateInstance"));
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    const auto result = next(info, allocator, instance);
    if (result == VK_SUCCESS) {
        std::lock_guard lock(state_lock);
        instances.emplace(dispatch_key(*instance), Instance{*instance, get, get_physical});
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkDevice* device) {
    auto* chain = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(info->pNext));
    while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO
                     || chain->function != VK_LAYER_LINK_INFO)) {
        chain = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(chain->pNext));
    }
    if (!chain) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const auto get_instance = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto get = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    const auto instance = instance_for(dispatch_key(physical));
    const auto next = reinterpret_cast<PFN_vkCreateDevice>(get_instance(instance.handle, "vkCreateDevice"));
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    const auto result = next(physical, info, allocator, device);
    if (result == VK_SUCCESS) {
        const auto d = *device;
        std::lock_guard lock(state_lock);
        devices.emplace(dispatch_key(d), Device{
            get,
            reinterpret_cast<PFN_vkAcquireNextImageKHR>(get(d, "vkAcquireNextImageKHR")),
            reinterpret_cast<PFN_vkAcquireNextImage2KHR>(get(d, "vkAcquireNextImage2KHR")),
            reinterpret_cast<PFN_vkWaitSemaphores>(get(d, "vkWaitSemaphores")),
            reinterpret_cast<PFN_vkWaitSemaphoresKHR>(get(d, "vkWaitSemaphoresKHR")),
            reinterpret_cast<PFN_vkWaitForFences>(get(d, "vkWaitForFences")),
            reinterpret_cast<PFN_vkQueuePresentKHR>(get(d, "vkQueuePresentKHR")),
        });
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL destroy_instance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    const auto key = dispatch_key(instance);
    const auto next = instance_for(key).get;
    {
        std::lock_guard lock(state_lock);
        instances.erase(key);
    }
    reinterpret_cast<PFN_vkDestroyInstance>(next(instance, "vkDestroyInstance"))(instance, allocator);
}

VKAPI_ATTR void VKAPI_CALL destroy_device(VkDevice device, const VkAllocationCallbacks* allocator) {
    const auto key = dispatch_key(device);
    const auto next = device_for(device).get;
    {
        std::lock_guard lock(state_lock);
        devices.erase(key);
    }
    reinterpret_cast<PFN_vkDestroyDevice>(next(device, "vkDestroyDevice"))(device, allocator);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_device(VkDevice device, const char* name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) {
        return reinterpret_cast<PFN_vkVoidFunction>(get_device);
    }
    if (!device) {
        return nullptr;
    }
    const auto next = device_for(device).get(device, name);
    if (!next) {
        return nullptr;
    }
#define HOOK(api, fn) if (!std::strcmp(name, #api)) return reinterpret_cast<PFN_vkVoidFunction>(fn)
    HOOK(vkAcquireNextImageKHR, acquire);
    HOOK(vkAcquireNextImage2KHR, acquire2);
    HOOK(vkWaitSemaphores, wait_semaphores);
    HOOK(vkWaitSemaphoresKHR, wait_semaphores_khr);
    HOOK(vkWaitForFences, wait_fences);
    HOOK(vkQueuePresentKHR, present);
    HOOK(vkCreateImage, create_image);
    HOOK(vkCreateImageView, create_image_view);
    HOOK(vkCreateBuffer, create_buffer);
    HOOK(vkAllocateMemory, allocate_memory);
    HOOK(vkBindBufferMemory, bind_buffer_memory);
    HOOK(vkBindImageMemory, bind_image_memory);
    HOOK(vkBindImageMemory2, bind_image_memory2);
    HOOK(vkBindImageMemory2KHR, bind_image_memory2_khr);
    HOOK(vkMapMemory, map_memory);
    HOOK(vkCreateCommandPool, create_command_pool);
    HOOK(vkAllocateCommandBuffers, allocate_command_buffers);
    HOOK(vkGetImageMemoryRequirements, get_image_memory_requirements);
    HOOK(vkGetImageMemoryRequirements2, get_image_memory_requirements2);
    HOOK(vkGetImageMemoryRequirements2KHR, get_image_memory_requirements2_khr);
    HOOK(vkDestroyDevice, destroy_device);
    return next;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_instance(VkInstance instance, const char* name) {
    HOOK(vkGetInstanceProcAddr, get_instance);
    HOOK(vkGetDeviceProcAddr, get_device);
    HOOK(vkCreateInstance, create_instance);
    if (instance) {
        HOOK(vkCreateDevice, create_device);
        HOOK(vkDestroyInstance, destroy_instance);
        const auto next = instance_for(dispatch_key(instance)).get(instance, name);
        if (next) {
            HOOK(vkGetPhysicalDeviceMemoryProperties2, get_physical_memory_properties2);
            HOOK(vkGetPhysicalDeviceMemoryProperties2KHR, get_physical_memory_properties2_khr);
        }
        return next;
    }
    return nullptr;
}
#undef HOOK

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_physical(VkInstance instance, const char* name) {
    const auto next = instance_for(dispatch_key(instance));
    return next.get_physical ? next.get_physical(instance, name) : next.get(instance, name);
}
}

extern "C" __declspec(dllexport) VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* info) {
    if (!info || info->loaderLayerInterfaceVersion < 2) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    info->loaderLayerInterfaceVersion = 2;
    info->pfnGetInstanceProcAddr = get_instance;
    info->pfnGetDeviceProcAddr = get_device;
    info->pfnGetPhysicalDeviceProcAddr = get_physical;
    return VK_SUCCESS;
}
