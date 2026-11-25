#pragma once
// Authenticated original HUD sprites -> owned modern window primitives.
// Source GS material/scissor admission remains the graphics owner's job.
#include "at1_hud_packets.hpp"
#include "at1_window_ui.hpp"
#include "at1_hud_layout.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <optional>
#include <span>

namespace at1::hud_canvas {
using ui_coordinates::CanvasSpace;
using ui_coordinates::RectD;
using hud_packets::Pair;
using window_ui::ImageQuad;
using Submit=window_ui::Submit;

struct TextureView {
    std::span<const std::uint32_t> pixels;
    std::uint32_t width{},height{}; // actual original or selected HD pixel extent
    RectD source_rect; // rectangle in original GS UV texels represented by pixels
};
struct Material {
    std::uint32_t rgba=0x80808080u; // raw GS vertex RGBA; 128 is modulation unity
    unsigned tfx=0; // TEX0: 0 modulate, 1 decal; highlight modes are not admitted
    bool tcc=true;
};

inline bool finite(RectD r) {
    return std::isfinite(r.left) && std::isfinite(r.top) && std::isfinite(r.right) && std::isfinite(r.bottom);
}
inline bool rectangle(RectD r) {return finite(r) && r.left<r.right && r.top<r.bottom;}
inline bool metadata(const Pair &p,const CanvasSpace &space) {
    const auto &a=p.first;const auto &b=p.second;
    return ui_coordinates::valid(space) && a.owner && a.frame && a.epoch &&
        !a.reserved && !b.reserved && hud_packets::same_owner(a,b) && a.display==space.display &&
        (a.family==hud_packets::Family::party || a.family==hud_packets::Family::encounter ||
         a.family==hud_packets::Family::dialogue_advance) &&
        (a.original>>32)==(b.original>>32);
}

// Explicit GS sampling boundary. In gpu.cpp the sprite covers integer samples
// ceil(minXY)..ceil(maxXY)-1; shade_at in gs.wgsl interpolates its UV at that
// integer X/Y. A corresponding window pixel centre is X+0.5/Y+0.5. Therefore
// Uwindow(P)=Ugs(P-0.5): shift BOTH UV endpoints by -0.5*dU/dX (and dV/dY),
// using the original pre-wide fixed16 slope. A positive authored1:1 caption
// has raw endpoints slot.x+0.5..slot.right+0.5, so becomes slot.x..slot.right.
// A mirrored or scaled axis needs its own signed slope, not a blanket -0.5.
// This maps source sample centres, not an enlarged640x448 buffer. The old
// non-HD upscaled point-snapping/coverage is a separate GS raster policy.
inline bool gs_uv_to_window(const Pair &p,RectD raw_uv,RectD &out) {
    if(!metadata(p,ui_coordinates::make_canvas(p.first.display)) || !finite(raw_uv))return false;
    const auto fixed_uv=[](double value) {
        return value>=0 && value<=16383.0/16.0 && value*16.0==std::floor(value*16.0);
    };
    if(!fixed_uv(raw_uv.left) || !fixed_uv(raw_uv.top) || !fixed_uv(raw_uv.right) || !fixed_uv(raw_uv.bottom) ||
       raw_uv.left==raw_uv.right || raw_uv.top==raw_uv.bottom)return false;
    const int dx=int(p.second.original&65535u)-int(p.first.original&65535u);
    const int dy=int((p.second.original>>16)&65535u)-int((p.first.original>>16)&65535u);
    if(!dx || !dy)return false;
    // dUV16/(2*dXY16) is already a displacement in texels. Keep the source
    // inputs exact until this final rational-to-double layout conversion.
    const double shift_x=((raw_uv.right-raw_uv.left)*16.0)/(2.0*dx);
    const double shift_y=((raw_uv.bottom-raw_uv.top)*16.0)/(2.0*dy);
    const RectD next{raw_uv.left-shift_x,raw_uv.top-shift_y,raw_uv.right-shift_x,raw_uv.bottom-shift_y};
    if(!finite(next) || next.left==next.right || next.top==next.bottom)return false;
    // Do not clamp a shifted endpoint to a material slot: such a clamp would
    // change every interpolation sample. image() separately proves ownership.
    out=next;return true;
}

struct Mapping {
    RectD bounds;   // source-scissored modern logical quad
    RectD fraction; // location on the original oriented source pair, for UVs
    bool aperture_clip=false;
};
inline bool placement_owned(hud_packets::Family family) noexcept {
    return family==hud_packets::Family::encounter || family==hud_packets::Family::dialogue_advance;
}
inline ui_layout::Placement placement(hud_packets::Family family) noexcept {
    if(family==hud_packets::Family::encounter)return ui_layout::field_encounter;
    if(family==hud_packets::Family::dialogue_advance)return ui_layout::dialogue_advance;
    return hud_layout::original_right;
}
inline bool geometry(const Pair &p,const CanvasSpace &space,Mapping &out,std::optional<RectD> source_clip={}) {
    if(!metadata(p,space) || (source_clip && !rectangle(*source_clip)))return false;
    const auto source_point=[](std::uint64_t xyz) {
        return ui_coordinates::Point{(int(xyz&65535u)-1728*16)/16.0,
            (int((xyz>>16)&65535u)-1824*16)/16.0};
    };
    const auto a=source_point(p.first.original),b=source_point(p.second.original);
    if(a.x==b.x || a.y==b.y)return false;
    const auto transform=hud_layout::resolve(space,placement(p.first.family));
    if(!transform.valid())return false;
    RectD clipped{std::min(a.x,b.x),std::min(a.y,b.y),std::max(a.x,b.x),std::max(a.y,b.y)};
    if(source_clip)clipped=ui_coordinates::intersect(clipped,*source_clip);
    const bool aperture_clip=placement_owned(p.first.family);
    // The final scene aperture is known only during render encoding. Clipping
    // an editable group to the full window here would lose pixels that a
    // later letterbox fit moves back into view. Source scissor stays exact.
    if(!aperture_clip)clipped=ui_coordinates::intersect(clipped,transform.source_viewport(space));
    if(!rectangle(clipped))return false;
    Mapping next;
    const auto mapped=transform.to_canvas(clipped);
    next.bounds=aperture_clip ? mapped : ui_coordinates::intersect(mapped,ui_coordinates::canvas_bounds(space));
    next.aperture_clip=aperture_clip;
    next.fraction={std::clamp((clipped.left-a.x)/(b.x-a.x),0.0,1.0),std::clamp((clipped.top-a.y)/(b.y-a.y),0.0,1.0),
                   std::clamp((clipped.right-a.x)/(b.x-a.x),0.0,1.0),std::clamp((clipped.bottom-a.y)/(b.y-a.y),0.0,1.0)};
    if(aperture_clip ? !window_ui::valid_hud_bounds(space,next.bounds) : !window_ui::valid_bounds(space,next.bounds))return false;
    out=next;return true;
}

inline std::uint32_t conventional_alpha(std::uint32_t rgba) {
    // Round the explicit GS [0,128] coverage to conventional [0,255]. RGB is
    // straight; source-over happens once, in the window compositor.
    return (rgba&0x00ffffffu)|((((rgba>>24)*255u+64u)/128u)<<24);
}
// Map a replacement caption from the actual source draw back to the
// authored HUD board. Scissor clips positions, not the original ink grid.
inline bool caption_geometry(const Pair &p,const CanvasSpace &space,RectD ink,RectD scissor,Mapping &out) {
    if(!metadata(p,space) || !rectangle(ink) || !rectangle(scissor))return false;
    using ui_coordinates::source::gs_point;
    const auto a=gs_point(p.first.actual),b=gs_point(p.second.actual);
    const auto oa=gs_point(p.first.original),ob=gs_point(p.second.original);
    if(a.x>=b.x || a.y>=b.y || oa.x>=ob.x || oa.y>=ob.y)return false;
    const auto transform=hud_layout::resolve(space,placement(p.first.family));
    if(!transform.valid())return false;
    const auto x=[&](double v){return oa.x+(v-a.x)*(ob.x-oa.x)/(b.x-a.x);};
    const auto y=[&](double v){return oa.y+(v-a.y)*(ob.y-oa.y)/(b.y-a.y);};
    const auto project=[&](RectD r){return transform.to_canvas(RectD{x(r.left),y(r.top),x(r.right),y(r.bottom)});};
    const auto full=project(ink);
    auto visible=ui_coordinates::intersect(full,project(scissor));
    const bool aperture_clip=placement_owned(p.first.family);
    if(!aperture_clip)visible=ui_coordinates::intersect(visible,ui_coordinates::canvas_bounds(space));
    if(!rectangle(full) || (aperture_clip ? !window_ui::valid_hud_bounds(space,visible)
                                         : !window_ui::valid_bounds(space,visible)))return false;
    const auto fx=[&](double v){return (v-full.left)/(full.right-full.left);};
    const auto fy=[&](double v){return (v-full.top)/(full.bottom-full.top);};
    out={visible,{fx(visible.left),fy(visible.top),fx(visible.right),fy(visible.bottom)},aperture_clip};
    return true;
}

inline bool material_pixel(std::uint32_t texel,Material m,std::uint32_t &out) {
    const unsigned vertex_alpha=m.rgba>>24,texture_alpha=texel>>24;
    if(m.tfx>1 || vertex_alpha>128 || (m.tcc && texture_alpha>128))return false;
    unsigned alpha=vertex_alpha;
    std::uint32_t rgb=texel&0x00ffffffu;
    if(m.tfx==0) {
        rgb=0;
        for(unsigned shift:{0u,8u,16u}) {
            const unsigned channel=std::min(255u,((texel>>shift)&255u)*((m.rgba>>shift)&255u)/128u);
            rgb|=channel<<shift;
        }
        if(m.tcc)alpha=texture_alpha*vertex_alpha/128u;
    } else if(m.tcc)alpha=texture_alpha;
    if(alpha>128)return false;
    out=conventional_alpha(rgb|(alpha<<24));return true;
}

inline bool image(const Pair &p,const CanvasSpace &space,const TextureView &texture,RectD source_uv,
                  Material material,ImageQuad &out,std::optional<RectD> source_clip={}) {
    Mapping mapping;
    if(!geometry(p,space,mapping,source_clip) || !texture.width || !texture.height ||
       texture.width>4096 || texture.height>4096 || std::uint64_t(texture.width)*texture.height!=texture.pixels.size() ||
       !rectangle(texture.source_rect) || texture.source_rect.left<0 || texture.source_rect.top<0 ||
       !finite(source_uv) || source_uv.left==source_uv.right || source_uv.top==source_uv.bottom ||
       material.tfx>1 || (material.rgba>>24)>128)return false;
    // Refuse wrapping/clamping outside the explicitly owned source image. The
    // GPU gate may admit a separately cropped source only after proving it.
    if(std::min(source_uv.left,source_uv.right)<texture.source_rect.left ||
       std::max(source_uv.left,source_uv.right)>texture.source_rect.right ||
       std::min(source_uv.top,source_uv.bottom)<texture.source_rect.top ||
       std::max(source_uv.top,source_uv.bottom)>texture.source_rect.bottom)return false;
    const auto f=mapping.fraction;
    const auto to_x=[&](double u){return std::clamp((u-texture.source_rect.left)*texture.width/
        (texture.source_rect.right-texture.source_rect.left),0.0,double(texture.width));};
    const auto to_y=[&](double v){return std::clamp((v-texture.source_rect.top)*texture.height/
        (texture.source_rect.bottom-texture.source_rect.top),0.0,double(texture.height));};
    RectD uv{to_x(std::lerp(source_uv.left,source_uv.right,f.left)),to_y(std::lerp(source_uv.top,source_uv.bottom,f.top)),
             to_x(std::lerp(source_uv.left,source_uv.right,f.right)),to_y(std::lerp(source_uv.top,source_uv.bottom,f.bottom))};
    if(uv.left==uv.right || uv.top==uv.bottom)return false;
    const auto x0=unsigned(std::floor(std::min(uv.left,uv.right))),x1=unsigned(std::ceil(std::max(uv.left,uv.right)));
    const auto y0=unsigned(std::floor(std::min(uv.top,uv.bottom))),y1=unsigned(std::ceil(std::max(uv.top,uv.bottom)));
    if(x0>=x1 || y0>=y1 || x1>texture.width || y1>texture.height || std::uint64_t(x1-x0)*(y1-y0)>4u*1024u*1024u)return false;
    try {
        ImageQuad next;next.bounds=mapping.bounds;next.width=x1-x0;next.height=y1-y0;
        next.pixels.reserve(std::size_t(next.width)*next.height);
        for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x) {
            std::uint32_t pixel;
            if(!material_pixel(texture.pixels[std::size_t(y)*texture.width+x],material,pixel))return false;
            next.pixels.push_back(pixel);
        }
        next.source_uv=RectD{uv.left-x0,uv.top-y0,uv.right-x0,uv.bottom-y0};
        next.sampling=window_ui::ImageSampling::nearest;
        next.hud_anchor=placement(p.first.family).anchor;
        next.aperture_clip=mapping.aperture_clip;
        out=std::move(next);return true;
    } catch(const std::bad_alloc &) {return false;}
}

