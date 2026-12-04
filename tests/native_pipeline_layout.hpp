#pragma once
#include <at1/hal.h>
#include <initializer_list>
#include <stdexcept>
#include <vector>

namespace hal_test {
inline At1HalBindGroupLayoutEntry buffer_binding(unsigned binding,At1HalBufferBindingType type,
        At1HalShaderStage stages=At1HalShaderStage_Vertex|At1HalShaderStage_Fragment|At1HalShaderStage_Compute) {
    auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding=binding;entry.visibility=stages;entry.buffer.type=type;return entry;
}
inline At1HalBindGroupLayoutEntry image_binding(unsigned binding,At1HalTextureSampleType type,
        At1HalShaderStage stages=At1HalShaderStage_Fragment|At1HalShaderStage_Compute) {
    auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding=binding;entry.visibility=stages;
    entry.texture.sampleType=type;entry.texture.viewDimension=At1HalTextureViewDimension_2D;return entry;
}
inline At1HalBindGroupLayoutEntry sampler_binding(unsigned binding) {
    auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;entry.binding=binding;
    entry.visibility=At1HalShaderStage_Fragment|At1HalShaderStage_Compute;
    entry.sampler.type=At1HalSamplerBindingType_Filtering;return entry;
}
// Fixtures declare the interface exercised by the test. The shader never
// manufactures a descriptor layout or decides its owner's resource contract.
struct NativePipelineLayout {
    std::vector<At1HalBindGroupLayout> groups;
    At1HalPipelineLayout value{};
    NativePipelineLayout(At1HalDevice device,
            std::initializer_list<std::initializer_list<At1HalBindGroupLayoutEntry>> sets,
            unsigned push_bytes=0) {
        for(const auto entries:sets) {
            auto set=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            set.entryCount=entries.size();set.entries=entries.begin();
            const auto group=at1HalDeviceCreateBindGroupLayout(device,&set);
            if(!group)throw std::runtime_error("test descriptor layout creation failed");
            groups.push_back(group);
        }
        auto layout=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout.bindGroupLayoutCount=groups.size();layout.bindGroupLayouts=groups.data();
        layout.pushConstantBytes=push_bytes;
        value=at1HalDeviceCreatePipelineLayout(device,&layout);
        if(!value)throw std::runtime_error("test pipeline layout creation failed");
    }
    ~NativePipelineLayout() {
        if(value)at1HalPipelineLayoutRelease(value);
        for(const auto group:groups)at1HalBindGroupLayoutRelease(group);
    }
    NativePipelineLayout(const NativePipelineLayout &)=delete;
};
}
