#include "at1/scene_renderer.hpp"
#include "at1/material_pipeline.hpp"
#include "at1/hse_pose_2d.hpp"
#include "at1/texture_resource_manager.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string_view>

namespace at1::wgpu_scene {
namespace {
using namespace effect_author;
constexpr std::uint32_t max_vertices=256*1024;
// Bound the extra retention of a small recording. The renderer keeps only the
// active page; retired pages survive only through their actual consumers.
constexpr std::uint64_t vertex_page_bytes=64*1024, small_recording_bytes=8*1024;
// Each retained stream owns at most one page (or an equally bounded dedicated
// buffer). The eight entries cost at most 512 KiB each of CPU and GPU storage;
// old Recordings independently retain whatever they still need.
constexpr std::size_t vertex_cache_entry_bytes=64*1024;
static_assert(sizeof(Vertex)%4==0); // required for queue writes and vertex binding offsets
constexpr unsigned triangles[]{0,1,2,1,3,2};
using Rect = std::array<std::uint32_t,4>;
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

std::optional<float> depth(std::int32_t z, const EffectTarget &target) noexcept {
    if (z<0 || std::uint32_t(z)>target.depth_max) return std::nullopt;
    return float(double(z)/(1.0+target.depth_max));
}

bool append_quad(EffectPlan &plan, const std::array<SpriteVertex,4> &quad,
                 const ClipTransform &dest, TextureExtent tex, const EffectTarget &target,
                 const std::array<float,4> &tint, bool surface) {
    std::array<Vertex,4> projected;
    for (unsigned i=0;i<4;++i) {
        const auto &p=quad[i];
        const auto z=depth(p.z,target);
        // The author rounds UV in sixteenths, including a half-texel bias at
        // the long-axis far edge. Clamp the sample, not the interpolation.
        const auto bias=surface?16:0;
        if (!z || p.u16<-bias || p.u16>16*std::int64_t(tex.width)+bias ||
                 p.v16<-bias || p.v16>16*std::int64_t(tex.height)+bias) return false;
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

bool append_mesh(EffectPlan &plan,const MeshDraw &draw,const EffectTarget &target) {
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
            !std::ranges::all_of(v.uv,unit) || !std::ranges::all_of(v.color,unit) ||
            std::ranges::all_of(v.clip,[](float c) { return c==0.f; })) return false;
        plan.vertices.push_back({v.clip[0]*target.x_scale,v.clip[1],v.clip[2],v.uv[0],v.uv[1],
            v.color[0]*draw.material.tint[0],v.color[1]*draw.material.tint[1],
            v.color[2]*draw.material.tint[2],v.color[3]*draw.material.tint[3],v.clip[3]});
    }
    return true;
}
} // namespace

SceneRenderer::SceneRenderer(WGPUDevice device,WGPUQueue queue) noexcept : device_(device),queue_(queue) {}

SceneRenderer::~SceneRenderer() {
    for (auto &entry:vertex_cache) if (entry.buffer) wgpuBufferRelease(entry.buffer);
    if (vertex_page) wgpuBufferRelease(vertex_page);
}

bool SceneRenderer::cacheable(const std::vector<Vertex> &vertices) noexcept {
    // Fully clipped passes can leave a tiny live range in a much larger
    // compiler allocation. Bound the allocation we retain, not just size.
    return !vertices.empty() && vertices.capacity()<=vertex_cache_entry_bytes/sizeof(Vertex);
}

bool SceneRenderer::probe_vertices(const std::vector<Vertex> &vertices) noexcept {
    if (!cacheable(vertices)) return false;
    if (vertex_skip) { --vertex_skip; return false; }
    return true;
}

std::size_t SceneRenderer::vertex_hash(std::span<const Vertex> vertices) noexcept {
    return std::hash<std::string_view>{}({reinterpret_cast<const char *>(vertices.data()),vertices.size_bytes()});
}

WGPUBuffer SceneRenderer::reuse(std::span<const Vertex> vertices,std::size_t &hash,std::uint64_t &offset) noexcept {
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

void SceneRenderer::remember(std::vector<Vertex> &vertices,std::size_t hash,WGPUBuffer buffer,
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

WGPUBuffer SceneRenderer::stream(std::span<const Vertex> vertices, std::uint64_t max_buffer_size,
                                 std::uint64_t &offset) {
    const auto size=vertices.size_bytes();
    if (size>small_recording_bytes || max_buffer_size<vertex_page_bytes) return {};
    if (!vertex_page || size>vertex_page_bytes-vertex_tail) {
        auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size=vertex_page_bytes;
        desc.usage=WGPUBufferUsage_Vertex|WGPUBufferUsage_CopyDst;
        const auto next=wgpuDeviceCreateBuffer(device_,&desc);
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
    wgpuQueueWriteBuffer(queue_,vertex_page,offset,vertices.data(),size);
    wgpuBufferAddRef(vertex_page);
    return vertex_page;
}

WGPUBuffer SceneRenderer::upload(std::vector<Vertex> &vertices,std::uint64_t max_buffer_size,
                                 std::uint64_t &offset) {
    offset=0;
    const bool probe=probe_vertices(vertices);
    std::size_t hash{};
    auto buffer=probe ? reuse(vertices,hash,offset) : nullptr;
    const bool reused=buffer;
    if (!reused) buffer=stream(vertices,max_buffer_size,offset);
    if (!buffer) {
        auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size=vertices.size()*sizeof(Vertex);
        desc.usage=WGPUBufferUsage_Vertex;
        desc.mappedAtCreation=true;
        buffer=wgpuDeviceCreateBuffer(device_,&desc);
        if (!buffer) return {};
        const auto dst=wgpuBufferGetMappedRange(buffer,0,desc.size);
        if (dst) std::memcpy(dst,vertices.data(),desc.size);
        wgpuBufferUnmap(buffer);
        // Upload owns the provisional buffer until publication, including
        // the failure to obtain its mapped range.
        if (!dst) { wgpuBufferRelease(buffer); return {}; }
    }
    if (probe && !reused) remember(vertices,hash,buffer,offset);
    return buffer;
}

bool EffectPlan::record(const Painter &painter, WGPUCommandEncoder encoder, WGPUBuffer buffer) const {
    if (batches.empty() || vertices.size()>max_vertices) return false;
    std::vector<ScenePass> passes;
    passes.reserve(batches.size());
    for (const auto &b:batches) passes.push_back({b.target,b.draws});
    return painter.encode_ordered(encoder,buffer,static_cast<std::uint32_t>(vertices.size()),passes);
}

bool SceneRenderer::accepts_direct(const Group &source) {
    return !source.passes.empty() && std::holds_alternative<Clear>(source.passes.front()) &&
        std::ranges::all_of(std::span(source.passes).subspan(1),[](const auto &pass) {
            return std::holds_alternative<MeshDraw>(pass) || std::holds_alternative<ImageQuad>(pass);
        });
}

static std::optional<EffectPlan> compile_scene_impl(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig, std::span<std::size_t> author_indices={},
        std::span<const EffectSnapshot> snapshots={}) {
    const bool complete_direct=!author_indices.empty();
    if (complete_direct && (source.passes.size()>author_indices.size()+1 || !SceneRenderer::accepts_direct(source)))
        return {}; // at most one index per authorized direct author
    constexpr unsigned position_bits=8;
    constexpr unsigned position_count=1u<<position_bits;
    if (source.passes.empty() || source.passes.size()>128 ||
        targets.empty() || targets.size()>32 || source.surfaces.size()!=targets.size() ||
        source.images.size()!=images.size() || images.size()>position_count) return std::nullopt;
    for (unsigned i=0;i<targets.size();++i) {
        const auto &clip=source.surfaces[i].clip;
        const auto &t=targets[i];
        if (!clip.width || !clip.height || !t.color || !t.depth || !t.width || !t.height ||
            !t.depth_max || !(t.x_scale>0.f && t.x_scale<=1.f) || (i && (!t.sampled || t.x_scale!=1.f))) return std::nullopt;
        for (unsigned j=0;j<i;++j)
            if (t.color==targets[j].color || t.depth==targets[j].depth) return std::nullopt;
    }
    // Sort only a compact ordinal-to-position index, never the source or
    // prepared bindings. Sparse 16-bit ordinals stay local to this group.
    std::array<std::uint32_t,position_count> image_order;
    const auto ordinals=std::span(image_order).first(images.size());
    const auto ordinal=[](std::uint32_t entry) { return entry>>position_bits; };
    const bool indexed=images.size()>8;
    bool sorted=true;
    for (unsigned i=0;i<images.size();++i) {
        if (!images[i].sampled || images[i].ordinal!=source.images[i].ordinal || !texture_extent(source.images[i]))
            return std::nullopt;
        if (!indexed) {
            for (unsigned j=0;j<i;++j) if (images[i].ordinal==images[j].ordinal) return std::nullopt;
            continue;
        }
        ordinals[i]=(std::uint32_t{images[i].ordinal}<<position_bits)|i;
        if (i && images[i-1].ordinal==images[i].ordinal) return std::nullopt;
        sorted &= i==0 || ordinals[i-1]<ordinals[i];
    }
    if (!sorted) {
        std::ranges::sort(ordinals);
        if (std::ranges::adjacent_find(ordinals,{},ordinal)!=ordinals.end()) return std::nullopt;
    }
    const auto find_image=[&](std::uint16_t id) -> std::optional<unsigned> {
        if (!indexed) {
            const auto pos=std::ranges::find(images,id,&EffectImage::ordinal);
            if (pos==images.end()) return std::nullopt;
            return unsigned(pos-images.begin());
        }
        const auto pos=std::ranges::lower_bound(ordinals,id,{},ordinal);
        if (pos==ordinals.end() || ordinal(*pos)!=id) return std::nullopt;
        return *pos&(position_count-1);
    };
    std::size_t vertices=0, snapshot_vertices=0;
    for (const auto &entry:source.passes) {
        std::size_t count=0;
        if (const auto *draw=std::get_if<HseDraw>(&entry)) {
            if (draw->pose.parts.size()>127) return std::nullopt;
            count=6*draw->pose.parts.size();
        } else if (const auto *draw=std::get_if<SurfaceDraw>(&entry)) {
            if (draw->sprites.size()>max_vertices/6 || draw->quads.size()>max_vertices/6) return std::nullopt;
            count=6*(draw->sprites.size()+draw->quads.size());
            if (draw->material.uses_surface_coverage()) {
                snapshot_vertices+=count;
                count+=count;
            }
        } else if (std::holds_alternative<ImageQuad>(entry)) count=6;
        else if (const auto *draw=std::get_if<MeshDraw>(&entry)) count=draw->count;
        if (count>max_vertices-vertices) return std::nullopt;
        vertices+=count;
    }
    EffectPlan plan;
    // Keep the same authored input limit, but reserve one copy quad per plan.
    plan.vertices.reserve(vertices-snapshot_vertices+(snapshot_vertices ? 6 : 0));
    std::optional<unsigned> snapshot_quad;
    plan.batches.reserve(source.passes.size());
    std::array<bool,32> ready{}, read{};
    ready[0]=!complete_direct;
    unsigned previous=targets.size();
    const auto push=[&](unsigned index, Rect rect, WGPULoadOp load, WGPUColor clear) -> EffectPlan::Batch & {
        previous=index;
        const auto &dest=targets[index];
        return plan.batches.emplace_back(EffectPlan::Batch{{dest.color,dest.depth,load,clear,rect},{}});
    };
    std::size_t author_index=0, emitted=0;
    const auto emit=[&](unsigned index,Rect rect,WGPUBindGroup material,Paint paint,unsigned first,MaterialPolicy policy,
                        bool samples_surface=false,WGPUBindGroup backdrop=nullptr) {
        const unsigned count=plan.vertices.size()-first;
        if (!count) return;
        if (previous!=index || (plan.batches.back().target.scissor!=rect && !plan.batches.back().draws.empty()))
            push(index,rect,WGPULoadOp_Load,{});
        auto &b=plan.batches.back();
        if (b.draws.empty()) b.target.scissor=rect;
        b.samples_surface |= samples_surface;
        if (!complete_direct && !b.draws.empty() && b.draws.back().paint==paint && b.draws.back().material==material && b.draws.back().policy==policy &&
            b.draws.back().backdrop==backdrop &&
            b.draws.back().first+b.draws.back().count==first) b.draws.back().count+=count;
        else b.draws.push_back({material,first,count,paint,policy,backdrop});
        if (complete_direct) author_indices[emitted++]=author_index;
    };
    for (;author_index<source.passes.size();++author_index) {
        const auto &entry=source.passes[author_index];
        const auto index=std::visit([](const auto &p){return p.target;},entry);
        if (index>=targets.size() || read[index]) return std::nullopt;
        const auto &clip=source.surfaces[index].clip;
        const auto &dest=targets[index];
        if (const auto *clear=std::get_if<Clear>(&entry)) {
            if (ready[index]) return std::nullopt;
            const auto &c=clear->rgba;
            if (clear->rgba8_exact) push(index,{},WGPULoadOp_Clear,{c[0]/255.0,c[1]/255.0,c[2]/255.0,c[3]/255.0});
            else {
                const double alpha=std::min(c[3]/128.0,1.0);
                push(index,{},WGPULoadOp_Clear,{std::min(c[0]/128.0,1.0)*alpha,
                    std::min(c[1]/128.0,1.0)*alpha,std::min(c[2]/128.0,1.0)*alpha,alpha});
            }
            ready[index]=true;
            continue;
        }
        if (!ready[index]) return std::nullopt;
        if (const auto *draw=std::get_if<HseDraw>(&entry)) {
            const auto shading=resolve_material(draw->material);
            const auto z=depth(draw->depth,dest);
            if (draw->projection || !shading || samples_straight(shading->paint) ||
                samples_surface(shading->paint) || !z) return std::nullopt;
            const PlaneTransform plane{(-1.f-float(double(clip.x16)/(8*clip.width)))*dest.x_scale,
                1.f+float(double(clip.y16)/(8*clip.height)),2.f*dest.x_scale/clip.width,0,0,-2.f/clip.height,*z};
            std::array<hse_geometry::Quad,127> quads;
            const auto selected=std::span(quads).first(draw->pose.parts.size());
            if (!hse_geometry::build(draw->pose,draw->transform,selected,trig)) return std::nullopt;
            for (const auto &q:selected) {
                const auto image=find_image(q.image);
                if (!image || plan.vertices.size()+6>max_vertices ||
                    !std::holds_alternative<Image::Indexed>(source.images[*image].pixels) ||
                    source.images[*image].sampling!=Image::Sampling::premultiplied)
                    return std::nullopt;
                const unsigned first=plan.vertices.size();
                plan.vertices.resize(first+6);
                auto tint=draw->material.tint;
                // HSE tint alpha is an authored byte in 1/128 units. The
                // part's low flag bits attenuate that byte before texturing,
                // with integer truncation; atlas opacity is a separate input.
                const auto alpha=static_cast<std::uint8_t>(std::lround(tint[3]*128.f));
                tint[3]=hse_pose_2d::part_alpha(alpha,draw->pose.parts[&q-selected.data()].flags)/128.f;
                if (!project_hse_quad(q,plane,tint,std::span<Vertex,6>(plan.vertices.data()+first,6)))
                    return std::nullopt;
                emit(index,{},images[*image].sampled,shading->paint,first,shading->policy);
            }
            continue;
        }
        if (const auto *draw=std::get_if<ImageQuad>(&entry)) {
            const auto image=find_image(draw->image);
            const auto shading=resolve_material(draw->material);
            if (!image || !shading || samples_surface(shading->paint)) return std::nullopt;
            const auto &source_image=source.images[*image];
            if (samples_straight(shading->paint)!=(source_image.sampling==Image::Sampling::straight_alpha128))
                return std::nullopt;
            if (!valid_scissor(draw->scissor)) return std::nullopt;
            const auto tex=texture_extent(source_image);
            const auto first=plan.vertices.size();
            if (!append_quad(plan,draw->vertices,clip,*tex,dest,draw->material.tint,false)) return std::nullopt;
            const auto clipped=scissor(draw->scissor,clip,dest);
            if (clipped) emit(index,*clipped,images[*image].sampled,shading->paint,first,shading->policy);
            else plan.vertices.resize(first);
            continue;
        }
        if (const auto *draw=std::get_if<MeshDraw>(&entry)) {
            const auto image=find_image(draw->image);
            const auto shading=resolve_material(draw->material);
            if (!image || !shading || samples_surface(shading->paint)) return std::nullopt;
            const auto &source_image=source.images[*image];
            if (samples_straight(shading->paint)!=(source_image.sampling==Image::Sampling::straight_alpha128))
                return std::nullopt;
            if (!valid_scissor(draw->scissor)) return std::nullopt;
            const auto first=plan.vertices.size();
            if (!append_mesh(plan,*draw,dest)) return std::nullopt;
            if (const auto clipped=scissor(draw->scissor,clip,dest))
                emit(index,*clipped,images[*image].sampled,shading->paint,first,shading->policy);
            else plan.vertices.resize(first);
            continue;
        }
        const auto &draw=std::get<SurfaceDraw>(entry);
        if (!draw.source || draw.source==index || draw.source>=targets.size() || !ready[draw.source])
            return std::nullopt;
        const auto shading=resolve_material(draw.material);
        if (!shading || samples_straight(shading->paint) || (!draw.sprites.empty() && !draw.quads.empty()) ||
            !valid_scissor(draw.scissor)) return std::nullopt;
        const auto clipped=scissor(draw.scissor,clip,dest);
        read[draw.source]=true;
        if (!clipped) continue;
        const auto &tex=source.surfaces[draw.source].clip;
        const TextureExtent size{tex.width,tex.height};
        if (draw.material.uses_surface_coverage()) {
            if (snapshots.size()!=targets.size()) return std::nullopt;
            const auto &snapshot=snapshots[index];
            if (!snapshot.color || !snapshot.depth || !snapshot.sampled || !snapshot.original)
                return std::nullopt;
            for (const auto &t:targets)
                if (snapshot.color==t.color || snapshot.depth==t.depth) return std::nullopt;
            const auto compose=[&](const std::array<SpriteVertex,4> &quad) {
                // One snapshot per authored quad preserves accumulation when
                // two consumers overlap. Its two triangles share one copy.
                const auto start=static_cast<unsigned>(plan.vertices.size());
                if (!snapshot_quad) {
                    if (start>max_vertices-12) return false;
                    constexpr std::array<Vertex,4> full{{
                        {-1,1,0,0,0,1,1,1,1},{1,1,0,1,0,1,1,1,1},
                        {-1,-1,0,0,1,1,1,1,1},{1,-1,0,1,1,1,1,1,1}}};
                    for (const auto i:triangles) plan.vertices.push_back(full[i]);
                }
                const auto first=static_cast<unsigned>(plan.vertices.size());
                if (!append_quad(plan,quad,clip,size,dest,draw.material.tint,true)) return false;
                // Use the actual submitted clip vertices, including the
                // target's aperture, to bound the copy. One pixel of padding
                // covers viewport rounding; the effective scissor is exact.
                double left=dest.width, top=dest.height, right=0, bottom=0;
                for (const auto &v:std::span(plan.vertices).subspan(first,6)) {
                    const auto x=(double(v.x)+1)*dest.width/2, y=(1-double(v.y))*dest.height/2;
                    left=std::min(left,x); right=std::max(right,x);
                    top=std::min(top,y); bottom=std::max(bottom,y);
                }
                const auto edge=[](double value,unsigned extent) {
                    return static_cast<unsigned>(std::clamp(value,0.0,double(extent)));
                };
                auto l=edge(std::floor(left)-1,dest.width), r=edge(std::ceil(right)+1,dest.width);
                auto t=edge(std::floor(top)-1,dest.height), b=edge(std::ceil(bottom)+1,dest.height);
                if ((*clipped)[2] && (*clipped)[3]) {
                    l=std::max(l,(*clipped)[0]); r=std::min(r,(*clipped)[0]+(*clipped)[2]);
                    t=std::max(t,(*clipped)[1]); b=std::min(b,(*clipped)[1]+(*clipped)[3]);
                }
                if (l>=r || t>=b) { plan.vertices.resize(start); return true; }
                // Copy NDC/UVs are identical for every destination; scissor,
                // original binding and execution order are still per snapshot.
                if (!snapshot_quad) snapshot_quad=start;
                plan.batches.push_back({{snapshot.color,snapshot.depth,WGPULoadOp_Clear,{},{l,t,r-l,b-t}},
                    {{snapshot.original,*snapshot_quad,6,Paint::solid,{{},DepthWrite::disabled}}},true});
                previous=targets.size();
                emit(index,*clipped,targets[draw.source].sampled,shading->paint,first,shading->policy,
                     true,snapshot.sampled);
                return true;
            };
            for (const auto &sprite:draw.sprites) {
                if (sprite.culled) continue;
                const auto &[a,b]=sprite.vertices;
                if (a.z!=b.z || !compose({a,{b.x16,a.y16,a.z,b.u16,a.v16},
                                          {a.x16,b.y16,a.z,a.u16,b.v16},b})) return std::nullopt;
            }
            for (const auto &quad:draw.quads)
                if (!quad.culled && !compose(quad.vertices)) return std::nullopt;
            continue;
        }
        const unsigned first=plan.vertices.size();
        for (const auto &sprite:draw.sprites) {
            if (sprite.culled) continue;
            const auto &[a,b]=sprite.vertices;
            if (a.z!=b.z) return std::nullopt; // a billboard has constant depth
            if (!append_quad(plan,{a,{b.x16,a.y16,a.z,b.u16,a.v16},
                {a.x16,b.y16,a.z,a.u16,b.v16},b},clip,size,dest,draw.material.tint,true)) return std::nullopt;
        }
        for (const auto &quad:draw.quads)
            if (!quad.culled && !append_quad(plan,quad.vertices,clip,size,dest,draw.material.tint,true)) return std::nullopt;
        emit(index,*clipped,targets[draw.source].sampled,shading->paint,first,shading->policy,true);
    }
    if (plan.batches.empty() || (plan.vertices.empty() && !complete_direct)) return std::nullopt;
    return plan;
}

std::optional<EffectPlan> SceneRenderer::compile(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig,std::span<const EffectSnapshot> snapshots) {
    return compile_scene_impl(source,targets,images,trig,{},snapshots);
}

std::optional<EffectPlan> SceneRenderer::compile_direct(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        std::span<std::size_t> author_indices, hse_geometry::Trig trig) {
    if (author_indices.empty()) return {};
    return compile_scene_impl(source,targets,images,trig,author_indices);
}

} // namespace at1::wgpu_scene
