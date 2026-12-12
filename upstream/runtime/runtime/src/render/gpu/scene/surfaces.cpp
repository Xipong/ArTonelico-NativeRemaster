#include "at1_pointer_trace.hpp"
// Color/depth ownership, snapshots and checkpoint surface import/export.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

std::optional<SeedDepthValue> full_z16s_seed(std::span<const Vtx> vertices,
        std::span<const std::uint32_t,4> scissor,unsigned w,unsigned h,unsigned lw,unsigned lh,
        unsigned zpsm,unsigned mask,unsigned origin,bool sloped,bool fragment_z) noexcept {
    if(zpsm!=0x3au || mask!=0xffffu || vertices.size()!=6 || !w || !h || !lw || !lh ||
       scissor[0] || scissor[1] || scissor[2]!=w || scissor[3]!=h || (!fragment_z && origin>mask)) return {};
    const auto &a=vertices[0],&d=vertices[4];
    if(a.x>0 || a.y>0 || d.x<float(lw) || d.y<float(lh)) return {};
    const std::array<float,6> x{a.x,d.x,a.x,d.x,d.x,a.x},y{a.y,a.y,d.y,a.y,d.y,d.y};
    const auto vertex_z=sloped ? 0.f : static_cast<float>(std::min(origin,0xffffffu))/16777216.f;
    for(unsigned i=0;i<6;++i) {
        const auto &v=vertices[i];
        if(!std::isfinite(v.x) || !std::isfinite(v.y) || v.x!=x[i] || v.y!=y[i] || v.z!=vertex_z) return {};
    }
    const auto raw=static_cast<std::uint16_t>(std::min(origin,mask));
    // A nonzero fixed-function raster depth is still copied. The native
    // fragment entry writes min(origin, mask) / 2^24 explicitly.
    return SeedDepthValue{raw,fragment_z || !origin};
}

At1VkTexture feedback_image(At1VkDevice device,unsigned width,unsigned height,At1VkTextureFormat format,bool snapshot) {
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.format=format;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    desc.sceneSnapshot=snapshot;
    const auto image=at1VkDeviceCreateTexture(device,&desc);
    if (!image)throw std::runtime_error("Cannot allocate sampled feedback image");
    return image;
}

bool screen_writes_zero_depth(const Run &run,const std::uint32_t *setup) noexcept {
    // One flat source origin supplies both the raw export and the fixed
    // raster Z at every corner. Positive zero is exact through viewport
    // mapping. A merged run may address more than one primitive setup.
    return run.shapes==1 && !setup[48] && !setup[49];
}

void pointer_color_write(Gen &g,std::uint64_t source) {
    g.checkpoint_color={};
    g.published_scene.reset();
    g.pointer_geometry.reset();
    if (!source || g.pointer_write_frame!=source) {
        g.pointer_author.reset();g.pointer_roster={};g.pointer_write_frame=source;
        if (g.dialogue_paint.source!=source) g.dialogue_paint={};
    }
}

bool retains_raster_draw(const LOp &op) {
    return op.kind==LOp::Draw && op.g->motion &&
        op.g->motion->depth_revision==op.g->depth_owner->motion_revision && !op.motion_clear &&
        !op.clear && !op.clear_color && !op.clear_depth && !op.motion_seed &&
        !op.sampled_color && (!op.src || (op.src==op.g && op.src_frozen));
}

bool logical_source_step(std::span<const LOp> suffix,std::uint32_t upto) noexcept {
    const auto &op=suffix.front();
    if (op.snapshot_consumer_distance==1 && suffix.size()>1 && suffix[1].after<=upto &&
        retains_raster_draw(suffix[1])) return true;
    if (op.src && op.src!=op.g) return false;
    switch (op.kind) {
    case LOp::SceneSeal:
    case LOp::LayoutCut:
    case LOp::Absorbed:
    case LOp::WorldUv: // Authored endpoint in host-visible storage.
        return true;
    case LOp::World:
        return owns_motion_prefix(op);
    case LOp::Draw:
        return op.motion_clear ? !op.overwrite_canvas_bank : retains_raster_draw(op);
    case LOp::VisualResolve:
        return !op.g->visual_dirty && (!op.read_shared_depth || !op.g->depth_owner ||
            !op.g->depth_owner->pending_recipe);
    default:
        return false;
    }
}

SceneForkReplacement fork_replacement(std::span<LOp> suffix,std::uint32_t upto,const Gen &destination) {
    LOp *first_draw=nullptr;
    // Every later fork is a barrier, so these walks cover disjoint suffixes.
    for (auto &op:suffix) {
        if (op.after>upto) return {nullptr,&op};
        if (op.kind==LOp::Absorbed || op.kind==LOp::WorldUv) continue;
        // A read of an independent image cannot observe the forked color or
        // change its shared depth. It must not force a preserving color copy.
        if (op.kind==LOp::VisualResolve && op.g!=&destination &&
            op.g->depth_owner!=destination.depth_owner) continue;
        if (op.kind!=LOp::Draw || op.g!=&destination || op.src || op.destination_snapshot)
            return {nullptr,&op};
        if (op.clear || op.clear_color || op.motion_clear ||
            (op.full_color_overwrite && (!op.motion_marked || op.motion_seed)))
            return {first_draw ? first_draw : &op,nullptr};
        // An RGB replacement must directly initialize the new attachment.
        // Keep any earlier operation or motion reader in its original order.
        if (!first_draw && op.full_rgb_overwrite && op.run_count==1 && !op.motion_marked)
            return {&op,&op,true};
        if (!op.clear_depth || op.run_count || op.surface_layout.color || op.motion_marked)
            return {nullptr,&op};
        if (!first_draw) first_draw=&op;
    }
    return {};
}

ResizeReplacement resize_replacement(std::span<LOp> suffix,std::uint32_t upto,const LOp &resize) {
    for(auto &writer:suffix) {
        if(writer.after>upto)break;
        if(writer.kind==LOp::Absorbed || writer.kind==LOp::WorldUv)continue;
        if(writer.kind==LOp::VisualResolve && writer.g && writer.g!=resize.g &&
           writer.g->color!=resize.g->color &&
           writer.g->depth_owner!=resize.g->depth_owner)continue;
        if(writer.g!=resize.g)break;
        if(writer.kind==LOp::SurfaceRestore)
            return {writer.surface_layout.color,writer.surface_layout.depth,&writer};
        if(writer.kind!=LOp::Draw || writer.src || writer.sampled_color ||
           writer.destination_snapshot || writer.motion_marked)break;
        if(writer.motion_clear) {
            // Deferred clears are not proof of physical initialization.
            // This exception is the already certified masked canvas clear.
            return {writer.overwrite_canvas_bank,writer.overwrite_canvas_bank,&writer};
        }
        const bool full_color=writer.full_color_overwrite && !writer.motion_seed && writer.run_count==1;
        const bool color=writer.clear || writer.clear_color || full_color;
        // For a depth-only proof, accept an attachment clear without draws.
        // Combined color replacement retains the original paired-clear proof.
        const bool depth=writer.clear || (writer.clear_depth && (color || !writer.run_count));
        if(resize.src && resize.src->color!=resize.g->color &&
           full_color && !writer.clear && !writer.clear_color)
            writer.initialize_replaced_color=true;
        return {color,depth,&writer};
    }
    return {};
}

SceneForkBarrier scene_fork_barrier(const LOp *op,std::uint32_t upto,const Gen &destination) {
    using Barrier=SceneForkBarrier;
    if (!op) return Barrier::encode_end;
    if (op->after>upto) return Barrier::encode_boundary;
    if (op->kind==LOp::SceneSeal || op->kind==LOp::SourceCopy || op->src==&destination)
        return Barrier::color_reader;
    if (op->destination_snapshot || op->kind==LOp::Copy) return Barrier::snapshot;
    if (op->kind==LOp::Draw && op->g==&destination)
        return op->surface_layout.color_format==1 ? Barrier::raster_rgb24 : Barrier::raster;
    if (op->kind==LOp::World && op->g==&destination) return Barrier::world;
    return Barrier::other;
}

