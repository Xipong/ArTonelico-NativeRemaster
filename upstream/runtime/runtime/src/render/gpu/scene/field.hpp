#pragma once

#include "source.hpp"

namespace ps2::renderer::gpu::hw {

namespace internal {
inline bool field_capture_family(const std::uint32_t *s) {
    // Surface ownership resolves the different GS layouts before either
    // format reaches these native R32Uint and Depth32Float attachments.
    return s[3]==PSMCT24 && (s[6]==PSMZ16 || s[6]==PSMZ16S) && (s[7]&0xf0ffffffu)==0x44215u;
}

bool field_capture_material(const Look &look,const std::uint32_t *s);

inline bool field_capture_material(const Run &run,const std::uint32_t *s) {
    return run.snapshot_afail==1 && s[41]==0u && s[6]==PSMZ16S && field_capture_material(run.look,s);
}

struct FieldBatch {
    scene_snapshot_batch::Rect bounds{};
    std::uint64_t sample_count{};
    FieldMetadataBinding metadata;
    const live::LOp *first{};
    At1VkDescriptorSet live_inputs{};
    At1VkTexture input_color{},input_depth{},input_raster{};
    bool bind_live(At1VkTexture color,At1VkTexture depth,At1VkTexture raster) {
        if (live_inputs && color==input_color && depth==input_depth && raster==input_raster) return true;
        if (live_inputs) at1VkDescriptorSetRelease(std::exchange(live_inputs,nullptr));
        live_inputs=create_field_inputs(color,depth,raster);
        input_color=color; input_depth=depth;input_raster=raster;
        return live_inputs!=nullptr;
    }
    void reset() {
        metadata.reset(); first=nullptr; bounds={}; sample_count=0;
    }
    ~FieldBatch() { reset(); if (live_inputs) at1VkDescriptorSetRelease(live_inputs); }
};

// World gather/fold pairs can reuse gate words from an earlier pair without
// clearing holes. The low 18 bits are Z16 and the color/depth write flags;
// Screen waves still clear their prefix and use tag zero.
class WorldFieldScratch {
    std::uint32_t begin_{}, end_{}, epoch_{};
public:
    std::uint32_t prepare(At1VkEncoder encoder,std::uint32_t base,std::uint32_t count) {
        constexpr std::uint32_t last_epoch=(1u<<14)-1;
        constexpr std::uint32_t capacity=field_sample_bytes/8;
        if (!count || base>capacity || count>capacity-base)
            throw std::logic_error("Invalid World field scratch span");
        // The known interval is local to this recording and to this epoch
        // cycle. At first use or wrap, even a previously used word must be
        // cleared before it can participate in another cycle.
        if (epoch_==last_epoch) begin_=end_=epoch_=0;
        const auto limit=base+count;
        const auto clear=[&](std::uint32_t first,std::uint32_t last) {
            at1VkEncoderClearBuffer(encoder,g_gpu.field_samples,first*sizeof(std::uint32_t),
                (last-first)*sizeof(std::uint32_t));
        };
        if (begin_==end_ || base>end_ || limit<begin_) {
            clear(base,limit);
            begin_=base;end_=limit;
        } else {
            // [0,base) may still contain live Screen records, even if a
            // previous World pair could use it. Never clear that prefix.
            if (base<begin_) { clear(base,begin_);begin_=base; }
            if (limit>end_) {
                const auto grown=std::min(capacity,std::max(limit,end_+(end_-begin_)));
                clear(end_,grown);
                end_=grown;
            }
        }
        return ++epoch_;
    }
};

// One command-state owner per native render pass, shared by source and
// retained scene execution. A new pass starts with no inherited state.
class NativePassCommands {
    At1VkRenderPass pass_{};
    At1VkRenderDrawState state_{};
    bool clip_set_{}, constant_set_{};
public:
    explicit NativePassCommands(At1VkRenderPass pass=nullptr) : pass_(pass) {}
    NativePassCommands(const NativePassCommands &)=delete;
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
        draw_trace::direct_draw();
        at1VkRenderPassDrawWithState(pass_,&state_,count,instances,first,instance);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.setMask=state_.vertexMask=0;
    }
    void draw_indirect(At1VkBuffer arguments,std::uint64_t offset,unsigned draw_capacity,std::uint64_t count_offset,
                       unsigned candidates) {
        draw_trace::indirect_call(candidates,draw_capacity,g_gpu.world_indirect_count);
        if (g_gpu.world_indirect_count)
            at1VkRenderPassDrawIndirectCountWithState(pass_,&state_,arguments,offset,arguments,count_offset,draw_capacity);
        else
            at1VkRenderPassDrawIndirectWithState(pass_,&state_,arguments,offset,draw_capacity);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.setMask=state_.vertexMask=0;
    }
};

struct OrderedFieldDraw {
    const std::uint32_t *scissor{};
    std::uint32_t vertices{}, first{};
    At1VkDescriptorSet material{};
    At1VkBuffer vertex_buffer{};
};

// Gathering reads material textures and writes disjoint fragment records.
// A batch with authoritative D32 also rejects fragments below its initial Z16.
template<class At>
void record_field_gather(At1VkEncoder enc,unsigned width,unsigned height,At1VkDescriptorSet metadata,
                         std::uint32_t metadata_offset,At1VkDescriptorSet inputs,bool raster_depth,
                         At1VkBuffer vertices,unsigned count,At at) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata_offset : nullptr;
    auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    rd.label=sv("native field gather");
    rd.fieldSamples=g_gpu.field_samples;
    rd.renderArea[2]=width;
    rd.renderArea[3]=height;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    commands.pipeline(raster_depth ? g_gpu.field_gather_d32 : g_gpu.field_gather);
    at1VkRenderPassSetDescriptorSet(pass,2,inputs,0,nullptr);
    commands.binding(1,metadata,offset);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        commands.binding(0,item.material);
        commands.scissor(item.scissor);
        commands.draw(item.vertices,item.first,i);
    }
    at1VkRenderPassEnd(pass);
}

