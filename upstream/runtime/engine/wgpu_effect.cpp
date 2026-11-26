#include "at1/wgpu_effect.hpp"
#include "at1/hse_pose_2d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string_view>

namespace at1::wgpu_scene {
namespace {
using namespace effect_author;
constexpr std::uint32_t max_vertices=256*1024;
constexpr auto surface_budget=96ull<<20;
constexpr auto image_budget=32ull<<20;
// Bound the extra retention of a small recording. Storage keeps only the
// active page; retired pages survive only through their actual consumers.
constexpr std::uint64_t vertex_page_bytes=64*1024, small_recording_bytes=8*1024;
// Each retained stream owns at most one page (or an equally bounded dedicated
// buffer). The eight entries cost at most 512 KiB each of CPU and GPU storage;
// old Recordings independently retain whatever they still need.
constexpr std::size_t vertex_cache_slots=8, vertex_cache_entry_bytes=64*1024;
static_assert(sizeof(Vertex)%4==0); // required for queue writes and vertex binding offsets
constexpr unsigned triangles[]{0,1,2,1,3,2};
using Rect = std::array<std::uint32_t,4>;
struct Extent { std::uint32_t width{}, height{}; };
WGPUBindGroup sample(const EffectTarget &target,Image::Address address,bool linear) noexcept {
    if (address==Image::Address::repeat) return linear ? target.repeated_linear : target.repeated;
    return linear ? target.sampled_linear : target.sampled;
}

std::optional<Extent> image_extent(const Image &image) noexcept {
    if (image.address>Image::Address::repeat || image.precision>Image::Precision::rgb5) return {};
    if (const auto *indexed=std::get_if<Image::Indexed>(&image.pixels)) {
        if (image.sampling!=Image::Sampling::premultiplied && image.sampling!=Image::Sampling::straight_coverage) return {};
        constexpr auto w=hse_source::IndexedImage::width,h=hse_source::IndexedImage::height;
        return *indexed && (*indexed)->indices.size()==w*h ? std::optional{Extent{w,h}} : std::nullopt;
    }
    if (image.precision!=Image::Precision::full) return {};
    if (image.sampling!=Image::Sampling::premultiplied && image.sampling!=Image::Sampling::straight_alpha128 &&
        image.sampling!=Image::Sampling::straight_coverage) return {};
    const auto &p=std::get<Image::Rgba>(image.pixels);
    if (!p || !p->width || !p->height || std::uint64_t(p->width)*p->height!=p->pixels.size())
        return std::nullopt;
    return Extent{p->width,p->height};
}

bool valid_scissor(const std::optional<Scissor> &s) noexcept {
    return !s || (s->left<=s->right && s->top<=s->bottom);
}

std::optional<Rect> scissor(const std::optional<Scissor> &s, const ClipTransform &clip,
                            const EffectTarget &dest) {
    if (!s) return Rect{};
    const auto edge=[](int x, unsigned grid, unsigned pixels) {
        const auto n=std::uint64_t(std::clamp(x,0,int(grid)))*2*pixels;
        return std::uint32_t((n+grid-1)/(2*grid));
    };
    const auto xedge=[&](int x) {
        if (dest.x_scale==1.f) return edge(x,clip.width,dest.width);
        const double physical=(0.5+(double(x)/clip.width-0.5)*dest.x_scale)*dest.width;
        return std::uint32_t(std::clamp(std::ceil(physical-0.5),0.0,double(dest.width)));
    };
    const auto l=xedge(s->left), r=xedge(s->right+1);
    const auto t=edge(s->top,clip.height,dest.height), b=edge(s->bottom+1,clip.height,dest.height);
    if (l>=r || t>=b) return std::nullopt;
    return Rect{l,t,r-l,b-t};
}

struct Shading {
    Paint paint;
    MaterialPolicy policy;
};

bool needs_snapshot(const Material &m,Surface::Encoding encoding) noexcept {
    return m.uses_surface_coverage() || m.destination_alpha!=Material::DestinationAlpha::always ||
        encoding!=Surface::Encoding::rgba8;
}

bool straight_image(const Group &group,std::uint16_t ordinal) noexcept {
    const auto image=std::ranges::find(group.images,ordinal,&Image::ordinal);
    return image!=group.images.end() && image->sampling==Image::Sampling::straight_coverage;
}
bool needs_snapshot(const effect_author::Pass &pass,const Group &group) noexcept {
    return std::visit([&](const auto &p) {
        if constexpr (requires {p.material;}) {
            if (needs_snapshot(p.material,group.surfaces[p.target].encoding)) return true;
            if constexpr (requires {p.image;}) return straight_image(group,p.image);
            if constexpr (requires {p.pose;})
                return std::ranges::any_of(p.pose.parts,[&](const auto &part){return straight_image(group,part.image);});
        }
        return false;
    },pass);
}

std::optional<Shading> resolve(const Material &m,Surface::Encoding encoding=Surface::Encoding::rgba8,
                                bool surface=false,bool straight_coverage=false) noexcept {
    if (!m.valid()) return {};
    // The author contract has no dependency on WGPU or shader encodings.
    constexpr std::array comparisons{AlphaCompare::always,AlphaCompare::never,AlphaCompare::less,
        AlphaCompare::less_equal,AlphaCompare::equal,AlphaCompare::greater_equal,
        AlphaCompare::greater,AlphaCompare::not_equal};
    constexpr std::array paints{Paint::source_over,Paint::additive,Paint::modulated_add_rgb,Paint::subtractive_rgb,
                                Paint::coverage_source_over_rgb,Paint::source_over_replace_alpha,
                                Paint::additive_replace_alpha};
    auto paint=paints[static_cast<unsigned>(m.blend)];
    if (m.coverage==Material::Coverage::nonzero_color_or_alpha) {
        if (m.uses_surface_coverage()) paint=Paint::nonzero_source_over_rgb;
        else if (m.blend==Material::Blend::additive) paint=Paint::surface_additive;
        else if (m.blend==Material::Blend::additive_replace_alpha) paint=Paint::surface_additive_replace_alpha;
        else if (m.blend==Material::Blend::source_over_replace_alpha) paint=Paint::surface_source_over_replace_alpha;
        else paint=Paint::surface_source_over;
    }
    Shading out{paint,
        {{comparisons[static_cast<unsigned>(m.alpha.compare)],m.alpha.reference},
         m.depth_write ? DepthWrite::enabled : DepthWrite::disabled,m.rgb_weight}};
    constexpr std::array depth_tests{DepthCompare::near_equal,DepthCompare::always,DepthCompare::never,DepthCompare::near};
    out.policy.depth_compare=depth_tests[static_cast<unsigned>(m.depth_compare)];
    if (encoding!=Surface::Encoding::rgba8 || m.destination_alpha!=Material::DestinationAlpha::always || straight_coverage) {
        if (m.uses_straight_sampling()) return {};
        constexpr std::array tests{DestinationAlpha::always,DestinationAlpha::zero,DestinationAlpha::one};
        out.policy.destination_alpha=tests[static_cast<unsigned>(m.destination_alpha)];
        out.policy.encoding=encoding==Surface::Encoding::rgb5a1 ? ColorEncoding::rgb5a1 : ColorEncoding::rgba8;
        // A source RGB-only attachment has no destination alpha bit to test;
        // its enabled destination-alpha test rejects both possible selectors.
        if (encoding==Surface::Encoding::rgb8 && m.destination_alpha!=Material::DestinationAlpha::always)
            out.policy.depth_compare=DepthCompare::never;
        if (m.uses_surface_coverage()) return out;
        out.paint=surface ? (encoding==Surface::Encoding::rgb8 ? Paint::ordered_surface_rgb : Paint::ordered_surface) :
                            (encoding==Surface::Encoding::rgb8 ? Paint::ordered_image_rgb : Paint::ordered_image);
        if (encoding==Surface::Encoding::rgba8_alpha128)
            out.paint=surface ? Paint::ordered_surface_alpha128 : Paint::ordered_image_alpha128;
        out.policy.binary_coverage=m.coverage==Material::Coverage::nonzero_color_or_alpha;
        out.policy.straight_coverage=straight_coverage;
        switch (m.blend) {
        case Material::Blend::source_over: out.policy.composite_blend=CompositeBlend::source_over; break;
        case Material::Blend::additive: out.policy.composite_blend=CompositeBlend::additive; break;
        case Material::Blend::source_over_replace_alpha: out.policy.composite_blend=CompositeBlend::source_over_replace_alpha; break;
        case Material::Blend::additive_replace_alpha: out.policy.composite_blend=CompositeBlend::additive_replace_alpha; break;
        default: return {};
        }
    }
    return out;
}

std::optional<float> depth(std::int32_t z, const EffectTarget &target) noexcept {
    if (z<0 || std::uint32_t(z)>target.depth_max) return std::nullopt;
    return float(double(z)/(1.0+target.depth_max));
}

bool append_quad(EffectPlan &plan, const std::array<SpriteVertex,4> &quad,
                 const ClipTransform &dest, Extent tex, const EffectTarget &target,
                 const std::array<float,4> &tint, bool surface,bool repeat=false) {
    std::array<Vertex,4> projected;
    for (unsigned i=0;i<4;++i) {
        const auto &p=quad[i];
        const auto z=depth(p.z,target);
        // The author rounds UV in sixteenths, including a half-texel bias at
        // the long-axis far edge. Clamp the sample, not the interpolation.
        const auto bias=surface?16:0;
        if (!z || (!repeat && (p.u16<-bias || p.u16>16*std::int64_t(tex.width)+bias ||
                 p.v16<-bias || p.v16>16*std::int64_t(tex.height)+bias))) return false;
        projected[i]={float(((double(p.x16)-dest.x16)/(8*dest.width)-1)*target.x_scale),
                      float(1-(double(p.y16)-dest.y16)/(8*dest.height)),*z,
                      p.u16/(16.f*tex.width),p.v16/(16.f*tex.height),
                      tint[0],tint[1],tint[2],tint[3]};
    }
    if (!surface) {
        const auto area=[](const Vertex &a,const Vertex &b,const Vertex &c) {
            return (double(b.x)-a.x)*(double(c.y)-a.y)-(double(b.y)-a.y)*(double(c.x)-a.x);
        };
        const auto a=area(projected[0],projected[1],projected[2]);
        const auto b=area(projected[1],projected[3],projected[2]);
        if (a==0 || b==0 || (a>0)!=(b>0)) return false; // no degenerate or folded strips
    }
    if (plan.vertices.size()+6>max_vertices) return false;
    for (unsigned i:triangles) plan.vertices.push_back(projected[i]);
    return true;
}

template<class Mesh> bool append_mesh(EffectPlan &plan,const Mesh &draw,const EffectTarget &target,bool repeat=false) {
    if (!draw.geometry || !draw.count || draw.first%3 || draw.count%3 ||
        draw.first>draw.geometry->indices.size() ||
        draw.count>draw.geometry->indices.size()-draw.first ||
        draw.count>max_vertices-plan.vertices.size()) return false;
    const auto unit=[](float v) { return v>=0.f && v<=1.f; };
    const auto &vertices=draw.geometry->vertices;
    for (const auto i:std::span(draw.geometry->indices).subspan(draw.first,draw.count)) {
        if (i>=vertices.size()) return false;
        const auto &v=vertices[i];
        if (!std::ranges::all_of(v.clip,[](float c) { return std::isfinite(c); }) ||
            !std::ranges::all_of(v.uv,[&](float c) {return std::isfinite(c) && (repeat || unit(c));}) ||
            !std::ranges::all_of(v.color,unit) ||
            std::ranges::all_of(v.clip,[](float c) { return c==0.f; })) return false;
        plan.vertices.push_back({v.clip[0]*target.x_scale,v.clip[1],v.clip[2],v.uv[0],v.uv[1],
            v.color[0]*draw.material.tint[0],v.color[1]*draw.material.tint[1],
            v.color[2]*draw.material.tint[2],v.color[3]*draw.material.tint[3],v.clip[3]});
    }
    return true;
}
} // namespace

bool EffectPlan::record(const Painter &painter, WGPUCommandEncoder encoder, WGPUBuffer buffer) const {
    if (batches.empty() || vertices.size()>max_vertices) return false;
    std::vector<ScenePass> passes;
    passes.reserve(batches.size());
    for (const auto &b:batches) passes.push_back({b.target,b.draws,b.samples_surface});
    return painter.encode_ordered(encoder,buffer,static_cast<std::uint32_t>(vertices.size()),passes);
}

static bool direct_scene_shape(const Group &source) {
    return !source.passes.empty() && std::holds_alternative<Clear>(source.passes.front()) &&
        std::ranges::all_of(std::span(source.passes).subspan(1),[](const auto &pass) {
            return std::holds_alternative<MeshDraw>(pass) || std::holds_alternative<ImageQuad>(pass);
        });
}

static std::optional<EffectPlan> compile_effect_impl(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig, std::span<std::size_t> author_indices={},
        std::span<const EffectSnapshot> snapshots={}) {
    const bool complete_direct=!author_indices.empty();
    if (complete_direct && (source.passes.size()>author_indices.size()+1 || !direct_scene_shape(source)))
        return {};
    if (source.passes.empty() || source.passes.size()>128 ||
        targets.empty() || targets.size()>32 || source.surfaces.size()!=targets.size() ||
        source.images.size()!=images.size() || images.size()>256) return {};
    for (unsigned i=0;i<targets.size();++i) {
        const auto &surface=source.surfaces[i];
        const auto &clip=surface.clip;
        const auto &t=targets[i];
        if (!clip.width || !clip.height || surface.encoding>Surface::Encoding::rgba8_alpha128 ||
            !t.color || !t.depth || !t.width || !t.height || !t.depth_max ||
            !(t.x_scale>0.f && t.x_scale<=1.f) || (i && (!t.sampled || t.x_scale!=1.f))) return {};
        for (unsigned j=0;j<i;++j)
            if (t.color==targets[j].color || t.depth==targets[j].depth) return {};
    }
    for (unsigned i=0;i<images.size();++i) {
        if (!images[i].sampled || images[i].ordinal!=source.images[i].ordinal || !image_extent(source.images[i])) return {};
        for (unsigned j=0;j<i;++j) if (images[i].ordinal==images[j].ordinal) return {};
    }
    std::size_t vertices=0;
    for (const auto &entry:source.passes) {
        const auto index=std::visit([](const auto &p){return p.target;},entry);
        if (index>=targets.size()) return {};
        const auto copied=needs_snapshot(entry,source);
        std::size_t count=0;
        if (const auto *draw=std::get_if<HseDraw>(&entry)) {
            if (draw->pose.parts.size()>127) return {};
            count=(copied?12:6)*draw->pose.parts.size();
        } else if (const auto *draw=std::get_if<SurfaceDraw>(&entry)) {
            if (draw->sprites.size()>max_vertices/12 || draw->quads.size()>max_vertices/12) return {};
            count=(copied?12:6)*(draw->sprites.size()+draw->quads.size());
        } else if (std::holds_alternative<ImageQuad>(entry)) count=copied?12:6;
        else if (const auto *draw=std::get_if<MeshDraw>(&entry)) count=std::uint64_t(draw->count)*(copied?3:1);
        else if (const auto *draw=std::get_if<SurfaceMesh>(&entry)) count=std::uint64_t(draw->count)*(copied?3:1);
        if (count>max_vertices-vertices) return {};
        vertices+=count;
    }
    EffectPlan plan;
    plan.vertices.reserve(vertices);
    plan.batches.reserve(source.passes.size());
    std::array<bool,32> ready{}, read{};
    ready[0]=!complete_direct;
    unsigned previous=targets.size();
    const auto push=[&](unsigned index,Rect rect,WGPULoadOp load,WGPUColor clear) -> EffectPlan::Batch & {
        previous=index;
        const auto &dest=targets[index];
        return plan.batches.emplace_back(EffectPlan::Batch{{dest.color,dest.depth,load,clear,rect},{}});
    };
    std::size_t author_index=0,emitted=0;
    const auto emit_raw=[&](unsigned index,Rect rect,WGPUBindGroup material,Shading shading,
                           unsigned first,unsigned count,bool sampled,WGPUBindGroup backdrop) {
        if (!count) return;
        if (previous!=index || (plan.batches.back().target.scissor!=rect && !plan.batches.back().draws.empty()))
            push(index,rect,WGPULoadOp_Load,{});
        auto &b=plan.batches.back();
        if (b.draws.empty()) b.target.scissor=rect;
        b.samples_surface |= sampled || backdrop;
        if (!complete_direct && !b.draws.empty() && b.draws.back().paint==shading.paint &&
            b.draws.back().material==material && b.draws.back().policy==shading.policy &&
            b.draws.back().backdrop==backdrop && b.draws.back().first+b.draws.back().count==first)
            b.draws.back().count+=count;
        else b.draws.push_back({material,first,count,shading.paint,shading.policy,backdrop});
        if (complete_direct) author_indices[emitted++]=author_index;
    };
    const auto emit=[&](unsigned index,Rect rect,WGPUBindGroup material,Shading shading,
                       unsigned first,unsigned count,bool sampled) {
        if (!count) return true;
        if (!reads_backdrop(shading.paint)) {
            emit_raw(index,rect,material,shading,first,count,sampled,nullptr);
            return true;
        }
        if (complete_direct || snapshots.size()!=targets.size() || plan.vertices.size()>max_vertices-6) return false;
        const auto &snapshot=snapshots[index];
        if (!snapshot.color || !snapshot.depth || !snapshot.sampled || !snapshot.original) return false;
        for (const auto &t:targets)
            if (snapshot.color==t.color || snapshot.depth==t.depth) return false;
        const auto &dest=targets[index];
        double left=dest.width,top=dest.height,right=0,bottom=0;
        for (const auto &v:std::span(plan.vertices).subspan(first,count)) {
            // Clipping a triangle across W=0 can expose the whole target.
            // Otherwise a projected convex primitive stays in its bounds.
            if (!(v.w>0.f)) {left=top=0;right=dest.width;bottom=dest.height;break;}
            const auto x=(double(v.x)/v.w+1)*dest.width/2;
            const auto y=(1-double(v.y)/v.w)*dest.height/2;
            left=std::min(left,x);right=std::max(right,x);
            top=std::min(top,y);bottom=std::max(bottom,y);
        }
        const auto edge=[](double value,unsigned extent) {
            return static_cast<unsigned>(std::clamp(value,0.0,double(extent)));
        };
        auto l=edge(std::floor(left)-1,dest.width),r=edge(std::ceil(right)+1,dest.width);
        auto t=edge(std::floor(top)-1,dest.height),b=edge(std::ceil(bottom)+1,dest.height);
        if (rect[2] && rect[3]) {
            l=std::max(l,rect[0]);r=std::min(r,rect[0]+rect[2]);
            t=std::max(t,rect[1]);b=std::min(b,rect[1]+rect[3]);
        }
        if (l>=r || t>=b) return true;
        const unsigned copy_first=plan.vertices.size();
        constexpr std::array<Vertex,4> full{{
            {-1,1,0,0,0,1,1,1,1},{1,1,0,1,0,1,1,1,1},
            {-1,-1,0,0,1,1,1,1,1},{1,-1,0,1,1,1,1,1,1}}};
        for (const auto i:triangles) plan.vertices.push_back(full[i]);
        // Every possible consumer fragment reads a texel copied here. Keeping
        // the rest avoids clearing a full attachment for every small triangle.
        plan.batches.push_back({{snapshot.color,snapshot.depth,WGPULoadOp_Load,{},{l,t,r-l,b-t}},
            {{snapshot.original,copy_first,6,Paint::solid,{{},DepthWrite::disabled}}},true});
        previous=targets.size();
        emit_raw(index,rect,material,shading,first,count,true,snapshot.sampled);
        return true;
    };
    const auto emit_mesh=[&](unsigned index,Rect rect,WGPUBindGroup material,Shading shading,
                            unsigned first,unsigned count,bool sampled) {
        // A mesh can overlap itself. Each source triangle observes the result
        // of its predecessors; a quad's two triangles instead share one copy.
        if (!reads_backdrop(shading.paint)) return emit(index,rect,material,shading,first,count,sampled);
        for (unsigned offset=0;offset<count;offset+=3)
            if (!emit(index,rect,material,shading,first+offset,3,sampled)) return false;
        return true;
    };
    for (;author_index<source.passes.size();++author_index) {
        const auto &entry=source.passes[author_index];
        const auto index=std::visit([](const auto &p){return p.target;},entry);
        if (read[index]) return {};
        const auto &surface=source.surfaces[index];
        const auto &clip=surface.clip;
        const auto &dest=targets[index];
        if (const auto *clear=std::get_if<Clear>(&entry)) {
            if (ready[index]) return {};
            const auto &c=clear->rgba;
            const double alpha=std::min(c[3]/128.0,1.0);
            WGPUColor color{std::min(c[0]/128.0,1.0)*alpha,std::min(c[1]/128.0,1.0)*alpha,
                            std::min(c[2]/128.0,1.0)*alpha,alpha};
            if (surface.encoding==Surface::Encoding::rgb5a1) {
                color={double(c[0]&248u)/255,double(c[1]&248u)/255,double(c[2]&248u)/255,c[3]>=128?1.0:0.0};
            } else if (surface.encoding==Surface::Encoding::rgba8_alpha128) {
                color={c[0]/255.0,c[1]/255.0,c[2]/255.0,c[3]/255.0};
            }
            push(index,{},WGPULoadOp_Clear,color);
            ready[index]=true;
            continue;
        }
        if (!ready[index]) return {};
        if (const auto *draw=std::get_if<HseDraw>(&entry)) {
            const auto z=depth(draw->depth,dest);
            if (draw->projection || !draw->material.valid() || draw->material.uses_straight_sampling() ||
                draw->material.uses_surface_coverage() || !z) return {};
            const PlaneTransform plane{(-1.f-float(double(clip.x16)/(8*clip.width)))*dest.x_scale,
                1.f+float(double(clip.y16)/(8*clip.height)),2.f*dest.x_scale/clip.width,0,0,-2.f/clip.height,*z};
            std::array<hse_geometry::Quad,127> quads;
            const auto selected=std::span(quads).first(draw->pose.parts.size());
            if (!hse_geometry::build(draw->pose,draw->transform,selected,trig)) return {};
            for (unsigned qindex=0;qindex<selected.size();++qindex) {
                const auto &q=selected[qindex];
                const auto image=std::ranges::find(images,q.image,&EffectImage::ordinal);
                if (image==images.end() || plan.vertices.size()+6>max_vertices) return {};
                const auto &input=source.images[image-images.begin()];
                if (!std::holds_alternative<Image::Indexed>(input.pixels)) return {};
                auto shading=resolve(draw->material,surface.encoding,false,
                    input.sampling==Image::Sampling::straight_coverage);
                if (!shading || samples_surface(shading->paint)) return {};
                shading->policy.linear=input.linear;
                shading->policy.repeat=input.address==Image::Address::repeat;
                const unsigned first=plan.vertices.size();
                plan.vertices.resize(first+6);
                auto tint=draw->material.tint;
                const auto alpha=static_cast<std::uint8_t>(std::lround(tint[3]*128.f));
                tint[3]=hse_pose_2d::part_alpha(alpha,draw->pose.parts[qindex].flags)/128.f;
                if (!project_hse_quad(q,plane,tint,std::span<Vertex,6>(plan.vertices.data()+first,6)) ||
                    !emit(index,{},image->sampled,*shading,first,6,false)) return {};
            }
            continue;
        }
        if (const auto *draw=std::get_if<ImageQuad>(&entry)) {
            const auto image=std::ranges::find(images,draw->image,&EffectImage::ordinal);
            auto shading=resolve(draw->material,surface.encoding,false,straight_image(source,draw->image));
            if (image==images.end() || !shading || samples_surface(shading->paint)) return {};
            const auto &input=source.images[image-images.begin()];
            shading->policy.linear=input.linear;
            shading->policy.repeat=input.address==Image::Address::repeat;
            if (samples_straight(shading->paint)!=(input.sampling==Image::Sampling::straight_alpha128) ||
                !valid_scissor(draw->scissor)) return {};
            const auto size=image_extent(input);
            const unsigned first=plan.vertices.size();
            if (!append_quad(plan,draw->vertices,clip,*size,dest,draw->material.tint,false,input.address==Image::Address::repeat)) return {};
            if (const auto clipped=scissor(draw->scissor,clip,dest)) {
                if (!emit(index,*clipped,image->sampled,*shading,first,6,false)) return {};
            } else plan.vertices.resize(first);
            continue;
        }
        if (const auto *draw=std::get_if<MeshDraw>(&entry)) {
            const auto image=std::ranges::find(images,draw->image,&EffectImage::ordinal);
            auto shading=resolve(draw->material,surface.encoding,false,straight_image(source,draw->image));
            if (image==images.end() || !shading || samples_surface(shading->paint)) return {};
            const auto &input=source.images[image-images.begin()];
            shading->policy.linear=input.linear;
            shading->policy.repeat=input.address==Image::Address::repeat;
            if (samples_straight(shading->paint)!=(input.sampling==Image::Sampling::straight_alpha128) ||
                !valid_scissor(draw->scissor)) return {};
            const unsigned first=plan.vertices.size();
            if (!append_mesh(plan,*draw,dest,input.address==Image::Address::repeat)) return {};
            if (const auto clipped=scissor(draw->scissor,clip,dest)) {
                if (!emit_mesh(index,*clipped,image->sampled,*shading,first,draw->count,false)) return {};
            } else plan.vertices.resize(first);
            continue;
        }
        const auto source_id=std::visit([](const auto &p)->SurfaceId {
            if constexpr (requires {p.source;}) return p.source;
            else return 0;
        },entry);
        if (!source_id || source_id==index || source_id>=targets.size() || !ready[source_id]) return {};
        read[source_id]=true;
        if (const auto *draw=std::get_if<SurfaceMesh>(&entry)) {
            if (draw->address>Image::Address::repeat || !valid_scissor(draw->scissor)) return {};
            auto shading=resolve(draw->material,surface.encoding,true);
            const auto binding=sample(targets[source_id],draw->address,draw->linear);
            if (!shading || samples_straight(shading->paint) || !binding) return {};
            shading->policy.linear=draw->linear;
            shading->policy.repeat=draw->address==Image::Address::repeat;
            const unsigned first=plan.vertices.size();
            if (!append_mesh(plan,*draw,dest,draw->address==Image::Address::repeat)) return {};
            if (const auto clipped=scissor(draw->scissor,clip,dest)) {
                if (!emit_mesh(index,*clipped,binding,*shading,first,draw->count,true)) return {};
            } else plan.vertices.resize(first);
            continue;
        }
        const auto &draw=std::get<SurfaceDraw>(entry);
        auto shading=resolve(draw.material,surface.encoding,true);
        if (!shading || samples_straight(shading->paint) || (!draw.sprites.empty() && !draw.quads.empty()) ||
            !valid_scissor(draw.scissor) || draw.address>Image::Address::repeat) return {};
        const auto binding=sample(targets[source_id],draw.address,draw.linear);
        if (!binding) return {};
        shading->policy.linear=draw.linear;
        shading->policy.repeat=draw.address==Image::Address::repeat;
        const auto clipped=scissor(draw.scissor,clip,dest);
        if (!clipped) continue;
        const auto &tex=source.surfaces[source_id].clip;
        const auto quad=[&](const std::array<SpriteVertex,4> &points) {
            const unsigned first=plan.vertices.size();
            return append_quad(plan,points,clip,{tex.width,tex.height},dest,draw.material.tint,true,
                               draw.address==Image::Address::repeat) &&
                emit(index,*clipped,binding,*shading,first,6,true);
        };
        for (const auto &sprite:draw.sprites) {
            if (sprite.culled) continue;
            const auto &[a,b]=sprite.vertices;
            if (a.z!=b.z || !quad({a,{b.x16,a.y16,a.z,b.u16,a.v16},{a.x16,b.y16,a.z,a.u16,b.v16},b})) return {};
        }
        for (const auto &item:draw.quads) if (!item.culled && !quad(item.vertices)) return {};
    }
    if (plan.batches.empty() || (plan.vertices.empty() && !complete_direct)) return {};
    return plan;
}

std::optional<EffectPlan> compile_effect(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig,std::span<const EffectSnapshot> snapshots) {
    return compile_effect_impl(source,targets,images,trig,{},snapshots);
}

struct EffectRenderer::Storage {
    struct Surface {
        WGPUTexture image{}, z{};
        EffectTarget target{};
        ~Surface() {
            if (target.sampled) wgpuBindGroupRelease(target.sampled);
            if (target.repeated) wgpuBindGroupRelease(target.repeated);
            if (target.sampled_linear) wgpuBindGroupRelease(target.sampled_linear);
            if (target.repeated_linear) wgpuBindGroupRelease(target.repeated_linear);
            if (target.color) wgpuTextureViewRelease(target.color);
            if (target.depth) wgpuTextureViewRelease(target.depth);
            if (image) wgpuTextureRelease(image);
            if (z) wgpuTextureRelease(z);
        }
    };
    struct CachedImage {
        Image source;
        std::shared_ptr<ImageMaterial> gpu;
        hse_source::Opacity opacity{};
        std::uint64_t bytes{}, last{};
    };
    struct CachedVertices {
        std::vector<Vertex> data;
        WGPUBuffer buffer{};
        std::uint64_t offset{}, last{};
        std::size_t hash{};
    };
    Painter painter;
    WGPUDevice device{};
    WGPUQueue queue{};
    NearDepth depth{};
    Interpolation interpolation{};
    WGPUBuffer vertex_page{};
    std::uint64_t vertex_tail{};
    std::array<std::unique_ptr<Surface>,8> surfaces;
    std::array<std::unique_ptr<Surface>,9> snapshots;
    std::array<CachedImage,64> cache;
    std::uint64_t cached_bytes{}, age{};
    std::array<CachedVertices,vertex_cache_slots> vertex_cache;
    CachedVertices *recent_vertices{};
    std::uint64_t vertex_age{};
    unsigned vertex_misses{}, vertex_skip{};

