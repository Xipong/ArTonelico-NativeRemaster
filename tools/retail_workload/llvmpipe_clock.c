// Build with cc -O2 llvmpipe_clock.c -lvulkan -o llvmpipe-clock.
// Check that the driver's timestamp ticks match the Linux monotonic time domain.
#include <inttypes.h>
#include <stdio.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { \
    VkResult status = (call); \
    if (status != VK_SUCCESS) { fprintf(stderr, "%s returned %d\n", #call, status); return 1; } \
} while (0)

int main(void) {
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance;
    CHECK(vkCreateInstance(&instance_info, NULL, &instance));
    uint32_t count = 0;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (count != 1) {
        fputs("Select only the llvmpipe ICD with VK_DRIVER_FILES\n", stderr);
        return 1;
    }
    VkPhysicalDevice physical;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, &physical));
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical, &properties);

    const float priority = 1;
    const char *extension = VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
    VkDeviceQueueCreateInfo queue = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &priority,
    };
    VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = &extension,
    };
    VkDevice device;
    CHECK(vkCreateDevice(physical, &device_info, NULL, &device));
    PFN_vkGetCalibratedTimestampsEXT get = (PFN_vkGetCalibratedTimestampsEXT)
        vkGetDeviceProcAddr(device, "vkGetCalibratedTimestampsEXT");
    if (!get) return 1;
    const VkCalibratedTimestampInfoEXT domains[] = {
        {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT, .timeDomain = VK_TIME_DOMAIN_DEVICE_EXT},
        {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT, .timeDomain = VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT},
    };
    printf("name=%s period=%f\n", properties.deviceName, properties.limits.timestampPeriod);
    for (unsigned i = 0; i < 5; ++i) {
        uint64_t t[2], error;
        CHECK(get(device, 2, domains, t, &error));
        long double delta = t[1] - (long double)t[0] * properties.limits.timestampPeriod;
        printf("gpu=%" PRIu64 " monotonic=%" PRIu64 " delta_ns=%.0Lf max_deviation_ns=%" PRIu64 "\n",
               t[0], t[1], delta, error);
    }
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    return 0;
}
