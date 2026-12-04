// Headless production rasterer with the effective Viola 8504 CT24/Z16S
// writer descriptor. Small fixture textures/geometry, no retail payload.
#define AT1_NATIVE_AFAIL_HELPERS
#include "native_afail_vulkan.cpp"
#include "ps2/at1_tail_trace.hpp"
#include "render/gpu/hwdraw.cpp"

namespace {
bool watch_field_sample{};
unsigned field_snapshot_copies{},field_descriptor_allocations{};
}
extern "C" void __real_at1HalEncoderCopyTextureToTexture(At1HalEncoder,const At1HalTexelCopyTextureInfo *,const At1HalTexelCopyTextureInfo *,const At1HalExtent3D *);
extern "C" void __wrap_at1HalEncoderCopyTextureToTexture(At1HalEncoder encoder,const At1HalTexelCopyTextureInfo *source,const At1HalTexelCopyTextureInfo *destination,const At1HalExtent3D *extent) {
    const auto &scratch=ps2::renderer::gpu::hw::live::LV.replay_scratch;
    if(watch_field_sample && ((scratch.shadow && destination->texture==scratch.shadow->texture) ||
       (scratch.planes && destination->texture==scratch.planes->depth_owner->snapshot)))++field_snapshot_copies;
    __real_at1HalEncoderCopyTextureToTexture(encoder,source,destination,extent);
}
extern "C" At1HalDescriptorSet __real_at1HalDeviceCreateDescriptorSet(At1HalDevice,const At1HalDescriptorSetDescriptor *);
extern "C" At1HalDescriptorSet __wrap_at1HalDeviceCreateDescriptorSet(At1HalDevice device,const At1HalDescriptorSetDescriptor *descriptor) {
    const auto &programs=ps2::renderer::gpu::hw::g_gpu;
    if(watch_field_sample && (descriptor->layout==programs.field_layout ||
       descriptor->layout==programs.field_read_layout))++field_descriptor_allocations;
    return __real_at1HalDeviceCreateDescriptorSet(device,descriptor);
}

