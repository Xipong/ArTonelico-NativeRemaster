#include "at1/scene_renderer.hpp"
#include "at1/material_pipeline.hpp"
#include "at1/hse_source.hpp"
#include "at1/texture_resource_manager.hpp"
#include "../runtime/include/ps2/fpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string_view>

namespace at1::vulkan_scene {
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
static_assert(sizeof(Vertex)%4==0);
constexpr unsigned triangles[]{0,1,2,1,3,2};
using Rect = std::array<std::uint32_t,4>;

bool axis_aligned(const std::array<SpriteVertex,4> &quad) noexcept {
    // Identical edge coordinates also quantize identically in the viewport.
    return quad[0].x16==quad[2].x16 && quad[1].x16==quad[3].x16 &&
        quad[0].y16==quad[1].y16 && quad[2].y16==quad[3].y16;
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

SceneRenderer::SceneRenderer(At1VkDevice device) noexcept : device_(device) {
    auto limits=AT1_VK_LIMITS_INIT;
    at1VkDeviceGetLimits(device,&limits);
    upload_alignment_=std::max<std::uint64_t>(4,limits.nonCoherentAtomSize);
    const auto alignment=std::max<std::uint64_t>(upload_alignment_,limits.minUniformBufferOffsetAlignment);
    sprite_stride_=static_cast<std::uint32_t>((sizeof(SpriteState)+alignment-1)&~(alignment-1));
}

SceneRenderer::~SceneRenderer() {
    for (auto &entry:vertex_cache) if (entry.buffer) at1VkBufferRelease(entry.buffer);
    if (vertex_page) at1VkBufferRelease(vertex_page);
    if(unit_quad_)at1VkBufferRelease(unit_quad_);
    if(sprite_page_)at1VkBufferRelease(sprite_page_);
    if(sprite_group_)at1VkDescriptorSetRelease(sprite_group_);
}

SceneRenderer::SpriteBatch::SpriteBatch(SceneRenderer &owner,const MaterialPipeline &materials)
    : owner_(owner),materials_(materials) {}

SceneRenderer::SpriteBatch::~SpriteBatch() { flush(); }

std::shared_ptr<const SpriteParameters> SceneRenderer::SpriteBatch::prepare(const EffectPlan::Sprite &source,bool sampled) {
    return owner_.sprite(materials_,source,sampled,*this);
}

void SceneRenderer::SpriteBatch::write(std::uint32_t offset,const SpriteState &state) {
    if (!bytes_) first_=offset;
    auto *mapped=static_cast<std::byte *>(at1VkBufferHostPointer(owner_.sprite_page_));
    std::memcpy(mapped+offset,&state,sizeof state);
    bytes_=offset-first_+sizeof state;
}

void SceneRenderer::SpriteBatch::flush() {
    if (!bytes_) return;
    at1VkBufferFlush(owner_.sprite_page_,first_,bytes_);
    bytes_=0;
}

std::shared_ptr<const SpriteParameters> SceneRenderer::sprite(const MaterialPipeline &materials,
        const EffectPlan::Sprite &source,bool sampled,SpriteBatch &batch) {
    if(source.lifetime && source.lifetime!=sprite_epoch_) { sprites_.clear();sprite_epoch_=source.lifetime; }
    const SpriteKey key{source.owner,source.author,source.part};
    if(const auto it=sprites_.find(key);it!=sprites_.end() && it->second.lifetime==source.lifetime &&
       it->second.incarnation==source.incarnation &&
       it->second.authored_clip==source.authored_clip && it->second.state==source.state)return it->second.parameters;
    auto state=source.state;
    if(!source.authored_clip && state.params[3]>=2 && state.params[3]<10) {
        const auto product=[](const auto &matrix,const auto &vector) {
            std::array<float,4> result{};
            for(unsigned row=0;row<4;++row) {
                auto value=ps2::fp::mul(std::bit_cast<std::uint32_t>(matrix[0][row]),std::bit_cast<std::uint32_t>(vector[0]));
                for(unsigned col=1;col<4;++col)value=ps2::fp::add(value,
                    ps2::fp::mul(std::bit_cast<std::uint32_t>(matrix[col][row]),std::bit_cast<std::uint32_t>(vector[col])));
                result[row]=std::bit_cast<float>(value);
            }
            return result;
        };
        auto model=state.model;
        if(state.params[3]==4 || state.params[3]==5 || state.params[3]==8 || state.params[3]==9)
            model[3]=product(state.view,model[3]);
        else for(unsigned col=0;col<4;++col)model[col]=product(state.view,state.model[col]);
        for(unsigned col=0;col<4;++col)state.clip[col]=product(state.projection,model[col]);
    }
    if(!unit_quad_) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;desc.size=6*sizeof(Vertex);
        desc.usage=At1VkBufferUsage_Vertex;desc.memory=At1VkMemory_Upload;
        unit_quad_=at1VkDeviceCreateBuffer(device_,&desc);if(!unit_quad_)return {};
        auto *out=static_cast<Vertex *>(at1VkBufferHostPointer(unit_quad_));
        for(unsigned i=0;i<6;++i) {
            const auto n=triangles[i];out[i]={n&1 ? 1.f : -1.f,n&2 ? 1.f : -1.f,0,
                n&1 ? 1.f : 0.f,n&2 ? 1.f : 0.f,1,1,1,1};
        }
        at1VkBufferFlush(unit_quad_,0,desc.size);
    }
    // Each state occupies one immutable aligned range. Old recordings retain
    // the exact lease; advancing animation never overwrites an in-flight pose.
    if(!sprite_page_ || sprite_tail_>sprite_page_bytes-sprite_stride_) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;desc.size=sprite_page_bytes;
        desc.usage=At1VkBufferUsage_Uniform;desc.memory=At1VkMemory_Upload;
        const auto page=at1VkDeviceCreateBuffer(device_,&desc);if(!page)return {};
        const auto group=materials.create_sprite(device_,page,sizeof(SpriteState));
        if(!group){at1VkBufferRelease(page);return {};}
        batch.flush();
        if(sprite_page_)at1VkBufferRelease(sprite_page_);
        if(sprite_group_)at1VkDescriptorSetRelease(sprite_group_);
        sprite_page_=page;sprite_group_=group;sprite_tail_=0;
    }
    auto lease=std::make_shared<SpriteParameters>();
    lease->vertices=unit_quad_;at1VkBufferAddRef(unit_quad_);
    lease->buffer=sprite_page_;at1VkBufferAddRef(sprite_page_);
    lease->group=sprite_group_;at1VkDescriptorSetAddRef(sprite_group_);
    lease->offset=sprite_tail_;
    batch.write(lease->offset,state);
    sprite_tail_+=sprite_stride_;
    // A visual sample owns its transient parameters. Preserve the source
    // state's lease so an unchanged next original frame stays zero-write.
    if(!sampled)sprites_[key]={source.state,source.lifetime,source.authored_clip,lease,source.incarnation};
    return lease;
}