    ~Storage() {
        for (auto &entry:vertex_cache) if (entry.buffer) wgpuBufferRelease(entry.buffer);
        if (vertex_page) wgpuBufferRelease(vertex_page);
    }

    static bool cacheable(const std::vector<Vertex> &vertices) noexcept {
        // Fully clipped passes can leave a tiny live range in a much larger
        // compiler allocation. Bound the allocation we retain, not just size.
        return !vertices.empty() && vertices.capacity()<=vertex_cache_entry_bytes/sizeof(Vertex);
    }

    bool probe_vertices(const std::vector<Vertex> &vertices) noexcept {
        if (!cacheable(vertices)) return false;
        if (vertex_skip) { --vertex_skip; return false; }
        return true;
    }

    static std::size_t vertex_hash(std::span<const Vertex> vertices) noexcept {
        return std::hash<std::string_view>{}({reinterpret_cast<const char *>(vertices.data()),vertices.size_bytes()});
    }

    WGPUBuffer reuse(std::span<const Vertex> vertices,std::size_t &hash,std::uint64_t &offset) noexcept {
        const auto matches=[&](const CachedVertices &entry) {
            return entry.buffer && entry.data.size()==vertices.size() &&
                !std::memcmp(entry.data.data(),vertices.data(),vertices.size_bytes());
        };
        const auto share=[&](CachedVertices &entry) {
            entry.last=++vertex_age;
            vertex_misses=vertex_skip=0;
            recent_vertices=&entry;
            offset=entry.offset;
            wgpuBufferAddRef(entry.buffer);
            return entry.buffer;
        };
        // A consecutive repeated stream needs one exact comparison, avoiding
        // an additional full hash pass over a large unchanged geometry array.
        if (recent_vertices && matches(*recent_vertices)) return share(*recent_vertices);
        hash=vertex_hash(vertices);
        for (auto &entry:vertex_cache) {
            if (&entry==recent_vertices || entry.hash!=hash || !matches(entry)) continue;
            // A hash hit never establishes geometry identity. Compare every
            // byte including clip W, UV and tint, then share only the immutable
            // vertex range. Materials, scissors, targets and order stay local.
            return share(entry);
        }
        return {};
    }

