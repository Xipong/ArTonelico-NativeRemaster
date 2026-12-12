#include "internal.hpp"
#include "at1_geometry.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_surface_source.hpp"
#include "at1_backdrop_source.hpp"
#include "../../kernel.hpp"
#include "ps2/at1_session_timing.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace ps2::renderer::source {

// The emulation thread owns display control. A queued picture copies its
// concrete scanout ID, independently of later display turns on either thread.
std::optional<::at1::display_resources::Turn> g_native_display_control;
std::optional<::at1::display_resources::Turn> g_native_display_render;
::at1::surface_resources::Lease g_native_surface;
bool g_second_material_context{};
std::array<WorldMaterialBinding,2> g_world_material_bindings{};
std::uint64_t g_primitives{};
std::atomic<std::uint64_t> reported_primitives{};

// Deferred captures are complete in FIFO order, not necessarily on the GPU.
// Bind the immutable raster owned by the completed request.
::at1::display_resources::RasterBand resolve_backdrop_band(::at1::display_resources::RasterBand band) {
    if(!band.pending)return band;
    const auto pending=std::exchange(band.pending,{});
    const auto &image=pending->shared();
    if(!image.raster)return {};
    band.raster=image.raster;
    band.tiles=image.storage;
    return band;
}

bool valid_native_display(const ::at1::display_resources::Turn &turn) {
    namespace display=::at1::display_resources;
    const auto &r=turn.resources;
    return r && r->object && r->epoch && r->lifetime && r->colors[0] && r->colors[1] && r->depth &&
        r->colors[0]!=r->colors[1] && r->colors[0]!=r->depth && r->colors[1]!=r->depth &&
        r->spec==display::SurfaceSpec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16} &&
        r->scanout==display::Scanout{640,448,true,false} && turn.serial &&
        turn.draw_bank==(turn.source_counter&1u) && turn.present_bank==(turn.draw_bank^1u) &&
        turn.viewport==display::Viewport{0,0,640,448} && !turn.clear.depth &&
        (!turn.initializing || turn.source_counter<2);
}

void update_native_display_control(const ::at1::display_resources::Turn &turn) {
    const bool new_picture=!g_native_display_control ||
        g_native_display_control->present_bank!=turn.present_bank;
    const bool new_identity = new_picture ||
        g_native_display_control->resources->lifetime != turn.resources->lifetime ||
        g_native_display_control->resources->epoch != turn.resources->epoch;
    if (new_identity) session_timing::session.image_selected(frame_count(), turn.resources->epoch,
        turn.resources->lifetime, turn.serial, turn.source_counter);
    g_native_display_control=turn;
    if(new_picture)kernel::pace_picture();
}

bool submit_native_display(const ::at1::display_resources::Turn &turn) {
    if(!gpu_on() || !valid_native_display(turn))return false;
    if(!queue_display(turn))return false;
    update_native_display_control(turn);
    return true;
}

void select_native_display(const ::at1::display_resources::Turn &turn,unsigned mask=3) {
    if(!valid_native_display(turn))throw std::logic_error("invalid native display material");
    const std::uint64_t frame=1ull<<24;
    for(unsigned i=0;i<2;++i) {
        if(!(mask&(1u<<i)))continue;
        auto &context=g_state.ctx[i];
        context.native_color=turn.resources->colors[turn.draw_bank].value;
        context.native_depth=turn.resources->depth.value;
        context.native_width=turn.resources->spec.width;
        context.native_height=turn.resources->spec.height;
        context.frame=frame;context.zbuf=10ull<<24;
        context.xyoffset=0x0000720000006c00ull;
        context.scissor=(639ull<<16)|(447ull<<48);
        context.test=i ? 0x50000u : 0x30000u;
    }
    g_state.colclamp=1;g_state.dthe=0;
    ++g_setup_generation;
}

void apply_native_display(const ::at1::display_resources::Turn &turn) {
    select_native_display(turn);
    g_native_display_render=turn;g_native_surface.reset();
    if(!state_only && gpu_on())gpu::publish_display(turn);
}

bool submit_native_surface(const ::at1::surface_resources::Turn &turn) {
    if(!gpu_on() || !::at1::surface_resources::valid(turn))return false;
    if (!turn.restore_display || turn.effect_serial) return queue_surface(turn);
    if (!queue::producing()) return false;
    // A restore names render-owned display state and has no source lease.
    // Carry only its selected contexts at the ordered draw position.
    finish_field_placements();
    queue::render().post({queue::kRestoreDisplay,turn.context_mask,0});
    return true;
}

