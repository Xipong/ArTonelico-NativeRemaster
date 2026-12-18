#pragma once

#include <at1/vulkan.h>
#include <initializer_list>
#include <memory>
#include <span>
#include <type_traits>

// Initialization owns the temporary layout and shader. The pipeline and
// descriptor set layout outlive both and stay with the rendering subsystem.
namespace ps2::renderer::gpu::descriptors {
inline At1VkDescriptorSetLayout layout(At1VkDevice device,std::span<const At1VkDescriptorSetLayoutEntry> entries) {
    auto desc=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    desc.entryCount=entries.size();
    desc.entries=entries.data();
    return at1VkDeviceCreateDescriptorSetLayout(device,&desc);
}

inline At1VkDescriptorSetLayout layout(At1VkDevice device,std::initializer_list<At1VkDescriptorSetLayoutEntry> entries) {
    return layout(device,std::span(entries.begin(),entries.size()));
}

using Shader=std::unique_ptr<std::remove_pointer_t<At1VkShaderModule>,decltype(&at1VkShaderModuleRelease)>;
using PipelineLayout=std::unique_ptr<std::remove_pointer_t<At1VkPipelineLayout>,decltype(&at1VkPipelineLayoutRelease)>;

// Single-set programs have no raster push constants.
inline PipelineLayout single_set(At1VkDevice device,At1VkDescriptorSetLayout bindings) {
    auto desc=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    desc.descriptorSetLayoutCount=1;
    desc.descriptorSetLayouts=&bindings;
    return {at1VkDeviceCreatePipelineLayout(device,&desc),at1VkPipelineLayoutRelease};
}

inline At1VkComputePipeline compute(At1VkDevice device,At1VkPipelineLayout layout,
        At1VkShaderModule module,At1VkStringView entry,At1VkStringView label=AT1_VK_STRING_VIEW_INIT) {
    auto desc=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    desc.layout=layout;
    desc.compute.module=module;
    desc.compute.entryPoint=entry;
    desc.label=label;
    return at1VkDeviceCreateComputePipeline(device,&desc);
}
} // namespace ps2::renderer::gpu::descriptors
