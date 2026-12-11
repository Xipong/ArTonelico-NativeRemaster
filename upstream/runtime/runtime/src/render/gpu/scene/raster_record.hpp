#pragma once

#include "bindings.hpp"

namespace ps2::renderer::gpu::hw::live {

// The ordered source planner and the visual sampler resolve dependencies,
// batching and coverage before recording. This immutable command borrows their
// exact operands; recording neither rebuilds a source draw nor acquires leases.
struct RasterCommand {
    const Run &run;
    const Look &look;
    At1VkDescriptorSet material{};
    std::uint32_t vertices{};
    const RasterPipelines *prepared{};
    // The prepared pipeline may use storage feedback instead of a local
    // input attachment. Both contracts bind the pass's color view in set 1.
    At1VkDescriptorSet color_input{};
    std::span<const scene_snapshot_batch::Rect> regions{};
    bool clipped{};
    std::uint32_t first_instance{};
};

struct RasterRecorded {
    unsigned draws{};
    // Conservative program traits, used by the unclipped source planner.
    // They do not certify changed pixels when a clipped command emits no draw.
    bool complete{true},depth{},fragment_depth{};
};

// Both source and retained Screen work use this pass owner and emitter. The
// planners keep their own source frontiers and temporal/damage policies, while
// every ordinary, fused or conditional-depth draw has one recording contract.
class RasterRecorder {
    At1VkRenderPass pass_{};
    NativePassCommands commands_;
public:
    RasterRecorder()=default;
    RasterRecorder(const RasterRecorder &)=delete;
    ~RasterRecorder() { finish(); }
    explicit operator bool() const noexcept { return pass_!=nullptr; }
    bool begin(At1VkRenderPass pass,At1VkBuffer vertices) {
        assert(!pass_);
        pass_=pass;
        commands_.reset(pass);
        commands_.vertices(0,vertices);
        return pass!=nullptr;
    }
    void finish() {
        if (pass_) at1VkRenderPassEnd(std::exchange(pass_,nullptr));
        commands_.reset();
    }
    void vertices(At1VkBuffer value) {commands_.vertices(0,value);}
    RasterRecorded record(const RasterCommand &command) {
        RasterRecorded result;
        commands_.binding(0,command.material);
        if (command.color_input) commands_.binding(1,command.color_input);
        if (!command.clipped) commands_.scissor(command.run.scissor);
        const auto emit=[&](At1VkRenderPipeline pipeline,const Look &look,bool depth_only,
                            std::uint32_t first,std::uint32_t count) {
            if (!pipeline) {result.complete=false;return;}
            commands_.pipeline(pipeline);
            if (command.clipped) for (const auto part:command.regions) {
                commands_.scissor(part.x,part.y,part.w,part.h);
                commands_.draw(count,first,command.first_instance);
                ++result.draws;
            } else {
                commands_.draw(count,first,command.first_instance);
                ++result.draws;
            }
            if (writes_depth(look,depth_only)) {
                result.depth=true;
                result.fragment_depth|=look.sloped_depth || look.hardware_z;
            }
        };
        if (command.look.two_pass) {
            record_split_shapes(command.run,command.look,command.run.first_vertex,emit,
                                WorldPath::none,command.prepared);
        } else {
            const auto pipeline=command.prepared ? command.prepared->color :
                pipeline_for(command.look,false,WorldPath::none,command.color_input!=nullptr);
            emit(pipeline,command.look,false,command.run.first_vertex,command.vertices);
        }
        return result;
    }
};

} // namespace ps2::renderer::gpu::hw::live
