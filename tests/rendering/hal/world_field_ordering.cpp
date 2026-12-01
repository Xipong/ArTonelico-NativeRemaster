// Opt-in, offscreen Windows Vulkan experiment. This isolates fragment ordering
// and exact World Field composition; the buffers are synthetic pixel planes.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr unsigned width = 512, height = 256, pixels = width * height, max_layers = 32;
constexpr VkDeviceSize plane_bytes = pixels * sizeof(std::uint32_t);
constexpr unsigned initial_color = 0x91807060, initial_depth = 3072;
struct Workload { std::uint32_t layers, compact; };
struct Buffer { VkBuffer buffer{}; VkDeviceMemory memory{}; };

void check(VkResult result, const char *why) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(why) + ": " + std::to_string(result));
}

struct Probe {
    VkInstance instance{};
    VkDebugUtilsMessengerEXT validation_messenger{};
    std::atomic_uint validation_errors{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkQueryPool queries{};
    VkFence fence{};
    VkCommandPool commands{};
    VkRenderPass render_pass{};
    VkFramebuffer framebuffer{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet set{};
    VkPipelineLayout layout{};
    VkPipeline ordered{}, gather{}, resolve{};
    Buffer output, samples, readback;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceMemoryProperties memory{};
    std::uint32_t family{}, timestamp_bits{};

    ~Probe() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (ordered) vkDestroyPipeline(device, ordered, nullptr);
            if (gather) vkDestroyPipeline(device, gather, nullptr);
            if (resolve) vkDestroyPipeline(device, resolve, nullptr);
            if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
            if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
            if (bindings) vkDestroyDescriptorSetLayout(device, bindings, nullptr);
            if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
            if (render_pass) vkDestroyRenderPass(device, render_pass, nullptr);
            if (commands) vkDestroyCommandPool(device, commands, nullptr);
            if (fence) vkDestroyFence(device, fence, nullptr);
            if (queries) vkDestroyQueryPool(device, queries, nullptr);
            for (const Buffer buffer : {output, samples, readback}) {
                if (buffer.buffer) vkDestroyBuffer(device, buffer.buffer, nullptr);
                if (buffer.memory) vkFreeMemory(device, buffer.memory, nullptr);
            }
            vkDestroyDevice(device, nullptr);
        }
        if (validation_messenger) {
            const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            destroy(instance, validation_messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    bool pick_device() {
        std::uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate adapters");
        std::vector<VkPhysicalDevice> candidates(count);
        check(vkEnumeratePhysicalDevices(instance, &count, candidates.data()), "enumerate adapters");
        for (auto candidate : candidates) {
            check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, nullptr), "enumerate extensions");
            std::vector<VkExtensionProperties> extensions(count);
            check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, extensions.data()),
                  "enumerate extensions");
            if (std::none_of(extensions.begin(), extensions.end(), [](const auto &ext) {
                return std::strcmp(ext.extensionName, VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME) == 0;
            })) continue;
            VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &interlock};
            vkGetPhysicalDeviceFeatures2(candidate, &features);
            if (!interlock.fragmentShaderPixelInterlock || !features.features.fragmentStoresAndAtomics) continue;
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.limits.maxStorageBufferRange < 2 * plane_bytes * max_layers ||
                !properties.limits.timestampComputeAndGraphics) continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (unsigned i = 0; i < count; ++i) {
                constexpr auto required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
                if ((families[i].queueFlags & required) != required || !families[i].timestampValidBits) continue;
                physical = candidate;
                timestamp_bits = families[i].timestampValidBits;
                family = i;
                vkGetPhysicalDeviceMemoryProperties(physical, &memory);
                return true;
            }
        }
        return false;
    }

    void create_buffer(Buffer &buffer, VkDeviceSize size, VkMemoryPropertyFlags flags) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(device, &info, nullptr, &buffer.buffer), "create buffer");
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer.buffer, &requirements);
        for (unsigned i = 0; i < memory.memoryTypeCount; ++i) {
            if (!(requirements.memoryTypeBits & (1u << i)) ||
                (memory.memoryTypes[i].propertyFlags & flags) != flags) continue;
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = i;
            check(vkAllocateMemory(device, &allocation, nullptr, &buffer.memory), "allocate buffer");
            check(vkBindBufferMemory(device, buffer.buffer, buffer.memory, 0), "bind buffer");
            return;
        }
        throw std::runtime_error("required Vulkan memory type unavailable");
    }

    static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(
        VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT *data, void *count) {
        ++*static_cast<std::atomic_uint *>(count);
        std::fprintf(stderr, "%s\n", data->pMessage);
        return VK_FALSE;
    }

    bool initialize(bool validation) {
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.pApplicationName = "World Field ordered pixel probe";
        application.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &application;
        const char *layer = "VK_LAYER_KHRONOS_validation";
        const std::array extensions{VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
        const auto synch = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation_features{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT, nullptr, 1, &synch};
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        if (validation) {
            debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            debug.pUserData = &validation_errors;
            debug.pfnUserCallback = validation_message;
            validation_features.pNext = &debug;
            info.enabledLayerCount = 1;
            info.ppEnabledLayerNames = &layer;
            info.enabledExtensionCount = extensions.size();
            info.ppEnabledExtensionNames = extensions.data();
            info.pNext = &validation_features;
        }
        check(vkCreateInstance(&info, nullptr, &instance), "create instance");
        if (validation) {
            const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            if (!create) throw std::runtime_error("Vulkan debug callback unavailable");
            check(create(instance, &debug, nullptr, &validation_messenger), "create debug callback");
        }
        if (!pick_device()) return false;
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue_info.queueFamilyIndex = family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
        interlock.fragmentShaderPixelInterlock = VK_TRUE;
        VkPhysicalDeviceFeatures features{};
        features.fragmentStoresAndAtomics = VK_TRUE;
        const char *extension = VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME;
        VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &interlock};
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        device_info.enabledExtensionCount = 1;
        device_info.ppEnabledExtensionNames = &extension;
        device_info.pEnabledFeatures = &features;
        check(vkCreateDevice(physical, &device_info, nullptr, &device), "create interlock device");
        vkGetDeviceQueue(device, family, 0, &queue);

        VkQueryPoolCreateInfo query_info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        query_info.queryCount = 2;
        check(vkCreateQueryPool(device, &query_info, nullptr, &queries), "create timestamp queries");
        VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fence_info, nullptr, &fence), "create fence");
        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.queueFamilyIndex = family;
        check(vkCreateCommandPool(device, &pool_info, nullptr, &commands), "create command pool");

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        VkRenderPassCreateInfo pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass_info.subpassCount = 1;
        pass_info.pSubpasses = &subpass;
        check(vkCreateRenderPass(device, &pass_info, nullptr, &render_pass), "create colorless render pass");
        VkFramebufferCreateInfo fb_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb_info.renderPass = render_pass;
        fb_info.width = width;
        fb_info.height = height;
        fb_info.layers = 1;
        check(vkCreateFramebuffer(device, &fb_info, nullptr, &framebuffer), "create framebuffer");

        const VkDeviceSize samples_bytes = 2 * plane_bytes * max_layers;
        create_buffer(output, 2 * plane_bytes, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        create_buffer(readback, 2 * plane_bytes, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        create_buffer(samples, samples_bytes, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        const std::array<VkDescriptorSetLayoutBinding, 2> resources{{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        }};
        VkDescriptorSetLayoutCreateInfo bind_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        bind_info.bindingCount = resources.size();
        bind_info.pBindings = resources.data();
        check(vkCreateDescriptorSetLayout(device, &bind_info, nullptr, &bindings), "create buffer layout");
        const VkDescriptorPoolSize descriptor_count{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
        VkDescriptorPoolCreateInfo descriptor_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptor_info.poolSizeCount = descriptor_info.maxSets = 1;
        descriptor_info.pPoolSizes = &descriptor_count;
        check(vkCreateDescriptorPool(device, &descriptor_info, nullptr, &descriptors), "create descriptor pool");
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = descriptors;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &bindings;
        check(vkAllocateDescriptorSets(device, &alloc, &set), "allocate descriptor set");
        const std::array<VkDescriptorBufferInfo, 2> buffers_info{{
            {output.buffer, 0, 2 * plane_bytes}, {samples.buffer, 0, samples_bytes},
        }};
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (unsigned i = 0; i < writes.size(); ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &buffers_info[i];
        }
        vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);

        const VkPushConstantRange constants{
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
            0, sizeof(Workload),
        };
        VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout_info.setLayoutCount = 1;
        layout_info.pSetLayouts = &bindings;
        layout_info.pushConstantRangeCount = 1;
        layout_info.pPushConstantRanges = &constants;
        check(vkCreatePipelineLayout(device, &layout_info, nullptr, &layout), "create pipeline layout");
        return true;
    }

    VkShaderModule shader(const char *file) const {
        std::ifstream input(file, std::ios::binary | std::ios::ate);
        const auto size = input.tellg();
        if (size <= 0 || size % 4) throw std::runtime_error(std::string("invalid SPIR-V size in ") + file);
        std::vector<std::uint32_t> words(static_cast<std::size_t>(size) / 4);
        input.seekg(0);
        if (!input.read(reinterpret_cast<char *>(words.data()), size))
            throw std::runtime_error(std::string("could not read ") + file);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = words.size() * sizeof(words[0]);
        info.pCode = words.data();
        VkShaderModule module{};
        check(vkCreateShaderModule(device, &info, nullptr, &module), "create shader");
        return module;
    }

    VkPipelineStageFlags shader_stages() const {
        return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    }

    void raster_pipeline(VkPipeline &pipeline, VkShaderModule vertex, VkShaderModule fragment) const {
        const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", nullptr},
        }};
        const VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        const VkViewport viewport{0, 0, width, height, 0, 1};
        const VkRect2D scissor{{0, 0}, {width, height}};
        VkPipelineViewportStateCreateInfo viewport_info{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport_info.viewportCount = viewport_info.scissorCount = 1;
        viewport_info.pViewports = &viewport;
        viewport_info.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples_info{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples_info.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        const VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = stages.size();
        info.pStages = stages.data();
        info.pVertexInputState = &inputs;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport_info;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples_info;
        info.pColorBlendState = &blend;
        info.layout = layout;
        info.renderPass = render_pass;
        check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "create graphics pipeline");
    }

    void pipelines(char **files) {
        struct Modules {
            VkDevice device;
            std::array<VkShaderModule, 4> handles{};
            ~Modules() {
                for (auto module : handles) if (module) vkDestroyShaderModule(device, module, nullptr);
            }
        } modules{device};
        for (unsigned i = 0; i < modules.handles.size(); ++i) modules.handles[i] = shader(files[i]);
        const auto [vertex, fragment, capture, compute] = modules.handles;
        raster_pipeline(ordered, vertex, fragment);
        raster_pipeline(gather, vertex, capture);
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                      compute, "main", nullptr};
        info.layout = layout;
        check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &resolve), "create compute pipeline");
    }

    void barrier(VkCommandBuffer cmd, VkPipelineStageFlags from, VkPipelineStageFlags to,
                 VkAccessFlags writes, VkAccessFlags next) const {
        const VkMemoryBarrier memory_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, writes, next};
        vkCmdPipelineBarrier(cmd, from, to, 0, 1, &memory_barrier, 0, nullptr, 0, nullptr);
    }

    double run(Workload workload, bool interlock, bool read_output = false) const {
        check(vkResetCommandPool(device, commands, 0), "reset command pool");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = commands;
        alloc.commandBufferCount = 1;
        VkCommandBuffer cmd{};
        check(vkAllocateCommandBuffers(device, &alloc, &cmd), "allocate commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd, &begin), "begin commands");
        vkCmdResetQueryPool(cmd, queries, 0, 2);
        vkCmdFillBuffer(cmd, output.buffer, 0, plane_bytes, initial_color);
        vkCmdFillBuffer(cmd, output.buffer, plane_bytes, plane_bytes, initial_depth);
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, 0);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 0, nullptr, 0, nullptr, 0, nullptr);
        // Each rectangle completely overwrites its own sample segment. This
        // measures a steady batch without charging gather an arena reset.

        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = render_pass;
        pass.framebuffer = framebuffer;
        pass.renderArea.extent = {width, height};
        vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
                           0, sizeof(workload), &workload);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interlock ? ordered : gather);
        for (std::uint32_t layer = 0; layer < workload.layers; ++layer) vkCmdDraw(cmd, 4, 1, 0, layer);
        vkCmdEndRenderPass(cmd);
        if (!interlock) {
            barrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, resolve);
            vkCmdDispatch(cmd, width / 8, height / 8, 1);
        }
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, 1);
        if (read_output) {
            barrier(cmd, shader_stages() | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            const VkBufferCopy copy{0, 0, 2 * plane_bytes};
            vkCmdCopyBuffer(cmd, output.buffer, readback.buffer, 1, &copy);
            barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        }
        check(vkEndCommandBuffer(cmd), "end commands");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        check(vkResetFences(device, 1, &fence), "reset submit fence");
        check(vkQueueSubmit(queue, 1, &submit, fence), "submit commands");
        check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "wait for probe");
        std::array<std::uint64_t, 2> ticks{};
        check(vkGetQueryPoolResults(device, queries, 0, ticks.size(), sizeof(ticks), ticks.data(), sizeof(ticks[0]),
                                    VK_QUERY_RESULT_64_BIT), "read timestamps");
        vkFreeCommandBuffers(device, commands, 1, &cmd);
        const auto timestamp_mask = UINT64_MAX >> (64 - timestamp_bits);
        return (double((ticks[1] - ticks[0]) & timestamp_mask) * properties.limits.timestampPeriod) / 1000000.0;
    }
};