bool SceneRenderer::prepare_instances(EffectPlan &plan,const MaterialPipeline &materials) {
    auto upload=sprite_batch(materials);
    for(auto &batch:plan.batches)for(auto &draw:batch.draws)if(draw.sprite_index!=UINT32_MAX) {
        if(draw.sprite_index>=plan.sprites.size())return false;
        draw.sprite=upload.prepare(plan.sprites[draw.sprite_index]);
        if(!draw.sprite)return false;
    }
    return true;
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

At1VkBuffer SceneRenderer::reuse(std::span<const Vertex> vertices,std::size_t &hash,std::uint64_t &offset) noexcept {
    const auto matches=[&](const CachedVertices &entry) {
        return entry.buffer && entry.data.size()==vertices.size() &&
            !std::memcmp(entry.data.data(),vertices.data(),vertices.size_bytes());
    };
    const auto share=[&](CachedVertices &entry) {
        entry.last=++vertex_age;
        vertex_misses=vertex_skip=0;
        recent_vertices=&entry;
        offset=entry.offset;
        at1VkBufferAddRef(entry.buffer);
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

void SceneRenderer::remember(std::vector<Vertex> &vertices,std::size_t hash,At1VkBuffer buffer,
                             std::uint64_t offset) noexcept {
    auto &entry=*std::ranges::min_element(vertex_cache,{},&CachedVertices::last);
    // The compiler already owns this exact byte stream. Retain it without
    // a second allocation/copy, so a cache miss adds no upload or copy and
    // cannot turn valid prepared work into an allocation failure.
    entry.data=std::move(vertices);
    at1VkBufferAddRef(buffer);
    if (entry.buffer) at1VkBufferRelease(entry.buffer);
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

At1VkBuffer SceneRenderer::stream(std::span<const Vertex> vertices, std::uint64_t max_buffer_size,
                                 std::uint64_t &offset) {
    const auto size=vertices.size_bytes();
    if (size>small_recording_bytes || max_buffer_size<vertex_page_bytes) return {};
    auto next_offset=(vertex_tail+upload_alignment_-1)&~(upload_alignment_-1);
    if (!vertex_page || size>vertex_page_bytes-next_offset) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size=vertex_page_bytes;
        desc.usage=At1VkBufferUsage_Vertex;desc.memory=At1VkMemory_Upload;
        const auto next=at1VkDeviceCreateBuffer(device_,&desc);
        if (!next) return {};
        if (vertex_page) at1VkBufferRelease(vertex_page);
        vertex_page=next;
        next_offset=0;
    }
    // Only the prepare owner appends. Earlier ranges are immutable even
    // after their Recordings die: an encoder/submission may still read
    // them. Never rewind or destroy a page; release our reference when
    // full, and let recordings and command buffers retain their exact buffer.
    // Atom-aligned ranges isolate cache flushes from previous GPU readers.
    offset=next_offset;
    vertex_tail=offset+size;
    auto *mapped=static_cast<std::byte *>(at1VkBufferHostPointer(vertex_page));
    std::memcpy(mapped+offset,vertices.data(),size);
    at1VkBufferFlush(vertex_page,offset,size);
    at1VkBufferAddRef(vertex_page);
    return vertex_page;
}

At1VkBuffer SceneRenderer::upload(std::vector<Vertex> &vertices,std::uint64_t max_buffer_size,
                                 std::uint64_t &offset) {
    offset=0;
    const bool probe=probe_vertices(vertices);
    std::size_t hash{};
    auto buffer=probe ? reuse(vertices,hash,offset) : nullptr;
    const bool reused=buffer;
    if (!reused) buffer=stream(vertices,max_buffer_size,offset);
    if (!buffer) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size=vertices.size()*sizeof(Vertex);
        desc.usage=At1VkBufferUsage_Vertex;
        desc.memory=At1VkMemory_Upload;
        buffer=at1VkDeviceCreateBuffer(device_,&desc);
        if (!buffer) return {};
        std::memcpy(at1VkBufferHostPointer(buffer),vertices.data(),desc.size);
        at1VkBufferFlush(buffer,0,desc.size);
    }
    if (probe && !reused) remember(vertices,hash,buffer,offset);
    return buffer;
}

bool EffectPlan::record(const Painter &painter, At1VkEncoder encoder, At1VkBuffer buffer) const {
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

bool SceneRenderer::rectangular_coverage(const SurfaceDraw &draw) noexcept {
    if (draw.resident) return draw.resident->transform.rectangle && draw.resident->wave[3]<=0.f;
    return std::ranges::all_of(draw.quads,[](const auto &quad) {
        return quad.culled || axis_aligned(quad.vertices);
    });
}

static std::optional<EffectPlan> compile_scene_impl(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig, std::span<std::size_t> author_indices={},
        std::span<const EffectSnapshot> snapshots={},
        std::optional<std::span<const EffectPlan::Sprite>> previous_sprites={}) {
    const bool complete_direct=!author_indices.empty();
    if (complete_direct && (source.passes.size()>author_indices.size()+1 || !SceneRenderer::accepts_direct(source)))
        return {}; // at most one index per authorized direct author
    constexpr unsigned position_bits=8;
    constexpr unsigned position_count=1u<<position_bits;
    if (!source.valid_pass_count() ||
        targets.empty() || targets.size()>32 || source.surfaces.size()!=targets.size() ||
        source.images.size()!=images.size() || images.size()>position_count) return std::nullopt;
    for (unsigned i=0;i<targets.size();++i) {
        const auto &clip=source.surfaces[i].clip;
        const auto &t=targets[i];
        // Direct compilation extracts only pose geometry and draw metadata.
        // Its eventual destination owns the attachments at sample recording.
        if (!clip.width || !clip.height || (!complete_direct && (!t.color || !t.depth)) ||
            !t.width || !t.height || !t.depth_max || !(t.x_scale>0.f && t.x_scale<=1.f) || (i && (!t.sampled || t.x_scale!=1.f))) return std::nullopt;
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
    std::size_t vertices=0;
    bool needs_snapshot_quad=false;
    for (const auto &entry:source.passes) {
        std::size_t count=0;
        if (const auto *draw=std::get_if<HseDraw>(&entry)) {
            if (!draw->pose || draw->pose->parts.size()>Group::max_parts) return std::nullopt;
            count=0; // immutable resident unit geometry; only instance parameters follow
        } else if (const auto *draw=std::get_if<SurfaceDraw>(&entry)) {
            if (draw->sprites.size()>max_vertices/6 || draw->quads.size()>max_vertices/6) return std::nullopt;
            if (draw->material.uses_surface_coverage() && draw->target<snapshots.size())
                needs_snapshot_quad |= snapshots[draw->target].original!=nullptr;
            if(draw->resident)continue;
            count=6*(draw->sprites.size()+draw->quads.size());
        } else if (const auto *draw=std::get_if<ImageQuad>(&entry)) count=draw->source ? 0 : 6;
        else if (const auto *draw=std::get_if<MeshDraw>(&entry)) count=draw->count;
        if (count>max_vertices-vertices) return std::nullopt;
        vertices+=count;
    }
    EffectPlan plan;
    // Keep the same authored input limit, but reserve one copy quad per plan.
    if (needs_snapshot_quad && vertices>max_vertices-6) return {};
    plan.vertices.reserve(vertices+(needs_snapshot_quad ? 6 : 0));
    std::optional<unsigned> snapshot_quad;
    plan.batches.reserve(source.passes.size());
    std::array<bool,32> ready{}, read{};
    ready[0]=!complete_direct;
    unsigned previous=targets.size();
    const auto push=[&](unsigned index, Rect rect, At1VkLoadOp load, At1VkColor clear) -> EffectPlan::Batch & {
        previous=index;
        const auto &dest=targets[index];
        return plan.batches.emplace_back(EffectPlan::Batch{{dest.color,dest.depth,load,clear,rect},{}});
    };
    std::size_t author_index=0, emitted=0;
    // Keep authored layers disjoint from ordinary pass indices. Several
    // layers can display the same HSE record, even on the same tick.
    const auto sprite_author=[&](std::uint32_t layer) {
        return layer ? 0x80000000u | layer : static_cast<std::uint32_t>(author_index);
    };
    const auto emit=[&](unsigned index,Rect rect,At1VkDescriptorSet material,Paint paint,unsigned first,MaterialPolicy policy,
                        At1VkDescriptorSet backdrop=nullptr) {
        const unsigned count=plan.vertices.size()-first;
        if (!count) return;
        if (previous!=index || (plan.batches.back().target.scissor!=rect && !plan.batches.back().draws.empty()))
            push(index,rect,At1VkLoadOp_Load,{});
        auto &b=plan.batches.back();
        if (b.draws.empty()) b.target.scissor=rect;
        if (!complete_direct && !b.draws.empty() && b.draws.back().sprite_index==UINT32_MAX && b.draws.back().paint==paint && b.draws.back().material==material && b.draws.back().policy==policy &&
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
            if (clear->rgba8_exact) push(index,{},At1VkLoadOp_Clear,{c[0]/255.0,c[1]/255.0,c[2]/255.0,c[3]/255.0});
            else {
                const double alpha=std::min(c[3]/128.0,1.0);
                push(index,{},At1VkLoadOp_Clear,{std::min(c[0]/128.0,1.0)*alpha,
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
            for(const auto &part:draw->pose->parts) {
                const auto image=find_image(part.image);
                if(!image || !std::holds_alternative<Image::Indexed>(source.images[*image].pixels) ||
                   source.images[*image].sampling!=Image::Sampling::premultiplied)return std::nullopt;
                SpriteState state;
                if(previous_sprites) {
                    // HSE coefficients include the source author's exact trig. Retain
                    // those immutable values without borrowing its callback at resize.
                    const auto &sprites=*previous_sprites;
                    const auto old=std::ranges::find_if(sprites,[&](const auto &sprite) {
                        return sprite.author==author_index && sprite.part==part.offset;
                    });
                    if(old==sprites.end())return std::nullopt;
                    state=old->state;
                    previous_sprites=sprites.subspan(std::size_t(old-sprites.begin())+1);
                } else {
                    const auto instance=hse_geometry::instance(*draw->pose,part,draw->transform,trig);
                    if(!instance)return std::nullopt;
                    state.x=instance->x;state.y=instance->y;state.axis=instance->axis;
                    state.uv={instance->uv16[0]/4096.f,instance->uv16[1]/4096.f,
                        (instance->uv16[2]-instance->uv16[0])/4096.f,(instance->uv16[3]-instance->uv16[1])/4096.f};
                    state.tint=draw->material.tint;
                    const auto alpha=static_cast<std::uint8_t>(std::lround(state.tint[3]*128.f));
                    state.tint[3]=hse_source::part_alpha(alpha,part.flags)/128.f;
                    state.chart={float(clip.x16),float(clip.y16),float(8*clip.width),float(8*clip.height)};
                    state.params[3]=instance->quantize ? 1.f : 0.f;
                }
                state.params[0]=dest.x_scale;
                state.params[2]=*z;
                const auto slot=static_cast<std::uint32_t>(plan.sprites.size());
                plan.sprites.push_back({state,source.owner,source.lifetime,static_cast<std::uint32_t>(author_index),part.offset});
                if(previous!=index || (plan.batches.back().target.scissor!=Rect{} && !plan.batches.back().draws.empty()))
                    push(index,{},At1VkLoadOp_Load,{});
                auto &batch=plan.batches.back();if(batch.draws.empty())batch.target.scissor={};
                Draw item{images[*image].sampled,0,6,shading->paint,shading->policy};item.sprite_index=slot;
                batch.draws.push_back(std::move(item));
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
            if(draw->source) {
                const auto clipped=scissor(draw->scissor,clip,dest);
                if(!clipped)continue;
                const auto &instance=*draw->source;
                const auto finite=[](const auto &value) { return std::ranges::all_of(value,[](float x){return std::isfinite(x);}); };
                if(!finite(instance.x) || !finite(instance.y))return {};
                for(const auto *matrix:{&instance.model,&instance.view,&instance.projection})
                    if(!std::ranges::all_of(*matrix,finite))return {};
                SpriteState state;
                state.x=instance.x;state.y=instance.y;state.tint=draw->material.tint;
                state.uv={instance.uv16[0]/float(tex->width*16),instance.uv16[1]/float(tex->height*16),
                    (instance.uv16[2]-instance.uv16[0])/float(tex->width*16),
                    (instance.uv16[3]-instance.uv16[1])/float(tex->height*16)};
                state.chart={float(clip.x16),float(clip.y16),float(8*clip.width),float(8*clip.height)};
                state.params={dest.x_scale,float(1.0/(1.0+dest.depth_max)),0,
                    float(2+unsigned(instance.rectangle)+2*unsigned(instance.billboard))};
                state.model=instance.model;state.view=instance.view;state.projection=instance.projection;
                if(instance.authored_clip) {
                    if(!std::ranges::all_of(*instance.authored_clip,finite))return {};
                    state.clip=*instance.authored_clip;
                }
                const auto slot=static_cast<std::uint32_t>(plan.sprites.size());
                // Projected HSE parts already carry an authenticated record
                // identity. Filtering or reordering preceding parts cannot
                // change this owner's channels; the complete ID and reset
                // incarnation stay intact through the renderer boundary.
                const bool identified=draw->motion_part && draw->motion_lifetime;
                const auto author=identified && !instance.motion_layer ? UINT32_MAX : sprite_author(instance.motion_layer);
                const auto part=identified || !instance.motion_layer ? draw->motion_part : instance.local_part;
                plan.sprites.push_back({state,source.owner,source.lifetime,author,part,
                    instance.authored_clip.has_value(),draw->motion_lifetime});
                if(previous!=index || (plan.batches.back().target.scissor!=*clipped && !plan.batches.back().draws.empty()))
                    push(index,*clipped,At1VkLoadOp_Load,{});
                auto &batch=plan.batches.back();if(batch.draws.empty())batch.target.scissor=*clipped;
                Draw item{images[*image].sampled,0,6,shading->paint,shading->policy};item.sprite_index=slot;
                batch.draws.push_back(std::move(item));
                if(complete_direct)author_indices[emitted++]=author_index;
                continue;
            }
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
        const EffectSnapshot *snapshot=nullptr;
        if (draw.material.uses_surface_coverage()) {
            if (snapshots.size()!=targets.size()) return {};
            snapshot=&snapshots[index];
            if (!snapshot->local_color) {
                if (!snapshot->color || !snapshot->sampled || bool(snapshot->depth)!=bool(snapshot->original)) return {};
                for (const auto &target:targets)
                    if (snapshot->color==target.color || (snapshot->depth && snapshot->depth==target.depth)) return {};
            }
            if (snapshot->original && !snapshot_quad) {
                // The optional sampled-only display import uses one fixed quad, shared by every capture.
                snapshot_quad=static_cast<unsigned>(plan.vertices.size());
                constexpr std::array<Vertex,4> full{{
                    {-1,1,0,0,0,1,1,1,1},{1,1,0,1,0,1,1,1,1},
                    {-1,-1,0,0,1,1,1,1,1},{1,-1,0,1,1,1,1,1,1}}};
                for (const auto i:triangles) plan.vertices.push_back(full[i]);
            }
        }
        const auto capture=[&](Rect region,bool local_candidate) {
            previous=targets.size();
            if (snapshot->local_color) return;
            auto &batch=plan.batches.emplace_back(EffectPlan::Batch{
                {snapshot->color,snapshot->depth,At1VkLoadOp_Clear,{},region,dest.color,local_candidate},{}});
            if (snapshot->original) batch.draws.push_back({snapshot->original,*snapshot_quad,6,Paint::solid,
                {{},DepthWrite::disabled}});
        };
        if(draw.resident) {
            if(!draw.sprites.empty() || !draw.quads.empty())return {};
            const auto &resident=*draw.resident;const auto &instance=resident.transform;
            const auto finite=[](const auto &value) { return std::ranges::all_of(value,[](float x){return std::isfinite(x);}); };
            if(!finite(instance.x) || !finite(instance.y) || !finite(resident.wave) || !finite(resident.box))return {};
            for(const auto *matrix:{&instance.model,&instance.view,&instance.projection})
                if(!std::ranges::all_of(*matrix,finite))return {};
            const bool wave=resident.wave[3]>0;
            if(wave && (resident.wave[3]>8192 || std::floor(resident.wave[3])!=resident.wave[3] ||
                resident.box[2]<=0 || resident.box[3]<=0 || resident.wave[1]<=0 || draw.material.uses_surface_coverage()))return {};
            const auto backdrop=snapshot ? snapshot->sampled : nullptr;
            // The rectangle vertex program projects two endpoints and
            // combines their X/Y coordinates. This holds at sampled poses too.
            const bool local_candidate=snapshot && instance.rectangle && !wave;
            if (snapshot) {
                if (snapshot->local_color && !local_candidate) return {};
                capture((*clipped)[2] ? *clipped : Rect{0,0,dest.width,dest.height},local_candidate);
            }
            SpriteState state;state.x=instance.x;state.y=instance.y;state.tint=draw.material.tint;
            state.uv={instance.uv16[0]/float(size.width*16),instance.uv16[1]/float(size.height*16),
                (instance.uv16[2]-instance.uv16[0])/float(size.width*16),
                (instance.uv16[3]-instance.uv16[1])/float(size.height*16)};
            state.chart={float(clip.x16),float(clip.y16),float(8*clip.width),float(8*clip.height)};
            state.params={dest.x_scale,float(1.0/(1.0+dest.depth_max)),0,
                float(wave ? 6+unsigned(resident.horizontal)+2*unsigned(instance.billboard) :
                    2+unsigned(instance.rectangle)+2*unsigned(instance.billboard))};
            state.axis[0]=static_cast<std::int32_t>(MaterialPipeline::packed_policy(shading->policy));
            state.model=instance.model;state.view=instance.view;state.projection=instance.projection;
            state.wave=resident.wave;state.box=resident.box;
            const auto slot=static_cast<std::uint32_t>(plan.sprites.size());
            plan.sprites.push_back({state,source.owner,source.lifetime,sprite_author(instance.motion_layer),0});
            if(previous!=index || (plan.batches.back().target.scissor!=*clipped && !plan.batches.back().draws.empty()))
                push(index,*clipped,At1VkLoadOp_Load,{});
            auto &batch=plan.batches.back();if(batch.draws.empty())batch.target.scissor=*clipped;
            Draw item{targets[draw.source].sampled,0,6,shading->paint,shading->policy,backdrop};
            item.sprite_index=slot;item.instances=wave ? static_cast<unsigned>(resident.wave[3]) : 0;
            batch.draws.push_back(std::move(item));
            if (local_candidate) {
                batch.target.local_color=snapshot->local_color;
                previous=targets.size();
            }
            continue;
        }
        if (snapshot) {
            const auto compose=[&](const std::array<SpriteVertex,4> &quad) {
                // One snapshot per authored quad preserves accumulation when
                // two consumers overlap. Its two triangles share one copy.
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
                if (l>=r || t>=b) { plan.vertices.resize(first); return true; }
                const bool local_candidate=axis_aligned(quad);
                if (snapshot->local_color && !local_candidate) return false;
                capture({l,t,r-l,b-t},local_candidate);
                emit(index,*clipped,targets[draw.source].sampled,shading->paint,first,shading->policy,snapshot->sampled);
                if (local_candidate) {
                    plan.batches.back().target.local_color=snapshot->local_color;
                    previous=targets.size();
                }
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
        emit(index,*clipped,targets[draw.source].sampled,shading->paint,first,shading->policy);
    }
    if (plan.batches.empty() || (plan.vertices.empty() && plan.sprites.empty() && !complete_direct)) return std::nullopt;
    return plan;
}

std::optional<EffectPlan> SceneRenderer::compile(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig,std::span<const EffectSnapshot> snapshots,
        std::optional<std::span<const EffectPlan::Sprite>> previous_sprites) {
    return compile_scene_impl(source,targets,images,trig,{},snapshots,previous_sprites);
}

std::optional<EffectPlan> SceneRenderer::compile_direct(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        std::span<std::size_t> author_indices, hse_geometry::Trig trig) {
    if (author_indices.empty()) return {};
    return compile_scene_impl(source,targets,images,trig,author_indices);
}

} // namespace at1::vulkan_scene
