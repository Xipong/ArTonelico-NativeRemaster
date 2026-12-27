#include "at1/vulkan_scene.hpp"
#include "at1/vulkan_hse.hpp"
#include "at1/vulkan_wave.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace at1::vulkan_scene {
namespace {
constexpr unsigned triangles[]{0,1,2,1,3,2};

bool can_transfer_snapshot(const Pass &pass) {
    return pass.snapshot_source && (at1VkTextureGetUsage(pass.snapshot_source)&At1VkTextureUsage_CopySrc) &&
        (at1VkTextureGetUsage(pass.color)&At1VkTextureUsage_CopyDst);
}

void copy_snapshot(At1VkEncoder encoder,const Pass &pass) {
    const auto [x,y,width,height]=pass.scissor;
    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=pass.snapshot_source;
    from.origin={x,y,0};
    auto to=from;
    to.texture=pass.color;
    const At1VkExtent3D size{width,height,1};
    at1VkEncoderCopyTextureToTexture(encoder,&from,&to,&size);
}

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

Painter::~Painter() = default;

void Painter::reset() { materials_.reset(); }

bool Painter::init(At1VkDevice device, NearDepth depth, bool allow_local_color, MaterialProfile profile) {
    return materials_.init(device,depth,allow_local_color,profile);
}

At1VkDescriptorSet Painter::create_material(At1VkDevice device, At1VkTexture texture, bool linear) const {
    return materials_.create_material(device, texture, linear);
}

bool Painter::encode(At1VkEncoder encoder, const Pass &pass, At1VkBuffer vertices,
                     std::uint32_t vertex_count, std::vector<Draw> ordered_draws) const {
    const ScenePass entry{pass,std::move(ordered_draws)};
    return encode_ordered(encoder,vertices,vertex_count,std::span(&entry,1));
}

bool Painter::encode_ordered(At1VkEncoder encoder, At1VkBuffer vertices,
                             std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    const RecordingView view{{vertices},vertex_count,passes};
    return encoder && materials_.ready() && valid_passes(view.streams,vertex_count,passes) &&
        encode_recordings(encoder,std::span(&view,1),nullptr,nullptr,nullptr);
}

bool Painter::valid_passes(Streams streams, std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    if (passes.empty()) return false;
    const auto size = std::uint64_t{vertex_count} * sizeof(Vertex);
    const auto has_vertex_range = [](At1VkBuffer buffer, std::uint64_t offset, std::uint64_t size) {
        if (!buffer || offset%4) return false;
        const auto available = at1VkBufferGetSize(buffer);
        return offset<=available && size<=available-offset &&
            (at1VkBufferGetUsage(buffer)&At1VkBufferUsage_Vertex);
    };
    bool has_draws=false;
    for (std::size_t i=0;i<passes.size();++i) {
        const auto &entry=passes[i];
        const auto &target=entry.target;
        if (target.local_color && (target.snapshot_source || target.load!=At1VkLoadOp_Load ||
            entry.draws.size()!=1 || !reads_backdrop(entry.draws.front().paint))) return false;
        if (target.snapshot_local_candidate) {
            if (!target.snapshot_source || i+1==passes.size()) return false;
            const auto &consumer=passes[i+1];
            if (consumer.target.color!=target.snapshot_source || consumer.target.load!=At1VkLoadOp_Load ||
                consumer.draws.size()!=1 || !reads_backdrop(consumer.draws.front().paint)) return false;
        }
        if (target.snapshot_source && !target.depth) {
            if (!target.color || !entry.draws.empty() || !target.scissor[2] || !target.scissor[3] ||
                !can_transfer_snapshot(target)) return false;
            continue;
        }
        if (!target.color || !target.depth || !target.valid_scissor() ||
            (target.load!=At1VkLoadOp_Clear && target.load!=At1VkLoadOp_Load)) return false;
        for (const auto &draw:entry.draws) {
            const bool resident=bool(draw.sprite);
            const bool model=bool(draw.model.vertices);
            if(model!=bool(draw.model.pose))return false;
            if(model && (resident || draw.instances || draw.first || draw.model.offset%sizeof(Vertex) || draw.model.offset/sizeof(Vertex)>UINT32_MAX-draw.count ||
               !has_vertex_range(draw.model.vertices.get(),draw.model.offset,std::uint64_t(draw.count)*sizeof(Vertex))))return false;
            has_draws|=!resident && !model;
            if(resident && (draw.first || draw.count!=6))return false;
            if (!draw.material || !draw.count || draw.count%3 || (!resident && !model && (draw.first>vertex_count ||
                draw.count>vertex_count-draw.first)) || draw.paint>=Paint::count ||
                !materials_.accepts(draw.paint,draw.policy,model,target.local_color) ||
                bool(draw.backdrop)!=(reads_backdrop(draw.paint) && !target.local_color)) return false;
        }
    }
    return !has_draws || has_vertex_range(streams.vertices,streams.vertex_offset,size);
}

bool Painter::encode_recordings(At1VkEncoder encoder,std::span<const RecordingView> ordered,
                                At1VkTexture scene_depth,At1VkTexture exact_depth,At1VkRenderPass scene_pass) const {
    if (!encoder || !materials_.ready() || ordered.empty()) return false;
    if (scene_pass || exact_depth) for(const auto &view:ordered) for(const auto &entry:view.passes)
        if(entry.target.clear_depth)return false; // an external or paired depth attachment cannot be implicitly cleared
    // External passes have validated ranges but no ownership proof. Keep
    // every explicit boundary and snapshot, even for matching attachments.
    const bool owned=scene_depth!=nullptr;
    At1VkRenderPass render=scene_pass;
    vulkan_draw_calls::Commands commands(scene_pass);
    Pass previous{};
    bool previous_local=false, next_local=false;
    using LocalBinding=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>;
    LocalBinding local_input(nullptr,at1VkDescriptorSetRelease);
    At1VkTexture local_color{};
    const auto bind_local=[&](At1VkTexture target) {
        if (local_color!=target) {
            local_input.reset(materials_.bind_local_color(target));
            local_color=target;
        }
        return bool(local_input);
    };
    const auto close=[&] {
        if (!render || scene_pass) return;
        at1VkRenderPassEnd(render);
        render=nullptr;
    };
    for (const auto &r:ordered) for (const auto &entry:r.passes) {
        auto target=entry.target;
        if (target.color==r.source_color) target.color=r.output_color;
        if (target.depth==r.source_depth) target.depth=r.output_depth;
        if (target.snapshot_source && target.snapshot_source==r.source_color) target.snapshot_source=r.output_color;
        if (owned && target.snapshot_local_candidate && !scene_pass && !exact_depth && bind_local(target.snapshot_source)) {
            next_local=true;
            continue;
        }
        if (can_transfer_snapshot(target)) {
            if (scene_pass) return false;
            close();
            copy_snapshot(encoder,target);
            continue;
        }
        const auto exact=target.depth==scene_depth ? exact_depth : nullptr;
        // Exact view identity fixes subresource, dimensions and usages.
        // Scissor changes have their own dynamic commands inside the pass.
        const bool local=next_local || target.local_color;
        next_local=false;
        if (target.local_color && (scene_pass || exact || !bind_local(target.color))) {
            close();
            return false;
        }
        const bool shares=scene_pass || (owned && render && local==previous_local &&
            !target.clear_depth && target.load==At1VkLoadOp_Load && previous.color==target.color && previous.depth==target.depth);
        if (!shares) {
            close();
            render=begin_pass(encoder,target,exact,local);
            if (!render) return false;
            commands.reset(render);
        } else if (target.scissor!=previous.scissor) {
            const auto &clip=target.scissor;
            at1VkRenderPassSetScissorRect(render,clip[0],clip[1],clip[2],clip[3]);
        }
        record_draws(commands,r,entry.draws,exact!=nullptr,local ? local_input.get() : nullptr);
        previous=target;
        previous_local=local;
    }
    close();
    return true;
}

At1VkRenderPass Painter::begin_pass(At1VkEncoder encoder,const Pass &pass,At1VkTexture exact_depth,bool local_color) const {
    At1VkRenderPassColorAttachment colors[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                           AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view = pass.color;
    colors[0].loadOp = pass.load;
    colors[0].storeOp = At1VkStoreOp_Store;
    colors[0].clearValue = pass.clear;
    colors[1].view = exact_depth;
    colors[1].loadOp = pass.load;
    colors[1].storeOp = At1VkStoreOp_Store;
    auto depth = AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view = pass.depth;
    depth.depthLoadOp = pass.clear_depth ? At1VkLoadOp_Clear : pass.load;
    depth.depthStoreOp = At1VkStoreOp_Store;
    depth.depthClearValue = materials_.clear_depth();
    auto desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = exact_depth ? 2 : 1;
    desc.colorAttachments = colors;
    desc.depthStencilAttachment = &depth;
    const auto render=local_color ? at1VkEncoderBeginColorInputPass(encoder,&desc) : at1VkEncoderBeginRenderPass(encoder,&desc);
    const auto [x,y,w,h]=pass.scissor;
    if (render && w && h) at1VkRenderPassSetScissorRect(render,x,y,w,h);
    return render;
}

void Painter::record_draws(vulkan_draw_calls::Commands &commands,const RecordingView &view,
                           std::span<const Draw> ordered_draws,bool paired_depth,At1VkDescriptorSet local_input) const {
    const auto *substitutions=view.substitutions;
    const auto material_for=[&](const Draw &draw) {
        return substitutions && draw.material==substitutions->source_material
            ? substitutions->sampled_material : draw.material;
    };
    // State is reset by the pass owner; never carry bindings across passes.
    // A streaming page alone is not identity: its immutable ranges differ.
    for (std::size_t i=0;i<ordered_draws.size();++i) {
        const auto &draw=ordered_draws[i];
        const auto *sprite=&draw.sprite;
        if (substitutions && draw.sprite_index<substitutions->sprites.size()) {
            if (const auto &sample=substitutions->sprites[draw.sprite_index]) sprite=&sample;
        }
        const bool resident=bool(*sprite);
        const bool model=bool(draw.model.vertices);
        if(model) {
            commands.binding(2,draw.model.pose.group.get(),&draw.model.pose.offset);
            commands.vertices(0,draw.model.vertices.get());
        } else if (resident) commands.binding(2,sprite->group.get(),&sprite->offset);
        else commands.vertices(0,view.streams.vertices,view.streams.vertex_offset,
                               std::uint64_t{view.vertex_count}*sizeof(Vertex));
        commands.pipeline(materials_.select(draw.paint,draw.policy,resident,paired_depth,local_input!=nullptr,model));
        const auto material=material_for(draw);
        commands.binding(0,material);
        if (const auto backdrop=local_input ? local_input : draw.backdrop)
            commands.binding(1,backdrop);
        // Each draw has one instance and no instance-rate buffers. Use its
        // firstInstance to carry the material policy and optional sample
        // fraction without uploads or device extensions.
        const auto alpha_test = MaterialPipeline::packed_policy(draw.policy);
        // Validated triangle lists in the same immutable streams. Keep primitive
        // order; never bridge a gap, a clip boundary or a material/snapshot change.
        const auto first=model ? std::uint32_t(draw.model.offset/sizeof(Vertex)) : draw.first;
        auto end = first + draw.count;
        while (!resident && i + 1 < ordered_draws.size()) {
            const auto &next = ordered_draws[i + 1];
            if (next.sprite || next.model.vertices!=draw.model.vertices || material_for(next)!=material || next.paint != draw.paint ||
                next.policy != draw.policy || next.backdrop != draw.backdrop) break;
            if(model) {
                if(next.model.offset!=std::uint64_t(end)*sizeof(Vertex) ||
                   next.model.pose.group!=draw.model.pose.group || next.model.pose.offset!=draw.model.pose.offset)break;
            } else if(next.first!=end)break;
            end += next.count;
            ++i;
        }
        ::at1::vulkan_draw_calls::record();
        commands.draw(end-first,first,draw.instances ? 0u : alpha_test,draw.instances ? draw.instances : 1);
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

} // namespace at1::vulkan_scene