std::array<std::uint32_t, 2> expected(unsigned x, unsigned y, Workload workload, bool reverse = false) {
    std::uint32_t rgb = initial_color;
    std::uint32_t old_z = initial_depth;
    for (unsigned ordinal = 0; ordinal < workload.layers; ++ordinal) {
        const unsigned layer = reverse ? workload.layers - 1 - ordinal : ordinal;
        if (workload.compact && (x - (layer * 37) % 320 >= 192 || y - (layer * 23) % 128 >= 128)) continue;
        const unsigned z = 2048 + ((layer % 6) << 10) + ((x + y) & 63);
        if (z < old_z) continue;
        const int alpha = (x + 3 * y + 39 * layer) & 255;
        const std::array<int, 3> color{int((3 * x + 29 * layer) & 255),
                                       int((7 * y + 13 * layer) & 255),
                                       int((11 * x + 47 * layer) & 255)};
        for (unsigned i = 0; i < color.size(); ++i) {
            const unsigned shift = 8 * i;
            const int dst = (rgb >> shift) & 255;
            const int product = (color[i] - dst) * alpha;
            const int floor_div = product >= 0 ? product / 128 : -((-product + 127) / 128);
            const auto c = static_cast<std::uint32_t>(std::clamp(dst + floor_div, 0, 255));
            rgb = (rgb & ~(255u << shift)) | (c << shift);
        }
        if (alpha >= ((layer % 5 == 1) ? 128 : 0)) old_z = z;
    }
    return {rgb, old_z};
}