inline bool solid(const Pair &p,const CanvasSpace &space,std::uint32_t rgba,ImageQuad &out,
                  std::optional<RectD> source_clip={}) {
    Mapping mapping;
    if(!geometry(p,space,mapping,source_clip) || (rgba>>24)>128)return false;
    try {
        ImageQuad next;next.bounds=mapping.bounds;next.width=next.height=1;
        next.pixels.push_back(conventional_alpha(rgba));next.sampling=window_ui::ImageSampling::nearest;
        next.hud_anchor=placement(p.first.family).anchor;
        next.aperture_clip=mapping.aperture_clip;
        out=std::move(next);return true;
    } catch(const std::bad_alloc &) {return false;}
}

class Builder {
    window_ui::Canvas pending_;
public:
    const window_ui::Canvas &pending() const noexcept {return pending_;}
    void reset() noexcept {pending_={};} // renderer reset owns the displayed slot
    bool prepend_authored(const window_ui::Canvas &base,Submit submit) {
        if(!submit || !base.authored_hud_base || !window_ui::valid(base) ||
           base.owner_epoch!=hud_packets::epoch.load(std::memory_order_acquire) ||
           base.space.display!=window_ui::display())return false;
        const bool same=pending_.frame==base.frame && pending_.owner_epoch==base.owner_epoch;
        if((same && (pending_.space!=base.space || pending_.authored_hud_base)) ||
           (pending_.owner_epoch==base.owner_epoch && pending_.frame>base.frame))return false;
        try {
            // Fixed composition: field base beneath every overlay, including
            // overlays already admitted for this frame.
            auto next=base;
            if(same)next.images.insert(next.images.end(),pending_.images.begin(),pending_.images.end());
            if(!window_ui::valid(next) || !submit(next))return false;
            pending_=std::move(next);return true;
        } catch(const std::bad_alloc &) {return false;}
    }
    bool append(const Pair &p,const CanvasSpace &space,const ImageQuad &image,Submit submit) {
        if(!submit || !metadata(p,space) || !hud_packets::current(p) ||
           space.display!=window_ui::display())return false;
        if(pending_.frame && p.first.epoch==pending_.owner_epoch && p.first.frame<pending_.frame)return false;
        if(pending_.authored_hud_base && pending_.frame==p.first.frame &&
           pending_.owner_epoch==p.first.epoch && pending_.space!=space)return false;
        const bool continuation=pending_.frame==p.first.frame && pending_.owner_epoch==p.first.epoch && pending_.space==space;
        if(continuation && pending_.images.size()>=256)return false;
        try {
            if(!continuation) {
                window_ui::Canvas next;
                next.space=space;next.frame=p.first.frame;next.owner_epoch=p.first.epoch;next.layer=window_ui::Layer::hud;
                next.images.push_back(image);
                if(!window_ui::valid(next) || !submit(next))return false;
                pending_=std::move(next);return true;
            }
            // The render-owner submission is synchronous. Append one owned
            // image without deep-copying all earlier accepted source images.
            pending_.images.push_back(image);
            try {
                if(window_ui::valid(pending_) && submit(pending_))return true;
            } catch (...) {
                pending_.images.pop_back();
                throw;
            }
            pending_.images.pop_back();return false;
        } catch(const std::bad_alloc &) {return false;}
    }
};
} // namespace at1::hud_canvas
