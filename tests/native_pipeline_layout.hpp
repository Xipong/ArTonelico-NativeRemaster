#pragma once
#include "vulkan_offscreen.hpp"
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
        std::vector<Owned<At1VkDescriptorSetLayout, at1VkDescriptorSetLayoutRelease>> owners;
        owners.reserve(sets.size());
        groups.reserve(sets.size());
        for(const auto entries:sets) {
            auto set=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            set.entryCount=entries.size();set.entries=entries.begin();
            owners.emplace_back(at1VkDeviceCreateDescriptorSetLayout(device,&set));
            require(bool(owners.back()), "test descriptor layout creation failed");
            groups.push_back(owners.back().get());
        }
        auto layout=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout.descriptorSetLayoutCount=groups.size();layout.descriptorSetLayouts=groups.data();
        layout.pushConstantBytes=push_bytes;
        value=at1VkDeviceCreatePipelineLayout(device,&layout);
        require(bool(value), "test pipeline layout creation failed");
        for (auto &group : owners) group.release();
    }
    ~NativePipelineLayout() {
        if(value)at1VkPipelineLayoutRelease(value);
        for(const auto group:groups)at1VkDescriptorSetLayoutRelease(group);
    }
    NativePipelineLayout(const NativePipelineLayout &)=delete;
};
}