void apply_native_surface(const ::at1::surface_resources::Turn &turn) {
    if(!::at1::surface_resources::valid(turn))throw std::logic_error("invalid native offscreen publication");
    if(turn.restore_display) {
        if(!g_native_display_render)throw std::logic_error("offscreen restore has no native display owner");
        select_native_display(*g_native_display_render,turn.context_mask);
        g_native_surface.reset();
        return;
    }
    const auto &r=*turn.resources;
    const auto color=r.spec.color==::at1::display_resources::ColorFormat::rgba8 ? 0u :
        r.spec.color==::at1::display_resources::ColorFormat::rgb8 ? 1u : 2u;
    const auto depth=r.spec.depth==::at1::display_resources::DepthFormat::unsigned32 ? 0u :
        r.spec.depth==::at1::display_resources::DepthFormat::unsigned24 ? 1u : 10u;
    for(unsigned i=0;i<2;++i) {
        if(!(turn.context_mask&(1u<<i)))continue;
        auto &context=g_state.ctx[i];
        context.native_color=r.color.value;context.native_depth=r.depth.value;
        context.native_width=r.spec.width;context.native_height=r.spec.height;
        context.frame=std::uint64_t(color)<<24;context.zbuf=(std::uint64_t(depth)<<24)|(1ull<<32);
        context.xyoffset=((2048ull-r.spec.height/2)*16<<32)|((2048ull-r.spec.width/2)*16);
        const auto &v=turn.viewport;
        context.scissor=std::uint64_t(v.left)|(std::uint64_t(v.left+v.width-1)<<16)|
            (std::uint64_t(v.top)<<32)|(std::uint64_t(v.top+v.height-1)<<48);
    }
    g_native_surface=turn.resources;
    ++g_setup_generation;
    if(gpu_on())gpu::publish_surface(turn);
}

void retire_image_bindings(std::span<const std::uint64_t> objects) {
    const auto retired=[&](std::uint64_t value) {
        return std::ranges::any_of(objects,[=](auto object) {
            return object ? value==object : !(value&at1_tim2_transfer::kNativeSourceBit);
        });
    };
    for(auto &binding:g_world_material_bindings) {
        if(retired(binding.image.object))binding.image={};
        if(retired(binding.palette.image.object))binding.palette={};
        for(auto &mip:binding.mips)if(retired(mip.object))mip={};
    }
    gpu::retire_images(objects);
}

void load_world_palette(const scene_source::PaletteSource &source) {
    if(!source)return;
    if(gpu_on() && !gpu::select_palette(source))
        throw std::logic_error("native palette source is unavailable");
}

void bind_field_placement_texture(const scene_source::WorldDraw &instance,bool load_palette) {
    // Every field placement authors one complete texture selection. The
    // ordered material latch still records it for subsequent native authors.
    if (instance.material) apply_world_material(*instance.material);
    if (instance.tex0) {
        const auto context=(instance.prim>>9)&1u;
        g_state.ctx[context].tex0=*instance.tex0;
        g_world_material_bindings[context]={instance.image_source,instance.palette_source,instance.mip_sources,0,{}};
        ++g_setup_generation;
        if (load_palette) load_world_palette(instance.palette_source);
    }
}

void bind_world(const scene_source::WorldDraw &draw,bool raster) {
    if (draw.material) apply_world_material(*draw.material);
    if (draw.material_only) return;
    const auto context=(draw.prim>>9)&1u;
    auto &binding=g_world_material_bindings[context];
    const auto image=draw.image_source ? draw.image_source :
        draw.material ? draw.material->image_source : scene_source::ImageSource{};
    const auto palette=draw.palette_source ? draw.palette_source :
        draw.material ? draw.material->palette_source : scene_source::PaletteSource{};
    const auto &mips=draw.image_source ? draw.mip_sources :
        draw.material ? draw.material->mip_sources : draw.mip_sources;
    // An authored write replaces this context's binding. A draw with no
    // material write inherits the earlier source-owned resource selection.
    if (draw.tex0) {
        g_state.ctx[context].tex0=*draw.tex0;
        binding={image,palette,mips,0,{}};
        ++g_setup_generation;
        if (!raster) load_world_palette(palette);
    } else {
        if(image) {binding.image=image;binding.mips=mips;binding.surface=0;binding.surface_lease.reset();}
        else if(std::any_of(mips.begin(),mips.end(),[](const auto &mip){return bool(mip);}))binding.mips=mips;
        if(palette)binding.palette=palette;
    }
}

template<bool Retained>
static void draw_world_row(scene_source::WorldDraw &&draw,bool raster,const scene_source::Camera *camera,
                std::optional<std::uint64_t> frame,std::shared_ptr<const scene_source::VisualWorldState> visual) {
    const auto emit=[&](std::uint64_t texture_surface) {
        if constexpr(Retained)
            gpu::draw_retained_world_geometry(g_state,std::move(draw),*camera,*frame,texture_surface);
        else gpu::draw_world_geometry(g_state,std::move(draw),camera,frame,nullptr,nullptr,texture_surface);
    };
    bind_world(draw,raster);
    if(!raster || draw.material_only)return;
    const auto &binding=g_world_material_bindings[(draw.prim>>9)&1u];
    if (draw.tex0 && !draw.material && !visual) {
        // A complete authored selection already matches the binding above.
        emit(0);
        return;
    }
    if(camera)draw.resolve_joint_model();
    if(visual)draw.placement_visual=std::move(visual);
    draw.image_source=binding.image;draw.palette_source=binding.palette;draw.mip_sources=binding.mips;
    emit(binding.surface);
}

