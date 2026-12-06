#pragma once

#include <at1/vulkan.h>
#include <cstdint>

// A descriptor retains the source and the immutable projection page that
// define it. Recorded commands acquire their own reference when binding it.
namespace ps2::renderer::gpu::hw {
class NativeRgbBinding {
    At1VkDescriptorSet group_{};
    const void *source_{};
    At1VkBuffer projection_{};
    std::uint64_t offset_{};
public:
    NativeRgbBinding()=default;
    NativeRgbBinding(const NativeRgbBinding &)=delete;
    NativeRgbBinding &operator=(const NativeRgbBinding &)=delete;
    ~NativeRgbBinding() { reset(); }

    void reset() {
        if(group_)at1VkDescriptorSetRelease(group_);
        group_=nullptr;
    }
    template<class Make>
    At1VkDescriptorSet get(const void *source,At1VkBuffer projection,std::uint64_t offset,Make make) {
        if (!group_ || source_!=source || projection_!=projection || offset_!=offset) {
            const auto group=make();
            reset();
            group_=group;source_=source;projection_=projection;offset_=offset;
        }
        return group_;
    }
};
}