    void remember(std::vector<Vertex> &vertices,std::size_t hash,WGPUBuffer buffer,
                  std::uint64_t offset) noexcept {
        auto &entry=*std::ranges::min_element(vertex_cache,{},&CachedVertices::last);
        // The compiler already owns this exact byte stream. Retain it without
        // a second allocation/copy, so a cache miss adds no upload or copy and
        // cannot turn valid prepared work into an allocation failure.
        entry.data=std::move(vertices);
        wgpuBufferAddRef(buffer);
        if (entry.buffer) wgpuBufferRelease(entry.buffer);
        entry.buffer=buffer;
        entry.offset=offset;
        entry.hash=hash;
        entry.last=++vertex_age;
        recent_vertices=&entry;
        // Animated streams with no recurrence should pay the original upload
        // cost, not hash and retain every transient mesh. Probe occasionally
        // so a stable scene automatically resumes reuse without a mode switch.
        if (vertex_misses<vertex_cache_slots) ++vertex_misses;
        if (vertex_misses==vertex_cache_slots) vertex_skip=31;
    }

    WGPUBuffer stream(std::span<const Vertex> vertices, std::uint64_t max_buffer_size,
                      std::uint64_t &offset) {
        const auto size=vertices.size_bytes();
        if (size>small_recording_bytes || max_buffer_size<vertex_page_bytes) return {};
        if (!vertex_page || size>vertex_page_bytes-vertex_tail) {
            auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
            desc.size=vertex_page_bytes;
            desc.usage=WGPUBufferUsage_Vertex|WGPUBufferUsage_CopyDst;
            const auto next=wgpuDeviceCreateBuffer(device,&desc);
            if (!next) return {};
            if (vertex_page) wgpuBufferRelease(vertex_page);
            vertex_page=next;
            vertex_tail=0;
        }
        // Only the prepare owner appends. Earlier ranges are immutable even
        // after their Recordings die: an encoder/submission may still read
        // them. Never rewind or destroy a page; release our reference when
        // full, and let Recordings and WGPU retain the exact buffer they use.
        // A write is enqueued before its Recording is published. A racing
        // submit may pick it up early, but cannot overlap any earlier range.
        offset=vertex_tail;
        vertex_tail+=size;
        wgpuQueueWriteBuffer(queue,vertex_page,offset,vertices.data(),size);
        wgpuBufferAddRef(vertex_page);
        return vertex_page;
    }

