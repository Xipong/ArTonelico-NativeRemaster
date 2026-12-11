// Descriptor admission with many source generations still retained by readers.
// Link the same source against each SDK. This measures the production binding
// owner on a software device, not game FPS or GPU frame execution.
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

namespace {
unsigned errors;
void error(At1VkDevice, At1VkErrorType, At1VkStringView message, void*) {
    ++errors;
    std::fprintf(stderr, "%.*s\n", int(message.length), message.data);
}
double cpu_us() {
    timespec stamp{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &stamp);
    return double(stamp.tv_sec) * 1e6 + double(stamp.tv_nsec) / 1e3;
}
constexpr unsigned draws = 64;
using Generation = std::array<At1VkDescriptorSet, draws>;
}

int main(int argc, char **argv) {
    const unsigned retained = argc > 1 ? unsigned(std::atoi(argv[1])) : 530;
    const unsigned advances = argc > 2 ? unsigned(std::atoi(argv[2])) : 256;
    if (!retained || retained > 4096 || !advances || advances > 4096) return 1;
    const auto instance = at1VkCreateInstance(nullptr);
    auto dd = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    dd.preference = At1VkDevicePreference_Software;
    dd.uncapturedErrorCallbackInfo.callback = error;
    const auto device = at1VkCreateDevice(instance, &dd);
    if (!device) return 2;
    std::array<At1VkDescriptorSetLayoutEntry, 2> declarations{
        AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    declarations[0].binding = 0;
    declarations[0].visibility = At1VkShaderStage_Vertex;
    declarations[0].type = At1VkDescriptor_UniformBuffer;
    declarations[1].binding = 1;
    declarations[1].visibility = At1VkShaderStage_Vertex;
    declarations[1].type = At1VkDescriptor_StorageBuffer;
    auto ld = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = declarations.size();
    ld.entries = declarations.data();
    const auto layout = at1VkDeviceCreateDescriptorSetLayout(device, &ld);
    if (!layout) return 3;
    // Each queued generation has its own resident parameter page. Retiring a
    // generation recycles that page only after its descriptor owners release.
    std::vector<At1VkBuffer> pages(retained);
    std::vector<Generation> queue(retained);
    for (auto &page : pages) {
        auto bd = AT1_VK_BUFFER_DESCRIPTOR_INIT;
        bd.size = draws * 256;
        bd.usage = At1VkBufferUsage_Uniform | At1VkBufferUsage_Storage;
        bd.memory = At1VkMemory_Upload;
        page = at1VkDeviceCreateBuffer(device, &bd);
        if (!page) return 4;
    }
    const auto replace = [&](unsigned slot) {
        for (auto set : queue[slot]) at1VkDescriptorSetRelease(set);
        for (unsigned draw = 0; draw < draws; ++draw) {
            std::array<At1VkDescriptorSetEntry, 2> entries{
                AT1_VK_DESCRIPTOR_SET_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            for (unsigned index = 0; index < entries.size(); ++index) {
                entries[index].binding = index;
                entries[index].buffer = pages[slot];
                entries[index].offset = draw * 256;
                entries[index].size = 128;
            }
            auto sd = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            sd.layout = layout;
            sd.entryCount = entries.size();
            sd.entries = entries.data();
            queue[slot][draw] = at1VkDeviceCreateDescriptorSet(device, &sd);
            if (!queue[slot][draw]) return false;
        }
        return true;
    };
    for (unsigned slot = 0; slot < retained; ++slot) if (!replace(slot)) return 5;
    std::vector<double> samples;
    unsigned next = 0;
    for (unsigned round = 0; round < 9; ++round) {
        const auto start = cpu_us();
        for (unsigned frame = 0; frame < advances; ++frame) {
            if (!replace(next)) return 6;
            next = (next + 1) % retained;
        }
        samples.push_back(cpu_us() - start);
    }
    At1VkResourceCounts held{};
    at1VkGetResourceCounts(device, &held);
    if (held.descriptorSets != retained * draws) return 7;
    for (const auto &generation : queue) for (auto set : generation) at1VkDescriptorSetRelease(set);
    for (auto page : pages) at1VkBufferRelease(page);
    At1VkResourceCounts retired{};
    at1VkGetResourceCounts(device, &retired);
    if (retired.descriptorSets || retired.buffers) return 8;
    std::sort(samples.begin(), samples.end());
    std::printf("{\"retained_generations\":%u,\"draws_per_generation\":%u,\"admissions_per_round\":%u,"
                "\"measured_rounds\":%zu,\"thread_cpu_median_us\":%.3f,\"thread_cpu_min_us\":%.3f,"
                "\"thread_cpu_max_us\":%.3f,\"retained_descriptor_sets\":%u,"
                "\"resources_retired\":true,\"errors\":%u}\n",
                retained, draws, advances * draws, samples.size(), samples[samples.size()/2],
                samples.front(), samples.back(), unsigned(held.descriptorSets), errors);
    at1VkDescriptorSetLayoutRelease(layout);
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
    return errors ? 9 : 0;
}