bool clear_depth_planes(At1VkEncoder encoder,At1VkTexture raw,At1VkTexture floating,std::uint32_t value,
                        scene_snapshot_batch::Rect area,At1VkStringView label) {
    if (!raw && !floating)return true;
    auto exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    exact.view=raw;exact.loadOp=At1VkLoadOp_Clear;exact.storeOp=At1VkStoreOp_Store;
    exact.clearValue.r=double(value);
    auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=floating;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
    depth.depthClearValue=float(value)/16777216.f;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.label=label;
    desc.colorAttachmentCount=raw ? 1 : 0;
    desc.colorAttachments=raw ? &exact : nullptr;
    desc.depthStencilAttachment=floating ? &depth : nullptr;
    desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
    desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
    const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
    if (!pass)return false;
    at1VkRenderPassEnd(pass);
    return true;
}

bool SceneDepth::allocate_integer(unsigned width,unsigned height,std::uint64_t trace_source,At1VkEncoder encoder) {
    if(integer) {
        if(encoder)integer_initialization.use(encoder);
        return true;
    }
    if(!width || !height)return false;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};desc.format=At1VkTextureFormat_R32Uint;
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_StorageBinding|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst;
    if(g_gpu.covered_field_pl)desc.usage|=At1VkTextureUsage_InputAttachment;
    const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-integer-depth" : nullptr,
        "graphics",trace_source,width,height,std::chrono::microseconds(250));
    if(encoder) {
        ::at1::vulkan::UploadStream initializer(g_gpu.ctx->device);
        auto capture=initializer.capture();
        using Image=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
        Image image(at1VkDeviceCreateTexture(g_gpu.ctx->device,&desc),at1VkTextureRelease);
        if(!image)return false;
        auto receipt=capture.seal();
        receipt.use(encoder);
        integer_initialization=std::move(receipt);
        integer=image.release();
    } else integer=at1VkDeviceCreateTexture(g_gpu.ctx->device,&desc);
    return integer!=nullptr;
}

void SceneDepth::materialize_integer(At1VkEncoder encoder,unsigned width,unsigned height,At1VkTexture floating,
                                     bool full_raster_read) {
    const auto recording=!integer || integer_materialization ? at1VkEncoderGetRecordingId(encoder) : 0;
    bool retry=false;
    if(integer) {
        if(!integer_initialization.pending())integer_materialization.reset();
        else if(integer_materialization && integer_materialization->recording!=recording) {
            IntegerMaterialization::restore(*this,*integer_materialization);
            retry=true;
        }
        integer_initialization.use(encoder);
        if(!retry)return;
    }
    if(!floating)floating=texture;
    if(!encoder || !floating)throw std::logic_error("Integer depth materialization has no recorder or D32 owner");
    if(!deferred_integer_clear && !raster_supplies_integer())
        throw std::logic_error("Independent integer depth has no retained raw representation");
    if(!integer) {
        auto materialization=std::make_unique<IntegerMaterialization>(*this,recording);
        if(!allocate_integer(width,height,0,encoder))throw std::runtime_error("Cannot allocate demanded integer depth");
        integer_materialization=std::move(materialization);
    }
    try {
        if(deferred_integer_clear && !(full_raster_read && authority==DepthAuthority::raster)) {
            if(!clear_depth_planes(encoder,integer,nullptr,*deferred_integer_clear))
                throw std::runtime_error("Cannot initialize demanded integer depth");
            deferred_integer_clear.reset();
        } else {
            // A D32-only import has no separately retained raw baseline. A
            // full raw read also needs every raster-derived texel immediately,
            // so its export initializes the image without a preceding clear.
            native_depth_sync.sync_authored_depth(encoder,floating,integer,{0,0,width,height},true,export_binding);
            deferred_integer_clear.reset();
            authority=DepthAuthority::paired_from_raster;
            reset_dirty_integer();
            // This export already served an integer consumer. Preserve its
            // demand so later native writers retain bounded export regions.
            sampled_integer_=true;
        }
        integer_materialization->recording=recording;
    } catch(...) {
        IntegerMaterialization::restore(*this,std::move(*integer_materialization));
        integer_materialization.reset();
        export_binding.reset();
        integer_initialization={};
        at1VkTextureRelease(std::exchange(integer,nullptr));
        throw;
    }
}

void SceneDepth::ensure_integer(At1VkEncoder encoder,unsigned width,unsigned height,At1VkTexture floating,
                               scene_snapshot_batch::Rect requested) {
    const scene_snapshot_batch::Rect extent{0,0,width,height};
    const bool full_read=!requested.area() || scene_snapshot_batch::intersection(extent,requested)==extent;
    materialize_integer(encoder,width,height,floating,full_read);
    // A resident paired image still has a raw consumer. Keep that demand
    // when the next native writer chooses how tightly to track dirty depth.
    if (!integer_pending()) {
        sampled_integer_=true;
        return;
    }
    const auto frame=tail_trace::source_frame;
    const bool trace=tail_trace::includes(frame);
    const auto begin=trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (!floating) floating=texture;
    if (!encoder || !floating || !integer || !width || !height)
        throw std::runtime_error("Native integer depth export has no source");
    // One descriptor belongs to this exact-depth owner. Repeated samples of
    // the same private D32 output reuse it; a different view replaces it.
    sampled_integer_=true;
    if (!integer_pending_in(requested)) return;
    const auto dirty=dirty_integer_.area() ? dirty_integer_ : scene_snapshot_batch::Rect{0,0,width,height};
    const auto box=requested.area() ? scene_snapshot_batch::intersection(dirty,requested) : dirty;
    if (!box.area())return;
    if (authority==DepthAuthority::raster && (box!=dirty || !raster_export_regions.empty())) {
        const auto prior=raster_export_regions.empty() ? std::span(&dirty,1) :
            std::span<const scene_snapshot_batch::Rect>(raster_export_regions);
        std::vector<scene_snapshot_batch::Rect> exported,remaining;
        for (const auto region:prior) {
            const auto part=scene_snapshot_batch::intersection(region,box);
            if (part.area()) exported.push_back(part);
            scene_snapshot_batch::outside(region,part,[&](auto rest){remaining.push_back(rest);});
        }
        std::uint64_t pixels=0;
        scene_snapshot_batch::emit_copy_regions(exported,[&](auto part) {
            native_depth_sync.sync_authored_depth(encoder,floating,integer,part,true,export_binding);
            pixels+=part.area();
        });
        raster_export_regions=std::move(remaining);
        dirty_integer_={};
        for (const auto rest:raster_export_regions) dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,rest);
        if (!dirty_integer_.area()) authority=DepthAuthority::paired_from_raster;
        if (raster_export_regions.size()>raster_export_region_limit) raster_export_regions.clear();
        if (trace && pixels) tail_trace::event("scene-depth-export",frame,true,pixels,begin,tail_trace::Clock::now());
        return;
    }
    if (!independent_writes.empty()) {
        std::vector<scene_snapshot_batch::Rect> remaining;
        std::uint64_t exported=0;
        for (const auto write:independent_writes) {
            const auto part=scene_snapshot_batch::intersection(write,box);
            if (!part.area()) { remaining.push_back(write);continue; }
            exported+=part.area();
            native_depth_sync.sync_authored_depth(encoder,floating,integer,part,false,export_binding);
            scene_snapshot_batch::outside(write,part,[&](auto rest){remaining.push_back(rest);});
        }
        independent_writes=std::move(remaining);
        dirty_integer_={};
        for (const auto rest:independent_writes) dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,rest);
        if (independent_writes.empty()) authority=DepthAuthority::paired;
        if (trace && exported) tail_trace::event("scene-depth-export",frame,false,exported,begin,tail_trace::Clock::now());
        return;
    }
    native_depth_sync.sync_authored_depth(encoder,floating,integer,box,authority==DepthAuthority::raster,export_binding);
    if(trace)tail_trace::event("scene-depth-export",frame,authority==DepthAuthority::raster,box.area(),
        begin,tail_trace::Clock::now());
    if (box==dirty) {
        if (authority==DepthAuthority::raster) authority=DepthAuthority::paired_from_raster;
        else authority=DepthAuthority::paired;
        dirty_integer_={};
    } else {
        dirty_integer_={};
        scene_snapshot_batch::outside(dirty,box,[&](auto remaining) {
            dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,remaining);
        });
    }
}