    std::unique_ptr<Surface> make_surface(unsigned width, unsigned height) const {
        auto s=std::make_unique<Surface>();
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1};
        desc.format=Painter::color_format;
        desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding;
        s->image=wgpuDeviceCreateTexture(device,&desc);
        if (!s->image) return {};
        s->target.color=wgpuTextureCreateView(s->image,nullptr);
        if (!s->target.color) return {};
        s->target.sampled=painter.create_material(device,s->target.color,false);
        if (!s->target.sampled) return {};
        s->target.repeated=painter.create_material(device,s->target.color,false,true);
        if (!s->target.repeated) return {};
        s->target.sampled_linear=painter.create_material(device,s->target.color,true);
        if (!s->target.sampled_linear) return {};
        s->target.repeated_linear=painter.create_material(device,s->target.color,true,true);
        if (!s->target.repeated_linear) return {};
        desc.format=Painter::depth_format;
        desc.usage=WGPUTextureUsage_RenderAttachment;
        s->z=wgpuDeviceCreateTexture(device,&desc);
        if (!s->z) return {};
        s->target.depth=wgpuTextureCreateView(s->z,nullptr);
        if (!s->target.depth) return {};
        s->target.width=width;
        s->target.height=height;
        return s;
    }

    std::shared_ptr<ImageMaterial> material(const Image &image, Extent size, hse_source::Opacity alpha) {
        const auto indexed=std::get_if<Image::Indexed>(&image.pixels);
        // An RGBA image already owns its alpha; the TIM8 policy is irrelevant.
        if (!indexed) alpha={};
        for (auto &c:cache) {
            if (c.gpu && c.source.pixels==image.pixels && c.source.generation==image.generation &&
                c.source.linear==image.linear && c.source.sampling==image.sampling &&
                c.source.address==image.address && c.source.precision==image.precision && c.opacity.zero==alpha.zero &&
                c.opacity.unflagged==alpha.unflagged && c.opacity.flagged==alpha.flagged) {
                c.last=++age;
                return c.gpu;
            }
        }
        auto replacement=std::make_shared<ImageMaterial>();
        std::vector<hse_source::Pixel> expanded;
        std::span<const hse_source::Pixel> rgba;
        if (indexed) {
            expanded.resize(std::size_t(size.width)*size.height);
            if (!hse_source::expand(**indexed,alpha,expanded)) return {};
            if (image.precision==Image::Precision::rgb5)
                for (auto &pixel:expanded) for (unsigned i=0;i<3;++i) pixel[i]&=248u;
            rgba=expanded;
        } else rgba=std::get<Image::Rgba>(image.pixels)->pixels;
        const auto encoding=image.sampling==Image::Sampling::straight_alpha128 ? ImageMaterial::Encoding::preserve_straight :
            image.sampling==Image::Sampling::straight_coverage ? ImageMaterial::Encoding::preserve_coverage :
            ImageMaterial::Encoding::premultiply;
        if (!replacement->upload(painter,device,queue,size.width,size.height,std::as_bytes(rgba),image.linear,encoding,
                                 image.address==Image::Address::repeat)) return {};
        const auto bytes=rgba.size_bytes();
        const auto oldest=[&]() -> CachedImage & { return *std::ranges::min_element(cache,{},&CachedImage::last); };
        while (cached_bytes+bytes>image_budget) {
            auto entry=std::ranges::min_element(cache,{},[](const CachedImage &c) {
                return c.gpu?c.last:UINT64_MAX;
            });
            cached_bytes-=entry->bytes;
            *entry={};
        }
        auto &slot=oldest();
        cached_bytes=cached_bytes-slot.bytes+bytes;
        slot={image,replacement,alpha,bytes,++age};
        return replacement;
    }

