#pragma once

#include <at1/vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace at1::vulkan_draw_calls {

// A runtime diagnostic may observe draw calls through the scene painter.
// Standalone users of the painter leave the counter unset.
inline thread_local std::uint64_t *current{};

inline void record() {
    if (current) [[unlikely]] ++*current;
}

// One command-state owner per native render pass, shared by source and
// retained scene execution. A new pass starts with no inherited state.
class Commands {
protected:
    At1VkRenderPass pass_{};
    At1VkRenderDrawState state_{};
    bool clip_set_{}, constant_set_{};
    void applied() {
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.setMask=state_.vertexMask=0;
    }
public:
    explicit Commands(At1VkRenderPass pass=nullptr) : pass_(pass) {}
    Commands(const Commands &)=delete;
    void reset(At1VkRenderPass pass=nullptr) {
        // The encoder retains applied handles through its submission fence.
        pass_=pass;state_={};clip_set_=constant_set_=false;
    }
    void pipeline(At1VkRenderPipeline value) {
        if (state_.pipeline==value) return;
        state_.pipeline=value;
        state_.setPipeline=true;
    }
    void binding(unsigned slot,At1VkDescriptorSet group,const std::uint32_t *dynamic=nullptr,unsigned count=1) {
        auto &previous=state_.sets[slot];
        count=dynamic ? std::min(2u,count) : 0u;
        if (previous.set==group && previous.offsetCount==count &&
            (!count || std::equal(dynamic,dynamic+count,previous.offsets))) return;
        previous.set=group;
        previous.offsetCount=count;
        if (count) std::copy_n(dynamic,count,previous.offsets);
        state_.setMask|=1u<<slot;
    }
    void vertices(unsigned slot,At1VkBuffer buffer,std::uint64_t offset=0,std::uint64_t size=AT1_VK_WHOLE_SIZE) {
        auto &previous=state_.streams[slot];
        if (previous.buffer==buffer && previous.offset==offset && previous.size==size) return;
        previous={buffer,offset,size};
        state_.vertexMask|=1u<<slot;
    }
    void scissor(std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
        const std::array value{x,y,w,h};
        if (clip_set_ && std::equal(value.begin(),value.end(),state_.scissor)) return;
        std::ranges::copy(value,state_.scissor);
        clip_set_=true;state_.setScissor=true;
    }
    void scissor(const std::uint32_t *s) { scissor(s[0],s[1],s[2],s[3]); }
    void blend(double value) {
        if (constant_set_ && state_.blend.r==value) return;
        state_.blend={value,value,value,value};
        constant_set_=true;state_.setBlend=true;
    }
    void draw(std::uint32_t count,std::uint32_t first,std::uint32_t instance=0,std::uint32_t instances=1) {
        at1VkRenderPassDrawWithState(pass_,&state_,count,instances,first,instance);
        applied();
    }
};

} // namespace at1::vulkan_draw_calls