void publish_shared_depth() {
    if (!SC.target().valid || !SC.target().depth || !SC.target().gen || !SC.target().gen->depth_owner) return;
    for (auto &bank:retained_scenes())
        if (bank.owned() && bank.gen && bank.gen->depth_owner==SC.target().gen->depth_owner)
            bank.depth=true;
}

void publish_depth_write(bool depth) {
    if(!depth)return;
    const auto &writer=*SC.target().gen;
    writer.depth_owner->checkpoint_z={};
    writer.depth_owner->last_writer_color=writer.color_resource;
    for(auto &bank:retained_scenes()) if(bank.owned() && bank.gen) {
        const auto &other=*bank.gen;
        if(other.depth_owner->resource==writer.depth_owner->resource &&
           other.depth_owner!=writer.depth_owner)bank.depth=false;
    }
}

void make_depth(Gen &g,bool working_float,std::uint64_t trace_source) {
    if (g.depth_owner) return;
    auto owner = std::make_shared<SceneDepth>();
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<unsigned>(g.w),static_cast<unsigned>(g.h),1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_Depth32Float;
    // Retained native seeds can restore this canonical D32 plane directly.
    td.usage = At1VkTextureUsage_DepthStencilAttachment | At1VkTextureUsage_TextureBinding |
        At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst;
    if (working_float) {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-float-depth" : nullptr,
                                           "graphics",trace_source,g.w,g.h,std::chrono::microseconds(250));
        owner->texture = at1VkDeviceCreateTexture(g_gpu.ctx->device,&td);
    }
    g.depth = owner->texture;
    g.depth_owner = std::move(owner);
    g.depth_owner->allocate_integer(g.w,g.h,trace_source);
}

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w , std::uint32_t logical_h ,
                              bool depth ,std::uint64_t trace_source,
                              SceneColorStorage retained_color) {
    const hitch_history::Scope generation(trace_source ? "display-bank-make-gen" : nullptr,"graphics",trace_source,
                                         w,h,std::chrono::microseconds(250));
    Context &c = *g_gpu.ctx;
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    g->color_storage=std::move(retained_color);
    g->color=g->color_storage.get();
    g->raster_view={static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                    logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
    // The pool contains only generations whose commands were encoded and
    // handed off. Even then, a detached plane may still supply source imports
    // or texture aliases through the bridge (including after a readback).
    // Transfer only unleased backing storage; all picture IDs, cached groups,
    // attachment layout and author history belong to the old generation.
    for (auto &entry : LV.recycled) {
        if(g->color)break;
        if (!entry || !entry->sealed_color.expired() ||
            (entry->color_storage && entry->color_storage.use_count()!=1) ||
            entry->w != w || entry->h != h ||
            entry->logical_w != logical_w || entry->logical_h != logical_h || entry->scale != c.scale) continue;
        auto spare = std::move(entry);
        g->color_storage=std::move(spare->color_storage);
        g->color = std::exchange(spare->color, nullptr);
        g->backdrop_pixels=std::move(spare->backdrop_pixels);
        if (depth && spare->depth_owner && spare->depth_owner.use_count() == 1) {
            g->depth_owner = std::move(spare->depth_owner);
            g->depth_owner->clear_pending();
            g->depth_owner->checkpoint_z={};
            g->depth = g->depth_owner->texture;
        }
        break;
    }
    if(trace_source) {
        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1);
        hitch_history::mark("display-bank-recycle-mask","graphics",trace_source,g->id,recycled);
    }
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.trackDisplayPaint=logical_w!=0;
    td.usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_StorageBinding | At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopySrc;
    if (g_gpu.local_color_pl) td.usage |= At1VkTextureUsage_InputAttachment;
    if (logical_w) td.usage |= At1VkTextureUsage_CopyDst;
    if (!g->color) {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-color" : nullptr,
                                           "graphics",trace_source,w,h,std::chrono::microseconds(250));
        if(auto texture=at1VkDeviceCreateTexture(c.device,&td)) {
            g->color_storage=SceneColorStorage(texture,at1VkTextureRelease);
            g->color=g->color_storage.get();
        }
    }
    if (!g->color) return {};
    if (depth && !g->depth_owner) make_depth(*g,true,trace_source);
    if (depth && !g->depth) return {};
    return g;
}

Gen *writable_scene(Gen *old, SceneForkReason reason,std::uint64_t trace_source) try {
    if (!old) return nullptr;
    if (old->sealed_color.expired()) {
        // No reader requires a fork. This writer can change the existing
        // texture, so its next seal must identify a new paint.
        old->sealed_color_serial=0;
        return old;
    }
    const hitch_history::Scope fork_trace(trace_source ? "display-bank-fork-sealed-color" : nullptr,"graphics",
                                         trace_source,old->color_resource,old->id,std::chrono::microseconds(250));
    auto *bank=surface_target(old->color_resource);
    if(!bank || bank->gen.get()!=old)return nullptr;
    auto &owner=bank->gen;
    LV.retired.reserve(LV.retired.size()+1);
    LV.ops.reserve(LV.ops.size()+1);
    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,trace_source);
    if (!next || !next->color) return nullptr;
    // Source presentation never samples depth. Sharing this still-working
    // plane preserves partial writes without another full-frame transfer.
    next->depth = old->depth;
    next->depth_owner = old->depth_owner;
    next->widescreen = old->widescreen;
    next->x_scale = old->x_scale;
    next->surface_layout = old->surface_layout;
    next->color_resource = old->color_resource;
    next->requires_visual_scene=old->requires_visual_scene;
    auto *result = next.get();
    next->encounter_field=old->encounter_field;
    next->pointer_roster=old->pointer_roster;
    next->pointer_author=old->pointer_author;
    next->pointer_write_frame=old->pointer_write_frame;
    if (old->pointer_geometry) try {
        auto geometry=std::make_shared<desktop_input::PresentedGeometry>(*old->pointer_geometry);
        geometry->image=next->id;
        next->pointer_geometry=std::move(geometry);
    } catch (const std::bad_alloc &) {} // optional input cannot refuse a canonical draw
    auto &fork=push_op(LOp::SceneFork,result);
    fork.src=old;
    fork.fork_reason=reason;
    LV.retired.push_back(std::move(owner));
    owner=std::move(next);
    return result;
} catch (const std::bad_alloc &) { return nullptr; }

bool create_shadow(SceneShadow &shadow,int width,int height) {
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst;
    td.sceneSnapshot = 1;
    shadow.texture = at1VkDeviceCreateTexture(g_gpu.ctx->device, &td);
    return shadow.texture != nullptr;
}

void recycle_source_snapshot(Gen *g) {
    if (!g || !g->source_snapshot_bytes) return;
    if (!g->obsolete_extent && g->source_snapshot && g_scene_shadow_bytes<=LV.cap_bytes) {
        for (auto &slot:LV.free_sources) if (!slot.storage.texture) {
            slot.w=g->w;slot.h=g->h;
            slot.storage.texture=std::exchange(g->source_snapshot,nullptr);
            slot.storage.bytes=std::exchange(g->source_snapshot_bytes,0);
            return;
        }
    }
    g->release_source_snapshot();
}

void retire_idle_shadows(SceneWork::ShadowExtent drawable) {
    for (auto it=LV.shadows.begin();it!=LV.shadows.end();) {
        if (it->first==drawable || it->second.recording==LV.shadow_recording) { ++it; continue; }
        if (LV.last_shadow==&it->second) LV.last_shadow=nullptr;
        it=LV.shadows.erase(it);
    }
}

