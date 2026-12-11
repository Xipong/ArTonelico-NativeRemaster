// Ordered motion prefixes and immutable visual publication.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

LOp &push_op(LOp::Kind kind, Gen *g) {
    LV.ops.emplace_back();
    LOp &o = LV.ops.back();
    o.kind = kind;
    o.after = LV.at;
    o.g = g;
    o.motion_epoch = LV.motion_epoch;
    if (g) {
        o.surface_layout = g->surface_layout;
        if (kind!=LOp::VisualResolve) g->visual_read_op=std::size_t(-1);
        // All physical color writers enter here. Do not retain bytes from
        // an earlier color version even when the allocation itself survives.
        switch(kind) {
        case LOp::Draw: case LOp::World: case LOp::Authored:
        case LOp::SceneCanvas: case LOp::SurfaceRgb24:
        case LOp::SurfaceRestore: case LOp::SurfaceResize: case LOp::SceneFork:
            g->checkpoint_color={};
            break;
        default: break;
        }
    }
    return o;
}

} // namespace live

void scene_visual_reset() noexcept {
    using namespace live;
    reset_physical_prefix();
    LV.applied_raster={};
    LV.sealed_motion.reset();
    LV.last_live_visual.reset();
    // Keep leased slots across cuts; a new epoch cannot allocate over the budget.
    if (LV.motion_epoch!=UINT64_MAX) ++LV.motion_epoch;
    const auto reset=[](Gen &g) {
        g.uniform_alpha.reset();g.masked_canvas_ink=false;g.motion.reset();g.published_scene.reset();g.pending_visual.reset();g.discard_deferred();
        g.checkpoint_color={};g.source_paint={};
        if(g.depth_owner) {
            g.depth_owner->clear_pending();
            g.depth_owner->checkpoint_z={};
        }
    };
    for (auto &bank:std::views::values(native_targets)) if (bank.gen) reset(*bank.gen);
    for (auto &old:LV.retired) reset(*old);
    LV.visual_geometry.clear();LV.visual_compositions.clear();
    LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_revision=0;LV.visual_roster_chart={};
    LV.closed_roster_revision=0;
    LV.visual_roster_end.reset();
}

