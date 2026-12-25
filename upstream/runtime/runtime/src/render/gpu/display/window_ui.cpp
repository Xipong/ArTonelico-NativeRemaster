#include "at1_dialogue_review.hpp"
#include "window_ui.hpp"
#include "at1_scene_visibility.hpp"

namespace ps2::renderer::gpu::detail {

std::uint64_t g_window_content_revision{};

at1::window_ui::FittedViewport picture_viewport(const native_video::BlitParams &params,native_video::SceneExtent drawable) {
    return {static_cast<int>((drawable.width - params.target_width) / 2),
            static_cast<int>((drawable.height - params.target_height) / 2),
            static_cast<int>(params.target_width), static_cast<int>(params.target_height)};
}

WindowRect intersect_window(WindowRect a,WindowRect b) {
    const auto x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    return {x,y,std::max(0,std::min(a.x+a.width,b.x+b.width)-x),
                std::max(0,std::min(a.y+a.height,b.y+b.height)-y)};
}

WindowRect unite_window(WindowRect a,WindowRect b) {
    if (!a.width || !a.height) return b;
    if (!b.width || !b.height) return a;
    const auto x=std::min(a.x,b.x),y=std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.width,b.x+b.width)-x,std::max(a.y+a.height,b.y+b.height)-y};
}

WindowRect MarkerViewport::bounds() const {
    if (!side) return {};
    const auto left=int(std::floor(x)),top=int(std::floor(y));
    return {left,top,int(std::ceil(x+side))-left,int(std::ceil(y+side))-top};
}