const SceneShadow *scene_shadow(const Gen &g,bool acquire,const char **failure) try {
    const SceneWork::ShadowExtent extent{std::uint32_t(g.w),std::uint32_t(g.h)};
    auto *shadow=extent==LV.last_shadow_extent ? LV.last_shadow : nullptr;
    if (!shadow) {
        const auto existing=LV.shadows.find(extent);
        if (existing!=LV.shadows.end()) shadow=&existing->second;
        else if (!acquire) return nullptr;
        else {
            const auto bytes=std::uint64_t(g.w)*g.h*4;
            const auto over_budget=[&] {
                return g_scene_shadow_bytes>LV.cap_bytes || bytes>LV.cap_bytes-g_scene_shadow_bytes;
            };
            if (over_budget()) {
                release_idle_source_snapshots();
                retire_idle_shadows({scene_output.width,scene_output.height});
                if (over_budget()) {
                    if (failure) *failure="scene snapshot memory budget";
                    return nullptr;
                }
            }
            const auto slot=LV.shadows.try_emplace(extent).first;
            shadow=&slot->second;
            bool created;
            try { created=create_shadow(*shadow,g.w,g.h); }
            catch (...) { LV.shadows.erase(slot); throw; }
            if (!created) {
                LV.shadows.erase(slot);
                if (failure) *failure="scene snapshot allocation";
                return nullptr;
            }
            shadow->bytes=bytes;
            g_scene_shadow_bytes+=bytes;
        }
        LV.last_shadow_extent=extent;
        LV.last_shadow=shadow;
    }
    if (acquire) shadow->recording=LV.shadow_recording;
    return shadow;
} catch (const std::bad_alloc &) {
    if (failure) *failure="scene snapshot allocation";
    return nullptr;
}

void make_source_snapshot(Gen &g) {
    if(g.source_snapshot) return;
    for (auto &slot:LV.free_sources) {
        if (!slot.storage.texture || slot.w!=g.w || slot.h!=g.h) continue;
        g.source_snapshot=std::exchange(slot.storage.texture,nullptr);
        g.source_snapshot_bytes=std::exchange(slot.storage.bytes,0);
        return;
    }
    auto td=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size={static_cast<std::uint32_t>(g.w),static_cast<std::uint32_t>(g.h),1};
    td.mipLevelCount=1;td.format=At1VkTextureFormat_RGBA8Unorm;
    td.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    g.source_snapshot=at1VkDeviceCreateTexture(g_gpu.ctx->device,&td);
    if(g.source_snapshot) {
        const auto bytes=std::uint64_t(g.w)*g.h*4;
        g_scene_shadow_bytes+=bytes;g.source_snapshot_bytes+=bytes;
    }
}

SceneWork::ReplayFeedback &replay_feedback(bool physical,unsigned width,unsigned height) {
    auto &pool=physical ? LV.source_replay : LV.replay_scratch.feedback;
    if (!pool || pool->width!=width || pool->height!=height) {
        pool=std::make_unique<SceneWork::ReplayFeedback>();
        pool->width=width;pool->height=height;
    }
    return *pool;
}

void prepare_replay_resources(std::uint32_t width,std::uint32_t height) {
    auto &pool=LV.replay_scratch;
    const auto &ctx=LV.ctx;
    if (pool.device==ctx.device && pool.width==width && pool.height==height) return;
    // Only feedback snapshots and prefix-cache admission are transient.
    // They are consumed within one ordered recording, never as the saved
    // depth evidence of a completed output.
    pool={};
    pool.device=ctx.device;pool.width=width;pool.height=height;
}

Gen *visual_target_planes(const ::at1::vulkan_scene::VisualTarget &output) noexcept {
    const auto *paint=dynamic_cast<const OwnedScene::TargetPaint *>(output.recording.get());
    return paint ? paint->planes.get() : nullptr;
}

Gen &ensure_visual_target_planes(const ::at1::vulkan_scene::VisualTarget &output) {
    auto *paint=dynamic_cast<OwnedScene::TargetPaint *>(output.recording.get());
    if (!paint) {
        auto value=std::make_unique<OwnedScene::TargetPaint>();
        paint=value.get();output.recording=std::move(value);
    }
    if (paint->planes) return *paint->planes;
    const auto width=output.layout().width,height=output.layout().height;
    if (!width || !height || !output.depth()) throw std::logic_error("Cannot allocate empty output depth");
    auto planes=std::make_shared<Gen>();
    planes->w=width; planes->h=height;
    // The exclusive output already owns D32. Its raw representation starts
    // as authority metadata and obtains storage only at an actual consumer.
    planes->depth_owner=std::make_shared<SceneDepth>();
    paint->planes=std::move(planes);
    return *paint->planes;
}

Gen &private_source_planes(At1VkEncoder encoder,const Gen &surface) {
    auto &target=LV.source_depth;
    if (!target || target->w!=surface.w || target->h!=surface.h) {
        auto next=std::make_unique<Gen>();
        next->w=surface.w;next->h=surface.h;
        // Initialization belongs to the allocation, including when its first
        // reader is abandoned. The next reader imports it and replays its seed.
        ::at1::vulkan::UploadStream initializer(LV.ctx.device);
        auto capture=initializer.capture();
        make_depth(*next);
        if (!next->depth || !next->depth_owner->integer)
            throw std::runtime_error("Cannot allocate private source depth");
        LV.source_depth_initialization=capture.seal();
        target=std::move(next);
    }
    LV.source_depth_initialization.use(encoder);
    target->color=surface.color;target->id=surface.id;
    target->logical_w=surface.logical_w;target->logical_h=surface.logical_h;
    target->scale=surface.scale;target->x_scale=surface.x_scale;target->widescreen=surface.widescreen;
    target->surface_layout=surface.surface_layout;
    return *target;
}

Gen &private_source_color(At1VkEncoder encoder,const OwnedScene &scene) {
    auto &target=LV.source_color;
    if (!target || target->w!=int(scene.width) || target->h!=int(scene.height)) {
        ::at1::vulkan::UploadStream initializer(LV.ctx.device);
        auto capture=initializer.capture();
        auto next=make_gen(scene.width,scene.height,scene.logical_w,scene.logical_h,false);
        if (!next || !next->color)throw std::runtime_error("Cannot allocate private source color");
        LV.source_color_initialization=capture.seal();
        target=std::move(next);
    }
    LV.source_color_initialization.use(encoder);
    return *target;
}
} // namespace live

std::array<std::uint32_t,2> scene_target_extent(const SceneBatch &b) {
    for(const auto &surface:live::source_surfaces)
        if(surface.color && surface.color==b.color_resource && surface.depth==b.depth_resource &&
           surface.width && surface.height && surface.width==b.width && surface.height==b.height)
            return {surface.width,surface.height};
    throw std::runtime_error("Native target has no source-owned surface");
}

std::optional<scene_source::RoomViewport> scene_room_viewport(std::uint64_t color,std::uint64_t depth,
                                                              unsigned width,unsigned height) noexcept {
    using namespace live;
    // A room must still establish a target change. Only reject room geometry
    // when the declared destination is already the live display chart.
    if(!SC.on || !SC.target().valid || !SC.target().gen || !SC.target().gen->depth_owner || SC.selection ||
       SC.target().gen->color_resource!=color || SC.target().gen->depth_owner->resource!=depth ||
       SC.chart().logical_w!=width || SC.chart().logical_h!=height || width!=scene_output.logical_w || height!=scene_output.logical_h ||
       SC.chart().x_scale!=scene_output.x_scale || SC.chart().widescreen!=scene_output.widescreen)return {};
    return scene_source::RoomViewport{width,height,SC.chart().x_scale};
}

void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &bindings) {
    for(const auto &binding:bindings) {
        if(!binding.color)continue;
        if(!binding.depth || !binding.width || !binding.height)
            throw std::runtime_error("Invalid native surface publication");
        live::native_targets.try_emplace(binding.color);
    }
    auto &withdrawn=live::withdrawn_targets;
    withdrawn.clear();
    for(const auto &[color,bank]:live::native_targets)
        if(std::ranges::find(bindings,color,&SceneSurfaceBinding::color)==bindings.end())
            withdrawn.push_back(color);
    live::registered_display.reset();
    live::source_surfaces.assign(bindings.begin(),bindings.end());
    live::surface_owners.clear();
}