void draw_world(scene_source::WorldDraw &&draw,bool raster,const scene_source::Camera *camera,
                std::optional<std::uint64_t> frame,std::shared_ptr<const scene_source::VisualWorldState> visual) {
    draw_world_row<false>(std::move(draw),raster,camera,frame,std::move(visual));
}
void draw_retained_world(const at1_geometry::WorldBatchLease &batch,std::size_t row,
                         const scene_source::Camera &camera,std::uint64_t frame,
                         std::shared_ptr<const scene_source::VisualWorldState> visual) {
    // Make one private mutable value; the seal owns the validated original.
    draw_world_row<true>(scene_source::WorldDraw(*batch.draws()[row]),true,&camera,frame,std::move(visual));
}

// Decoded once from the authored material record, separately from local
// geometry. This only updates the shared material binding; it is not a GS
// command-list replay and cannot contain transfers, signals or vertices.
void apply_world_globals(const scene_source::WorldMaterialGlobals &v) {
    using V=scene_source::WorldMaterialGlobals;
    auto &s=g_state;
    if(v.second_context.has_value())g_second_material_context=*v.second_context;
    if(v.fields&V::scan_mask)s.scanmsk=v.scan_mask_value;
    if(v.fields&V::texture_alpha)s.texa=v.texture_alpha_value;
    if(v.fields&V::fog_color)s.fogcol=v.fog_color_value;
    if(v.fields&V::dither_matrix)s.dimx=v.dither_matrix_value;
    if(v.fields&V::dither)s.dthe=v.dither_value;
    if(v.fields&V::color_clamp)s.colclamp=v.color_clamp_value;
    if(v.fields&V::alpha_blend)s.pabe=v.alpha_blend_value;
}

void apply_world_material(const scene_source::WorldMaterial &material) {
    using C=scene_source::WorldMaterialContext;
    auto &s=g_state;
    const auto &v=material.values;
    apply_world_globals(v);
    bool selected_binding=false;
    for(unsigned i=0;i<v.contexts.size();++i) {
        const auto &from=v.contexts[i];
        auto &to=s.ctx[i];auto &binding=g_world_material_bindings[i];
        if(from.fields&C::texture) {
            selected_binding=true;
            const auto texture=(to.tex0&~from.texture_mask)|(from.texture_value&from.texture_mask);
            if(from.replaces_image)binding={material.image_source,material.palette_source,material.mip_sources,material.surface_source,material.surface_lease};
            else {
                if((to.tex0^texture)&(63ull<<20)) {binding.image={};binding.mips={};binding.surface=0;binding.surface_lease.reset();}
                if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;binding.surface_lease.reset();}
                binding.palette=material.palette_source;
            }
            if(material.surface_source) {
                binding.image={};binding.palette={};binding.mips={};
                binding.surface=material.surface_source;binding.surface_lease=material.surface_lease;
            }
            to.tex0=texture;load_world_palette(material.palette_source);
        }
        if(from.fields&C::clamp)to.clamp=from.clamp_value;
        if(from.fields&C::filter)to.tex1=from.filter_value;
        if(from.fields&C::origin)to.xyoffset=from.origin_value;
        if(from.fields&C::scissor)to.scissor=from.scissor_value;
        if(from.fields&C::blend)to.alpha=from.blend_value;
        if(from.fields&C::test)to.test=from.test_value;
        if(from.fields&C::force_alpha)to.fba=from.force_alpha_value;
        if(from.fields&C::color_policy)to.frame=from.color_value;
        if(from.fields&C::depth_policy)to.zbuf=from.depth_value;
        if(from.fields&C::first_mips)std::copy_n(material.mip_sources.begin(),3,binding.mips.begin());
        if(from.fields&C::second_mips)std::copy_n(material.mip_sources.begin()+3,3,binding.mips.begin()+3);
    }
    if(!selected_binding) {
        auto &binding=g_world_material_bindings[g_second_material_context];
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;binding.surface_lease.reset();}
        else if(std::any_of(material.mip_sources.begin(),material.mip_sources.end(),
            [](const auto &mip){return bool(mip);}))binding.mips=material.mip_sources;
        if(material.palette_source)binding.palette=material.palette_source;
    }
    ++g_setup_generation;
}

} // namespace ps2::renderer::source

namespace ps2::renderer {
using namespace source;

void render_surface(const ::at1::surface_resources::Turn &turn) {apply_native_surface(turn);}

at1::hud_source::TextureSource source_texture(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    const auto &binding=g_world_material_bindings[context];
    return {g_state.ctx[context].tex0,binding.image,binding.palette,binding.surface};
}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    return g_world_material_bindings[context].mips;
}

DisplayPicture display_picture() {
    if(!g_native_display_control)return {};
    const auto &turn=*g_native_display_control;
    const auto &size=turn.resources->scanout;
    return {turn.present_color().value,size.width,size.height};
}

bool display(const DisplayPicture &picture, std::vector<std::uint32_t> &rgba,
             std::uint32_t &width, std::uint32_t &height) {
    if(picture && gpu_on())return gpu::read_surface_color(picture.native_color,rgba,width,height);
    rgba.clear();width=height=0;return false;
}

} // namespace ps2::renderer
