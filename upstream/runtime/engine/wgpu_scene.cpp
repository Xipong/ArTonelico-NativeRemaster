#include "at1/wgpu_scene.hpp"
#include "at1/wgpu_draw_calls.hpp"
#include "at1/wgpu_hse.hpp"
#include "at1/wgpu_wave.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace at1::wgpu_scene {
namespace {
constexpr unsigned fraction_shift = 20; // low 11 bits: alpha test; next 9 bits: RGB weight
constexpr unsigned fraction_scale = 1u << (32 - fraction_shift);
constexpr unsigned triangles[]{0,1,2,1,3,2};

bool valid_tint_depth(const PlaneTransform &plane, std::array<float,4> tint) noexcept {
    return plane.depth>=0 && plane.depth<=1 && tint[3]<=1 &&
        std::ranges::all_of(tint,[](float v){ return v>=0 && v<=4; });
}

Vertex project(const PlaneTransform &plane, std::array<float,4> tint,
               float x, float y, float u, float v) noexcept {
    return {plane.x+x*plane.xx+y*plane.yx,plane.y+x*plane.xy+y*plane.yy,
        plane.depth,u,v,tint[0],tint[1],tint[2],tint[3]};
}

bool finite_atlas(const Vertex &v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && v.u>=0 && v.u<=1 && v.v>=0 && v.v<=1;
}

} // namespace

SpriteParameters::~SpriteParameters() {
    if(group)at1HalBindGroupRelease(group);
    if(buffer)at1HalBufferRelease(buffer);
    if(vertices)at1HalBufferRelease(vertices);
}
Painter::~Painter() = default;

void Painter::reset() { materials_.reset(); }

bool Painter::init(At1HalDevice device, NearDepth depth, Interpolation interpolation) {
    return materials_.init(device, depth, interpolation);
}

At1HalBindGroup Painter::create_material(At1HalDevice device, At1HalTextureView texture, bool linear) const {
    return materials_.create_material(device, texture, linear);
}