void scene_surface_binding(const SceneSurfaceBinding &binding) {
    if(!binding.color || !binding.depth || !binding.width || !binding.height ||
       binding.width>4096 || binding.height>4096)
        throw std::runtime_error("invalid native offscreen surface publication");
    auto found=std::find_if(live::source_surfaces.begin(),live::source_surfaces.end(),
        [&](const auto &known){return known.color==binding.color;});
    if(found!=live::source_surfaces.end()) {
        if(*found!=binding)throw std::runtime_error("native surface identity changed its extent or policy");
        return;
    }
    live::source_surfaces.push_back(binding);
    live::native_targets.try_emplace(binding.color);
    std::erase(live::withdrawn_targets,binding.color);
}

void scene_surface_owner(std::uint64_t resource,std::weak_ptr<const void> owner) {
    if(owner.expired() || !live::native_targets.contains(resource))
        throw std::runtime_error("native surface lifetime is not available");
    live::surface_owners[resource]=std::move(owner);
}

void scene_display_bindings(const ::at1::display_resources::Lease &owner,
                            const std::array<SceneSurfaceBinding,2> &bindings) {
    // The immutable lease identifies both banks independently of the current
    // draw/scanout selection. Registry replacement invalidates this receipt.
    auto &registered=live::registered_display;
    if(registered==owner)return;
    for(const auto &binding:bindings) {
        scene_surface_binding(binding);
        scene_surface_owner(binding.color,owner);
    }
    registered=owner;
}

std::vector<SceneSurfaceBinding> scene_surface_bindings() {return live::source_surfaces;}

std::pair<std::uint64_t,std::uint64_t> scene_surface_identity(const SceneBatch &b) {
    if(!b.color_resource || !b.depth_resource)
        throw std::runtime_error("Native target has no source-owned identity");
    return {b.color_resource,b.depth_resource};
}
namespace live {

SceneOutput target_chart(const SceneSurfaceBinding &binding,unsigned color_format) {
    const auto &out=scene_output;
    const bool display=binding.display_chart && binding.width==out.logical_w &&
        color_format<=1 && binding.height<=out.logical_h;
    if(display)return {out.width,out.height,binding.width,binding.height,out.widescreen,out.x_scale};
    const auto density=out.logical_h ? double(out.height)/out.logical_h : double(LV.ctx.scale);
    return {std::max(1u,std::uint32_t(std::ceil(binding.width*density))),
            std::max(1u,std::uint32_t(std::ceil(binding.height*density))),
            binding.width,binding.height,false,::at1::camera::classic_x_scale};
}

Gen *depth_producer(std::uint64_t resource,const SceneOutput &chart) {
    Gen *source=nullptr;
    const auto consider=[&](Gen *g,bool valid) {
        if(!valid || !g || !g->depth_owner || g->depth_owner->resource!=resource ||
           g->logical_w!=chart.logical_w || g->logical_h!=chart.logical_h)return;
        if(!source || (matches_chart(*g,chart) && !matches_chart(*source,chart)) ||
           (g->depth_owner==source->depth_owner && g->color_resource==g->depth_owner->last_writer_color))
            source=g;
    };
    // Prefer the active writer when equally current planes share one Z identity.
    if(SC.target().owned())consider(SC.target().gen.get(),SC.target().depth);
    for(auto &bank:retained_scenes())if(bank.owned())consider(bank.gen.get(),bank.depth);
    return source;
}

Gen *saved_depth_source(std::uint64_t resource) {
    const auto it=saved_depths.find(resource);
    if(it==saved_depths.end())return nullptr;
    const auto &v=*it->second;
    auto g=std::make_unique<Gen>();
    g->w=v.width;g->h=v.height;g->logical_w=v.logical_w;g->logical_h=v.logical_h;
    g->widescreen=v.widescreen;g->x_scale=v.x_scale;g->scale=v.scale;
    make_depth(*g);
    if(!g->depth || !g->depth_owner->integer)
        throw std::runtime_error("Cannot restore native depth resource");
    g->obsolete_extent=true; // only its shared depth allocation can survive
    g->depth_owner->resource=resource;g->depth_owner->exact_float_view=v.exact_float!=0;
    g->depth_owner->saved=it->second;
    LV.retired.reserve(LV.retired.size()+1);
    auto &op=push_op(LOp::SurfaceRestore,g.get());
    op.surface=it->second;op.surface_layout.depth=true;op.surface_layout.color=false;
    auto *result=g.get();
    LV.retired.push_back(std::move(g));
    saved_depths.erase(it);
    return result;
}

void admit_saved_color(std::uint64_t resource) {
    const auto it=saved_colors.find(resource);
    if(it==saved_colors.end())return;
    const auto &v=*it->second;
    const auto binding=std::ranges::find(source_surfaces,resource,&SceneSurfaceBinding::color);
    if(binding==source_surfaces.end())return;
    const SceneOutput saved{v.width,v.height,v.logical_w,v.logical_h,bool(v.widescreen),v.x_scale};
    auto g=make_gen(v.width,v.height,v.logical_w,v.logical_h,false);
    if(!g || !g->color)throw std::runtime_error("Cannot restore native color resource");
    LV.ops.reserve(LV.ops.size()+2);
    auto *source=depth_producer(v.depth_resource,saved);
    if(!source)source=saved_depth_source(v.depth_resource);
    if(!source)throw std::runtime_error("Native checkpoint depth has no owner");
    const bool same_z=source->w==int(v.width) && source->h==int(v.height) &&
        source->widescreen==bool(v.widescreen) && source->x_scale==v.x_scale;
    g->depth_owner=source->depth_owner;
    // A sibling may already own a newer chart. Its Z is never attached
    // to the historical-size color: demand_chart will join the live pair.
    g->depth=same_z ? source->depth : nullptr;
    g->color_resource=resource;g->widescreen=v.widescreen;g->x_scale=v.x_scale;g->scale=v.scale;
    g->surface_layout={resource,v.depth_resource,binding->color_format,binding->depth_format,
        v.logical_w,v.logical_h,v.width,v.height,v.scale,scene_x_projection(v.x_scale),true,false};
    g->chart_pending=true;
    g->saved_color=it->second;
    auto &op=push_op(LOp::SurfaceRestore,g.get());
    op.surface=it->second;
    auto &bank=native_targets.at(resource);
    bank.gen=std::move(g);bank.depth=same_z;bank.valid=bank.awaiting_source=true;
    saved_colors.erase(it);
}

void publish_chart_depth(const Gen &owner) {
    const auto mark_old=[&](Gen *g,bool &valid) {
        if(valid && g && g->depth_owner->resource==owner.depth_owner->resource && g->depth_owner!=owner.depth_owner) {
            valid=false;g->chart_pending=true;
        }
    };
    for(auto &bank:std::views::values(native_targets))if(bank.owned())mark_old(bank.gen.get(),bank.depth);
}

Gen *demand_chart(Gen &old) {
    const auto layout=authored_scene::layout.load(std::memory_order_relaxed);
    if(old.admitted_layout!=layout) {
        // All prior accesses are already on the tape. Cut this generation
        // immediately before its first access in the new composition.
        push_op(LOp::LayoutCut,&old);
        old.admitted_layout=layout;
        old.chart_pending=true;
    }
    if(!old.chart_pending)return &old;
    const auto binding=std::ranges::find(source_surfaces,old.color_resource,&SceneSurfaceBinding::color);
    if(binding==source_surfaces.end())return &old;
    const auto chart=target_chart(*binding,binding->color_format);
    if(!chart.width || !chart.height)return &old; // no drawable; the old bank still owns its pixels
    auto &slot=native_targets.at(old.color_resource);
    auto &owner=slot.gen;
    auto &depth_valid=slot.depth;
    if(matches_chart(old,chart) && depth_valid) {
        old.chart_pending=false;
        return &old;
    }
    // A different display bank may already have migrated or written this
    // shared Z identity. A late color consumer cannot overwrite its result.
    auto *depth_source=depth_producer(binding->depth,chart);
    if(!depth_source)throw std::runtime_error("Native chart change has no current depth owner");
    const bool share=matches_chart(*depth_source,chart);
    const bool retain_color=matches_chart(old,chart);
    auto next=make_gen(chart.width,chart.height,old.logical_w,old.logical_h,!share,0,
                       retain_color ? old.color_storage : SceneColorStorage{});
    if(!next || !next->color)throw std::runtime_error("Cannot allocate native chart color");
    if(share) {next->depth_owner=depth_source->depth_owner;next->depth=next->depth_owner->texture;}
    if(!next->depth || !next->depth_owner->integer)
        throw std::runtime_error("Cannot allocate native chart depth");
    next->color_resource=old.color_resource;
    next->depth_owner->resource=binding->depth;
    if(!share)next->depth_owner->last_writer_color=next->color_resource;
    next->widescreen=chart.widescreen;next->x_scale=chart.x_scale;
    next->surface_layout={old.color_resource,binding->depth,binding->color_format,binding->depth_format,
        old.logical_w,old.logical_h,chart.width,chart.height,LV.ctx.scale,scene_x_projection(chart.x_scale),true,!share};
    LV.retired.reserve(LV.retired.size()+1);
    auto &op=push_op(LOp::SurfaceResize,next.get());
    op.src=&old;
    op.resize_depth=share ? nullptr : depth_source;
    if(retain_color) {
        // Preserve the immutable reader identity and its COW boundary.
        // Old tape entries can still name their original depth generation.
        op.surface_layout.color=false;
        next->sealed_color=old.sealed_color;
        next->sealed_color_serial=old.sealed_color_serial;
        next->checkpoint_color=old.checkpoint_color;
    }
    old.obsolete_extent=true;
    LV.retired.push_back(std::move(owner));
    owner=std::move(next);
    depth_valid=true;
    // Only the new physical plane represents this chart from here on.
    // An idle sibling keeps its color and picks up current Z on demand.
    publish_chart_depth(*owner);
    return owner.get();
}
} // namespace live

