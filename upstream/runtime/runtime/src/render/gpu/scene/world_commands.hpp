#pragma once

#include "world_projection.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

struct WorldAttachments {
    At1VkTexture color{},exact{},depth{},shadow{},depth_snapshot{};
    At1VkDescriptorSet local_inputs{};
    At1VkRenderPassDescriptor pass(std::array<At1VkRenderPassColorAttachment,2> &colors,
            At1VkRenderPassDepthStencilAttachment &z) const {
        colors[0].view=color;
        colors[1].view=exact;
        for (auto &a:colors) { a.loadOp=At1VkLoadOp_Load; a.storeOp=At1VkStoreOp_Store; }
        z.view=depth; z.depthLoadOp=At1VkLoadOp_Load; z.depthStoreOp=At1VkStoreOp_Store;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label=sv("native resident world");
        desc.colorAttachmentCount=exact ? colors.size() : 1; desc.colorAttachments=colors.data();
        desc.depthStencilAttachment=depth ? &z : nullptr;
        return desc;
    }
};

struct WorldBindingTelemetry {
    unsigned hits{},creates{};
    void record(bool hit) { ++(hit ? hits : creates); }
    void trace(const char *route,std::uint64_t frame) const {
        std::fprintf(stderr,"[world-bindings] route=%s frame=%llu hits=%u creates=%u\n",
            route,static_cast<unsigned long long>(frame),hits,creates);
    }
};

enum WorldBucketSplit : unsigned {
    world_split_material=1u<<0, world_split_coverage=1u<<1, world_split_depth=1u<<2,
    world_split_scissor=1u<<3, world_split_texture=1u<<4, world_split_resource=1u<<5,
    world_split_order=1u<<6, world_split_block=1u<<7
};

class ReplayParameterSlab;
struct PreparedWorldRows {
    std::vector<PairedWorldVertex> vertices;
    std::uint64_t identity{};
    std::size_t bytes() const { return vertices.size()*sizeof(PairedWorldVertex); }
};
struct PreparedWorldInput {
    std::shared_ptr<const PreparedWorldRows> rows;
    ReplayParameterSlab *recording{};
    std::uint64_t window{};
    explicit operator bool() const { return bool(rows); }
};

struct WorldPaint {
    PreparedWorldInput literal{};
    At1VkBuffer vertices{};
    At1VkDescriptorSet material{},camera{};
    std::array<std::uint32_t,2> material_offsets{};
    std::uint32_t camera_offset{};
    std::array<std::uint32_t,4> scissor{};
    std::array<At1VkRenderPipeline,4> pipelines{};
    unsigned count{},first{},instance{};
    double blend_constant{};
    bool blend{},native{};
    bool copy_color{},copy_depth{};
    unsigned writes{};
    scene_snapshot_batch::Rect bounds{};
    bool indirect{},cull{},paired_coverage{};
    At1VkBuffer pose_page{},camera_page{};
    std::array<scene_source::Vector,2> mesh_bounds{};
    SceneBindingKey indirect_key{};
    std::uint32_t setup_words{};

    unsigned audit_coverage{},audit_depth{};