namespace live {

bool motion_write(const LOp &op,bool depth) noexcept {
    auto &g=*op.g;
    if (op.motion_epoch!=LV.motion_epoch || !g.depth_owner) {
        if (g.motion) g.motion_refusal=!g.depth_owner ? "unowned-motion-depth" : "motion-epoch-changed";
        g.motion.reset();
        return false;
    }
    auto &owner=*g.depth_owner;
    auto &revision=owner.motion_revision;
    if (g.motion && (g.motion->epoch!=op.motion_epoch || g.motion->depth_revision!=revision)) {
        g.motion_refusal=g.motion->epoch!=op.motion_epoch ? "motion-epoch-changed" : "shared-depth-intervening-write";
        g.motion.reset();
    }
    if (depth && revision<UINT64_MAX) ++revision;
    if (revision==UINT64_MAX) {
        g.motion_refusal="motion-depth-revision-exhausted";
        g.motion.reset();
        return false;
    }
    if (g.motion) g.motion->depth_revision=revision;
    return true;
}

void motion_begin(Gen &g,std::uint64_t layout) {
    g.motion=Gen::MotionHistory{};
    auto &h=*g.motion;
    h.epoch=LV.motion_epoch;
    h.layout=layout;
    h.depth_revision=g.depth_owner->motion_revision;
}

void motion_begin_native(Gen &g,const LOp &draw) {
    // A new tape invalidates its predecessor's draws. A fresh, untouched
    // physical clear belongs to the output planes, independently of the tape.
    if (LV.applied_raster.scene || LV.applied_raster.surface!=&g) LV.applied_raster={};
    if (g.motion && g.motion->native && g.motion->native->has_parts())
        ++g.motion_reseeded;
    const auto rgba=draw.motion_clear.value_or(std::array<std::uint8_t,4>{});
    motion_begin(g,draw.picture_layout);
    auto &native=g.motion->native;
    native=acquire_composition();
    // Only the admission writer owns this slot. Reuse its capacity after all
    // output/readback leases expire; world mesh/material storage stays resident.
    native->actions.clear();native->held_vertices.clear();native->held_setups.clear();
    native->camera_sources.clear();native->fixed_publication.reset();
    native->topology.clear();native->geometry_current=false;native->seed.reset();
    native->source_depth_initialized=false;native->authored_depth_actions=false;
    native->has_source_copy=false;native->source_time_ns=0;native->events_published=false;native->fixed_lifetimes=false;
    native->roster_revision=0;
    native->continuity=LV.motion_epoch;native->picture=0;
    native->paint_owner.lifetime.reset();
    native->layout_generation=draw.picture_layout;
    native->device=LV.ctx.device;
    native->width=g.w; native->height=g.h;
    native->logical_w=g.logical_w; native->logical_h=g.logical_h;
    native->scale=g.scale; native->projection=g.x_scale;
    native->clear=rgba;
    g.motion_refusal=g.motion_reseeded ? "prefix-overwrote-marked-draws" : "no-trackable-draw";
}

void copy_seed_plane(At1VkEncoder enc,At1VkTexture src,At1VkTexture dst,At1VkExtent3D extent,
                     At1VkTextureAspect aspect,At1VkOrigin3D source,At1VkOrigin3D destination) {
    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=src;to.texture=dst;from.aspect=to.aspect=aspect;
    from.origin=source;to.origin=destination;
    LV.encoded_work=true;
    at1VkEncoderCopyTextureToTexture(enc,&from,&to,&extent);
}

void copy_seed_attachments(At1VkEncoder encoder,At1VkExtent3D extent,
        std::array<SeedCopyPlane,3> planes,At1VkOrigin3D source,At1VkOrigin3D destination) {
    At1VkTexelCopyTextureInfo from[3]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,
        AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    At1VkTexelCopyTextureInfo to[3]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,
        AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    unsigned count=0;
    for (unsigned plane=0;plane<planes.size();++plane) {
        const auto [src,dst]=planes[plane];
        if (!src && !dst) continue;
        if (!src || !dst)throw std::logic_error("Incomplete scene attachment copy");
        from[count].texture=src;to[count].texture=dst;
        from[count].origin=source;to[count].origin=destination;
        from[count].aspect=to[count].aspect=plane==2 ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_All;
        ++count;
    }
    if (!count)throw std::logic_error("Empty scene attachment copy");
    LV.encoded_work=true;
    if (count==3)at1VkEncoderCopyTextureTriple(encoder,from,to,&extent);
    else if (count==2)at1VkEncoderCopyTexturePair(encoder,from,to,&extent);
    else at1VkEncoderCopyTextureToTexture(encoder,from,to,&extent);
}

void copy_snapshot_box(At1VkEncoder encoder,scene_snapshot_batch::Rect box,
                       At1VkTexture first,At1VkTexture first_snapshot,
                       At1VkTexture second,At1VkTexture second_snapshot) {
    At1VkTexelCopyTextureInfo from[2]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    At1VkTexelCopyTextureInfo to[2]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    from[0].texture=first;to[0].texture=first_snapshot;
    from[0].origin=to[0].origin={box.x,box.y,0};
    const At1VkExtent3D extent{box.w,box.h,1};
    if (second) {
        from[1].texture=second;to[1].texture=second_snapshot;
        from[1].origin=to[1].origin=from[0].origin;
        at1VkEncoderCopyTexturePair(encoder,from,to,&extent);
    } else {
        at1VkEncoderCopyTextureToTexture(encoder,from,to,&extent);
    }
}

bool motion_snapshot_seed(At1VkEncoder enc,Gen &g,SeedRole role) {
    materialize_shared_depth(enc,*g.depth_owner);
    materialize_visual_surface(enc,g);
    auto &replay=*g.motion->native;
    auto &z=*g.depth_owner;
    if (!z.independent_writes.empty()) z.ensure_integer(enc,g.w,g.h,g.depth);
    const auto known=z.integer_pending() ? std::optional<SeedDepthValue>{} :
        z.seed_depth_prefix.at({g.motion->epoch,g.motion->layout},z.motion_revision);
    const bool derive=!known && z.raster_supplies_integer();
    const OwnedScene::Seed::PlanePlan plan{known,derive};
    if(!replay.width || !replay.height)throw std::runtime_error("Empty native feedback resource extent");
    auto &pool=LV.feedback_resources;
    if(pool.device!=replay.device) {pool={};pool.device=replay.device;}
    SceneWork::FeedbackResources::Slot *slot=nullptr,*retirable=nullptr;
    for(auto &candidate:pool.slots) {
        if(!candidate.reusable())continue;
        if(candidate.width==replay.width && candidate.height==replay.height) {slot=&candidate;break;}
        if(!retirable)retirable=&candidate;
    }
    if(!slot && retirable) {slot=retirable;*slot={};}
    if(!slot)slot=&pool.slots.emplace_back();
    auto seed=slot->storage ? slot->storage : std::make_shared<OwnedScene::Seed>();
    const At1VkExtent3D extent{replay.width,replay.height,1};
    if(!seed->prepare(replay.device,extent,plan))throw std::runtime_error("Cannot own native feedback resource planes");
    *slot={seed,false,replay.width,replay.height};
    // A native <=24-bit scene needs only its canonical D32 seed. Keep raw
    // history only when it carries high bits that cannot be derived from D32.
    copy_seed_attachments(enc,extent,{{{g.color,seed->color},
        {seed->exact ? z.integer : nullptr,seed->exact},
        {seed->depth ? g.depth : nullptr,seed->depth}}});
    seed->exact_float_view=z.exact_float_view || (known && known->float_known);
    seed->z16_range=z.z16_range || bool(known);
    seed->z24_range=z.z24_range || bool(known);
    seed->authority=derive ? DepthAuthority::raster : z.authority;
    const auto owner=g.pending_visual ? g.pending_visual : g.published_scene;
    seed->content_key=owner && owner==g.source_paint.scene.lock() ? g.source_paint.content : 0;
    replay.source_depth_initialized=role==SeedRole::color_continuation;
    replay.seed=std::move(seed);
    LV.applied_raster={enc,g,&replay,0};
    LV.applied_raster.captured_seed=replay.seed.get();
    LV.applied_raster.seed_revision=replay.seed->revision;
    return true;
}

void motion_mark_written(const LOp &op) noexcept {
    if (!op.motion_owner_written || op.motion_epoch!=LV.motion_epoch) return;
    auto &g=*op.g;
    if (op.surface_layout.color) {
        g.motion_clean_color={};
        g.motion_alpha_from_mover |= op.surface_layout.color_format!=1;
    }
    if (op.surface_layout.depth && g.depth_owner) g.depth_owner->motion_clean_z={};
}

void publish_visual_scene(const LOp &op) {
    namespace scene=::at1::vulkan_scene;
    LV.sealed_motion.reset();
    auto last_live=std::exchange(LV.last_live_visual,{});
    if (!op.g || !op.picture || !op.picture_layout) return;
    auto &surface=*op.g;
    // A deferred bank must retain its exact authored pixels even when the
    // motion history was revoked by a shared-depth write or a scene cut.
    if (surface.visual_dirty && (!surface.pending_visual || !surface.depth_owner || !surface.depth))
        throw std::runtime_error("Native deferred surface has no scene owner");
    std::shared_ptr<const OwnedScene> publication;
    if ((op.motion_epoch || surface.visual_dirty) && surface.depth_owner && surface.depth) {
        publication=op.motion_epoch ? surface.published_scene : surface.pending_visual;
        if (auto update=std::exchange(surface.motion,std::nullopt); update && update->native) {
            if (update->epoch!=LV.motion_epoch || update->layout!=op.picture_layout)
                throw std::runtime_error("Stale visual scene publication");
            auto &current=*update->native;
            current.continuity=LV.motion_epoch;current.picture=op.picture;
            current.trace=LV.motion_audit==op.picture;
            publication=std::move(update->native);
            surface.published_scene=publication;
        }
    }
    // The ordered tape retains its seed and complete draw inputs. A change
    // to shared physical Z can revoke further writes to the tape without
    // revoking independent replay in the same visual chart. A physical reader
    // can materialize it before or after this seal without changing its mode.
    const auto previous=publication;
    if (surface.visual_dirty || (op.motion_epoch && surface.pending_visual &&
            surface.source_paint.scene.lock()==surface.pending_visual)) {
        publication=surface.pending_visual;
    }
    // Reselecting a dormant bank may be an authored step even within one
    // layout. Only a current/awaiting source or a repeat of the same live
    // recipe may promote a deferred tape without an ordinary live seal.
    const bool active_bank=publication==previous || op.source_live_bank || last_live.lock()==publication;
    const bool fixed_sample=!op.motion_epoch || (publication &&
        (!active_bank || publication->continuity!=op.motion_epoch || publication->layout_generation!=op.picture_layout ||
            (publication->events_published && publication->roster_revision<=LV.closed_roster_revision)));
    if (!fixed_sample) LV.last_live_visual=publication;
    // A physical Screen writer may have already materialized the previous
    // composition and revoked its recipe. The selected color is then the
    // native owner, not a missing scene or a previous-frame substitute.
    if (!publication && !surface.requires_visual_scene) return;
    auto color_owner=surface.sealed_color.lock();
    if (!publication && !color_owner)
        throw std::runtime_error("Native physical surface has no sealed color owner");
    // A selector may return to an older authored bank after a layout cut.
    // Its envelope identifies this new source frame, but the scene and its
    // attachments must still belong to the chart that produced those pixels.
    const auto chart=publication ? publication->layout_generation : op.picture_layout;
    const auto target=scene::VisualTarget::retain_source(
        {chart,std::uint32_t(surface.w),std::uint32_t(surface.h)},surface.id,
        surface.color,0xffffffu,surface.x_scale);
    struct Owner { std::shared_ptr<const void> color;scene::VisualTarget::Lease target; };
    auto owner=std::make_shared<const Owner>(Owner{std::move(color_owner),target});
    if (!publication) {
        // No additional rasterization, copies or motion sampling: the seal
        // certifies this exact color generation at the ordered frontier.
        LV.sealed_motion.emplace(VisualPublication{op.picture,op.picture_layout,LV.motion_epoch,
            scene::VisualTarget::Lease(std::move(owner),target.get()),{},true,std::nullopt});
        return;
    }
    // The real source reader already painted every ordered Screen operation.
    // Bind the receipt to these color pixels, never to a reused bank address.
    const bool physical_paint=!surface.visual_dirty && publication->geometry_current &&
        surface.source_paint.scene.lock()==publication;
    const bool physical_raster=physical_paint && surface.source_paint.raster_current;
    const auto sample_time=fixed_sample ? std::optional{publication->source_time_ns} : std::nullopt;
    LV.sealed_motion.emplace(VisualPublication{op.picture,op.picture_layout,LV.motion_epoch,
        scene::VisualTarget::Lease(std::move(owner),target.get()),std::move(publication),physical_raster,sample_time,
        physical_paint ? surface.source_paint.content : 0,physical_paint ? surface.source_paint.recording : nullptr});
}

void record_motion_authored(const LOp &op,const SceneWork::AuthoredWork &work) {
    if (!motion_write(op,op.surface_layout.depth)) return;
    auto &g=*op.g;
    const auto &group=work.motion;
    if (!group || !work.motion_layout || group->surfaces.empty() || group->passes.empty()) return;
    motion_mark_written(op);
    if (const auto *clear=std::get_if<::at1::effect_author::Clear>(&group->passes.front());
        clear && !clear->target && op.surface_layout.depth) {
        auto begin=op;begin.motion_clear=clear->rgba;
        motion_begin_native(g,begin);
    }
    if (!g.motion || !g.motion->native || g.motion->layout!=work.motion_layout) return;
    auto &scene=*g.motion->native;
    scene.authored_depth_actions=true;
    scene.actions.emplace_back(OwnedScene::Authored{group,work.resident});scene.actions_changed();

}
} // namespace live
} // namespace ps2::renderer::gpu::hw
