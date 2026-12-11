// Compare native interface counts and CPU construction against two SDKs.
// Device selection is explicitly software; this does not measure game FPS.
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <vector>

static unsigned errors;
static void error(At1VkDevice, At1VkErrorType, At1VkStringView message, void*) {
    ++errors;
    std::fprintf(stderr, "%.*s\n", int(message.length), message.data);
}
static double thread_us() {
    timespec stamp{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &stamp);
    return double(stamp.tv_sec)*1e6+double(stamp.tv_nsec)/1e3;
}

int main() {
    auto instance = at1VkCreateInstance(nullptr);
    auto dd = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    dd.preference = At1VkDevicePreference_Software;
    dd.uncapturedErrorCallbackInfo.callback = error;
    auto device = at1VkCreateDevice(instance, &dd);
    if (!device) return 2;
    constexpr unsigned requests = 128;
    std::array<At1VkDescriptorSetLayout, requests> groups{};
    std::array<At1VkPipelineLayout, requests> layouts{};
    std::vector<double> construction_us;
    std::size_t native_groups = 0, native_layouts = 0;
    for (unsigned round=0; round<17; ++round) {
        const auto start = thread_us();
        for (unsigned i=0; i<requests; ++i) {
            At1VkDescriptorSetLayoutEntry entries[]{AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,
                                                   AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
            entries[0].binding = 0;
            entries[0].visibility = At1VkShaderStage_Fragment;
            entries[0].type = At1VkDescriptor_SampledImage;
            entries[1].binding = 3;
            entries[1].visibility = At1VkShaderStage_Fragment;
            entries[1].type = At1VkDescriptor_Sampler;
            if (i%2) std::swap(entries[0], entries[1]);
            auto gd = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            gd.entries = entries;
            gd.entryCount = 2;
            groups[i] = at1VkDeviceCreateDescriptorSetLayout(device, &gd);
            if (!groups[i]) return 3;
            auto pd = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            pd.descriptorSetLayoutCount = 1;
            pd.descriptorSetLayouts = &groups[i];
            pd.pushConstantBytes = 64;
            layouts[i] = at1VkDeviceCreatePipelineLayout(device, &pd);
            if (!layouts[i]) return 4;
        }
        const auto elapsed = thread_us()-start;
        if (round) construction_us.push_back(elapsed);
        At1VkResourceCounts live{};
        at1VkGetResourceCounts(device, &live);
        if (!live.descriptorSetLayouts || !live.pipelineLayouts) return 5;
        if (round && (native_groups != live.descriptorSetLayouts || native_layouts != live.pipelineLayouts)) return 6;
        native_groups = live.descriptorSetLayouts;
        native_layouts = live.pipelineLayouts;
        for (auto layout:layouts) at1VkPipelineLayoutRelease(layout);
        for (auto group:groups) at1VkDescriptorSetLayoutRelease(group);
        At1VkResourceCounts retired{};
        at1VkGetResourceCounts(device, &retired);
        if (retired.descriptorSetLayouts || retired.pipelineLayouts || retired.descriptorSets) return 7;
    }
    std::sort(construction_us.begin(),construction_us.end());
    const auto middle = construction_us.size()/2;
    const auto median = (construction_us[middle-1]+construction_us[middle])/2;
    std::printf("{\"requests_per_round\":%u,\"measured_rounds\":%zu,\"native_descriptor_layouts\":%zu,"
                "\"native_pipeline_layouts\":%zu,\"construction_thread_cpu_median_us\":%.3f,"
                "\"construction_thread_cpu_min_us\":%.3f,\"construction_thread_cpu_max_us\":%.3f,"
                "\"all_rounds_retired\":true,\"errors\":%u}\n",
                requests,construction_us.size(),native_groups,native_layouts,median,
                construction_us.front(),construction_us.back(),errors);
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
    return errors ? 8 : 0;
}