void scene_bind_target(const SceneBatch &b,live::LOp **color_init) {
    using namespace live;
    const auto refuse=[](const char *reason) { throw std::runtime_error(std::string("Native target: ")+reason); };
    const auto [logical_w,logical_h]=scene_target_extent(b);
    const auto [color_resource,depth_resource]=scene_surface_identity(b);
    const auto binding=std::find_if(source_surfaces.begin(),source_surfaces.end(),
        [&](const auto &surface){return surface.color==color_resource;});
    if(!saved_colors.empty())admit_saved_color(color_resource);
    const auto chart=target_chart(*binding,b.color_format);
    const auto wide=chart.widescreen;
    const auto x_scale=chart.x_scale;
    if(auto *bank=surface_target(color_resource))demand_chart(*bank->gen);
    bool same=SC.target().valid && SC.target().gen && SC.target().gen->color_resource==color_resource &&
        SC.target().gen->depth_owner->resource==depth_resource && SC.chart().logical_w==logical_w && SC.chart().logical_h>=logical_h &&
        SC.chart().widescreen==wide && SC.chart().x_scale==x_scale;
    if(same && b.trace_display_bank)
        hitch_history::mark("display-bank-current-target","graphics",b.input_source,color_resource,SC.target().gen->id);
    if(!same) {
        if(auto *retained=scene_retained_target(color_resource,depth_resource,true);
           retained && retained->gen->logical_w==logical_w && retained->gen->logical_h>=logical_h &&
           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale) {
            if(b.trace_display_bank)
                hitch_history::mark("display-bank-retained-target","graphics",b.input_source,color_resource,retained->gen->id);
            const hitch_history::Scope resume(b.trace_display_bank ? "display-bank-resume-retained" : nullptr,
                                             "graphics",b.input_source,color_resource,retained->gen->id,
                                             std::chrono::microseconds(250));
            same=scene_resume_retained(retained);
        }
    }
    if(!same) {
        const hitch_history::Scope rebind(b.trace_display_bank ? "display-bank-rebind" : nullptr,"graphics",
                                         b.input_source,color_resource,depth_resource,std::chrono::microseconds(250));
        const auto width=chart.width,height=chart.height;
        Gen *color_source=nullptr;
        const auto matching_color=[&](const Gen *g) {
            return g && g->color_resource==color_resource && scene_color_fork_compatible(g,logical_w,logical_h,wide,x_scale,width,height,color_resource);
        };
        if(const auto *bank=surface_target(color_resource);bank && matching_color(bank->gen.get()))
            color_source=bank->gen.get();
        if(SC.target().valid && SC.target().gen) scene_release_writer();
        else if(SC.target().gen) LV.retired.push_back(std::move(SC.target().gen));
        // Resolve shared depth while the old target still owns its plane.
        // A rebind replaces a generation inside its one canonical target.
        auto *depth_source=depth_producer(depth_resource,chart);
        if(!depth_source && !saved_depths.empty())depth_source=saved_depth_source(depth_resource);
        const auto shared_depth=depth_source && matches_chart(*depth_source,chart) ? depth_source->depth_owner : nullptr;
        SC.writer=&native_targets.at(color_resource);
        if(SC.target().gen) {
            scene_portrait_forget(SC.target());
            for(auto &group:scene_party.groups)
                if(group.count && !group.attachment && group.gen==SC.target().gen->id)
                    group.discard();
            LV.retired.push_back(std::move(SC.target().gen));
        }
        SC.target().awaiting_source=false;
        SC.target().valid=SC.target().depth=false;
        SC.target().gen=make_gen(width,height,logical_w,logical_h,!shared_depth,
                        b.trace_display_bank ? b.input_source : 0);
        if(SC.target().gen && shared_depth) {
            SC.target().gen->depth_owner=shared_depth;
            SC.target().gen->depth=shared_depth->texture;
        }
        if(!SC.target().gen || !SC.target().gen->color || !SC.target().gen->depth || !SC.target().gen->depth_owner ||
           !SC.target().gen->depth_owner->integer) {refuse("native target allocation");return;}
        SC.target().gen->widescreen=wide;
        SC.target().gen->color_resource=color_resource;
        SC.target().gen->depth_owner->resource=depth_resource;
        SC.target().gen->x_scale=x_scale;
        SC.target().gen->surface_layout={color_resource,depth_resource,b.color_format,b.depth_format,logical_w,logical_h,
            width,height,LV.ctx.scale,scene_x_projection(x_scale),true,true};
        // The resource owner initializes new planes. Existing color/depth
        // survive a target switch or presentation resize at this boundary.
        if(color_source) {
            auto &fork=push_op(LOp::SceneFork,SC.target().gen.get());
            fork.src=color_source;
            fork.fork_reason=SceneForkReason::target_rebind;
        }
        if(depth_source && !shared_depth) {
            auto &resize=push_op(LOp::SurfaceResize,SC.target().gen.get());
            resize.surface_layout.color=false;
            resize.resize_depth=depth_source;
            SC.target().gen->depth_owner->last_writer_color=color_resource;
            publish_chart_depth(*SC.target().gen);
        }
        if(!color_source || !depth_source) {
            if(b.initialize_surfaces) {
                auto &initialize=push_op(LOp::Draw,SC.target().gen.get());
                initialize.clear_color=initialize.motion_reset_color=!color_source;
                initialize.clear_depth=initialize.motion_reset_z=!depth_source;
                if(!depth_source)SC.target().gen->depth_owner->last_writer_color=color_resource;
                initialize.surface_layout.color=!color_source;
                initialize.surface_layout.depth=!depth_source;
                initialize.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
                if(color_init && initialize.clear_color)*color_init=&initialize;
            } else {
                throw std::runtime_error("Native target: surface was not initialized by its owner (color=" +
                    std::to_string(color_resource) + ", depth=" + std::to_string(depth_resource) +
                    ", source=" + std::to_string(b.input_source) + ", prior color=" +
                    std::to_string(bool(color_source)) + ", shared depth=" +
                    std::to_string(bool(shared_depth)) + ")");
            }
        }
        SC.target().valid=SC.target().depth=true;
        SC.target().triangles=SC.target().rgba8_draws=SC.target().sprites=SC.target().canvases=0;
        SC.target().wide_clear=false;
    }
}

void scene_display_target(const SceneBatch &target) {scene_bind_target(target);}