namespace ps2::renderer::gpu {
namespace {
constexpr unsigned n=24, initial_raw_z=64, atlas_index=0x8b,atlas_color=0x808e471fu;
constexpr float grid_z=initial_raw_z/16777216.f;
constexpr float authored_z=std::bit_cast<float>(std::bit_cast<unsigned>(grid_z)+1);
struct Ink { unsigned r,g,b,a,z; };
Ink ink(unsigned i) {
    constexpr unsigned alpha[]{31,63,64,98,128,170,0,255};
    return {128,i%2 ? 78u : 128u,i%2 ? 120u : 64u,alpha[i%8],(i%5==3 ? 58u : 64u+i%4)};
}

void run_field(const char *output,std::string_view route,bool sparse,bool varied) {
    need(init(Mode::primary) && g_scale==1 && g_pc_scene,"headless field initialization");
    hw::scene_motion_capture(true);
    hw::scene_extent(w,h,w,h);
    seed_native_planes(PSMCT24,PSMZ16S,[](unsigned){return initial_raw_z;});
    auto state0=state(0,PSMCT24);
    state0.ctx[0].zbuf=0x0a000000u;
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
    auto owner=std::make_shared<At1HalTextureView>(target.depth);
    need(hw::scene_append(target.generation,owner,+[](At1HalEncoder enc,std::span<const void *const> work) noexcept {
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=*static_cast<const At1HalTextureView *>(work.front());
        depth.depthLoadOp=At1HalLoadOp_Clear; depth.depthStoreOp=At1HalStoreOp_Store;
        depth.depthClearValue=authored_z;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT; desc.depthStencilAttachment=&depth;
        auto pass=at1HalEncoderBeginRenderPass(enc,&desc);
        at1HalRenderPassEnd(pass); at1HalRenderPassRelease(pass);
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
    const std::array<std::uint8_t,4> indices{atlas_index,atlas_index,atlas_index,atlas_index};
    std::array<std::uint32_t,256> entries{};entries[atlas_index]=atlas_color;
    publish_image({{image_id,0,0},2,2,PSMT8H,indices});
    publish_image({{palette_id,0,0},256,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    const scene_source::PaletteSource palette{{palette_id,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
    std::array<unsigned,kSetupWords> setup{};make_setup(draw_state,draw_state.prim,setup.data());
    const auto image=bind_native_image(setup.data(),nullptr,{image_id,0,0},palette);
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
        for (unsigned i=0;i<4;++i) {
            const unsigned x=i<2 ? 4u : 44u, y=4u, edge=8u;
            const auto vertices=i&1 ? std::array{std::pair{x+edge,y+edge},std::pair{x,y+edge},std::pair{x+edge,y}}
                                    : std::array{std::pair{x,y},std::pair{x+edge,y},std::pair{x,y+edge}};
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
        c.test=0x50000u | (1u<<12) | (aref(i)<<4) | (5u<<1) | 1u;
        auto s=ink(i);
        if (varied && i==0) { s.a=0; s.z=82; } // first pixel requires a zero-alpha depth write
        const auto left=i==0 ? 2u : 4u;
        std::array<Vertex,3> v{};
        for (unsigned j=0;j<v.size();++j) {
            v[j].x=16*(left+(j==1 ? 16 : 0)); v[j].y=16*(4+(j==2 ? 16 : 0));
            v[j].z=s.z+(j==1 ? 16 : 0); v[j].u=v[j].v=8; v[j].q=1;
            v[j].r=s.r; v[j].g=s.g; v[j].b=s.b; v[j].a=s.a; v[j].f=255;
        }
        queue_vertices(draw_state,v,route=="separate" ? i+2 : 2,textured(i)?image:owned_image::TextureLease{});
    }
    hw::scene_prepare();
    ps2::tail_trace::source_frame=1;
    auto enc=at1HalBeginEncoding(g_device);
    hw::scene_encode(enc,1,nullptr);
    namespace live=hw::live;
    auto &source=*live::SC.gen;
    live::LOp opening{};
    opening.g=&source;opening.after=1;opening.picture=1;opening.picture_layout=700;
    opening.motion_epoch=live::LV.motion_epoch;
    source.motion_clean_color=source.depth_owner->motion_clean_z={opening.motion_epoch,opening.picture_layout};
    live::motion_prefix_before_draw(enc,opening,true);
    need(source.motion && source.motion->native && source.motion->native->seed,"capture field prefix before its first draw");
    for(auto &op:live::LV.ops)if(op.after>1) {
        op.picture=opening.picture;op.picture_layout=opening.picture_layout;op.motion_epoch=opening.motion_epoch;
    }
    hw::scene_encode(enc,~0u,nullptr);
    need(source.motion && source.motion->native,"retain the ordered field tape");
    const auto retained=std::move(source.motion->native);
    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    auto buf=make_buffer(bytes*plane_count,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    copy_native_planes(enc,buf);
    const auto commands=at1HalEncoderFinish(enc);
    at1HalSubmit(g_device,1,&commands); hw::scene_submitted();
    at1HalCommandBufferRelease(commands); at1HalEncoderRelease(enc);
    std::array<unsigned,3*w*h> actual{};
    need(read_replay_buffer(buf,sizeof actual,actual.data()),"field three-plane readback");
    at1HalBufferRelease(buf);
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
                if (x<left || (2*(x-left)+1)+(2*(y-4)+1)>=32) continue;
                const auto source_z=s.z+x-left;
                if (source_z<z) continue;
                const unsigned mul[]{s.r,s.g,s.b};
                for (unsigned c=0;c<3;++c) {
                    const auto shift=c*8;
                    const int texel=(atlas_color>>shift)&255u;
                    const int src=textured(i) ? (((texel*int(mul[c]))>>7)*255)>>8 : int(mul[c]);
                    const int dst=(color>>shift)&255u;
                    const auto out=std::clamp(dst+(((src-dst)*int(s.a))>>7),0,255);
                    color=(color&~(255u<<shift)) | (unsigned(out)<<shift);
                }
                if (s.a>=aref(i)) {z=source_z; fz=float(z)/16777216.f;}
            }
            const auto at=y*w+x;
            const std::array expected{color,z,std::bit_cast<unsigned>(fz)};
            for (unsigned k=0;k<3;++k) if (actual[k*w*h+at]!=expected[k]) {
                std::cerr<<"x="<<x<<" plane="<<k<<" expected="<<std::hex<<expected[k]<<" actual="<<actual[k*w*h+at]<<'\n';
                throw std::runtime_error("field exact integer/float oracle mismatch");
            }
        }
    }
    if(!sparse) {
        auto replay=live::make_gen(w,h,w,h);
        const auto target=::at1::vulkan_scene::HeldSceneTarget::retain({700,w,h},701,replay->color,replay->depth,0xffffffu);
        need(bool(target),"retain field replay destination");
        auto preparation=at1HalBeginEncoding(g_device);
        need(retained->prepare_pair(*retained,preparation),"prepare immutable field replay");
        need(retained->geometry && !retained->geometry->fields.empty(),"retained field must use the native gather/compute fold");
        auto prepared=at1HalEncoderFinish(preparation);
        at1HalSubmit(g_device,1,&prepared);
        at1HalCommandBufferRelease(prepared);at1HalEncoderRelease(preparation);
        for(unsigned quarter=1;quarter<=3;++quarter) {
            auto sample=at1HalBeginEncoding(g_device);
            field_snapshot_copies=field_descriptor_allocations=0;watch_field_sample=true;
            need(retained->record_sample(*retained,{quarter,4},sample,*target),"record native field sample");
            watch_field_sample=false;
            need(!field_snapshot_copies,"retained field copied live color or depth into a snapshot");
            if(quarter>1)need(!field_descriptor_allocations,"retained field reallocated immutable field descriptors");
            const auto buffer=make_buffer(sizeof actual,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
            const std::array textures{target->color(),live::LV.replay_scratch.planes->depth_owner->integer,target->depth()};
            for(unsigned plane=0;plane<textures.size();++plane) {
                auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=textures[plane];
                auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=buffer;
                dst.layout.offset=plane*bytes;dst.layout.bytesPerRow=w*4;dst.layout.rowsPerImage=h;
                const At1HalExtent3D extent{w,h,1};at1HalEncoderCopyTextureToBuffer(sample,&src,&dst,&extent);
            }
            live::flush_world_parameters();
            auto command=at1HalEncoderFinish(sample);at1HalSubmit(g_device,1,&command);
            at1HalCommandBufferRelease(command);at1HalEncoderRelease(sample);
            std::array<unsigned,3*w*h> sampled{};
            need(read_replay_buffer(buffer,sizeof sampled,sampled.data()),"read native field sample");
            at1HalBufferRelease(buffer);
            need(sampled==actual,"retained field changed exact RGBA8/R32Uint/Depth32Float");
        }
        std::cout<<"PASS retained field: three sampled phases share the native compute fold with no snapshot copies or repeated field descriptor allocation.\n";
    }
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
    struct RendererLifetime { ~RendererLifetime() { ps2::renderer::gpu::shutdown(); } } renderer_lifetime;
    if (argc!=4) throw std::runtime_error("usage: native-field OUTPUT grouped|separate textured|sparse|varied");
    if(std::string_view(argv[2])!="grouped" && std::string_view(argv[2])!="separate")throw std::runtime_error("invalid command ordering");
    ps2::renderer::gpu::run_field(argv[1],argv[2],std::string_view(argv[3])=="sparse",std::string_view(argv[3])=="varied");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