    // Vertex and instance ranges live in the GPU roster. The bound program
    // and fragment material stay fixed. Report every conflicting requirement
    // in the trace and stop at the first one when admitting an indirect draw.
    template<bool Diagnose=false>
    unsigned bucket_splits(const WorldPaint &other) const {
        const auto &a=indirect_key,&b=other.indirect_key;
        const bool pipeline=pipelines[0]!=other.pipelines[0];
        const bool material=pipeline || a.world!=b.world || blend!=other.blend ||
            (blend && blend_constant!=other.blend_constant);
        if (!Diagnose && material) return world_split_material;
        const bool resources=vertices!=other.vertices || a.setup!=b.setup || a.arena!=b.arena ||
            a.view!=b.view || a.program!=b.program || a.uv_left!=b.uv_left || a.uv_right!=b.uv_right ||
            a.setup_offset!=b.setup_offset || a.setup_size!=b.setup_size ||
            material_offsets[1]!=other.material_offsets[1];
        if (!Diagnose && resources) return world_split_resource;
        const bool texture=a.image!=b.image || a.sampler!=b.sampler;
        if (!Diagnose && texture) return world_split_texture;
        const bool order=a.source!=b.source || a.destination!=b.destination;
        if (!Diagnose && order) return world_split_order;
        const bool depth=a.depth!=b.depth;
        const bool scissor_split=scissor!=other.scissor;
        if constexpr (!Diagnose)
            return depth ? world_split_depth : scissor_split ? world_split_scissor : 0u;
        const bool extra_direct_pipeline=!indirect && !other.indirect && pipelines!=other.pipelines;
        const bool coverage=(pipeline || extra_direct_pipeline) && native==other.native &&
            audit_coverage!=other.audit_coverage;
        const bool depth_pipeline=(pipeline || extra_direct_pipeline) && audit_depth!=other.audit_depth;
        return unsigned(material || extra_direct_pipeline)*world_split_material |
            unsigned(resources)*world_split_resource | unsigned(texture)*world_split_texture |
            unsigned(order || native!=other.native || indirect!=other.indirect)*world_split_order |
            unsigned(depth || depth_pipeline)*world_split_depth | unsigned(scissor_split)*world_split_scissor |
            unsigned(coverage)*world_split_coverage;
    }
    bool same_bucket(const WorldPaint &other) const { return !bucket_splits(other); }
    void paint_bucket(NativePassCommands &commands,At1VkDescriptorSet input,std::uint32_t offset,
                        unsigned first_candidate,unsigned candidates,unsigned draw_capacity,unsigned bucket,
                        std::uint64_t command_base,At1VkBuffer identity,NativeBufferSlice authored,
                        unsigned first_command) const {
        commands.vertices(0,vertices);
        commands.vertices(1,identity ? identity : g_gpu.world_indirect_commands,identity ? 0 : command_base+world_indirect_roster_offset,
                          world_indirect_roster_bytes);
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,input,&offset);
        commands.scissor(scissor.data());
        if (blend) commands.blend(blend_constant);
        commands.pipeline(pipelines[0]);
        if (identity) {
            if (authored.buffer)
                commands.draw_indirect(authored.buffer,authored.offset+16ull*first_command,draw_capacity,
                    authored.offset+authored.size+16ull*bucket,candidates);
            else commands.draw(count,first,first_candidate,candidates);
            return;
        }
        commands.draw_indirect(g_gpu.world_indirect_commands,command_base+16ull*first_candidate,draw_capacity,
                               command_base+16ull*(world_indirect_limit+bucket),candidates);
    }

    void bind_direct(NativePassCommands &commands) const {
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,camera,&camera_offset);
    }
    void bind_raster(NativePassCommands &commands) const {
        bind_direct(commands);
        commands.vertices(0,vertices);
        const auto box=raster_bounds();
        commands.scissor(box.x,box.y,box.w,box.h);
        if (blend) commands.blend(blend_constant);
    }
    scene_snapshot_batch::Rect raster_bounds() const {
        if(copy_color || copy_depth)return bounds;
        return {scissor[0],scissor[1],scissor[2],scissor[3]};
    }
    unsigned paint(NativePassCommands &commands) const {
        bind_raster(commands);
        if (paired_coverage) {
            // The passed and failed gates cannot write the same sample of
            // one triangle. Alternate their local order so adjacent equal
            // gates share a vertex span without changing triangle order.
            constexpr unsigned triangle=3;
            unsigned gate=0;
            const auto draw_gate=[&](unsigned size,unsigned start) {
                commands.pipeline(pipelines[gate]);
                commands.draw(size,start,instance);
                gate^=1;
            };
            const auto last=first+count-triangle;
            draw_gate(triangle,first);
            for (unsigned start=first;start<last;start+=triangle)
                draw_gate(2*triangle,start);
            draw_gate(triangle,last);
            const auto passes=count/triangle+1;
            if (draw_trace::current) [[unlikely]] draw_trace::current->coverage_passes+=passes;
            return passes;
        }
        unsigned draws=0;
        for (const auto pipeline:pipelines) {
            if (!pipeline) break;
            commands.pipeline(pipeline);
            commands.draw(count,first,instance);
            ++draws;
        }
        if (draws>1 && draw_trace::current) [[unlikely]] draw_trace::current->coverage_passes+=draws;
        return draws;
    }
};