void scene_clear_offscreen_rgba5551(const SceneBatch &target,std::uint32_t rgba) {
    using namespace live;
    if(!SC.on)throw std::runtime_error("Offscreen clear requires the native renderer");
    LOp *initialize=nullptr;
    scene_bind_target(target,&initialize);
    if(!initialize && !writable_scene(SC.target().gen.get(),SceneForkReason::raster_color))
        throw std::runtime_error("Cannot clear sealed offscreen color");
    auto &g=*SC.target().gen;
    pointer_color_write(g,target.input_source);
    g.surface_layout.color=true;
    g.surface_layout.depth=false;
    auto &clear=initialize ? *initialize : push_op(LOp::Draw,&g);
    // CT16 stores the high five RGB bits and the GS alpha bit in RGBA8.
    // The full offscreen viewport covers the native attachment at any density.
    clear.clear_rgba=rgba&0x80f8f8f8u;
    clear.clear_color=true;
}

void scene_seal_selection() {
    using namespace live;
    if (SC.selection && SC.selection->widescreen && SC.selection->logical_w==640) {
        // A queued read of this exact wide picture survives rollover, but
        // never grants permission to edit a different picture or 4:3 frame.
        for (auto &g : scene_portraits.groups) {
            if (!g.count || g.gen != SC.selection->id || g.seal != kNoPortraitField) continue;
            const auto *owner=scene_portrait_owner(g);
            if(!owner || owner->gen.get()!=SC.selection)continue;
            if (g.count == g.source.reserved / 2) {
                g.seal = LV.ops.size();
            } else g.count = 0;
        }
    }
    LOp &op = push_op(LOp::SceneSeal, SC.selection);
    op.picture=SC.source_frame;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    op.source_live_bank=SC.selection_live;
    if(op.motion_epoch) {
        const auto *bank=SC.selection ? surface_target(SC.selection->color_resource) : nullptr;
        if(!SC.selection_allows_motion || !bank || bank->gen.get()!=SC.selection || !bank->depth)
            op.motion_epoch=0;
    }
}
namespace internal {

live::Gen *surface_generation(std::uint64_t resource,bool consume) {
    using namespace live;
    if(!resource)return nullptr;
    if(consume && !saved_colors.empty())admit_saved_color(resource);
    const auto *bank=surface_target(resource);
    return bank ? bank->gen.get() : nullptr;
}

std::shared_ptr<const void> color_lease(live::Gen &generation) {
    auto owner=generation.sealed_color.lock();
    if (!owner) {
        owner=std::shared_ptr<At1VkTextureImpl>(at1VkTextureAddRef(generation.color),at1VkTextureRelease);
        generation.sealed_color=owner;
    }
    // An untouched back bank can outlive every reader. Its pixel identity
    // survives that gap even though the next reader needs a fresh lease.
    static std::uint64_t serial{};
    if (!generation.sealed_color_serial) generation.sealed_color_serial=++serial;
    return owner;
}
} // namespace internal

void scene_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                         std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                         ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid) {
    using namespace live;
    auto *generation=surface_generation(resource);
    if(!generation || width!=generation->logical_w || height!=generation->logical_h ||
       (raster ? (pixels || !*raster || raster->logical_w!=width || raster->logical_h!=height) :
        (!pixels || pixels->size()!=std::uint64_t(width)*height)))
        throw std::invalid_argument("Native RGB upload requires the complete owned surface");
    generation=demand_chart(*generation);
    LV.ops.reserve(LV.ops.size()+2);
    generation=writable_scene(generation,SceneForkReason::rgb24);
    if(!generation)throw std::runtime_error("Cannot preserve native RGB surface lease");
    auto &op=push_op(LOp::SurfaceRgb24,generation);
    op.rgb24=std::move(pixels);
    op.surface_layout.logical_w=width;op.surface_layout.logical_h=height;
    op.rgb24_raster=std::move(raster);
    op.rgb24_surround=surround;
    op.rgb24_grid=grid;
    op.surface_layout.color=true;op.surface_layout.depth=false;
    generation->motion.reset();
    generation->published_scene.reset();generation->requires_visual_scene=false;
    generation->last_motion_op=0;generation->motion_clean_color={};
    generation->encounter_field=0;generation->portrait_paint={};
    pointer_color_revoke(*generation);
}

void queue_visual_read(live::Gen &g,bool depth) {
    using namespace live;
    // Admission takes an immutable color lease. Once every preceding op has
    // been encoded, a clean image already contains the requested version.
    if(LV.cursor==LV.ops.size() && !g.visual_dirty && (!depth || !g.depth_owner || !g.depth_owner->pending_recipe))return;
    // All reads of this generation before its next operation see the same
    // ordered image. Only the first needs to put a materialization on tape.
    const auto at=g.visual_read_op;
    if (at<LV.cursor || at>=LV.ops.size() || LV.ops[at].kind!=LOp::VisualResolve || LV.ops[at].g!=&g ||
        (depth && at+1!=LV.ops.size())) {
        push_op(LOp::VisualResolve,&g);
        g.visual_read_op=LV.ops.size()-1;
    }
    LV.ops[g.visual_read_op].read_shared_depth|=depth;
}

SceneColorRead ordered_color_read(live::Gen &bank,bool depth) {
    queue_visual_read(bank,depth);
    return {bank.color,color_lease(bank),bank.color_resource,bank.id,
        std::uint32_t(bank.w),std::uint32_t(bank.h),bank.logical_w,bank.logical_h,
        bank.scale,bank.x_scale,bank.surface_layout.color_format,bank.sealed_color_serial};
}

SceneColorRead scene_read_color(std::uint64_t resource) {
    auto *bank=surface_generation(resource);
    if (!bank || !bank->color) return {};
    return ordered_color_read(*live::demand_chart(*bank),false);
}

SceneSurfaceRead scene_read_surface(std::uint64_t resource) {
    auto *bank=surface_generation(resource);
    if (!bank || !bank->color || !bank->depth_owner || !bank->depth_owner->resource) return {};
    bank=live::demand_chart(*bank);
    const auto &depth=bank->depth_owner;
    return {ordered_color_read(*bank,true),depth->integer,depth->texture,depth,depth->resource,
        depth->exact_float_view,bank->widescreen};
}

SceneCheckpointPlanes scene_checkpoint_planes(const SceneSurfaceRead &surface) {
    SceneCheckpointPlanes result;
    auto *g=surface_generation(surface.color.resource,false);
    if(!g || g->id!=surface.color.generation || g->color!=surface.color.color ||
       g->depth_owner!=surface.depth_owner)return result;
    if(!g->visual_dirty)result.planes[0]=g->checkpoint_color;
    const auto &z=*surface.depth_owner;
    result.raster_depth=!z.pending_recipe && z.raster_supplies_integer();
    if(!z.pending_recipe && (!z.integer_pending() || result.raster_depth)) {
        result.planes[1]=z.checkpoint_z[0];
        result.planes[2]=z.checkpoint_z[1];
    }
    result.exact_float=z.exact_float_view;
    return result;
}

void scene_publish_checkpoint_planes(const SceneSurfaceRead &surface,const SceneCheckpointPlanes &value) {
    auto *g=surface_generation(surface.color.resource,false);
    if(!g || g->id!=surface.color.generation || g->color!=surface.color.color ||
       g->depth_owner!=surface.depth_owner || g->visual_dirty)return;
    const auto pixels=std::size_t(surface.color.width)*surface.color.height;
    if(value.planes[0] && value.planes[0].pixels.size()==pixels)
        g->checkpoint_color=value.planes[0];
    auto &z=*surface.depth_owner;
    if(!z.pending_recipe && value.exact_float==z.exact_float_view &&
       ((value.raster_depth && z.raster_supplies_integer()) ||
        (!z.integer_pending() && value.planes[1] && value.planes[1].pixels.size()==pixels)) &&
       value.planes[2] && value.planes[2].pixels.size()==pixels) {
        z.checkpoint_z={value.planes[1],value.planes[2]};
    }
}

