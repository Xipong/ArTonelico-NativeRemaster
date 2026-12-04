#pragma once
#include <at1/vulkan.h>
#include <initializer_list>
#include <stdexcept>
#include <vector>

namespace vulkan_test {
inline At1VkDescriptorSetLayoutEntry binding(unsigned number, At1VkDescriptorType type,
        At1VkShaderStage stages = At1VkShaderStage_Vertex | At1VkShaderStage_Fragment | At1VkShaderStage_Compute) {
    return {number, stages, type};
}
// Fixtures declare the interface exercised by the test. The shader never
// manufactures a descriptor layout or decides its owner's resource contract.
struct NativePipelineLayout {
    std::vector<At1VkDescriptorSetLayout> groups;
    At1VkPipelineLayout value{};
    NativePipelineLayout(At1VkDevice device,
            std::initializer_list<std::initializer_list<At1VkDescriptorSetLayoutEntry>> sets,
            unsigned push_bytes=0) {
        for(const auto entries:sets) {
            auto set=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            set.entryCount=entries.size();set.entries=entries.begin();
            const auto group=at1VkDeviceCreateDescriptorSetLayout(device,&set);
            if(!group)throw std::runtime_error("test descriptor layout creation failed");
            groups.push_back(group);
        }
        auto layout=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout.descriptorSetLayoutCount=groups.size();layout.descriptorSetLayouts=groups.data();
        layout.pushConstantBytes=push_bytes;
        value=at1VkDeviceCreatePipelineLayout(device,&layout);
        if(!value)throw std::runtime_error("test pipeline layout creation failed");
    }
    ~NativePipelineLayout() {
        if(value)at1VkPipelineLayoutRelease(value);
        for(const auto group:groups)at1VkDescriptorSetLayoutRelease(group);
    }
    NativePipelineLayout(const NativePipelineLayout &)=delete;
};
}
