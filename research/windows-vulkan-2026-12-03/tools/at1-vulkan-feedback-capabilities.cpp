#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

int main() {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &app;
    VkInstance instance{};
    if (vkCreateInstance(&create, nullptr, &instance) != VK_SUCCESS) return 1;
    std::uint32_t count{};
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS) return 2;
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS) return 2;
    for (auto device : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device, &properties);
        std::uint32_t extension_count{};
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, nullptr) != VK_SUCCESS) return 3;
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, extensions.data()) != VK_SUCCESS) return 3;
        const auto supports = [&](const char* name) {
            return std::ranges::any_of(extensions, [name](const auto& extension) {
                return std::strcmp(extension.extensionName, name) == 0;
            });
        };
        VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock{};
        interlock.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
        VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT ordered{};
        ordered.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT;
        interlock.pNext = &ordered;
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &interlock;
        vkGetPhysicalDeviceFeatures2(device, &features);
        std::cout << properties.deviceName
                  << " pixel_interlock_ext=" << supports(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME)
                  << " pixel_interlock=" << interlock.fragmentShaderPixelInterlock
                  << " ordered_attachment_ext=" << supports(VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME)
                  << " ordered_color=" << ordered.rasterizationOrderColorAttachmentAccess
                  << " ordered_depth=" << ordered.rasterizationOrderDepthAttachmentAccess
                  << " feedback_layout_ext=" << supports(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME)
                  << " local_read_ext=" << supports(VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME)
                  << " fragment_storage=" << features.features.fragmentStoresAndAtomics << '\n';
    }
    vkDestroyInstance(instance, nullptr);
    return devices.empty();
}