// Forward counterpart of field_grid::pick. Use the actual sampled matrix and
// aperture even on a repeated picture, never the source tick's camera or mouse.
static MarkerViewport project_marker(const at1::hud_source::FieldMarker &goal,
                                     const at1::vulkan_scene::VisualCamera &camera,WindowRect fitted) {
    if (!goal.camera || goal.camera!=camera.identity || !goal.generation || goal.generation!=camera.generation ||
        !camera.source_sample || !(camera.x_scale>0.f && camera.x_scale<=1.f)) return {};
    namespace scene=at1_scene_visibility;
    const auto &m=camera.world_to_screen;
    const auto &[x,y,z]=goal.position;
    const auto clip=[&](unsigned row) {
        return double(x)*m[row]+double(y)*m[row+4]+double(z)*m[row+8]+m[row+12];
    };
    const auto w=clip(3);
    if (!(w>0) || !std::isfinite(w)) return {};
    const auto source_x=clip(0)/w-scene::source_origin_x16/16.;
    const auto u=at1::camera::project_x(source_x,scene::logical_width,camera.x_scale)/scene::logical_width;
    const auto v=(clip(1)/w-scene::source_origin_y16/16.)/scene::logical_height;
    if (!(u>=0 && u<1 && v>=0 && v<1)) return {};
    const auto side=std::max(16.f,fitted.height/18.f);
    return {float(fitted.x+u*fitted.width)-side/2,float(fitted.y+v*fitted.height)-side/2,side};
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::visual {

// A slot's serial identifies a completed scene recording. The window shader
// also depends on the fitted rectangle and sampling mode. Issue a new tag
// whenever either operand changes, even when a scene image is reused.

struct BlitIdentity {
    std::uint64_t paint{};
    native_video::BlitParams params{};
    unsigned width{},height{};
    std::array<WindowDraw,3> layers{};
    MarkerViewport marker{};
    bool discrete{},submitted_paint{};
    bool operator==(const BlitIdentity &) const = default;
};

using PaintRect=native_video::PixelRect;

using RepaintRegion=native_video::RepaintRegion;

struct WindowPaint {
    BlitIdentity identity;
    std::uint64_t tag{}, scene_parent{};
    PaintRect scene_delta{};
    std::optional<PaintRect> nonblack{};
    bool fitted_only{};
    std::array<std::shared_ptr<const WindowLayerPaint>,3> layers{};

    const WindowLayerPaint &layer(unsigned index) const {
        static const WindowLayerPaint empty{};
        return layers[index] ? *layers[index] : empty;
    }
};

std::array<WindowPaint, 8> recent_paints{};

std::uint64_t paints_issued{};

const WindowPaint *window_paint(std::uint64_t tag) {
    if (!tag) return nullptr;
    const auto &paint=recent_paints[(tag-1)%recent_paints.size()];
    return paint.tag==tag ? &paint : nullptr;
}

bool same_aperture(const BlitIdentity &a,const BlitIdentity &b) {
    return a.width==b.width && a.height==b.height && a.params.target_width==b.params.target_width &&
           a.params.target_height==b.params.target_height;
}

bool same_scene_chart(const BlitIdentity &a,const BlitIdentity &b) {
    return !a.discrete && !b.discrete && a.width==b.width && a.height==b.height && a.params==b.params;
}

// Recover only the scene damage; HUD differences are computed independently
// from the actual old and new window paints, even across intervening HUDs.

std::optional<PaintRect> damage_from_parent(const WindowPaint *next,const WindowPaint *old) {
    if (old->identity.paint>=next->identity.paint) return {};
    WindowRect combined{};
    for (std::size_t hops=0;hops<recent_paints.size();++hops) {
        const auto parent=next->scene_parent;
        if (!parent || parent>=next->identity.paint || parent<old->identity.paint) return {};
        const auto &[x,y,w,h]=next->scene_delta;
        combined=unite_window(combined,{int(x),int(y),int(w),int(h)});
        if (parent==old->identity.paint)
            return PaintRect{unsigned(combined.x),unsigned(combined.y),unsigned(combined.width),unsigned(combined.height)};
        const auto found=std::find_if(recent_paints.begin(),recent_paints.end(),[&](const auto &candidate) {
            return candidate.tag && candidate.identity.paint==parent && candidate.scene_parent &&
                   same_scene_chart(candidate.identity,old->identity);
        });
        if (found==recent_paints.end()) return {};
        next=&*found;
    }
    return {};
}

std::optional<PaintRect> damage_since(std::uint64_t current,std::uint64_t acquired) {
    const auto *old=window_paint(acquired),*next=window_paint(current);
    if (!old || !next || !same_scene_chart(old->identity,next->identity)) return {};
    if (auto delta=damage_from_parent(next,old)) return delta;
    // Independent visual targets can cover different pixels. The source
    // proves both backgrounds black outside the union, even without ancestry.
    if (!old->nonblack || !next->nonblack) return {};
    const auto &[ax,ay,aw,ah]=*old->nonblack;
    const auto &[bx,by,bw,bh]=*next->nonblack;
    const auto combined=unite_window({int(ax),int(ay),int(aw),int(ah)},{int(bx),int(by),int(bw),int(bh)});
    return PaintRect{unsigned(combined.x),unsigned(combined.y),unsigned(combined.width),unsigned(combined.height)};
}

std::optional<PaintRect> changed_window_layers(std::uint64_t previous,std::uint64_t current,
        WindowRect viewport,std::uint64_t scene_base,
        RepaintRegion scene_damage) {
    const auto *a=window_paint(previous),*b=window_paint(current);
    if (!a || !b) return {};
    const auto &old=a->identity,&next=b->identity;
    if (old.discrete!=next.discrete || old.submitted_paint!=next.submitted_paint || old.params!=next.params ||
        old.width!=next.width || old.height!=next.height) return {};
    WindowRect changed{};
    if (old.paint!=next.paint) {
        if (old.discrete || !scene_base || old.paint!=scene_base || !scene_damage.bounded()) return {};
        const auto &[x,y,w,h]=scene_damage.rect;
        changed={int(x),int(y),int(w),int(h)};
    }
    if (old.marker!=next.marker) {
        const auto bounds=unite_window(old.marker.bounds(),next.marker.bounds());
        changed=unite_window(changed,intersect_window(bounds,viewport));
    }
    for (unsigned i=0;i<next.layers.size();++i) {
        if (old.layers[i]==next.layers[i]) continue;
        const auto &before=a->layer(i),&after=b->layer(i);
        if (old.layers[i].hud!=next.layers[i].hud ||
            old.layers[i].first_instance!=next.layers[i].first_instance ||
            before.quads.size()!=after.quads.size()) {
            changed=unite_window(changed,unite_window(before.bounds,after.bounds));
            continue;
        }
        // Shader order is significant for overlapping transparent siblings.
        // A revision travels only down the same ordinal of a shown layer.
        for (std::size_t j=0;j<after.quads.size();++j) {
            if (before.quads[j].revision!=after.quads[j].revision)
                changed=unite_window(changed,unite_window(before.quads[j].bounds,after.quads[j].bounds));
        }
    }
    // The scene triangle restores the old HUD underneath its new one. A
    // modal extending into the black bars needs the ordinary attachment clear.
    if (!changed.width || !changed.height || changed.x<viewport.x || changed.y<viewport.y ||
        changed.x+changed.width>viewport.x+viewport.width || changed.y+changed.height>viewport.y+viewport.height ||
        (changed.width==viewport.width && changed.height==viewport.height)) return {};
    return PaintRect{unsigned(changed.x),unsigned(changed.y),unsigned(changed.width),unsigned(changed.height)};
}

std::uint64_t blit_tag(const VisualSceneOutput::SampledImage &image,const native_video::BlitParams &params,const WindowPlan &window,
                       std::optional<std::array<unsigned,4>> black_bounds) {
    if(g_overlay.on || !window.content || !image.paint_serial)return 0;
    // Remember a few completed paints: alternating native display banks can
    // return while the matching pixels still occupy an acquired image.
    const BlitIdentity current{image.paint_serial,params,window.drawable.width,window.drawable.height,
        window.draws,window.marker,image.source_pixels,image.source_submitted};
    const auto count=std::min<std::uint64_t>(recent_paints.size(),paints_issued);
    for (std::size_t i=0;i<count;++i) {
        const auto &prior=recent_paints[(paints_issued-1-i)%recent_paints.size()];
        if (prior.identity==current) return prior.tag;
    }
    const auto tag=paints_issued+1;
    WindowPaint paint{current,tag};
    if (black_bounds) {
        const auto box=PaintRect::from_array(*black_bounds);
        if (box.inside(params.source_width,params.source_height)) paint.nonblack=box;
    }
    if (image.changed_pixels && image.base_paint_serial &&
        image.width==params.source_width && image.height==params.source_height) {
        const auto box=PaintRect::from_array(*image.changed_pixels);
        if (box.inside(params.source_width,params.source_height)) {
            paint.scene_parent=image.base_paint_serial;
            paint.scene_delta=box;
        }
    }
    const auto rect=picture_viewport(params,window.drawable);
    paint.fitted_only=std::ranges::all_of(window.draws,[](const auto &draw) {
        return !draw.draws || draw.hud;
    });
    // A new scene does not move an unchanged HUD. Share its projected quad
    // bounds, without extending the lifetime of a GPU payload or UI ticket.
    const auto *prior=window_paint(paints_issued);
    const bool reuse=prior && same_aperture(prior->identity,current);
    for (unsigned i=0;i<window.count;++i) {
        if (reuse && prior->identity.layers[i]==current.layers[i])
            paint.layers[i]=prior->layers[i];
        else
            paint.layers[i]=std::make_shared<WindowLayerPaint>(window.layer_paint(i,rect));
    }
    recent_paints[paints_issued%recent_paints.size()]=std::move(paint);
    paints_issued=tag;
    return tag;
}

// The centered aperture is the only region ever painted by a fitted HUD
// and its background. A modal layer or an overlay can also paint the bars.

bool retained_black_bars(std::uint64_t current,std::uint64_t acquired) {
    const auto *now=window_paint(current),*old=window_paint(acquired);
    return now && old && now->fitted_only && old->fitted_only && same_aperture(now->identity,old->identity);
}

} // namespace ps2::renderer::gpu::detail::visual

namespace ps2::renderer::gpu::detail {

bool window_fits_drawable(at1::ui_coordinates::DisplayMetrics display,native_video::SceneExtent drawable) {
    return at1::ui_coordinates::valid(display) &&
        display.drawable_width==int(drawable.width) && display.drawable_height==int(drawable.height);
}

WindowReceipts encode_picture(At1VkEncoder enc,At1VkTexture present_texture,const RetainedPicture &picture,
                              const native_video::BlitParams &params,const VisualSceneOutput::SampledImage &image,
                              std::uint64_t &content_key) {
    wt::Scope s(wt::kRenderPass);
    const native_video::SceneExtent drawable{at1VkTextureGetWidth(present_texture),at1VkTextureGetHeight(present_texture)};
    const auto rect=picture_viewport(params,drawable);
    if(&picture==&g_picture && ::at1::dialogue_review::range().includes(picture.frame)) {
        const auto side=picture.side_balloon.shown_at(picture.frame) ? picture.side_balloon : decltype(picture.side_balloon){};
        std::fprintf(stderr,"[at1-dialogue-review] kind=compose source=%llu epoch=%u output=%llu drawable=%u,%u viewport=%d,%d,%d,%d raster=%u,%u aspect=%d,%d side_source=%llu side_slot=%u side_serial=%llu side_dx=%d\n",
            static_cast<unsigned long long>(picture.frame),picture.publication.epoch,
            static_cast<unsigned long long>(visual::rendered+1),drawable.width,drawable.height,rect.x,rect.y,rect.width,rect.height,
            params.source_width,params.source_height,picture.aspect.width,picture.aspect.height,
            static_cast<unsigned long long>(side.source),side.slot,static_cast<unsigned long long>(side.serial),side.dx);
    }
    const auto window=plan_window_ui(picture.window,rect,drawable,image.sample.camera);
    const auto black_bounds=image.width==params.source_width && image.height==params.source_height ? image.black_bounds : std::nullopt;
    const auto tag=(&picture==&g_picture) ? visual::blit_tag(image,params,window,black_bounds) : 0;
    const bool preserved=tag && at1VkEncoderReusePresentation(enc,present_texture,tag);
    std::uint64_t previous_tag=preserved ? tag : 0;
    At1VkRenderPass rp=nullptr;
    std::optional<WindowRect> window_clip;
    if(!preserved) {
        auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        // A complete previous paint can also serve as a base for a changed
        // Screen rectangle. Both the unclipped image and the sampling chart
        // must match; source bounds alone say nothing about an acquired image.
        previous_tag=tag ? at1VkTextureSetPresentationContent(present_texture,tag) : 0;
        const auto previous=previous_tag;
        const native_video::PixelRect viewport{unsigned(rect.x),unsigned(rect.y),unsigned(rect.width),unsigned(rect.height)};
        native_video::RepaintRegion scene_damage;
        if (const auto box=visual::damage_since(tag,previous))
            scene_damage=native_video::project_affected_region(params,*box,viewport);
        const auto *old=scene_damage.bounded() ? visual::window_paint(previous) : nullptr;
        const auto damage=visual::changed_window_layers(previous,tag,rect,old ? old->identity.paint : 0,scene_damage);
        auto crop=black_bounds ? native_video::project_affected_region(params,native_video::PixelRect::from_array(*black_bounds),viewport) :
            native_video::RepaintRegion{};
        if (damage) {
            if (crop.bounded()) {
                const auto &[x,y,w,h]=crop.rect;
                const auto clip=intersect_window({int(x),int(y),int(w),int(h)},
                    {int(damage->x),int(damage->y),int(damage->width),int(damage->height)});
                crop=native_video::RepaintRegion::clipped({unsigned(clip.x),unsigned(clip.y),unsigned(clip.width),unsigned(clip.height)});
            } else crop=native_video::RepaintRegion::clipped(*damage);
        }
        const bool full_aperture=rect.width==int(drawable.width) && rect.height==int(drawable.height);
        const bool keep_bars=!damage && !crop.bounded() && !full_aperture && visual::retained_black_bars(tag,previous);
        color.view=present_texture;
        // The opaque full-screen triangle defines every color and alpha lane.
        const bool opaque_overwrite=damage ? crop.rect==*damage : !crop.bounded() && (full_aperture || keep_bars);
        color.loadOp=opaque_overwrite ? At1VkLoadOp_Undefined : At1VkLoadOp_Clear;
        color.storeOp=At1VkStoreOp_Store;
        color.clearValue={0.0,0.0,0.0,1.0};
        auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount=1;rd.colorAttachments=&color;
        if (damage) {
            std::ranges::copy(damage->array(),rd.renderArea);
            window_clip=WindowRect{int(damage->x),int(damage->y),int(damage->width),int(damage->height)};
        } else if (keep_bars) {
            const visual::PaintRect aperture{unsigned(rect.x),unsigned(rect.y),unsigned(rect.width),unsigned(rect.height)};
            std::ranges::copy(aperture.array(),rd.renderArea);
        }
        rp=at1VkEncoderBeginRenderPass(enc,&rd);
        at1VkRenderPassSetViewport(rp, static_cast<float>(rect.x), static_cast<float>(rect.y),
                                        static_cast<float>(rect.width), static_cast<float>(rect.height), 0.0f, 1.0f);
        auto pipeline=g_programs->blit;
        const bool unorm8=g_programs->format==At1VkTextureFormat_BGRA8Unorm ||
                          g_programs->format==At1VkTextureFormat_RGBA8Unorm;
        switch (params.pipeline(unorm8,drawable.width,drawable.height)) {
        case native_video::BlitPipeline::point_sample: pipeline=g_programs->native_size; break;
        case native_video::BlitPipeline::fractional_area: if (g_programs->area) pipeline=g_programs->area; break;
        case native_video::BlitPipeline::double_area: if (g_programs->double_area) pipeline=g_programs->double_area; break;
        case native_video::BlitPipeline::general: break;
        }
        at1VkRenderPassSetPipeline(rp,pipeline);
        at1VkRenderPassSetDescriptorSet(rp, 0, image.group, 0, nullptr);
        // Redraw pixels which became black as well as newly visible ones.
        if (!crop.bounded()) {
            at1VkRenderPassDraw(rp,3,1,0,0);
        } else if (crop.draws()) {
            at1VkRenderPassSetScissorRect(rp,crop.rect.x,crop.rect.y,crop.rect.width,crop.rect.height);
            at1VkRenderPassDraw(rp,3,1,0,0);
            at1VkRenderPassSetScissorRect(rp,0,0,drawable.width,drawable.height);
        }
    }
    if(!preserved)window.record(enc,rp,rect,window_clip);
    const auto window_content=window.content;
    at1::VisualContent content;
    content.add(content_key);content.add(params.source_width);content.add(params.source_height);
    content.add(params.target_width);content.add(params.target_height);content.add(params.options);content.add(window_content);
    content.add(drawable.width);content.add(drawable.height);
    const bool overlay_drawn=g_overlay.on && g_overlay.group && drawable.width && drawable.height;
    content.add(overlay_drawn);
    if (overlay_drawn) {
        content.add(g_overlay.content_key);
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, drawable.width - 1), oy = std::min(g_overlay.y, drawable.height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, drawable.width - ox), oh = std::min(g_overlay.height, drawable.height - oy);
        at1VkRenderPassSetScissorRect(rp, 0, 0, drawable.width, drawable.height); // independent of the HUD aperture
        at1VkRenderPassSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        at1VkRenderPassSetPipeline(rp, g_programs->overlay);
        at1VkRenderPassSetDescriptorSet(rp, 0, g_overlay.group, 0, nullptr);
        at1VkRenderPassDraw(rp, 3, 1, 0, 0);
    }
    if(rp)at1VkRenderPassEnd(rp);
    if(scene_trace::observing()) {
        std::uint64_t swapchain{};
        const auto image=at1VkTextureGetSurfaceImageIndex(present_texture,&swapchain);
        scene_trace::graphics(scene_trace::Stage::blit,
            {swapchain,image,tag,previous_tag,preserved,window_clip ? 1u : preserved ? 0u : 2u,window_content,overlay_drawn});
    }
    content_key=content_key && window_content && (!overlay_drawn || g_overlay.content_key) ? content.key() : 0;
    if (&picture==&g_picture && g_present_capture.armed())
        g_present_capture.encode(g_device,enc,present_texture,picture.capture_frame,params,g_video_limits.maxBufferSize);
    return window.receipts;
}

At1VkDescriptorSetLayout create_window_layout() {
    constexpr auto both=At1VkShaderStage_Vertex|At1VkShaderStage_Fragment;
    return descriptors::layout(g_device,{
        {0,both,At1VkDescriptor_UniformBuffer},
        {1,both,At1VkDescriptor_StorageBuffer},
        {2,At1VkShaderStage_Fragment,At1VkDescriptor_StorageBuffer},
    });
}

WindowPlan plan_window_ui(const WindowPicture &window,WindowRect fitted,native_video::SceneExtent drawable,
                          const std::optional<at1::vulkan_scene::VisualCamera> &camera) {
    WindowPlan plan;
    plan.drawable=drawable;
    at1::VisualContent content;
    bool known=true;
    plan.content=content.key();
    if((!window.visible_hud() && !window.layers[1] && !window.marker.camera) ||
       !g_programs || !window_fits_drawable(window.display,drawable) ||
       !at1::window_ui::same_display(window.display,at1::window_ui::display()))return plan;
    if (camera && window.marker.viewport==window.display.revision && !window.layers[1]) {
        plan.marker=project_marker(window.marker,*camera,fitted);
        if (plan.marker.side) content.add(plan.marker);
    }
    const auto append=[&](const WindowLayer &layer,unsigned draws) {
        if (!draws || !layer.gpu || !layer.gpu->group) return false;
        const bool hud=layer.packet.layer==at1::window_ui::Layer::hud;
        const auto instances=hud ? at1::window_ui::hud_fitted_instances(window.display,fitted)
                                 : std::optional<std::uint32_t>{0};
        if(!instances)return false;
        plan.layers[plan.count]=&layer;
        plan.draws[plan.count++]={layer.content_revision,draws,*instances,hud};
        known=known && layer.content_revision;
        content.add(layer.content_revision);content.add(draws);content.add(hud);content.add(*instances);
        return true;
    };
    // A carried base contributes just its prefix and has no current UI ticket.
    if(const auto &base=window.encounter_base;base && !g_overlay.on)
        append(*base,base->packet.encounter_base_draws);
    for(unsigned i=0;i<window.layers.size();++i) {
        const auto &layer=window.layers[i];
        if(layer && append(*layer,unsigned(layer->packet.draws.size())))
            plan.receipts[i]={layer->packet.frame,layer->packet.space.display.revision,layer->packet.owner_epoch,layer->packet.layer};
    }
    plan.content=known ? content.key() : 0;
    return plan;
}

WindowLayerPaint WindowPlan::layer_paint(unsigned index,const WindowRect &fitted) const {
    const auto &draw=draws[index];
    const WindowRect full{0,0,int(drawable.width),int(drawable.height)};
    const auto clip=draw.hud ? fitted : full;
    const auto &layer=*layers[index];
    const auto &packet=layer.packet;
    const auto trim=(draw.first_instance>>at1::window_ui::draw_index_bits)&32767u;
    const bool letterbox=draw.first_instance&at1::window_ui::letterbox_bit;
    const float scale=letterbox ? float(full.height-trim)/full.height : 1.f;
    const float sx=float(full.width)/packet.space.width*scale, sy=float(full.height)/packet.space.height*scale;
    WindowLayerPaint result;
    result.quads.reserve(draw.draws);
    for (unsigned i=0;i<draw.draws;++i) {
        const auto &quad=packet.draws[i];
        const float anchor=1.f-.5f*float((quad.side>>28)&3u);
        const float dx=letterbox ? anchor*full.width*(1.f-scale) : float(trim/2)-anchor*trim;
        const float dy=letterbox ? float(trim/2) : 0.f;
        // Include a pixel on either edge for host/shader f32 raster rounding.
        // Clip before converting: off-window geometry is valid.
        const auto edge=[](float x,int limit) {return std::clamp(x,0.f,float(limit));};
        const int x=int(std::floor(edge(quad.left*sx+dx,full.width)))-1;
        const int y=int(std::floor(edge(quad.top*sy+dy,full.height)))-1;
        const int right=int(std::ceil(edge(quad.right*sx+dx,full.width)))+1;
        const int bottom=int(std::ceil(edge(quad.bottom*sy+dy,full.height)))+1;
        const auto bounds=intersect_window({x,y,right-x,bottom-y},clip);
        result.bounds=unite_window(result.bounds,bounds);
        result.quads.push_back({layer.quad_revisions[i],bounds});
    }
    return result;
}

void WindowPlan::record(At1VkEncoder encoder,At1VkRenderPass pass,WindowRect fitted,std::optional<WindowRect> clip) const {
    // The marker is visual only, below the authored HUD and outside its click map.
    if (marker.side) {
        auto area=intersect_window(marker.bounds(),fitted);
        if (clip) area=intersect_window(area,*clip);
        if (area.width && area.height) {
            at1VkRenderPassSetViewport(pass,marker.x,marker.y,marker.side,marker.side,0,1);
            at1VkRenderPassSetScissorRect(pass,unsigned(area.x),unsigned(area.y),unsigned(area.width),unsigned(area.height));
            at1VkRenderPassSetPipeline(pass,g_programs->field_marker);
            at1VkRenderPassDraw(pass,3,1,0,0);
        }
    }
    if (!count)return;
    at1VkRenderPassSetViewport(pass,0,0,float(drawable.width),float(drawable.height),0,1);
    at1VkRenderPassSetPipeline(pass,g_programs->window);
    std::optional<bool> previous_hud;
    At1VkDescriptorSet group{};
    for(unsigned i=0;i<count;++i) {
        const auto &draw=draws[i];
        if(previous_hud!=draw.hud) {
            auto area=draw.hud ? fitted : WindowRect{0,0,int(drawable.width),int(drawable.height)};
            if (clip) area=intersect_window(area,*clip);
            at1VkRenderPassSetScissorRect(pass,unsigned(area.x),unsigned(area.y),unsigned(area.width),unsigned(area.height));
            previous_hud=draw.hud;
        }
        layers[i]->use(encoder);
        const auto *payload=layers[i]->gpu.get();
        if(group!=payload->group)
            at1VkRenderPassSetDescriptorSet(pass,0,group=payload->group,0,nullptr);
        g_window_payload_pool.record(payload);
        at1VkRenderPassDraw(pass,6,draw.draws,0,draw.first_instance);
    }
}

bool stage_window_packet(at1::window_ui::Packet packet) {
    if(!initialized || !g_device || !has_surface() || g_device_lost.load(std::memory_order_acquire))return false;
    if(!g_programs)return false;
    if(!g_window_pictures.can_stage(packet.layer,packet.frame))return false;
    const auto current=at1::window_ui::display();
    if(!at1::window_ui::same_display(packet.space.display,current) ||
       current.drawable_width!=int(g_surface_width) || current.drawable_height!=int(g_surface_height))return false;
    try {
        const auto draw_bytes=packet.draws.size()*sizeof(at1::window_ui::Draw);
        const auto atlas_bytes=packet.atlas.size()*sizeof(std::uint32_t);
        const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize)&~std::uint64_t(3);
        if(draw_bytes>limit || atlas_bytes>limit)return false;
        const auto shown=g_window_pictures.shown(current)[packet.layer==at1::window_ui::Layer::hud?0:1];
        if(shown && shown->packet.space==packet.space && shown->packet.draws==packet.draws && shown->packet.atlas==packet.atlas) {
            auto layer=std::make_shared<WindowLayer>();
            layer->packet=std::move(packet);layer->gpu=shown->gpu;
            layer->content_revision=shown->content_revision;
            layer->quad_revisions=shown->quad_revisions;
            return g_window_pictures.stage(std::move(layer));
        }
        if(auto *pending=g_window_pictures.pending_hud(packet);
           pending && !pending->gpu->initialized && g_window_payload_pool.exclusive(pending->gpu) &&
           draw_bytes<=pending->gpu->draw_capacity && atlas_bytes<=pending->gpu->atlas_capacity) {
            // The previous payload is a byte/field-identical prefix of this
            // same unpresented frame. Its unused suffix has no GPU readers.
            const auto draws=pending->packet.draws.size();
            pending->update_quad_revisions(packet,shown.get(),++g_window_content_revision,draws);
            pending->packet=std::move(packet);
            return true;
        }
        auto layer=std::make_shared<WindowLayer>();layer->packet=std::move(packet);
        const bool pooled=layer->packet.layer==at1::window_ui::Layer::hud;
        // Read Vulkan's completed prefix directly. Staging may overlap a post
        // handoff and must not mutate the LiveSubmissions owner's counters.
        const auto completed=pooled ? at1VkDeviceGetCompletedSubmissionIndex(g_device) : 0;
        auto payload=pooled ? g_window_payload_pool.acquire(draw_bytes,atlas_bytes,completed) : nullptr;
        if (!payload) {
            payload=std::make_shared<WindowLayer::Payload>();
            auto &gpu=*payload;
            const auto capacity=[&](std::size_t bytes,std::size_t floor) {
                if(!pooled)return bytes;
                // Window UI validity bounds both requested sizes well below
                // size_t max. Round up for amortized growth, but never past Vulkan.
                return std::size_t(std::min<std::uint64_t>(std::bit_ceil(std::max(bytes,floor)),limit));
            };
            gpu.draw_capacity=capacity(draw_bytes,256);gpu.atlas_capacity=capacity(atlas_bytes,1024);
            gpu.surface=make_ui_buffer(16,At1VkBufferUsage_Uniform);
            gpu.draws=make_ui_buffer(gpu.draw_capacity,At1VkBufferUsage_Storage);
            gpu.atlas=make_ui_buffer(gpu.atlas_capacity,At1VkBufferUsage_Storage);
            if(!gpu.surface || !gpu.draws || !gpu.atlas)return false;
            gpu.group=bind_group(g_window_layout,{buffer_binding(0,gpu.surface),buffer_binding(1,gpu.draws),
                                                  buffer_binding(2,gpu.atlas)});
            if(!gpu.group)return false;
            if(pooled)g_window_payload_pool.remember(payload,completed);
        }
        // A late/dropped source cannot overwrite a retained page. Once sealed
        // a layer is immutable; an encoded async job owns its references.
        layer->gpu=std::move(payload);
        layer->update_quad_revisions(layer->packet,shown.get(),++g_window_content_revision);
        return g_window_pictures.stage(std::move(layer));
    } catch(const std::bad_alloc &) {return false;}
}