void verify(const Probe &probe, Workload workload, bool interlock) {
    void *data{};
    check(vkMapMemory(probe.device, probe.readback.memory, 0, 2 * plane_bytes, 0, &data), "map rendered pixels");
    const auto *words = static_cast<const std::uint32_t *>(data);
    unsigned mismatches = 0, order_sensitive = 0;
    for (unsigned i = 0; i < pixels; ++i) {
        const auto reference = expected(i % width, i / width, workload);
        order_sensitive += reference != expected(i % width, i / width, workload, true);
        if (words[i] == reference[0] && words[pixels + i] == reference[1]) continue;
        if (!mismatches) std::fprintf(stderr,
            "first mismatch (%u,%u): RGB %08x vs %08x, depth %u vs %u\n",
            i % width, i / width, words[i], reference[0], words[pixels + i], reference[1]);
        ++mismatches;
    }
    vkUnmapMemory(probe.device, probe.readback.memory);
    if (mismatches) throw std::runtime_error(std::to_string(mismatches) + " pixels differ from CPU reference");
    if (!order_sensitive) throw std::runtime_error("fixture is insensitive to primitive order");
    std::printf("%s verified %u pixels (%u order-sensitive)\n",
                interlock ? "interlock" : "gather/resolve", pixels, order_sensitive);
}