    bool own_images(std::span<const Image> images, hse_source::Opacity opacity,
                    std::uint32_t max_extent, std::span<EffectImage> materials,
                    std::span<std::shared_ptr<ImageMaterial>> owned) {
        std::uint64_t bytes=0;
        std::array<Extent,64> sizes{};
        if (images.size()>sizes.size()) return false;
        for (unsigned i=0;i<images.size();++i) {
            const auto size=image_extent(images[i]);
            if (!size || size->width>max_extent || size->height>max_extent ||
                std::uint64_t(size->width)*size->height>(image_budget-bytes)/4) return false;
            for (unsigned j=0;j<i;++j) if (images[i].ordinal==images[j].ordinal) return false;
            bytes+=4ull*size->width*size->height;
            sizes[i]=*size;
        }
        for (unsigned i=0;i<images.size();++i) {
            owned[i]=material(images[i],sizes[i],opacity);
            if (!owned[i]) return false;
            materials[i]={images[i].ordinal,owned[i]->group()};
        }
        return true;
    }
};

EffectRenderer::EffectRenderer()=default;
EffectRenderer::~EffectRenderer()=default;

EffectRenderer::Recording::~Recording() {
    for (const auto &p:passes_) {
        for (const auto &d:p.draws) {
            wgpuBindGroupRelease(d.material);
            if (d.backdrop) wgpuBindGroupRelease(d.backdrop);
        }
        wgpuTextureViewRelease(p.target.depth);
        wgpuTextureViewRelease(p.target.color);
    }
    if (vertices_) wgpuBufferRelease(vertices_);
}