// A panel resize publishes its new buffer and descriptor together.

struct OverlayAllocation {
    At1VkDescriptorSet group{};
    At1VkBuffer pixels{};
    ~OverlayAllocation() {
        if(group)at1VkDescriptorSetRelease(group);
        if(pixels)at1VkBufferRelease(pixels);
    }
};

At1VkBuffer make_ui_buffer(std::uint64_t size,At1VkBufferUsage usage) {
    auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size=size;
    desc.usage=usage|At1VkBufferUsage_CopyDst;
    return at1VkDeviceCreateBuffer(g_device,&desc);
}

bool prepare_overlay_resources(std::uint64_t bytes) {
    if (!g_device || !has_surface() || !g_programs || !bytes) return false;
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    if (bytes>limit) return false;
    if (bytes>g_overlay.capacity || !g_overlay.group) {
        // Commit the replacement only when every native resource exists.
        OverlayAllocation pending;
        const auto capacity=std::min(limit,std::max<std::uint64_t>(bytes,1u<<20));
        pending.pixels=make_ui_buffer(capacity,At1VkBufferUsage_Storage);
        if (!pending.pixels) return false;
        pending.group=bind_group(g_overlay.layout,{buffer_binding(0,pending.pixels),buffer_binding(1,g_overlay.rect,16)});
        if (!pending.group) return false;
        std::swap(g_overlay.group,pending.group);
        std::swap(g_overlay.pixels,pending.pixels);
        g_overlay.capacity=capacity;
    }
    return true;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    // Only visual recording consumes the overlay. Its previous reads were
    // submitted on this owner, and Vulkan orders staged writes to those
    // buffers before their next reader. Source submission has no overlay lease.
    // A failed update must never expose stale pixels with a new rectangle.
    g_overlay.on=false;
    if (!rgba || !width || !height || !has_surface()) return;
    // A runtime notice is optional: its failed update must not unwind SDL's
    // graphics transaction and stop the game. A lost device still takes the
    // normal terminal path, as do unexpected errors and required scene work.
    const auto refuse=[](const char *why) {
        require_live_device();
        std::fprintf(stderr,"[gpu] optional overlay not shown: %s\n",why);
    };
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    const auto texels=std::uint64_t(width)*height;
    if (texels>limit/4) return refuse("overlay exceeds native buffer limits");
    const std::uint64_t bytes=texels*4;
    if (!prepare_overlay_resources(bytes)) return refuse("cannot allocate overlay resources");
    const std::uint32_t rect[4]={x,y,width,height};
    if (!at1VkUploadBuffer(g_device,g_overlay.pixels,0,rgba,bytes) ||
        !at1VkUploadBuffer(g_device,g_overlay.rect,0,rect,sizeof rect))
        return refuse("native overlay upload failed");
    at1::VisualContent content;
    content.add(rect);content.bytes(std::as_bytes(std::span(rgba,std::size_t(texels))));
    g_overlay.content_key=content.key();
    g_overlay.x=x;g_overlay.y=y;g_overlay.width=width;g_overlay.height=height;
    g_overlay.on=true;
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

void WindowLayer::update_quad_revisions(const at1::window_ui::Packet &next,const WindowLayer *shown,
                               std::uint64_t revision,std::size_t first) {
        quad_revisions.resize(next.draws.size(),revision);
        if (shown && shown->packet.space==next.space) {
            const auto &old=shown->packet;
            const auto count=std::min(old.draws.size(),next.draws.size());
            for (auto i=first;i<count;++i) {
                auto draw=next.draws[i];
                const auto offset=draw.offset;
                draw.offset=old.draws[i].offset;
                if (draw==old.draws[i] &&
                    (!draw.side || next.atlas.same_block(offset,old.atlas,draw.offset)))
                    quad_revisions[i]=shown->quad_revisions[i];
            }
        }
        content_revision=revision;
    }

WindowLayer::Payload::~Payload() {
            if(group)at1VkDescriptorSetRelease(group);
            if(surface)at1VkBufferRelease(surface);
            if(draws)at1VkBufferRelease(draws);
            if(atlas)at1VkBufferRelease(atlas);
        }

void WindowLayer::use(At1VkEncoder encoder) const {
    if(!gpu->initialized) {
        if(!window_uploads)window_uploads=std::make_unique<::at1::vulkan::UploadStream>(g_device);
        auto capture=window_uploads->capture();
        const auto &display=packet.space.display;
        const float surface[]{float(display.drawable_width),float(display.drawable_height),
                              float(packet.space.width),float(packet.space.height)};
        const auto upload=[](At1VkBuffer buffer,std::size_t offset,const void *data,std::size_t size) {
            if(size && !at1VkUploadBuffer(g_device,buffer,offset,data,size))
                throw std::runtime_error("Cannot initialize retained window pixels");
        };
        upload(gpu->surface,0,surface,sizeof surface);
        upload(gpu->draws,0,packet.draws.data(),packet.draws.size()*sizeof(at1::window_ui::Draw));
        packet.atlas.visit(0,[&](std::size_t offset,std::span<const std::uint32_t> block){
            upload(gpu->atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
        });
        gpu->initialization=capture.seal();
        gpu->initialized=true;
    }
    // The independent initialization precedes the consuming command list,
    // including when this call occurs inside its logical rendering scope.
    gpu->initialization.use(encoder);
}

bool WindowLayer::Pool::reusable(const Slot &slot,At1VkSubmissionIndex completed) {
            return slot.payload && slot.payload.use_count()==1 && !slot.recorded &&
                   slot.last_submit<=completed;
        }

std::shared_ptr<WindowLayer::Payload> WindowLayer::Pool::acquire(std::size_t draws,std::size_t atlas,At1VkSubmissionIndex completed) {
            for(auto &slot:slots_)
                if(reusable(slot,completed) && slot.payload->draw_capacity>=draws &&
                   slot.payload->atlas_capacity>=atlas) {
                    // This storage has no logical reader and its last GPU
                    // reader is complete. A new packet needs its own pixels.
                    slot.payload->initialization={};
                    slot.payload->initialized=false;
                    return slot.payload;
                }
            return {};
        }

void WindowLayer::Pool::remember(const std::shared_ptr<Payload> &payload,At1VkSubmissionIndex completed) {
            // Animated HUDs benefit from a small warm pool. Do not retain
            // multi-megabyte transient atlases indefinitely (32 MiB total).
            constexpr std::size_t limit=8u<<20;
            if(payload->draw_capacity>limit || payload->atlas_capacity>limit-payload->draw_capacity) return;
            for(auto &slot:slots_) if(!slot.payload) {slot={payload};return;}
            for(auto &slot:slots_) if(reusable(slot,completed)) {slot={payload};return;}
        }

bool WindowLayer::Pool::exclusive(const std::shared_ptr<const Payload> &payload) {
            for(const auto &slot:slots_) if(slot.payload.get()==payload.get())
                return !slot.recorded && payload.use_count()==2;
            return payload.use_count()==1;
        }

void WindowLayer::Pool::record(const Payload *payload) {
            for(auto &slot:slots_) if(slot.payload.get()==payload) {slot.recorded=true;return;}
        }

void WindowLayer::Pool::submitted(At1VkSubmissionIndex fence) {
            for(auto &slot:slots_) if(slot.recorded) {
                slot.last_submit=fence;slot.recorded=false;
            }
        }

void WindowLayer::Pool::clear() {
            slots_={};
        }

} // namespace ps2::renderer::gpu::detail