bool SceneSurfaceRead::export_depth(At1VkEncoder encoder) const {
    depth_owner->ensure_integer(encoder,color.width,color.height,depth);
    return depth_owner->exact_float_view;
}
namespace live {

void restore_saved_planes(At1VkEncoder encoder,Gen &g,bool color,bool depth) {
    if(color && g.saved_color) {
        const auto &v=*g.saved_color;
        g.backdrop_pixels={};
        surface_resampler.restore(LV.ctx.device,encoder,{g.color,nullptr,nullptr},
            v.width,v.height,v.color,{},{});
        g.saved_color.reset();
        LV.encoded_work=true;
    }
    if(depth && g.depth_owner->saved) {
        auto &z=*g.depth_owner;
        const auto &v=*z.saved;
        const bool raster=v.integer.empty();
        surface_resampler.restore(LV.ctx.device,encoder,{nullptr,raster ? nullptr : z.integer,z.texture},
            v.width,v.height,{},v.integer,v.depth);
        z.exact_float_view=v.exact_float!=0;
        z.authority=raster ? DepthAuthority::raster : DepthAuthority::paired;
        z.reset_dirty_integer();
        const auto bound=raster ? 0xffffffu : std::ranges::max(v.integer);
        z.z16_range=bound<=0xffffu;z.z24_range=bound<=0xffffffu;
        z.saved.reset();
        LV.encoded_work=true;
    }
}
} // namespace live

void scene_export_depth(At1VkEncoder encoder,std::uint64_t resource) {
    auto *selected=surface_generation(resource);
    if (!selected || !selected->depth_owner || !selected->depth_owner->resource)
        throw std::runtime_error("Native surface depth export has no published owner");
    live::restore_saved_planes(encoder,*selected,true,true);
    live::materialize_shared_depth(encoder,*selected->depth_owner);
    live::materialize_visual_surface(encoder,*selected,true);
    selected->depth_owner->ensure_integer(encoder,unsigned(selected->w),unsigned(selected->h));
}

SceneSavedSurface scene_saved_surface(std::uint64_t resource) {
    using namespace live;
    const auto color=saved_colors.find(resource);
    if(color==saved_colors.end())return {};
    const auto depth=saved_depths.find(color->second->depth_resource);
    // Admission of any sibling consumes the saved depth owner. Never use
    // a historical checkpoint Z when a live writer may have replaced it.
    if(depth==saved_depths.end())return {};
    const auto &c=*color->second;
    const auto &z=*depth->second;
    if(c.width!=z.width || c.height!=z.height)return {};
    return {color->second,depth->second};
}

bool checkpoint_has_exact_float(const SceneSurfaceValue &value) {
    if (!value.exact_float || value.depth.empty()) return false;
    if (!value.integer.empty()) {
        return std::ranges::equal(value.integer,value.depth,[](std::uint32_t raw,std::uint32_t bits) {
            return float(std::min(raw,0xffffffu))/16777216.f==std::bit_cast<float>(bits);
        });
    }
    return std::ranges::all_of(value.depth,[](std::uint32_t bits) {
        const float scaled=std::bit_cast<float>(bits)*16777216.f;
        return scaled>=0.f && scaled<=16777215.f && scaled==std::trunc(scaled);
    });
}

void scene_restore_surface_values(std::vector<SceneSurfaceValue> values) {
    using namespace live;
    // Checkpoint order assigns each depth payload to the first color
    // naming that resource. Validate the entire import before retiring readers.
    decltype(saved_colors) colors;
    decltype(saved_depths) depths;
    for(auto &value:values) {
        const auto binding=std::ranges::find(source_surfaces,value.color_resource,&SceneSurfaceBinding::color);
        if(binding==source_surfaces.end() || binding->depth!=value.depth_resource)
            throw std::runtime_error("native surface snapshot has no published owner");
        const auto pixels=std::size_t(value.width)*value.height;
        if(!pixels || value.color.size()!=pixels)
            throw std::runtime_error("incomplete native color plane");
        auto saved=std::make_shared<SceneSurfaceValue>(std::move(value));
        if(!colors.emplace(saved->color_resource,saved).second)
            throw std::runtime_error("duplicate native color state");
        const auto [owner,first]=depths.try_emplace(saved->depth_resource,saved);
        if(first) {
            if(saved->depth.size()!=pixels || (!saved->integer.empty() && saved->integer.size()!=pixels))
                throw std::runtime_error("incomplete native depth planes");
            saved->exact_float=checkpoint_has_exact_float(*saved);
        } else if(!saved->integer.empty() || !saved->depth.empty() ||
                  saved->width!=owner->second->width || saved->height!=owner->second->height) {
            throw std::runtime_error("invalid shared native depth reference");
        }
    }
    scene_reset(true);
    for(auto &bank:std::views::values(native_targets))if(bank.gen)LV.retired.push_back(std::move(bank.gen));
    SC.detach();native_targets.clear();withdrawn_targets.clear();
    for(const auto &binding:source_surfaces)if(binding.color)native_targets.try_emplace(binding.color);
    saved_colors.swap(colors);
    saved_depths.swap(depths);
}

SceneTexture scene_seal_texture(SceneTextureDestination destination, void *context) {
    using namespace live;
    auto *selected = SC.selection;
    const auto fail=[&](const char *reason) {
        char detail[288];
        std::snprintf(detail,sizeof detail,"Native scanout seal: %s (frame=%llu target=%llu color=%llu extent=%dx%d)",
            reason,static_cast<unsigned long long>(SC.source_frame),static_cast<unsigned long long>(selected?selected->id:0),
            static_cast<unsigned long long>(selected?selected->color_resource:0),selected?selected->w:0,selected?selected->h:0);
        throw std::logic_error(detail);
    };
    if (!selected) fail("no selected target");
    if (!selected->id) fail("missing target generation");
    if (!selected->color) fail("selected target has no color image");
    auto owner=color_lease(*selected);
    if (!owner) fail("cannot retain selected color image");
    // No partially published party/portrait seal if the tape cannot grow.
    LV.ops.reserve(LV.ops.size()+1);
    LV.sealed_colors.reserve(LV.sealed_colors.size()+1);
    if (destination && !destination(selected->color, context)) return {};
    const auto side=scene_dialogue_selected();
    // The selected bank owns input geometry. Complete its potentially
    // allocating projection before appending the seal to the ordered tape.
    // A retained, unwritten color keeps this exact immutable source payload.
    if (!selected->pointer_geometry && SC.selection_allows_pointer) {
        const auto frame=side ? side.source : selected->pointer_roster.source;
        const auto &source=selected->pointer_author;
        const bool balloon=source && side && source->dialogue_serial==side.serial && source->dialogue_slot==side.slot;
        if (source && source->ticket.identity.source==frame &&
            source->ticket.packet_epoch==at1::hud_source::epoch.load(std::memory_order_acquire) &&
            (balloon || selected->pointer_roster.complete(*source)))
            selected->pointer_geometry=at1::presented_geometry::project(source,selected->id,selected->x_scale,balloon?side.dx:0);
    }
    if (::at1::pointer_trace::enabled()) {
        const auto &proof=selected->pointer_author;
        const auto &roster=selected->pointer_roster;
        std::fprintf(stderr,"[at1-pointer-render] source=%llu bank=%llu allowed=%u author=%llu roster=%llu seen=%zu expected=%u refused=%u geometry=%llu\n",
            static_cast<unsigned long long>(SC.source_frame),
            static_cast<unsigned long long>(selected->id),unsigned(SC.selection_allows_pointer),
            static_cast<unsigned long long>(proof?proof->ticket.identity.source:0),
            static_cast<unsigned long long>(roster.source),roster.seen.count(),proof?proof->parts:0,
            unsigned(roster.refused),static_cast<unsigned long long>(selected->pointer_geometry?selected->pointer_geometry->identity.source:0));
    }
    scene_seal_selection();
    LV.sealed_colors.push_back(owner);
    selected->sealed_color=owner;
    return {selected->color,std::move(owner),selected->id,
        static_cast<std::uint32_t>(selected->w),static_cast<std::uint32_t>(selected->h),
        SC.non_movie_source && selected->requires_visual_scene,
        selected->encounter_field,side,SC.selection_allows_pointer?selected->pointer_geometry:desktop_input::GeometryReceipt{},
        selected->sealed_color_serial};
}
} // namespace ps2::renderer::gpu::hw