bool Painter::encode(At1HalEncoder encoder, const Pass &pass, At1HalBuffer vertices,
                     std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const {
    const ScenePass entry{pass,ordered_draws};
    return encode_ordered(encoder,vertices,vertex_count,std::span(&entry,1));
}

bool Painter::encode_ordered(At1HalEncoder encoder, At1HalBuffer vertices,
                             std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    return encode_passes(encoder, {vertices}, vertex_count, passes);
}

bool Painter::encode_interpolated(At1HalEncoder encoder, const Pass &pass, Streams streams,
                                  std::uint32_t vertex_count, double fraction,
                                  std::span<const Draw> draws, std::span<const Clip> clips) const {
    if (!streams.previous || !streams.vertices || !(fraction > 0 && fraction < 1)) return false;
    // Twelve bits of unsigned Q0.12: ordinary roundoff <= 1/8192. Clamp
    // near the endpoints to strictly interior fractions; error < 1/4096.
    // Real endpoints always go through the unquantized single-stream path.
    const auto step = std::clamp(static_cast<unsigned>(fraction * fraction_scale + 0.5),
                                 1u, fraction_scale - 1);
    // Only ScenePlayback can supply these inputs. Its source tickets own the
    // two complete vertex ranges, ordered materials and resolved scissors.
    // Revalidating immutable streams and draw ranges at every interior slot
    // would redo both WebGPU buffer queries and a full CPU walk of the scene.
    const auto render=begin_pass(encoder,pass);
    if (!render) return false;
    DrawState state;
    streams.fraction_bits=step << fraction_shift;
    record_draws(render,streams,std::uint64_t{vertex_count}*sizeof(Vertex),draws,state,clips);
    at1HalRenderPassEnd(render);
    at1HalRenderPassRelease(render);
    return true;
}

bool Painter::encode_clipped(At1HalEncoder encoder, const Pass &pass, Streams streams,
                             std::uint32_t vertex_count, std::span<const Draw> draws,
                             std::span<const Clip> clips) const {
    const ScenePass entry{pass,draws};
    if (clips.empty()) return encode_passes(encoder,streams,vertex_count,std::span(&entry,1));
    // Only trusted authored plans use this path: every rect has already been
    // resolved against the exact attachment extent, including the full rect.
    if (!encoder || !materials_.ready() || clips.size()!=draws.size() ||
        !std::ranges::all_of(clips,[](const auto &rect) { return rect[2] && rect[3]; }) ||
        !valid_passes(streams,vertex_count,std::span(&entry,1))) return false;
    const auto render=begin_pass(encoder,pass);
    if (!render) return false;
    DrawState state;
    record_draws(render,streams,std::uint64_t{vertex_count}*sizeof(Vertex),draws,state,clips);
    at1HalRenderPassEnd(render);
    at1HalRenderPassRelease(render);
    return true;
}

bool Painter::encode_passes(At1HalEncoder encoder, Streams streams,
                            std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    return encoder && materials_.ready() && valid_passes(streams,vertex_count,passes) &&
           encode_validated_passes(encoder,streams,vertex_count,passes);
}

bool Painter::encode_validated_passes(At1HalEncoder encoder, Streams streams,
                                      std::uint32_t vertex_count,std::span<const ScenePass> passes) const {
    if (!encoder || !materials_.ready()) return false;
    const auto size = std::uint64_t{vertex_count} * sizeof(Vertex);
    for (const auto &entry:passes) {
        if (!entry.sampled_views.empty())
            at1HalEncoderPrepareReads(encoder,0,nullptr,entry.sampled_views.size(),entry.sampled_views.data());
        const auto render=begin_pass(encoder,entry.target);
        if (!render) return false;
        DrawState state;
        record_draws(render,streams,size,entry.draws,state);
        at1HalRenderPassEnd(render);
        at1HalRenderPassRelease(render);
    }
    return true;
}

bool Painter::valid_passes(Streams streams, std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    if (passes.empty()) return false;
    const auto size = std::uint64_t{vertex_count} * sizeof(Vertex);
    const auto has_vertex_range = [size](At1HalBuffer buffer, std::uint64_t offset) {
        if (!buffer || offset%4) return false;
        const auto available = at1HalBufferGetSize(buffer);
        return offset<=available && size<=available-offset &&
            (at1HalBufferGetUsage(buffer)&At1HalBufferUsage_Vertex);
    };
    if (streams.previous && !has_vertex_range(streams.previous,streams.previous_offset)) return false;
    bool has_draws=false;
    for (const auto &entry:passes) {
        const auto &target=entry.target;
        if (!target.color || !target.depth || !target.valid_scissor() ||
            (target.load!=At1HalLoadOp_Clear && target.load!=At1HalLoadOp_Load)) return false;
        for (const auto &draw:entry.draws) {
            const bool resident=bool(draw.sprite);
            has_draws|=!resident;
            if(resident && (!draw.sprite->vertices || !draw.sprite->buffer || !draw.sprite->group ||
               draw.first || draw.count!=6))return false;
            if (!draw.material || !draw.count || draw.count%3 || (!resident && (draw.first>vertex_count ||
                draw.count>vertex_count-draw.first)) || draw.paint>=Paint::count ||
                !draw.policy.valid() ||
                bool(draw.backdrop)!=reads_backdrop(draw.paint)) return false;
        }
    }
    return !has_draws || has_vertex_range(streams.vertices,streams.vertex_offset);
}

bool Painter::encode_recordings(At1HalEncoder encoder,std::span<const RecordingView> ordered,
                                At1HalTextureView scene_depth,At1HalTextureView exact_depth,At1HalRenderPass scene_pass) const {
    if (!encoder || !materials_.ready() || ordered.empty()) return false;
    // EffectRenderer verifies owner identity for the entire batch first.
    // Each Recording already validated these immutable ranges and passes.
    At1HalRenderPass render=scene_pass;
    DrawState state;
    Pass previous{};
    bool previous_samples=false;
    const auto close=[&] {
        if (!render || scene_pass) return;
        at1HalRenderPassEnd(render);
        at1HalRenderPassRelease(render);
        render=nullptr;
    };
    for (const auto &r:ordered) for (const auto &entry:r.passes) {
        auto target=entry.target;
        if (target.color==r.source_color) target.color=r.output_color;
        if (target.depth==r.source_depth) target.depth=r.output_depth;
        const auto exact=target.depth==scene_depth ? exact_depth : nullptr;
        // Exact view identity fixes subresource, dimensions and usages.
        // Scissor changes have their own dynamic commands inside the pass.
        const bool shares=scene_pass || (render && !previous_samples && entry.sampled_views.empty() &&
            target.load==At1HalLoadOp_Load && previous.color==target.color && previous.depth==target.depth);
        if (!shares) {
            close();
            if (!entry.sampled_views.empty()) {
                // Scene compilation admits at most 32 surfaces. Substitute
                // only the sampled scene plane when replay targets a new owner.
                std::array<At1HalTextureView,32> sampled;
                std::ranges::transform(entry.sampled_views,sampled.begin(),[&](At1HalTextureView view) {
                    return r.output_color && view==r.source_color ? r.output_color : view;
                });
                at1HalEncoderPrepareReads(encoder,0,nullptr,entry.sampled_views.size(),sampled.data());
            }
            render=begin_pass(encoder,target,exact);
            if (!render) return false;
            state={};
        } else if (target.scissor!=previous.scissor) {
            const auto &clip=target.scissor;
            at1HalRenderPassSetScissorRect(render,clip[0],clip[1],clip[2],clip[3]);
        }
        record_draws(render,r.streams,std::uint64_t{r.vertex_count}*sizeof(Vertex),entry.draws,state,{},
                     exact!=nullptr,r.substitutions);
        previous=target;
        previous_samples=!entry.sampled_views.empty();
    }
    close();
    return true;
}

At1HalRenderPass Painter::begin_pass(At1HalEncoder encoder,const Pass &pass,At1HalTextureView exact_depth) const {
    At1HalRenderPassColorAttachment colors[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                           AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view = pass.color;
    colors[0].loadOp = pass.load;
    colors[0].storeOp = At1HalStoreOp_Store;
    colors[0].clearValue = pass.clear;
    colors[1].view = exact_depth;
    colors[1].loadOp = pass.load;
    colors[1].storeOp = At1HalStoreOp_Store;
    auto depth = AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view = pass.depth;
    depth.depthLoadOp = pass.load;
    depth.depthStoreOp = At1HalStoreOp_Store;
    depth.depthClearValue = materials_.clear_depth();
    auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = exact_depth ? 2 : 1;
    desc.colorAttachments = colors;
    desc.depthStencilAttachment = &depth;
    const auto render = at1HalEncoderBeginRenderPass(encoder, &desc);
    const auto [x,y,w,h]=pass.scissor;
    if (render && w && h) at1HalRenderPassSetScissorRect(render,x,y,w,h);
    return render;
}

void Painter::record_draws(At1HalRenderPass render, Streams streams, std::uint64_t size,
                           std::span<const Draw> ordered_draws, DrawState &state,
                           std::span<const Clip> clips,bool paired_depth,
                           const DrawSubstitutions *substitutions) const {
    if (ordered_draws.empty()) return;
    const auto material_for=[&](const Draw &draw) {
        return substitutions && draw.material==substitutions->source_material
            ? substitutions->sampled_material : draw.material;
    };
    const auto bind=[&](unsigned slot,At1HalBuffer buffer,std::uint64_t offset,std::uint64_t bytes) {
        const DrawState::VertexRange range{buffer,offset,bytes};
        if (state.streams[slot]==range) return;
        at1HalRenderPassSetVertexBuffer(render,slot,buffer,offset,bytes);
        state.streams[slot]=range;
    };
    // State is reset by the pass owner; never carry bindings across passes.
    // A streaming page alone is not identity: its immutable ranges differ.
    Clip active{};
    for (std::size_t i=0;i<ordered_draws.size();++i) {
        const auto &draw=ordered_draws[i];
        if (!clips.empty() && clips[i]!=active) {
            active=clips[i];
            at1HalRenderPassSetScissorRect(render,active[0],active[1],active[2],active[3]);
        }
        const auto *sprite=draw.sprite.get();
        if (sprite && substitutions && draw.sprite_index<substitutions->sprites.size()) {
            if (const auto &sample=substitutions->sprites[draw.sprite_index]) sprite=sample.get();
        }
        const bool resident=sprite!=nullptr;
        if(resident)bind(0,sprite->vertices,0,6*sizeof(Vertex));
        else {
            bind(0,streams.vertices,streams.vertex_offset,size);
            if(streams.previous)bind(1,streams.previous,streams.previous_offset,size);
        }
        const auto p = materials_.select(draw.paint,draw.policy,!resident && streams.previous!=nullptr,resident,paired_depth);
        if (state.pipeline != p) at1HalRenderPassSetPipeline(render, state.pipeline = p);
        const auto material=material_for(draw);
        if (state.material!=material) at1HalRenderPassSetBindGroup(render,0,state.material=material,0,nullptr);
        const auto backdrop=draw.backdrop;
        if(backdrop && state.backdrop!=backdrop)
            at1HalRenderPassSetBindGroup(render,1,state.backdrop=backdrop,0,nullptr);
        if(resident && (state.sprite!=sprite->group || state.sprite_offset!=sprite->offset)) {
            state.sprite=sprite->group;state.sprite_offset=sprite->offset;
            at1HalRenderPassSetBindGroup(render,2,state.sprite,1,&state.sprite_offset);
        }
        // Each draw has one instance and no instance-rate buffers. Use its
        // firstInstance to carry the material policy and optional sample
        // fraction without uploads or device extensions.
        const auto alpha_test = MaterialPipeline::packed_policy(draw.policy);
        // Validated triangle lists in the same immutable streams. Keep primitive
        // order; never bridge a gap, a clip boundary or a material/snapshot change.
        auto end = draw.first + draw.count;
        while (!resident && i + 1 < ordered_draws.size()) {
            const auto &next = ordered_draws[i + 1];
            if (next.sprite || next.first != end || material_for(next)!=material || next.paint != draw.paint ||
                next.policy != draw.policy || next.backdrop != draw.backdrop ||
                (!clips.empty() && clips[i + 1] != active)) break;
            end += next.count;
            ++i;
        }
        ::at1::wgpu_draw_calls::record();
        at1HalRenderPassDraw(render, end - draw.first, draw.instances ? draw.instances : 1, draw.first,
            draw.instances ? 0u : alpha_test | (resident ? 0u : streams.fraction_bits));
    }
}

bool project_wave(std::span<const effect_wave::Strip> source, const PlaneTransform &plane,
                  std::array<float,4> tint, std::span<Vertex> output) noexcept {
    if (source.empty() || source.size() > 4096 || output.size() != source.size()*6 ||
        !valid_tint_depth(plane,tint)) return false;
    const auto corners = [&](const effect_wave::Strip &r) {
        return std::array{project(plane,tint,r.x0,r.y0,r.u0,r.v0),project(plane,tint,r.x1,r.y0,r.u1,r.v0),
                          project(plane,tint,r.x0,r.y1,r.u0,r.v1),project(plane,tint,r.x1,r.y1,r.u1,r.v1)};
    };
    for (const auto &band:source) {
        if (!(band.x0 < band.x1 && band.y0 < band.y1) ||
            !std::ranges::all_of(corners(band),finite_atlas)) return false;
    }
    std::size_t offset=0;
    for (const auto &band:source) {
        const auto v=corners(band);
        for (unsigned vertex:triangles) output[offset++]=v[vertex];
    }
    return true;
}

bool project_hse_quad(const hse_geometry::Quad &quad, const PlaneTransform &plane,
                      std::array<float,4> tint, std::span<Vertex,6> output) noexcept {
    if (!valid_tint_depth(plane,tint)) return false;
    constexpr auto units=16.f;
    constexpr auto u_scale=1.f/(units*hse_source::IndexedImage::width);
    constexpr auto v_scale=1.f/(units*hse_source::IndexedImage::height);
    auto corners=std::array<Vertex,4>{};
    for (unsigned i=0;i<corners.size();++i) {
        const auto &v=quad.vertices[i];
        corners[i]=project(plane,tint,v.x16/units,v.y16/units,v.u16*u_scale,v.v16*v_scale);
        if (!finite_atlas(corners[i])) return false;
    }
    for (unsigned i=0;i<output.size();++i) output[i]=corners[triangles[i]];
    return true;
}

} // namespace at1::wgpu_scene