// Raster buckets are contiguous physical bindings. An indirect API call is
// one bucket. Adjacent direct paint records with equivalent bindings share
// one material bucket while emitting their own direct and coverage work.
class WorldDrawBucketAudit {
    std::optional<WorldPaint> previous_;
    unsigned frontier_{},previous_flush_{},previous_block_{},previous_ordinal_{};
    bool seen_{};
    const bool verbose_;
    const std::uint64_t stream_;
    static std::uint64_t stream(bool enabled) {
        static std::atomic_uint64_t serial{};
        return enabled ? ++serial : 0;
    }
    static unsigned coverage(const pc_material::Material &material) {
        unsigned key=material.pass_count;
        for (unsigned i=0;i<material.pass_count;++i) {
            const auto &pass=material.passes[i];
            key |= (unsigned(pass.gate) | (unsigned(pass.alpha_only)<<4))<<(3+5*i);
        }
        return key;
    }
public:
    WorldDrawBucketAudit() : verbose_(draw_trace::bucket_details()),stream_(stream(verbose_)) {}
    void frontier(unsigned reasons) {
        if (seen_) frontier_|=reasons;
        previous_.reset();
    }
    void bucket(const WorldPaint &run,unsigned ordinal,unsigned capacity,
                unsigned flush=0,unsigned block=0,unsigned bucket=0,bool instanced=false) {
        unsigned reasons=frontier_;
        if (previous_) {
            reasons|=previous_->bucket_splits<true>(run);
            if (previous_->camera_page!=run.camera_page || previous_->pose_page!=run.pose_page ||
                (!run.indirect && !previous_->indirect && previous_->camera!=run.camera))
                reasons|=world_split_resource;
            if (previous_->indirect && run.indirect && previous_flush_==flush && previous_block_!=block)
                reasons|=world_split_block;
        }
        const bool start=!seen_;
        if (start || reasons || run.indirect) {
            ++draw_trace::current->material_buckets;
            if (verbose_) {
                const auto id=draw_trace::current->id();
                std::fprintf(stderr,
                    "[world-bucket-boundary] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u prior=%u "
                    "start=%u reasons=%u kind=%s flush=%u block=%u bucket=%u records=%u\n",
                    id.route,draw_trace::number(id.source),draw_trace::number(id.next),
                    draw_trace::number(id.serial),draw_trace::number(stream_),ordinal,
                    previous_ordinal_,unsigned(start),reasons,instanced ? "instanced" : run.indirect ? "indirect" : "direct",
                    flush,block,bucket,capacity);
            }
        }
        seen_=true;
        frontier_=0;
        previous_=run;previous_ordinal_=ordinal+capacity-1;
        previous_flush_=flush;previous_block_=block;
    }
    void direct(const WorldPaint &run,unsigned ordinal,unsigned calls,unsigned flush=0) {
        if (!calls) return;
        bucket(run,ordinal,1,flush);
        if (!verbose_) return;
        const auto id=draw_trace::current->id();
        std::fprintf(stderr,
            "[world-direct-record] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u calls=%u\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),draw_trace::number(id.serial),
            draw_trace::number(stream_),ordinal,calls);
    }
    void object(unsigned ordinal,const WorldInstance &node,const SceneDepth &depth,const pc_material::Material &material,
                WorldPaint *paint,unsigned vertices,unsigned instances,const char *decision) const {
        const auto depth_mask=node.material->setup[23];
        const unsigned gates=coverage(material);
        const unsigned domain=unsigned(depth.z16_range) | (unsigned(depth.z24_range)<<1) |
            (unsigned(depth.exact_float_view)<<2) | (unsigned(depth.integer_pending())<<3);
        if (paint) {
            paint->audit_coverage=paint->native ? gates :
                (unsigned(paint->pipelines[1]!=nullptr) | (unsigned(node.material->look.two_pass)<<6));
            paint->audit_depth=unsigned(material.depth) | (unsigned(material.uses_depth())<<2) |
                (unsigned(paint->copy_depth)<<3);
        }
        if (!verbose_) return;
        const auto id=draw_trace::current->id();
        const auto &object=node.source.object;
        std::uint64_t setup=14695981039346656037ull;
        for (const auto word:node.material->setup) setup=(setup^word)*1099511628211ull;
        std::uint64_t image=0;
        if (const auto &replacement=node.material->replacement) {
            for (const unsigned char value:replacement->source.image->key) image=(image^value)*1099511628211ull;
        } else if (const auto &texture=node.material->native_image) {
            const auto key=texture->key();
            const auto add=[&](std::uint64_t word){ image=(image^word)*1099511628211ull; };
            add(key.base);
            add(key.palette);
            add((std::uint64_t(key.width)<<32)|key.height);
            add(key.levels);
            add((std::uint64_t(key.texa)<<1)|key.aem);
            add(key.palette_format);
            for (const auto mip:key.mips) add(mip);
        }
        const auto &scissor=node.scissor;
        std::fprintf(stderr,
            "[world-object-path] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u "
            "lifetime=%llu instance=%llu resource=%llu mesh=%llu setup=%016llx image=%016llx decision=%s "
            "depth_owner=%llu depth_mask=%08x depth_domain=%u depth_compare=%u effect=%u "
            "coverage=%u alpha_compare=%u alpha_ref=%u afail=%u texture_format=%x atlas=%u atlas_min=%u atlas_max=%u atlas_fold=%u "
            "native=%u indirect=%u gpu_cull=%u color_snapshot=%u depth_snapshot=%u "
            "vertices=%u instances=%u step=%u scissor=%u,%u,%u,%u\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),
            draw_trace::number(id.serial),draw_trace::number(stream_),ordinal,
            draw_trace::number(object.lifetime),draw_trace::number(object.instance),
            draw_trace::number(object.resource),draw_trace::number(object.geometry->revision),
            draw_trace::number(setup),draw_trace::number(image),decision,draw_trace::number(depth.resource),
            depth_mask,domain,unsigned(material.depth),unsigned(material.effect),gates,unsigned(material.alpha),unsigned(material.reference),
            unsigned(node.material->authored.alpha_fail),node.material->setup[14],unsigned(node.material->atlas_alpha.known),
            node.material->atlas_alpha.minimum,node.material->atlas_alpha.maximum,
            unsigned(material.exact_texel_filter),unsigned(paint && paint->native),unsigned(paint && paint->indirect),unsigned(paint && paint->cull),
            unsigned(paint && paint->copy_color),unsigned(paint && paint->copy_depth),vertices,instances,
            paint ? paint->count : 0,scissor[0],scissor[1],scissor[2],scissor[3]);
    }
};