void report(const char *name, std::vector<double> &times) {
    std::sort(times.begin(), times.end());
    std::printf("%s p50=%.3f ms p95=%.3f ms (%zu samples)\n", name, times[times.size() / 2],
                times[(times.size() * 95 + 99) / 100 - 1], times.size());
}
}

int main(int argc, char **argv) {
    if (argc != 5 && (argc != 6 || std::strcmp(argv[5], "--validation") != 0)) {
        std::fprintf(stderr, "usage: world_field_ordering vertex.spv ordered.spv gather.spv resolve.spv [--validation]\n");
        return 2;
    }
    try {
        Probe probe;
        if (!probe.initialize(argc == 6)) {
            std::fprintf(stderr, "no adapter with ordered pixel interlock, fragment storage and GPU timestamps\n");
            return 77;
        }
        probe.pipelines(argv + 1);
        std::printf("%s, fragmentShaderPixelInterlock=true, %ux%u\n", probe.properties.deviceName, width, height);
        for (const Workload workload : {Workload{8, 1}, Workload{32, 1}, Workload{32, 0}}) {
            std::printf("%u separate draws, %s coverage\n", workload.layers, workload.compact ? "bounded" : "full");
            for (const bool ordered : {false, true}) {
                probe.run(workload, ordered, true);
                verify(probe, workload, ordered);
            }
            if (argc == 6) continue;
            std::array<std::vector<double>, 2> times;
            for (unsigned i = 0; i < 70; ++i) {
                for (const unsigned ordered : {i % 2, 1 - i % 2}) {
                    const double ms = probe.run(workload, ordered != 0);
                    if (i >= 10) times[ordered].push_back(ms);
                }
            }
            report("gather/resolve", times[0]);
            report("interlock", times[1]);
        }
        if (probe.validation_errors) throw std::runtime_error("Vulkan validation reported errors");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}