void record_world_feedback_gather(At1VkEncoder enc,unsigned width,unsigned height,
        const FieldMetadataBinding &metadata,const auto &paint,unsigned first,unsigned vertices,bool stock=false) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata.offset : nullptr;
    auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    rd.label=sv("native World feedback gather");
    rd.fieldSamples=g_gpu.field_samples;
    rd.renderArea[2]=width;rd.renderArea[3]=height;
    const auto pass=memlog::begin_render(enc,&rd);
    if (!pass) throw std::runtime_error("Cannot begin World feedback gather");
    NativePassCommands commands(pass);
    commands.pipeline(stock && g_gpu.world_feedback_gather_stock ? g_gpu.world_feedback_gather_stock : g_gpu.world_feedback_gather);
    commands.binding(0,paint.material,paint.material_offsets.data(),paint.material_offsets.size());
    commands.binding(1,paint.camera,&paint.camera_offset);
    at1VkRenderPassSetDescriptorSet(pass,2,metadata.group,offset ? 1u : 0u,offset);
    commands.vertices(0,paint.vertices);
    commands.scissor(paint.scissor.data());
    commands.draw(vertices,first);
    at1VkRenderPassEnd(pass);
}

template<class At>
void record_field_ordered(At1VkEncoder enc,At1VkRenderPassDescriptor rd,At1VkDescriptorSet inputs,
                          At1VkTexture color,At1VkTexture raw,At1VkBuffer vertices,unsigned count,At at,
                          std::span<const scene_snapshot_batch::Rect> regions,NativeDepthSync::CachedGroup &depth_input) {
    auto depth=*rd.depthStencilAttachment;
    depth.depthReadOnly=AT1_VK_TRUE;
    rd.depthStencilAttachment=&depth;
    rd.label=sv("native ordered field");
    rd.colorAttachmentCount=0;
    rd.orderedColor=color;
    rd.orderedDepth=raw;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    commands.pipeline(g_gpu.field_ordered);
    at1VkRenderPassSetDescriptorSet(pass,2,inputs,0,nullptr);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        commands.vertices(0,item.vertex_buffer ? item.vertex_buffer : vertices);
        commands.binding(0,item.material);
        commands.scissor(item.scissor);
        commands.draw(item.vertices,item.first);
    }
    at1VkRenderPassEnd(pass);
    live::native_depth_sync.sync_raster_depth_regions(enc,raw,depth.view,regions,depth_input);
}

void record_field_resolve(At1VkEncoder enc,At1VkRenderPassDescriptor rd,At1VkDescriptorSet metadata,
                          std::uint32_t metadata_offset,At1VkDescriptorSet inputs,bool raster_depth,
                          At1VkTexture color,At1VkTexture raw,scene_snapshot_batch::Rect box);

} // namespace

} // namespace ps2::renderer::gpu::hw