// Buffer reservations belong to the Vulkan encoder through cancellation or
// queue retirement. The retained pages limit idle memory, never the number of
// live source readers or the maximum size of a composition.
class ReplayParameterSlab {
    At1VkDevice device_;
    At1VkEncoder encoder_;
    At1VkBufferUsage usage_;
    std::span<SceneBuffer> cache_;
    const char *label_;
    WorldVertexPages *vertex_pages_{};
    std::size_t cache_slot_{};
    std::uint64_t generation_{};
    std::uint64_t recording_{},planned_offset_{},planned_window_{};
    At1VkBuffer destination_{};
    std::byte *mapped_{};
    std::uint64_t alignment_{},capacity_{},next_{},used_{},payload_{},published_{};
    bool cached_{};
    unsigned slices_{};

    static std::uint64_t identity() {
        static std::uint64_t serial{};
        if(!++serial)throw std::runtime_error("Prepared vertex recording identity exhausted");
        return serial;
    }

    std::uint64_t align(std::uint64_t bytes) const {
        return (bytes+alignment_-1)/alignment_*alignment_;
    }
    void query_limits() {
        if (capacity_) return;
        auto limits=AT1_VK_LIMITS_INIT;
        if (at1VkDeviceGetLimits(device_,&limits)!=At1VkStatus_Success)
            throw std::runtime_error("Cannot query Vulkan replay upload limits");
        const auto uniform=(usage_&At1VkBufferUsage_Uniform) ? limits.minUniformBufferOffsetAlignment : 1u;
        const auto storage=(usage_&At1VkBufferUsage_Storage) ? limits.minStorageBufferOffsetAlignment : 1u;
        // A vertex-only page is flushed as one upload. Contiguous mesh
        // records need no per-slice descriptor or flush alignment.
        alignment_=usage_==At1VkBufferUsage_Vertex ? 4u :
            std::max<std::uint64_t>({4,uniform,storage,limits.nonCoherentAtomSize});
        // The indirect reader can expose the whole parameter page as
        // storage even when the draw binds an individual uniform slice.
        capacity_=std::min<std::uint64_t>({limits.maxBufferSize,limits.maxStorageBufferBindingSize,2ull<<20});
    }
    void acquire(std::size_t binding_range) {
        query_limits();
        if (binding_range>capacity_)
            throw std::runtime_error("Replay parameter binding exceeds the upload page capacity");
        const auto reserve=[&](At1VkBuffer buffer,std::size_t slot) {
            mapped_=static_cast<std::byte *>(at1VkEncoderReserveUpload(encoder_,buffer,capacity_));
            if (mapped_) {
                destination_=buffer;cache_slot_=slot;
                if(vertex_pages_) {
                    generation_=identity();
                    if(slot<cache_.size())vertex_pages_->publications[slot]={generation_,capacity_};
                }
            }
            return mapped_!=nullptr;
        };
        cached_=true;
        for (std::size_t i=0;i<cache_.size();++i)
            if (cache_[i] && reserve(cache_[i].get(),i)) return;

        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label=sv(label_);desc.size=capacity_;desc.usage=usage_;desc.memory=At1VkMemory_Upload;
        SceneBuffer page(at1VkDeviceCreateBuffer(device_,&desc),at1VkBufferRelease);
        const auto empty=std::ranges::find(cache_,nullptr);
        const auto slot=std::size_t(empty-cache_.begin());
        if (!page || !reserve(page.get(),slot))
            throw std::runtime_error("Cannot reserve a new Vulkan replay upload page");
        // The native reservation already owns this buffer. Retain only the
        // ordinary working set on the CPU after its last queued consumer.
        cached_=empty!=cache_.end();
        if (cached_) *empty=std::move(page);
    }
public:
    ReplayParameterSlab(At1VkDevice device,At1VkEncoder encoder,At1VkBufferUsage usage,
                        std::span<SceneBuffer> cache,const char *label,WorldVertexPages *vertex_pages=nullptr)
        :device_(device),encoder_(encoder),usage_(usage),cache_(cache),label_(label),vertex_pages_(vertex_pages),
         recording_(vertex_pages ? at1VkEncoderGetRecordingId(encoder) : 0) {}
    ReplayParameterSlab(const ReplayParameterSlab &)=delete;