bool EffectRenderer::init(WGPUDevice device,WGPUQueue queue,NearDepth depth,Interpolation interpolation) {
    if (!device || !queue) return false;
    if (storage_ && storage_->device==device && storage_->queue==queue && storage_->depth==depth &&
        storage_->interpolation==interpolation) return true;
    auto next=std::make_shared<Storage>();
    if (!next->painter.init(device,depth,interpolation)) return false;
    next->device=device;
    next->queue=queue;
    next->depth=depth;
    next->interpolation=interpolation;
    storage_=std::move(next);
    return true;
}

void EffectRenderer::reset() { storage_.reset(); }

const Painter *EffectRenderer::painter_on(WGPUDevice device) const noexcept {
    return storage_ && storage_->device==device ? &storage_->painter : nullptr;
}

std::optional<EffectRenderer::DirectPlan> EffectRenderer::prepare_direct(const Group &source,
        EffectTarget scene, hse_source::Opacity opacity) const {
    if (!storage_ || source.surfaces.size()!=1 || source.passes.size()>128 || !direct_scene_shape(source)) return {};
    // The direct compiler checks the clear and every author before exposing
    // its exact position. No material matching is used to infer identities.
    auto &s=*storage_;
    auto limits=WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(s.device,&limits)!=WGPUStatus_Success ||
        scene.width>limits.maxTextureDimension2D || scene.height>limits.maxTextureDimension2D) return {};
    std::array<EffectImage,64> bindings;
    std::array<std::shared_ptr<ImageMaterial>,64> owned;
    if (!s.own_images(source.images,opacity,limits.maxTextureDimension2D,bindings,owned)) return {};
    const auto images=std::span(bindings).first(source.images.size());
    std::array<std::size_t,127> author_indices{};
    auto plan=compile_effect_impl(source,std::span(&scene,1),images,{},author_indices);
    if (!plan || plan->batches.front().target.load!=WGPULoadOp_Clear) return {};
    // A single target can change scissors throughout alpha/depth composition.
    // Flatten in author order; use one explicit nonempty rect per draw.
    DirectPlan direct{std::move(plan->vertices),{},{},plan->batches.front().target.clear};
    const auto count=source.passes.size()-1;
    direct.parts.reserve(count);
    direct.clips.reserve(count);
    for (const auto &batch:plan->batches) {
        if (batch.samples_surface || (direct.parts.size() && batch.target.load!=WGPULoadOp_Load)) return {};
        const auto rect=batch.target.scissor[2] ? batch.target.scissor : Rect{0,0,scene.width,scene.height};
        for (const auto &item:batch.draws) {
            const auto i=direct.parts.size();
            if (i>=count) return {};
            const auto author=author_indices[i];
            if (!author || author>=source.passes.size()) return {};
            const auto &pass=source.passes[author];
            const auto ordinal=std::holds_alternative<MeshDraw>(pass) ? std::get<MeshDraw>(pass).image :
                                                                       std::get<ImageQuad>(pass).image;
            const auto m=std::ranges::find(images,ordinal,&EffectImage::ordinal);
            if (m==images.end() || m->sampled!=item.material) return {};
            const auto index=m-images.begin();
            direct.parts.push_back({owned[index],source.images[index].generation,item,author});
            direct.clips.push_back(rect);
        }
    }
    return direct;
}

