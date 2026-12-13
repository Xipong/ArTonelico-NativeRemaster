// Headless production rasterer with the effective Viola 8504 CT24/Z16S
// writer descriptor. Small fixture textures/geometry, no retail payload.
#define AT1_NATIVE_AFAIL_HELPERS
#include "native_afail_vulkan.cpp"
#include "ps2/at1_tail_trace.hpp"
#include "render/gpu/scene/internal.hpp"

namespace {
std::string_view requested_field_path="device";
unsigned raw_folds{},raster_folds{},ordered_passes{},gathers{};
unsigned transfer_images{};
bool separate_screen{};
unsigned paired_inputs{};
std::uint64_t restored_seed_bytes{};
void observe_seed_read(const At1VkTexelCopyTextureInfo *sources,unsigned count,const At1VkExtent3D *extent) {
    for(unsigned i=0;i<count;++i)
        if(at1VkTextureGetUsage(sources[i].texture)==(At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst))
            restored_seed_bytes+=std::uint64_t(extent->width)*extent->height*extent->depthOrArrayLayers*4;
}
}
extern "C" At1VkBool __real_at1VkDeviceHasFeature(At1VkDevice,At1VkFeatureName);
extern "C" At1VkBool __wrap_at1VkDeviceHasFeature(At1VkDevice device,At1VkFeatureName feature) {
    return !(separate_screen && feature==At1VkFeatureName_OrderedColorAttachmentRead) &&
        __real_at1VkDeviceHasFeature(device,feature);
}
extern "C" At1VkRenderPass __real_at1VkEncoderBeginColorInputsPass(At1VkEncoder,const At1VkRenderPassDescriptor *,std::uint32_t);
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginColorInputsPass(At1VkEncoder encoder,const At1VkRenderPassDescriptor *pass,std::uint32_t count) {
    paired_inputs+=count==2;
    return __real_at1VkEncoderBeginColorInputsPass(encoder,pass,count);
}
extern "C" At1VkBool __real_at1VkDeviceHasOrderedFragmentInterlock(At1VkDevice);
extern "C" At1VkBool __wrap_at1VkDeviceHasOrderedFragmentInterlock(At1VkDevice device) {
    return requested_field_path=="device" && __real_at1VkDeviceHasOrderedFragmentInterlock(device);
}
extern "C" void __real_at1VkRenderPassDrawWithState(At1VkRenderPass,const At1VkRenderDrawState *,
        std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDrawWithState(At1VkRenderPass pass,const At1VkRenderDrawState *state,
        std::uint32_t vertices,std::uint32_t instances,std::uint32_t first,std::uint32_t base) {
    if (state && state->setPipeline && state->pipeline) {
        const auto &gpu=ps2::renderer::gpu::hw::g_gpu;
        raw_folds+=state->pipeline==gpu.field_fold;
        raster_folds+=state->pipeline==gpu.field_fold_d32;
        ordered_passes+=state->pipeline==gpu.field_ordered;
        gathers+=state->pipeline==gpu.field_gather || state->pipeline==gpu.field_gather_d32;
    }
    __real_at1VkRenderPassDrawWithState(pass,state,vertices,instances,first,base);
}
extern "C" void __real_at1VkEncoderCopyTextureToTexture(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToTexture(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    observe_seed_read(a,1,n);__real_at1VkEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTexturePair(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTexturePair(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    observe_seed_read(a,2,n);__real_at1VkEncoderCopyTexturePair(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTextureTriple(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureTriple(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    observe_seed_read(a,3,n);__real_at1VkEncoderCopyTextureTriple(e,a,b,n);
}
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor *);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice device,const At1VkTextureDescriptor *desc) {
    if(desc->usage==(At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst))++transfer_images;
    return __real_at1VkDeviceCreateTexture(device,desc);
}

namespace ps2::renderer::gpu {
namespace {
constexpr unsigned n=24, initial_raw_z=64, atlas_index=0x8b,atlas_color=0x808e471fu;
// Sample these at fixed texel centers, a horizontal midpoint and the
// center of all four cells. Each channel, including alpha, has its own sum.
constexpr std::array<unsigned,4> varied_texels{atlas_color,0x41fa2367,0xc00bac72,0x20b0f7e8};
constexpr float grid_z=initial_raw_z/16777216.f;
constexpr float authored_z=std::bit_cast<float>(std::bit_cast<unsigned>(grid_z)+1);

void run_field_planner() {
    namespace live=hw::live;
    using Scene=live::OwnedScene;
    using Rect=hw::scene_snapshot_batch::Rect;
    constexpr unsigned count=300;
    std::vector<Scene::Action> actions(count);
    std::vector<std::uint8_t> admitted(count,1);
    // Both limits belong to gather storage. Dense ordered geometry can exceed
    // the old 16/128-shape stacks and the 32 MB sample arena without a split.
    for (const Rect box:{Rect{4,4,8,8},Rect{4,4,1024,1024}}) {
        const std::vector<Rect> sampled(count,box);
        for (const bool transient:{false,true}) {
            const auto ordered=live::local::plan_held_fields(actions,sampled,admitted,transient,true);
            need(ordered.size()==1 && ordered.front().batches.size()==1 &&
                 ordered.front().batches.front().action==0 && ordered.front().batches.front().count==count &&
                 ordered.front().size()==count && ordered.front().pixels==box.area()*count,
                 "a dense contiguous Interlock run must have one depth publication regardless of gather capacity");
            const auto gathered=live::local::plan_held_fields(actions,sampled,admitted,transient,false);
            std::size_t next=0;
            for(const auto &wave:gathered) {
                need(wave.pixels<=hw::field_sample_bytes/8,"portable gather must retain its sample arena bound");
                for(const auto &batch:wave.batches) {
                    need(batch.action==next && batch.count<=unsigned(transient ? hw::field_batch_max : 128),
                         "portable gather must retain source order and bounded fold stacks");
                    next+=batch.count;
                }
            }
            need(next==count,"both Field plans must retain every admitted draw");
        }
    }
    // Interlock has no layer fold to amortize. Short runs still replace their
    // per-primitive destination snapshots with one ordered pass/publication.
    for(unsigned length=1;length<=3;++length) {
        const std::vector<Rect> sampled(length,Rect{4,4,8,8});
        for(const bool transient:{false,true}) {
            const auto ordered=live::local::plan_held_fields(std::span(actions).first(length),sampled,
                std::span(admitted).first(length),transient,true);
            need(ordered.size()==1 && ordered.front().batches.size()==1 &&
                 ordered.front().batches.front().count==length,
                 "one to three admitted Field draws must use direct ordered composition");
            need(live::local::plan_held_fields(std::span(actions).first(length),sampled,
                std::span(admitted).first(length),transient,false).empty(),
                 "short portable runs must retain the existing snapshot path");
        }
    }
    // A disconnected screen region has no per-layer fold cost. Two distant
    // overlapping stacks share one ordered pass and publish two tight boxes.
    {
        std::vector<Rect> sampled(count);
        for(unsigned i=0;i<count;++i)sampled[i]={4u+4096u*(i&1u),4,8,8};
        const auto ordered=live::local::plan_held_fields(actions,sampled,admitted,false,true);
        need(ordered.size()==1 && ordered.front().batches.front().count==count,
             "distant Field clusters must share the ordered pass without a fold-stack density limit");
        hw::scene_snapshot_batch::DisjointRects publication;
        const auto &batch=ordered.front().batches.front();
        for(auto box:std::span(sampled).subspan(batch.raster,batch.count))publication.include(box);
        need(publication.parts().size()==2 && publication.area()==128 && publication.bounds().area()>publication.area(),
             "disconnected Field clusters must keep the untouched gap out of depth publication");
    }
    actions.clear();
    std::vector<Rect> sampled;
    admitted.clear();
    std::vector<std::pair<std::size_t,std::size_t>> runs;
    const auto append=[&](unsigned length) {
        runs.emplace_back(actions.size(),length);
        actions.insert(actions.end(),length,Scene::Draw{});
        sampled.insert(sampled.end(),length,Rect{4,4,8,8});
        admitted.insert(admitted.end(),length,1);
    };
    append(140);
    actions.emplace_back(Scene::Copy{Rect{4,4,8,8}});
    append(172);
    actions.emplace_back(Scene::World{nullptr});
    append(17);
    actions.emplace_back(Scene::Draw{});
    sampled.emplace_back(Rect{4,4,8,8});
    admitted.push_back(0);
    append(19);
    for(const bool transient:{false,true}) {
        const auto ordered=live::local::plan_held_fields(actions,sampled,admitted,transient,true);
        need(ordered.size()==runs.size(),"observation, World and unadmitted draws must close an Interlock run");
        for(std::size_t i=0;i<runs.size();++i) {
            need(ordered[i].batches.size()==1 && ordered[i].batches.front().action==runs[i].first &&
                 ordered[i].batches.front().count==runs[i].second,
                 "Interlock planning must preserve every command boundary and source ordinal");
        }
    }
    // Padding between marks is allowed only if overlaps in this run
    // already paid for it. Keep the final disjoint draw in source order.
    {
        std::vector<Scene::Action> edits(10);
        std::vector<Rect> marks{{0,0,8,8}};
        for(unsigned i=0;i<8;++i)marks.push_back({i*10,0,8,8});
        marks.push_back({248,120,8,8});
        std::vector<std::uint8_t> supported(edits.size(),1);
        const auto padded=live::local::plan_held_fields(edits,marks,supported,false,true);
        need(padded.size()==1 && padded[0].size()==marks.size() && padded[0].pixels==640,
             "one overlapping mark pays for a short gap without a second publication");
        const auto &batch=padded[0].batches.front();
        need(batch.raster==0 && batch.action==0 && batch.count==marks.size(),
             "compaction must preserve the authored draw coordinates and order");
    }
    // A long sparse tape keeps up to eight disjoint regions in each ordered
    // pass. With no overlap to pay for padding the ninth starts a new pass.
    actions.assign(65536,Scene::Draw{});
    admitted.assign(actions.size(),1);
    sampled.clear();sampled.reserve(actions.size());
    for(unsigned i=0;i<actions.size();++i)sampled.push_back({16*i,4,8,8});
    const auto sparse=live::local::plan_held_fields(actions,sampled,admitted,false,true);
    constexpr auto capacity=hw::scene_snapshot_batch::DisjointRects::capacity;
    need(sparse.size()==actions.size()/capacity,
         "sparse Interlock draws must share a bounded publication without suffix rescanning");
    std::size_t next=0;
    for(const auto &wave:sparse) {
        need(wave.batches.size()==1 && wave.batches.front().action==next &&
             wave.batches.front().count==capacity && wave.size()==capacity,
             "sparse region capacity must split only between consecutive Field draws");
        hw::scene_snapshot_batch::DisjointRects publication;
        const auto &batch=wave.batches.front();
        for(auto box:std::span(sampled).subspan(batch.raster,batch.count))publication.include(box);
        need(publication.parts().size()==capacity && publication.area()==wave.pixels &&
             publication.bounds().area()>publication.area(),
             "sparse Field publication must cover only the admitted boxes, preserving gaps");
        next+=capacity;
    }
    need(next==actions.size(),"sparse Interlock planning must retain every draw in original order");
    std::puts("PASS Field planner: short, dense and sparse Interlock runs, bounded publication regions, portable gather and observation/material boundaries without a GPU.");
}

void run_regional_depth_export() {
    namespace live=hw::live;
    using Rect=hw::scene_snapshot_batch::Rect;
    need(init(nullptr) && g_scale==1,"headless depth export initialization");
    ps2::tail_trace::source_frame=1;
    live::SceneDepth owner;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={w,h,1};
    desc.format=At1VkTextureFormat_Depth32Float;
    desc.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding;
    owner.texture=at1VkDeviceCreateTexture(g_device,&desc);
    desc.format=At1VkTextureFormat_R32Uint;
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_StorageBinding|At1VkTextureUsage_CopySrc;
    owner.integer=at1VkDeviceCreateTexture(g_device,&desc);
    const auto encoder=at1VkBeginEncoding(g_device);
    need(owner.texture && owner.integer && encoder,"allocate depth export witness");
    const vulkan_test::Readback raw(g_device,3*w*h*sizeof(unsigned));
    constexpr Rect full{0,0,w,h},center{16,8,16,16},neighbor{24,8,16,16},change{20,12,4,4};
    const auto paint=[&](Rect area,unsigned z,bool both) {
        auto exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        exact.view=owner.integer;exact.loadOp=At1VkLoadOp_Clear;exact.storeOp=At1VkStoreOp_Store;
        exact.clearValue.r=initial_raw_z;
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=owner.texture;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
        depth.depthClearValue=float(z)/16777216.f;
        auto pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount=both;pass.colorAttachments=both ? &exact : nullptr;
        pass.depthStencilAttachment=&depth;
        pass.renderArea[0]=area.x;pass.renderArea[1]=area.y;pass.renderArea[2]=area.w;pass.renderArea[3]=area.h;
        const auto opened=at1VkEncoderBeginRenderPass(encoder,&pass);
        need(opened,"record a depth change");
        at1VkRenderPassEnd(opened);
    };
    const auto capture=[&](unsigned index) {
        copy_to_buffer(encoder,owner.integer,raw.get(),{w,h,1},{std::uint64_t(index)*w*h*sizeof(unsigned),w*sizeof(unsigned),h});
    };
    paint(full,initial_raw_z,true);
    owner.native_clear();
    paint(full,2*initial_raw_z,false);
    owner.mark_native_depth_write(0xffffu,true);
    owner.ensure_integer(encoder,w,h,nullptr,center);
    need(!owner.integer_pending_in(center) && owner.integer_pending_in(neighbor),
         "a repeated read sees reconciled depth, and a wider read still needs export");
    capture(0);
    owner.ensure_integer(encoder,w,h,nullptr,center);
    owner.ensure_integer(encoder,w,h,nullptr,neighbor);
    paint(change,3*initial_raw_z,false);
    owner.mark_native_depth_write(0xffffu,true,change);
    need(owner.integer_pending_in(change) && !owner.integer_pending_in(neighbor),
         "a new D32 write invalidates only its affected region");
    owner.ensure_integer(encoder,w,h,nullptr,change);
    capture(1);
    owner.ensure_integer(encoder,w,h);
    need(!owner.integer_pending(),"full observation reconciles the remaining raw plane");
    capture(2);
    const auto producing=submit_replay(encoder,"submit regional depth export witness");
    std::array<unsigned,3*w*h> result{};
    need(raw.read(sizeof result,result.data(),producing),"read regional depth export witness");
    const auto includes=[](Rect area,unsigned x,unsigned y) {
        return x>=area.x && x<area.x+area.w && y>=area.y && y<area.y+area.h;
    };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto at=y*w+x;
        const bool changed=includes(change,x,y);
        need(result[at]==initial_raw_z*(includes(center,x,y) ? 2 : 1),"the first export touches only its region");
        const auto exported=includes(center,x,y) || includes(neighbor,x,y);
        const auto value=changed ? 3 : exported ? 2 : 1;
        need(result[w*h+at]==initial_raw_z*value,"overlapping reads and rewrites preserve the unrequested raw pixels");
        need(result[2*w*h+at]==initial_raw_z*(changed ? 3 : 2),"the final raw plane matches D32 everywhere");
    }
    std::puts("PASS regional depth export: one central read exports 256 of 3072 texels, repeated reads reuse it, and later writes preserve exact raw depth.");
}

struct Ink { unsigned r,g,b,a,z; };
Ink ink(unsigned i) {
    constexpr unsigned alpha[]{31,63,64,98,128,170,0,255};
    return {128,i%2 ? 78u : 128u,i%2 ? 120u : 64u,alpha[i%8],(i%5==3 ? 58u : 64u+i%4)};
}

void run_field(const char *output,std::string_view route,bool sparse,bool varied,bool battle,bool cells) {
    separate_screen=(battle || cells) && route=="separate";
    need(init(nullptr) && g_scale==1,"headless field initialization");
    hw::scene_extent(w,h,w,h);
    seed_native_planes(PSMCT24,battle ? PSMZ16 : PSMZ16S,[](unsigned){return initial_raw_z;});
    auto state0=state(0,PSMCT24);
    state0.ctx[0].zbuf=battle ? 0x02000000u : 0x0a000000u;
    state0.ctx[0].test=0x30000u;
    state0.prim=3;
    std::array<Vertex,3> seed{};
    seed[0].x=48*16; seed[0].y=32*16;
    seed[1].x=56*16; seed[1].y=32*16;
    seed[2].x=48*16; seed[2].y=36*16;
    for (auto &p:seed) {p.z=initial_raw_z;p.q=1;p.a=128;}
    queue_vertices(state0,seed,0);
    const auto target=hw::scene_attachment();
    need(target.generation && target.depth,"field target opened");
    hw::scene_position(1);
    auto owner=std::make_shared<At1VkTexture>(target.depth);
    need(hw::scene_append(target.generation,owner,+[](At1VkEncoder enc,std::span<const void *const> work) noexcept {
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=*static_cast<const At1VkTexture *>(work.front());
        depth.depthLoadOp=At1VkLoadOp_Clear; depth.depthStoreOp=At1VkStoreOp_Store;
        depth.depthClearValue=authored_z;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT; desc.depthStencilAttachment=&depth;
        auto pass=at1VkEncoderBeginRenderPass(enc,&desc);
        at1VkRenderPassEnd(pass);
    },hw::SceneDepthAccess::may_write),"off-grid authored depth invalidation");

    auto draw_state=state0;
    draw_state.prim=0x173u;
    draw_state.texa=1u<<15;
    draw_state.fogcol=0x005f9182u;
    auto &c=draw_state.ctx[0];
    c.tex0=(1ull<<14) | (std::uint64_t(PSMT8H)<<20) |
        (1ull<<26) | (1ull<<30) | (1ull<<34);
    c.tex1=1u<<5;
    c.alpha=0x44u | (128ull<<32);
    c.test=0x50000u | (1u<<12) | (64u<<4) | (5u<<1) | 1u;
    constexpr std::uint64_t image_id=at1_tim2_transfer::kNativeSourceBit|0xf51001u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0xf51002u;
    std::array<std::uint8_t,4> indices{};
    std::array<std::uint32_t,256> entries{};
    for(unsigned i=0;i<indices.size();++i) {
        indices[i]=atlas_index+i;
        entries[indices[i]]=varied ? varied_texels[i] : atlas_color;
    }
    publish_image({{image_id,0,0},2,2,PSMT8H,indices});
    publish_image({{palette_id,0,0},256,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    const scene_source::PaletteSource palette{{palette_id,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
    auto setup=compiled_material(draw_state,draw_state.prim).setup;
    const auto image=bind_native_image(setup.data(),0,{image_id,0,0},palette);
    need(bool(image),"field owns indexed image and palette");
    const auto aref=[varied](unsigned i) {
        constexpr unsigned refs[]{0,64,255,96,128,170,0,255};
        return varied ? refs[i%8] : 64u;
    };
    const auto textured=[varied](unsigned i) { return !varied || i%2==0; };
    if (sparse) {
        draw_state.prim=3u|64u; // untextured destination-dependent alpha blend
        c.alpha=0x64u | (64ull<<32);
        c.test=0x50000u;
        for (unsigned i=0;i<7;++i) {
            const unsigned x=i<2 ? 4u : 44u, y=4u, edge=8u;
            auto vertices=i&1 ? std::array{std::pair{x+edge,y+edge},std::pair{x,y+edge},std::pair{x+edge,y}}
                                    : std::array{std::pair{x,y},std::pair{x+edge,y},std::pair{x,y+edge}};
            // This slanted pair shares a diagonal through sample centers.
            // Opposite winding must not change edge ownership. The last
            // triangle covers the first again and must observe its blend.
            if (i>=4) vertices={std::pair{15u,5u},std::pair{31u,21u},
                i==5 ? std::pair{15u,18u} : std::pair{30u,4u}};
            std::array<Vertex,3> v{};
            for (unsigned j=0;j<v.size();++j) {
                v[j].x=vertices[j].first*16; v[j].y=vertices[j].second*16;
                v[j].z=initial_raw_z+i+1; v[j].q=1;
                v[j].r=121u+i*21u; v[j].g=42u+i*29u; v[j].b=84u+i*11u; v[j].a=128;
            }
            // Distinct timeline frontiers produce the independent serial
            // control. Co-located frontiers can combine exact shared edges.
            queue_vertices(draw_state,v,route=="separate" ? i+2 : 2);
        }
    } else for (unsigned i=0;i<n;++i) {
        c.clamp=i&1 ? 6 : 5;
        draw_state.prim=textured(i) ? 0x173u : 0x43u;
        const auto filter=varied ? (i/2)%4 : 0u;
        if (varied && textured(i)) {
            if (filter&1u) draw_state.prim&=~0x100u; // STQ with Q=2
            c.tex1=filter>=2 ? 1u<<5 : 0;
            if (filter==3) c.tex0&=~(1ull<<34);
            else c.tex0|=1ull<<34;
        }
        // Interleave flat textured, GREATER and sloping untextured
        // writers across the independent D32 and raw integer backdrop.
        const bool greater=(battle || cells) && i%4==0;
        c.test=(greater ? 0x70000u : 0x50000u) | (1u<<12) | (aref(i)<<4) | (5u<<1) | 1u;
        auto s=ink(i);
        if (varied && i==0) { s.a=0; s.z=82; } // first pixel requires a zero-alpha depth write
        const auto left=i==0 ? 2u : 4u;
        std::array<Vertex,3> v{};
        for (unsigned j=0;j<v.size();++j) {
            v[j].x=16*(left+(j==1 ? 16 : 0)); v[j].y=16*(4+(j==2 ? 16 : 0));
            v[j].z=s.z+(j==1 && !(battle && textured(i)) ? 16 : 0); v[j].u=v[j].v=8; v[j].q=1;
            if (varied && textured(i)) {
                constexpr std::array<unsigned,4> u{8,24,16,16},vcoord{8,8,16,8};
                v[j].u=u[filter]; v[j].v=vcoord[filter]; v[j].q=2;
                v[j].s=float(v[j].u)/16.f; v[j].t=float(v[j].v)/16.f;
            }
            v[j].r=s.r; v[j].g=s.g; v[j].b=s.b; v[j].a=s.a; v[j].f=255;
        }
        const auto texture=textured(i) ? image : owned_image::TextureLease{};
        const auto position=route=="separate" ? i+2 : 2;
        if (cells) {
            // The producer sees an actual GS sprite, not an arbitrary
            // six-vertex list. The centre lies on the shared diagonal.
            draw_state.prim=(draw_state.prim&~7u)|6u;
            auto corners=std::array{v[0],v[2]};
            corners[1].x=(left+16)*16;
            corners[1].z=s.z;
            queue_vertices(draw_state,corners,position,texture);
        } else queue_vertices(draw_state,v,position,texture);
    }
    hw::scene_prepare();
    ps2::tail_trace::source_frame=1;
    auto enc=at1VkBeginEncoding(g_device);
    hw::scene_encode(enc,1);
    namespace live=hw::live;
    auto &source=*live::SC.target().gen;
    live::LOp opening{};
    opening.g=&source;opening.after=1;opening.picture=1;opening.picture_layout=700;
    opening.motion_epoch=live::LV.motion_epoch;
    source.motion_clean_color=source.depth_owner->motion_clean_z={opening.motion_epoch,opening.picture_layout};
    live::motion_prefix_before_draw(enc,opening);
    need(source.motion && source.motion->seed,"capture field prefix before its first draw");
    for(auto &op:live::LV.ops)if(op.after>1) {
        op.picture=opening.picture;op.picture_layout=opening.picture_layout;op.motion_epoch=opening.motion_epoch;
    }
    if (requested_field_path=="raw")source.depth_owner->ensure_integer(enc,w,h,source.depth);
    hw::scene_encode(enc,~0u);
    need(bool(source.motion),"retain the ordered field tape");
    const auto retained=source.motion;
    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    const vulkan_test::Readback buf(g_device,bytes*plane_count);
    copy_native_planes(enc,buf.get());
    const auto commands=at1VkEncoderFinish(enc);
    const auto producing=at1VkSubmit(g_device,1,&commands); hw::scene_submitted();
    at1VkCommandBufferRelease(commands); at1VkEncoderRelease(enc);
    std::array<unsigned,3*w*h> actual{};
    need(buf.read(sizeof actual,actual.data(),producing),"field three-plane readback");
    if (sparse) {
        need(actual[5*w+5]!=background(5,5) && actual[5*w+45]!=background(45,5) &&
             actual[5*w+33]==background(33,5),"sparse draw coverage");
    } else {
        for (auto x:{2u,8u,17u}) {
            constexpr unsigned y=5;
            unsigned color=background(x,y),z=initial_raw_z;
            float fz=authored_z;
            for (unsigned i=0;i<n;++i) {
                auto s=ink(i);
                if (varied && i==0) { s.a=0; s.z=82; }
                const auto left=i==0 ? 2u : 4u;
                if (x<left || (cells ? x>=left+16 : (2*(x-left)+1)+(2*(y-4)+1)>=32)) continue;
                const auto source_z=s.z+(cells || (battle && textured(i)) ? 0u : x-left);
                if (source_z<z || ((battle || cells) && i%4==0 && source_z==z)) continue;
                const auto filter=varied ? (i/2)%4 : 0u;
                const auto sample=[&](unsigned shift) {
                    const auto channel=[&](unsigned i){return (varied_texels[i]>>shift)&255u;};
                    switch (filter) {
                    case 0: return channel(0);
                    case 1: return channel(1);
                    case 2: return (channel(0)+channel(1)+channel(2)+channel(3)+2)/4;
                    default: return (channel(0)+channel(1)+1)/2;
                    }
                };
                const auto alpha=textured(i) && filter!=3 ? std::min(255u,sample(24)*s.a/128) : s.a;
                const unsigned mul[]{s.r,s.g,s.b};
                for (unsigned c=0;c<3;++c) {
                    const auto shift=c*8;
                    const int src=textured(i) ? int(std::min(255u,sample(shift)*mul[c]/128)*255/256) : int(mul[c]);
                    const int dst=(color>>shift)&255u;
                    const auto out=std::clamp(dst+(((src-dst)*int(alpha))>>7),0,255);
                    color=(color&~(255u<<shift)) | (unsigned(out)<<shift);
                }
                if (alpha>=aref(i)) {z=source_z; fz=float(z)/16777216.f;}
            }
            const auto at=y*w+x;
            const std::array expected{color,z,std::bit_cast<unsigned>(fz)};
            for (unsigned k=0;k<3;++k) if (actual[k*w*h+at]!=expected[k]) {
                std::cerr<<"x="<<x<<" plane="<<k<<" expected="<<std::hex<<expected[k]<<" actual="<<actual[k*w*h+at]<<'\n';
                throw std::runtime_error("field exact integer/float oracle mismatch");
            }
        }
    }
    {
        auto replay=live::make_gen(w,h,w,h);
        const auto target=::at1::vulkan_scene::VisualTarget::retain({700,w,h},701,replay->color,replay->depth,0xffffffu);
        need(bool(target),"retain field replay destination");
        auto mixed=std::make_shared<live::OwnedScene>(*retained);
        // A timed invisible canvas follows the static terrain. It may become
        // visible independently, so a captured prefix must stop before it.
        mixed->actions.emplace_back(live::OwnedScene::Canvas{});
        mixed->geometry_current=false;
        auto preparation=at1VkBeginEncoding(g_device);
        mixed->prepare_source();
        submit_replay(preparation);
        {
            // The action plan must be rebuilt when a later visibility owner
            // enters the composition. None of the four frozen Screen/Field
            // storage ranges have changed. Exercise more distinct rosters
            // than the recent-geometry window and read back the final one.
            const auto baseline=mixed->geometry;
            need(baseline && baseline->vertices && baseline->setups && baseline->view,
                 "mixed scene has immutable raster GPU operands");
            if (route=="grouped" && !sparse && !varied)
                need(hw::g_gpu.field_ordered ? !baseline->metadata && !hw::g_gpu.field_samples : bool(baseline->metadata),
                     "only gathered terrain allocates Field records");
            for (unsigned count=1;count<=8;++count) {
                auto roster=std::make_shared<live::OwnedScene>(*mixed);
                roster->actions.emplace_back(live::OwnedScene::Canvas{});
                roster->geometry_current=false;
                roster->prepare_source();
                need(roster->geometry!=mixed->geometry &&
                     roster->geometry->vertices==baseline->vertices &&
                     roster->geometry->setups==baseline->setups &&
                     roster->geometry->view==baseline->view &&
                     roster->geometry->metadata==baseline->metadata,
                     "changing the action roster must not reconstruct unchanged Screen or Field uploads");
                mixed=std::move(roster);
            }
        }
        live::OwnedScene::RasterStats stats;
        const auto read_sample=[&](std::int64_t time,const live::OwnedScene *prior=nullptr) {
            auto sample=at1VkBeginEncoding(g_device);
            if (sparse) {
                stats={};
                need(mixed->record(time,sample,*target,nullptr,{},prior,nullptr,&stats),"record sparse Screen sample");
            } else {
                need(prior ? mixed->record_over(*prior,time,sample,*target) :
                             mixed->record_at(time,sample,*target),"record native field sample");
            }
            const vulkan_test::Readback buffer(g_device,sizeof actual);
            auto &depth=*live::visual_target_planes(*target)->depth_owner;
            depth.ensure_integer(sample,w,h,target->views().depth);
            copy_planes(sample,buffer.get(),std::array{target->color(),depth.integer,target->depth()},w,h,2);
            live::flush_world_parameters();
            auto command=at1VkEncoderFinish(sample);
            const auto producing=command ? at1VkSubmit(g_device,1,&command) : 0;
            need(producing,"submit native field sample");
            mixed->recording_submitted(*target);
            at1VkCommandBufferRelease(command);at1VkEncoderRelease(sample);
            std::array<unsigned,3*w*h> sampled{};
            need(buffer.read(sizeof sampled,sampled.data(),producing),"read native field sample");
            return sampled;
        };
        for(unsigned quarter=1;quarter<=3;++quarter) {
            if(quarter==2) {
                // A capture in an abandoned encoder must never authorize a
                // later restore. Retry immediately at the same timestamp.
                auto dropped=at1VkBeginEncoding(g_device);
                need(mixed->record_at(8'000'000,dropped,*target),"record abandoned terrain sample");
                at1VkEncoderRelease(dropped);
            }
            need(read_sample(std::int64_t(quarter)*4'000'000)==actual,
                 "retained field changed exact RGBA8/R32Uint/Depth32Float");
            if (sparse && route=="grouped" && stats.copies[1]) {
                need(stats.snapshot_shapes==6,
                     "the slanted pair shares a snapshot but its overlapping successor must split");
            }
        }
        // Keep every draw and material, but replace the original off-grid
        // backdrop with a transparent clear. The uncovered corner observes
        // all three new planes and rules out restoring the old terrain.
        const auto original_seed=std::exchange(mixed->seed,{});
        const auto original_clear=mixed->clear;
        mixed->clear={};
        const auto replaced=read_sample(12'000'000);
        need(replaced[0]==0 && replaced[w*h]==0 && replaced[2*w*h]==0,
             "changing the scene seed must invalidate the cached terrain");
        need(read_sample(16'000'000)==replaced && read_sample(20'000'000)==replaced,
             "replayed terrain must preserve both its footprint and the surrounding clear");
        if (route=="grouped" && !sparse && !varied) {
            // The terrain is stationary on three different backgrounds. Verify
            // each complete image and compare actual Vulkan pass counts on cold
            // and repeated samples, even across a discarded capture.
            const std::array<std::uint8_t,4> dark{},red{255,0,0,255},blue{0,0,255,255};
            const auto observed=[&](auto clear,unsigned &work) {
                mixed->clear=clear;
                const auto before=render_passes;
                auto result=read_sample(20'000'000);
                work=render_passes-before;
                return result;
            };
            unsigned cold{},hot{};
            const auto on_red=observed(red,cold);
            need(on_red[0]==0xff0000ffu && on_red!=replaced,"first red backdrop must reach every consumer");
            auto dropped=at1VkBeginEncoding(g_device);
            need(mixed->record_at(20'000'000,dropped,*target),"record alternate terrain before cancellation");
            at1VkEncoderRelease(dropped);
            need(observed(dark,hot)==replaced && hot<cold,"cancelled red capture must preserve the hot dark backdrop");
            need(observed(red,hot)==on_red,"retry red capture after cancellation");
            const auto on_blue=observed(blue,cold);
            need(on_blue[0]==0xffff0000u && on_blue!=on_red,"third backdrop must be an independent image");
            need(observed(red,hot)==on_red && hot<cold,"second complete backdrop must stay warm");
            need(observed(blue,hot)==on_blue,"capture the third backdrop after its repeat");
            need(observed(dark,hot)==replaced && hot<cold,"first backdrop must survive the third publication");
            const auto dark_hot=hot;
            need(observed(blue,hot)==on_blue && hot<cold,"third cached backdrop must preserve all three planes");

            // This captured input has arbitrary pixels across the whole target.
            // Its three full planes consume the entire terrain storage budget.
            mixed->seed=original_seed;
            need(observed(original_clear,cold)==actual && observed(original_clear,cold)==actual,
                 "full seeded terrain must reproduce its independent three-plane oracle");
            need(observed(original_clear,hot)==actual && hot<cold,"the full seeded terrain must be reusable");
            mixed->seed.reset();
            need(observed(dark,cold)==replaced && cold>dark_hot,"full-sized terrain must evict the old patch");
            // Re-acquire one feedback pool allocation after its previous scene
            // releases it. The allocation and all image handles can stay the
            // same while a later producer replaces its color at the same time.
            auto pooled=std::make_shared<live::OwnedScene::Seed>();
            const auto replace_pooled_color=[&](unsigned color) {
                need(pooled.use_count()==1,"feedback seed can be overwritten only after its readers release it");
                const At1VkExtent3D size{w,h,1};
                need(pooled->prepare(g_device,size,{live::SeedDepthValue{0,true},false}),"prepare pooled feedback image");
                pooled->exact_float_view=pooled->z16_range=pooled->z24_range=true;
                auto dst=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=pooled->color;
                At1VkTexelCopyBufferLayout rows{};rows.bytesPerRow=w*4;rows.rowsPerImage=h;
                std::array<unsigned,w*h> rgba{};rgba.fill(color);
                at1VkUploadTexture(g_device,&dst,rgba.data(),sizeof rgba,&rows,&size);
            };
            replace_pooled_color(0xff221168u);
            mixed->seed=pooled;
            const auto orange=observed(dark,cold);
            need(orange[0]==0xff221168u && observed(dark,cold)==orange && observed(dark,hot)==orange && hot<cold,
                 "first version of pooled feedback must become reusable");
            mixed->seed.reset();
            need(observed(std::array<std::uint8_t,4>{0,255,0,255},cold)[0]==0xff00ff00u,"release old feedback readers");
            replace_pooled_color(0xffab7981u);
            mixed->seed=pooled;
            const auto replacement=observed(dark,cold);
            need(replacement[0]==0xffab7981u && replacement!=orange,"overwritten pooled feedback pixels must invalidate terrain");
            // Begin a new display history. Only a submitted restore or proven
            // second observation can admit another unseen backdrop immediately.
            mixed->seed.reset();
            live::LV.replay_scratch.prefixes={};
            const auto discard=[&](auto clear) {
                mixed->clear=clear;
                auto abandoned=at1VkBeginEncoding(g_device);
                need(mixed->record_at(20'000'000,abandoned,*target),"record terrain before dropping its encoder");
                at1VkEncoderRelease(abandoned);
            };
            auto before=transfer_images;
            discard(blue);
            need(transfer_images-before==3,"first clipped terrain may capture three spare images");
            before=transfer_images;
            need(observed(red,cold)==on_red && transfer_images-before==3,
                 "dropped capture must allow the first successful small terrain capture");
            discard(red);
            before=transfer_images;
            need(observed(blue,hot)==on_blue && transfer_images==before && hot==cold,
                 "dropped restore cannot admit new terrain");
            need(observed(red,hot)==on_red && hot<cold,"one submitted capture must suffice for a clipped terrain hit");
            need(observed(dark,cold)==replaced && transfer_images-before==3,
                 "successful restore must admit one new clipped terrain");
            before=transfer_images;
            for(std::uint8_t shade=1;shade<=8;++shade) {
                const std::array<std::uint8_t,4> clear{shade,0,0,255};
                need(observed(clear,cold)[0]==(0xff000000u|shade),"unique background must reach the output");
                need(observed(red,hot)==on_red && hot<cold,"old warm backdrop must stay usable");
            }
            need(transfer_images==before,"unique publications interleaved with old hot hits must allocate no more terrain images");

            live::LV.replay_scratch.prefixes={};
            const auto stationary=mixed->geometry;
            const auto vertices=mixed->held_vertices;
            const auto place=[&](unsigned offset) {
                const auto prior=mixed->geometry;
                mixed->held_vertices=vertices;
                for(auto &v:mixed->held_vertices)v.x+=float(offset);
                mixed->geometry_current=false;
                auto encoder=at1VkBeginEncoding(g_device);
                mixed->prepare_source();
                if (prior!=mixed->geometry) {
                    need(prior->vertices!=mixed->geometry->vertices,
                         "different raster vertex bytes must not alias their old upload");
                    need(prior->setups==mixed->geometry->setups && prior->view==mixed->geometry->view,
                         "moving vertices must not invalidate unchanged setup and viewport buffers");
                }
                submit_replay(encoder,"submit translated terrain geometry");
            };
            need(observed(red,cold)==on_red && observed(red,hot)==on_red && hot<cold,
                 "keep the original terrain warm across geometry changes");
            std::array<unsigned,3*w*h> last_position;
            for(unsigned x=1;x<=6;++x) {
                place(x);
                before=transfer_images;
                const auto moved=observed(red,cold);
                need(moved!=on_red && observed(red,hot)==moved && hot<cold && transfer_images-before==3,
                     "expired terrain must leave room for a new patch on its first visit");
                last_position=moved;
                place(0);
                need(mixed->geometry==stationary && observed(red,hot)==on_red && hot<cold,
                     "returning to live terrain must retain its three original planes");
            }
            place(6);
            before=transfer_images;
            need(observed(red,hot)==last_position && hot<cold && transfer_images==before,
                 "republishing identical retired terrain must restore its three exact planes");
            place(0);
            before=transfer_images;
            for(unsigned x=1;x<=6;++x) {
                place(x);
                need(observed(blue,cold)!=on_blue,"new positions must reach all three planes");
                place(0);
                need(observed(red,hot)==on_red && hot<cold,"live terrain must outlast unobserved positions");
            }
            need(transfer_images-before==3,"expiring unobserved terrain must not renew its capture allowance");

            // A completed target already contains the immutable terrain
            // outside the old suffix. Move a real subsequent writer across
            // the patch boundary, then remove it. Compare all three planes
            // with independently full recordings and measure actual copies.
            live::LV.replay_scratch.prefixes={};
            mixed->clear=red;
            const auto background=mixed;
            const auto overlay=[&](float shift) {
                auto composition=std::make_shared<live::OwnedScene>(*background);
                const auto source=std::ranges::find_if(background->actions,[](const auto &action) {
                    const auto *draw=std::get_if<live::OwnedScene::Draw>(&action);
                    return draw && draw->destination && draw->run.shapes==1 && draw->run.vertices==3;
                });
                need(source!=background->actions.end(),"a retained triangle can act as a later framebuffer writer");
                auto draw=std::get<live::OwnedScene::Draw>(*source);
                const auto vertices=std::span(background->held_vertices).subspan(draw.run.first_vertex,draw.run.vertices);
                draw.run.first_vertex=static_cast<unsigned>(composition->held_vertices.size());
                for(auto v:vertices) {v.x+=shift;composition->held_vertices.push_back(v);}
                composition->actions.emplace_back(std::move(draw));
                composition->geometry_current=false;
                return composition;
            };
            const auto outside=overlay(28),overlap=overlay(12);
            const auto terrain=read_sample(20'000'000);
            need(terrain==on_red,"independent static terrain reference");
            mixed=outside;
            const auto outside_pixels=read_sample(20'000'000);
            mixed=overlap;
            const auto full_begin=restored_seed_bytes;
            const auto overlap_pixels=read_sample(20'000'000);
            const auto full_bytes=restored_seed_bytes-full_begin;
            need(outside_pixels!=terrain && overlap_pixels!=terrain && outside_pixels!=overlap_pixels,
                 "moving real suffix writers must affect the independently recorded planes");
            need(full_bytes,"a live terrain prefix must remain reusable after geometry history churn");
            mixed=outside;
            need(read_sample(20'000'000)==outside_pixels,"prepare completed outside writer");
            const auto *receipt=outside->paint_for(*target);
            need(receipt && !receipt->room.background.expired() && receipt->room.suffix.area(),
                 "submitted field capture and previous writer footprint must own the output");
            mixed=overlap;
            const auto repair_begin=restored_seed_bytes;
            need(read_sample(20'000'000,outside.get())==overlap_pixels,
                 "repair outside the terrain patch before painting the overlapping writer");
            need(restored_seed_bytes-repair_begin<full_bytes,"bounded repair must copy fewer actual seed bytes");
            mixed=background;
            const auto intersect_begin=restored_seed_bytes;
            need(read_sample(20'000'000,overlap.get())==terrain,
                 "removing a writer crossing the patch boundary restores color and both depth planes");
            const auto intersect_bytes=restored_seed_bytes-intersect_begin;
            need(intersect_bytes && intersect_bytes<full_bytes,"copy only the dirty intersection with the captured patch");
            mixed=outside;
            const auto clean_begin=restored_seed_bytes;
            need(read_sample(20'000'000,background.get())==outside_pixels && restored_seed_bytes==clean_begin,
                 "a clean completed background requires no seed copies before adding a writer");
        }
        std::cout<<"PASS retained field: three visual timestamps match the original color/depth.\n";
    }
    if (route=="grouped" && !sparse && !varied) {
        if (hw::g_gpu.field_ordered) {
            need(ordered_passes && !gathers && !raw_folds && !raster_folds,
                 "ordered Field writes its three planes without gather or resolve passes");
        } else {
            need(!ordered_passes && gathers && raw_folds+raster_folds>=gathers,
                 "portable Field pairs every gather with at least one ordered fold");
            if (requested_field_path=="raster")need(raster_folds,"exercise an immediate D32 gather and fold");
            if (requested_field_path=="raw")need(raw_folds,"exercise the paired R32 fold");
        }
        std::printf("FIELD_PIPELINES ordered=%u gathers=%u raw_folds=%u raster_folds=%u\n",
                    ordered_passes,gathers,raw_folds,raster_folds);
    }
    if ((battle || cells) && hw::g_gpu.screen_pair_layout) need(paired_inputs,"ordered Screen pair exercised");
    if ((battle || cells) && separate_screen) need(!paired_inputs,"separate Screen reads retained");
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()),sizeof actual); file.close();
    need(bool(file),"field independent plane output");
    std::cout<<"PASS native field "<<(sparse ? "sparse disjoint draw bounds" :
        varied ? "variable AREF and source shading" : "owned indexed source")
        <<": RGBA8, R32Uint and Depth32Float output; route="<<route<<'\n';
}
}
}

int main(int argc,char **argv) try {
    if (argc==2 && std::string_view(argv[1])=="planner") {
        ps2::renderer::gpu::run_field_planner();
        return 0;
    }
    struct RendererLifetime { ~RendererLifetime() { ps2::renderer::gpu::shutdown(); } } renderer_lifetime;
    if (argc==2 && std::string_view(argv[1])=="regional-depth") {
        ps2::renderer::gpu::run_regional_depth_export();
        return 0;
    }
    if (argc<4 || argc>5)throw std::runtime_error("usage: native-field OUTPUT grouped|separate textured|sparse|varied|battle|cells [raw|raster]");
    if (argc==5) {
        requested_field_path=argv[4];
        if (requested_field_path!="raw" && requested_field_path!="raster")throw std::runtime_error("invalid Field depth source");
    }
    if(std::string_view(argv[2])!="grouped" && std::string_view(argv[2])!="separate")throw std::runtime_error("invalid command ordering");
    const std::string_view material=argv[3];
    ps2::renderer::gpu::run_field(argv[1],argv[2],material=="sparse",material=="varied" || material=="battle" || material=="cells",material=="battle",material=="cells");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