    bool fits_page(std::uint64_t bytes) {
        query_limits();
        return bytes<=capacity_;
    }
    // Keep the original source-stream page boundaries even when an earlier
    // run reuses resident vertices and consumes no physical upload space.
    std::uint64_t plan(std::uint64_t bytes) {
        query_limits();
        assert(bytes && bytes<=capacity_);
        if(bytes>capacity_-planned_offset_) {planned_offset_=0;++planned_window_;}
        planned_offset_+=align(bytes);
        return planned_window_;
    }
    std::uint64_t recording() const { return recording_; }

    template<class Write>
    NativeBufferSlice append(std::size_t bytes,std::size_t binding_range,Write write) {
        // Dynamic offsets must expose the full descriptor range, including
        // the unused tail of an indirect block.
        if (!bytes || bytes>binding_range)
            throw std::logic_error("Replay parameter payload exceeds its binding range or is empty");
        if (destination_ && binding_range>capacity_-next_ && !finish())
            throw std::runtime_error("Cannot seal a filled Vulkan replay upload page");
        if (!destination_) acquire(binding_range);
        const auto offset=next_;
        next_=std::min(capacity_,next_+align(bytes));
        std::memset(mapped_+used_,0,offset-used_);
        write(mapped_+offset);
        used_=offset+bytes;payload_+=bytes;++slices_;
        return {destination_,offset,bytes};
    }
    template<class T>
    NativeBufferSlice append(const T &value) {
        static_assert(sizeof(T)%4==0);
        return append(sizeof(T),sizeof(T),[&](auto out){std::memcpy(out,&value,sizeof(T));});
    }
    WorldVertexPages::Receipt receipt(const NativeBufferSlice &slice) const {
        assert(vertex_pages_ && slice.buffer==destination_);
        return {generation_,slice.offset,slice.size};
    }
    NativeBufferSlice reuse(const WorldVertexPages::Receipt &receipt) {
        if(!receipt.generation || receipt.generation!=generation_ || receipt.offset>used_ ||
           receipt.size>used_-receipt.offset)return {};
        return {destination_,receipt.offset,receipt.size};
    }
    void mark_reused() {
        if(vertex_pages_ && cache_slot_<cache_.size())vertex_pages_->publications[cache_slot_].reused=true;
    }
    bool finish() {
        if (destination_ && !at1VkEncoderSealUpload(encoder_,destination_,used_)) return false;
        if(destination_ && vertex_pages_ && cache_slot_<cache_.size()) {
            auto &publication=vertex_pages_->publications[cache_slot_];
            if(publication.generation==generation_)publication.bytes=used_;
        }
        published_+=used_;destination_=nullptr;mapped_=nullptr;next_=used_=generation_=0;
        return true;
    }
    bool cached() const { return cached_; }
    unsigned slices() const { return slices_; }
    std::uint64_t payload_bytes() const { return payload_; }
    std::uint64_t copy_bytes() const { return published_+used_; }
};

// A rigid triangle reads the same camera × local chart at every corner.

} // namespace live
} // namespace ps2::renderer::gpu::hw