std::unique_ptr<EffectRenderer::Recording> EffectRenderer::prepare(const Group &source, EffectTarget scene,
        hse_source::Opacity opacity, hse_geometry::Trig trig) {
    if (!storage_ || source.surfaces.empty() || !scene.color || !scene.depth ||
        !scene.width || !scene.height || !scene.depth_max) return {};
    auto &s=*storage_;
    if (source.surfaces.size()>s.surfaces.size()+1 || source.images.size()>s.cache.size() ||
        source.passes.empty() || source.passes.size()>128) return {};

    const auto &base=source.surfaces.front().clip;
    if (!base.width || !base.height) return {};
    const auto extent=[](unsigned size,unsigned phys,unsigned logical) {
        return (std::uint64_t(size)*phys+logical-1)/logical;
    };
    // Bound the attachment working set (color and depth) independently of
    // image uploads; valid existing surface-only extents are unchanged.
    std::uint64_t bytes=0;
    std::array<std::array<unsigned,2>,8> sizes{};
    auto limits=WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(s.device,&limits)!=WGPUStatus_Success ||
        scene.width>limits.maxTextureDimension2D || scene.height>limits.maxTextureDimension2D ||
        !(scene.x_scale>0.f && scene.x_scale<=1.f)) return {};
    for (unsigned i=1;i<source.surfaces.size();++i) {
        const auto &clip=source.surfaces[i].clip;
        const auto w=extent(clip.width,scene.width,base.width),h=extent(clip.height,scene.height,base.height);
        if (!w || !h || w>limits.maxTextureDimension2D || h>limits.maxTextureDimension2D ||
            w*h>(surface_budget-bytes)/8) return {};
        bytes+=8*w*h;
        sizes[i-1]={unsigned(w),unsigned(h)};
    }
    std::array<bool,9> snapshot_used{};
    for (const auto &pass:source.passes) {
        const auto target=std::visit([](const auto &p){return p.target;},pass);
        if (target>=source.surfaces.size()) return {};
        if (needs_snapshot(pass,source)) snapshot_used[target]=true;
    }
    for (unsigned i=0;i<source.surfaces.size();++i) {
        if (!snapshot_used[i]) continue;
        const auto w=i?sizes[i-1][0]:scene.width, h=i?sizes[i-1][1]:scene.height;
        if (std::uint64_t(w)*h>(surface_budget-bytes)/8) return {};
        bytes+=8ull*w*h;
    }
    const auto active_surface_bytes=bytes;
    std::array<EffectImage,64> materials;
    std::array<std::shared_ptr<ImageMaterial>,64> owned;
    if (!s.own_images(source.images,opacity,limits.maxTextureDimension2D,materials,owned)) return {};
    // Keep unneeded color/depth pairs warm across a direct-only transaction.
    // Reserve the active set first; inactive cache entries consume only the
    // remainder. Recordings already own any views evicted from this cache.
    auto spare_surface_bytes=surface_budget-active_surface_bytes;
    for (unsigned i=0;i<s.surfaces.size();++i) {
        auto &t=s.surfaces[i];
        if (!sizes[i][0] && t) {
            const auto footprint=8ull*t->target.width*t->target.height;
            if (footprint>spare_surface_bytes) t.reset();
            else spare_surface_bytes-=footprint;
        }
    }
    for (unsigned i=0;i<s.snapshots.size();++i) {
        auto &t=s.snapshots[i];
        if (!snapshot_used[i] && t) {
            const auto footprint=8ull*t->target.width*t->target.height;
            if (footprint>spare_surface_bytes) t.reset();
            else spare_surface_bytes-=footprint;
        }
    }
    std::array<EffectTarget,9> targets;
    targets[0]=scene;
    for (unsigned i=1;i<source.surfaces.size();++i) {
        const auto [w,h]=sizes[i-1];
        auto &t=s.surfaces[i-1];
        if (!t || t->target.width!=w || t->target.height!=h) t=s.make_surface(w,h);
        if (!t) return {};
        targets[i]=t->target;
        targets[i].depth_max=scene.depth_max;
    }

    std::array<EffectSnapshot,9> snapshots{};
    struct Bindings {
        std::array<WGPUBindGroup,9> source{};
        ~Bindings() { for (const auto group:source) if (group) wgpuBindGroupRelease(group); }
    } bindings;
    for (unsigned i=0;i<source.surfaces.size();++i) {
        if (!snapshot_used[i]) continue;
        const auto &target=targets[i];
        auto &snapshot=s.snapshots[i];
        if (!snapshot || snapshot->target.width!=target.width || snapshot->target.height!=target.height)
            snapshot=s.make_surface(target.width,target.height);
        if (!snapshot) return {};
        // Creating a binding does not read this target. The snapshot draw is
        // encoded later at the exact consumer position, after prior writes.
        auto &original=bindings.source[i];
        original=s.painter.create_material(s.device,target.color,false);
        if (!original) return {};
        const auto &copy=snapshot->target;
        snapshots[i]={copy.color,copy.depth,copy.sampled,original};
    }

    auto plan=compile_effect(source,std::span(targets).first(source.surfaces.size()),
        std::span(materials).first(source.images.size()),trig,
        std::span(snapshots).first(source.surfaces.size()));
    if (!plan) return {};

    auto out=std::unique_ptr<Recording>(new Recording);
    out->owner_=storage_;
    out->vertex_count_=static_cast<std::uint32_t>(plan->vertices.size());
    out->batches_=std::move(plan->batches);
    out->passes_.reserve(out->batches_.size());
    const bool probe=s.probe_vertices(plan->vertices);
    std::size_t hash{};
    if (probe) out->vertices_=s.reuse(plan->vertices,hash,out->vertex_offset_);
    const bool reused=out->vertices_;
    if (!reused) out->vertices_=s.stream(plan->vertices,limits.maxBufferSize,out->vertex_offset_);
    if (!out->vertices_) {
        auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size=plan->vertices.size()*sizeof(Vertex);
        desc.usage=WGPUBufferUsage_Vertex;
        desc.mappedAtCreation=true;
        const auto buffer=out->vertices_=wgpuDeviceCreateBuffer(s.device,&desc);
        if (!buffer) return {};
        const auto dst=wgpuBufferGetMappedRange(buffer,0,desc.size);
        if (dst) std::memcpy(dst,plan->vertices.data(),desc.size);
        wgpuBufferUnmap(buffer);
        if (!dst) return {};
    }
    if (probe && !reused) s.remember(plan->vertices,hash,out->vertices_,out->vertex_offset_);
    for (const auto &batch:out->batches_) {
        wgpuTextureViewAddRef(batch.target.color);
        wgpuTextureViewAddRef(batch.target.depth);
        for (const auto &d:batch.draws) {
            wgpuBindGroupAddRef(d.material);
            if (d.backdrop) wgpuBindGroupAddRef(d.backdrop);
        }
        out->passes_.push_back({batch.target,batch.draws,batch.samples_surface});
    }
    return out;
}

bool EffectRenderer::record(WGPUCommandEncoder encoder,const Recording &recording) const {
    if (!storage_ || !encoder || recording.owner_.lock().get()!=storage_.get()) return false;
    return storage_->painter.encode_passes(encoder,
        {.vertices=recording.vertices_,.vertex_offset=recording.vertex_offset_},recording.vertex_count_,recording.passes_);
}

bool EffectRenderer::record_batch(WGPUCommandEncoder encoder,std::span<const Recording *const> ordered) const {
    if (!storage_ || !encoder || ordered.empty() || ordered.size()>max_recordings) return false;
    std::array<Painter::RecordingView,max_recordings> views;
    for (std::size_t i=0;i<ordered.size();++i) {
        const auto *r=ordered[i];
        if (!r || r->owner_.lock().get()!=storage_.get()) return false;
        views[i]={{.vertices=r->vertices_,.vertex_offset=r->vertex_offset_},r->vertex_count_,r->passes_};
    }
    return storage_->painter.encode_recordings(encoder,std::span(views).first(ordered.size()));
}

bool EffectRenderer::record(WGPUCommandEncoder encoder,const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig) {
    if (!encoder) return false;
    const auto recording=prepare(source,scene,opacity,trig);
    return recording && record(encoder,*recording);
}
} // namespace at1::wgpu_scene
