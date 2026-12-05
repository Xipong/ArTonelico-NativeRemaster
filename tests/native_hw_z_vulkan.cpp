#include "native_pipeline_layout.hpp"
// Exercise real depth comparisons and authored writes against independent pixels.
#define AT1_NATIVE_AFAIL_HELPERS
#include "native_afail_vulkan.cpp"

namespace ps2::renderer::gpu {
namespace {
constexpr unsigned base=0xfffffcu;
constexpr float off_grid=std::bit_cast<float>(0x3e000001u);
struct Draw {
    unsigned x,y,z,color,mask=0,afail=0;
    bool greater=false, slope=false, blend=false;
    bool zmask=false, fixed=false;
};
constexpr Draw draws[]{
    {0,0,base,0xd719c345},
    {3,3,base+1,0x90123445}, {8,3,base,0x90234556}, // overlap rejects only where drawn earlier
    {13,3,base,0x90345667,0,0,true}, // strict equality reject
    {20,3,base+2,0x90456778,0xff00u}, {32,3,base+1,0x90567889,0x3cu},
    {40,3,base+2,0x9067899a,0,0,false,false,true}, // true blend needs RGB copy
    {3,10,base+1,0x20789aab,0,1}, {8,10,base+1,0x2089abbc,0,2},
    {14,10,base+2,0x209abccd,0,3}, {18,10,base+2,0x90a1cdde,0,3},
    {3,26,base+2,0x90aabbcc}, // saturated old Z still rejects this candidate
    {9,26,0xffffffu,0x90bbccdd}, // would pass falsely on a clamped GEQUAL
    {16,26,far_z+1,0x90ccddee,0,0,true}, // distinct saturated values must still order exactly
    {25,3,base+2,0x90ddeeff,0,0,false,true}, // positive depth slope, even though all sample floors are zero
    {8,3,0x200000u,0x20436587,0,1}, {3,30,0x200000u,0x906789ab}
};
constexpr unsigned base16=0xfffcu;
constexpr Draw z16_draws[]{
    {0,0,0x10000u,0x80123445},
    {3,3,base16+1,0x80123445,0xff00u,0,false,false,false,true},
    {8,3,base16,0x90234556,0,0,true,false,false,true},
    {13,3,base16,0x90345667,0,0,false,false,false,true},
    {20,3,base16+2,0x90456778,0x3cu,0,false,false,true,true},
    {25,3,0x12345u,0x9067899a}, // clamp both exact and float write
    {3,10,0x10000u,0x20789aab,0,1}, {8,10,0x10000u,0x2089abbc,0,2},
    {14,10,0x10000u,0x209abccd,0,3}, {18,10,0x10000u,0x90a1cdde,0,3},
    {3,26,base16+2,0x90aabbcc,0,0,false,false,false,true},
    {9,26,0xffffu,0x90bbccdd,0,0,true,false,false,true},
    {16,26,0x10000u,0x90ccddee},
    {45,26,0xffffu,0x90ddeeff,0,0,false,false,false,true,true}, // fixed-function, no snapshots
    {8,3,0x10000u,0x20436587,0,1}, // authored high bits need masked integer compare
    {3,30,0x10000u,0x906789ab}
};

void record(const Draw &s,unsigned at,unsigned format) {
    auto gs=state(0,PSMCT24);
    gs.prim=3;
    auto &c=gs.ctx[0];
    c.frame |= std::uint64_t(s.mask)<<32;
    c.zbuf=(std::uint64_t(format&15u)<<24) | (std::uint64_t(s.zmask)<<32);
    c.test=s.greater ? 0x70000u : 0x50000u;
    if (s.afail) c.test|=(s.afail<<12) | (64u<<4) | (5u<<1) | 1u;
    if (s.blend) { gs.prim|=64u; c.alpha=0x64u | (64ull<<32); } // (Cs-Cd)*64/128+Cd
    else if (format!=PSMZ32 && !s.fixed) gs.prim|=64u; // effective source-only ABE, still native composition with Z
    std::array<Vertex,3> v{};
    for (unsigned i=0;i<v.size();++i) {
        v[i].x=16*(s.x+(i==1 ? leg_x : 0)); v[i].y=16*(s.y+(i==2 ? leg_y : 0));
        v[i].z=s.z+unsigned(s.slope && i==1); v[i].q=1;
        v[i].r=s.color; v[i].g=s.color>>8; v[i].b=s.color>>16; v[i].a=s.color>>24;
    }
    queue_vertices(gs,v,at);
}

struct ScopedDepthWrite {
    At1VkTexture depth{};
    At1VkRenderPipeline pipeline{};
    ~ScopedDepthWrite() { if(pipeline) at1VkRenderPipelineRelease(pipeline); }
};
std::shared_ptr<ScopedDepthWrite> authored_write(At1VkTexture depth) {
    auto work=std::make_shared<ScopedDepthWrite>();
    work->depth=depth;
    auto shader=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.code ={R"WGSL(
@vertex fn vs(@builtin(vertex_index) i:u32)->@builtin(position) vec4<f32> {
    let p=array<vec2<f32>,3>(vec2<f32>(-1.,-1.),vec2<f32>(3.,-1.),vec2<f32>(-1.,3.));
    return vec4<f32>(p[i],0.,1.);
}
@fragment fn fs()->@builtin(frag_depth) f32 { return bitcast<f32>(0x3e000001u); }
)WGSL",AT1_VK_STRLEN};
    const auto module=at1VkCompileShader(g_device,&shader);
    auto pipeline=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline.vertex.module=module;
    pipeline.vertex.entryPoint={"vs",2};
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=module;
    fragment.entryPoint={"fs",2};
    pipeline.fragment=&fragment;
    auto z=AT1_VK_DEPTH_STENCIL_STATE_INIT;
    z.format=At1VkTextureFormat_Depth32Float;
    z.depthCompare=At1VkCompareFunction_Always;
    z.depthWriteEnabled=AT1_VK_TRUE;
    pipeline.depthStencil=&z;
    const vulkan_test::NativePipelineLayout layout(g_device,{});pipeline.layout=layout.value;
    work->pipeline=at1VkDeviceCreateRenderPipeline(g_device,&pipeline);
    at1VkShaderModuleRelease(module);
    need(work->pipeline,"scoped authored depth pipeline");
    return work;
}

void run_paired_depth(const char *output,bool paired,bool saturated,bool mesh_only=false) {
    namespace author=::at1::effect_author;
    need(init(Mode::primary) && g_scale==1 && g_pc_scene,"production headless paired depth initialization");
    hw::scene_extent(w,h,w,h);
    constexpr unsigned ceiling=0xffffffu,old=0x1234u;
    const auto initial=[saturated](unsigned y) { return saturated && y>=32 ? far_z : old; };
    seed_native_planes(PSMCT24,PSMZ32,initial);
    auto seed=state(0,PSMCT24);
    seed.ctx[0].zbuf=1ull<<32;
    initialize_fixture_target(seed);
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    for (unsigned i=0;i<3;++i) {
        geometry->vertices[i].local={i==1 ? 30.f : 14.f,i==2 ? 18.f : 2.f,8.f,1.f};
        geometry->vertices[i].rgba=0x80803210u;
    }
    if(mesh_only) {
        // Both the vertex payload and its topology index stream span multiple
        // uploads. Degenerate trailing triangles keep the pixel oracle exact.
        geometry->count=16389;
        geometry->vertices.resize(geometry->count);
        std::fill(geometry->vertices.begin()+3,geometry->vertices.end(),geometry->vertices[0]);
    }
    scene_source::WorldDraw world;
    world.instance=world.resource=7;world.lifetime=1;world.frame=1;world.prim=3;
    world.geometry=geometry;world.space=scene_source::WorldSpace::world;
    world.source.version=scene_source::qmap_version;world.source.kind=scene_source::actor_strip;
    world.source.camera.identity=world.source.camera.generation=world.source.camera.sample=1;
    world.source.camera.view=world.source.camera.projection=identity;
    if(paired) {
        // The depth/color witness consumes the mesh in the middle of a
        // cold geometry page. The synchronous route admits it at first use.
        std::vector<scene_source::WorldMeshResource> prepared;
        for(unsigned i=0;i<224;++i) {
            if(i==112)prepared.push_back({world.resource,world.lifetime,geometry});
            auto local=std::make_shared<scene_source::WorldGeometry>();
            local->revision=1;local->topology=scene_source::WorldTopology::triangles;local->count=48;
            local->vertices.resize(local->count);
            local->vertices.front().normal_residual=.5f;
            prepared.push_back({100000+i,world.lifetime,std::move(local)});
        }
        prepare_meshes(std::move(prepared));
    }
    seed.ctx[0].test=0x30000;
    // The effect covers this color-only triangle before the first checkpoint.
    // The source consumer must keep its order and can reuse its live pass.
    draw_world_geometry(seed,world,nullptr);
    const auto attachment=hw::scene_attachment();
    need(attachment.generation && attachment.depth,"paired depth target opened");
    if(mesh_only) {
        hw::scene_prepare({});
        const auto enc=at1VkBeginEncoding(g_device);
        std::array<unsigned,plane_count*w*h> pixels{};
        auto buf=make_buffer(sizeof pixels,At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst);
        hw::scene_encode(enc,~0u);
        copy_native_planes(enc,buf,0);
        const auto commands=at1VkEncoderFinish(enc);
        at1VkSubmit(g_device,1,&commands);hw::scene_submitted();
        at1VkCommandBufferRelease(commands);at1VkEncoderRelease(enc);
        need(read_replay_buffer(buf,sizeof pixels,pixels.data()),"cold World source readback");
        at1VkBufferRelease(buf);
        unsigned painted=0;
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto i=y*w+x;
            painted+=(pixels[i]&0xffffffu)!=(background(x,y)&0xffffffu);
            need(pixels[w*h+i]==old,"color-only mesh changed the depth plane");
        }
        need(painted && painted<w*h,"prepared geometry should visibly cover part of the target");
        std::ofstream file(output,std::ios::binary);
        file.write(reinterpret_cast<const char *>(pixels.data()),sizeof pixels);file.close();
        need(bool(file),"write cold World color and depth witness");
        std::cout<<"PASS cold World mesh witness, "<<painted<<" painted pixels\n";
        return;
    }

    const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
    const auto blend=paired ? author::Material::Blend::source_over : author::Material::Blend::source_over_replace_alpha;
    const auto append=[&](unsigned at,int l,int t,int r,int b,unsigned left_z,unsigned right_z,
                          std::array<float,4> color,bool write=true,bool reject=false) {
        hw::scene_position(at);
        author::Group group;
        group.surfaces={{{0,0,w,h}}};
        group.images={{1,author::Image::Rgba{white},1,false}};
        const auto v=[](int x,int y,unsigned z,int u,int v) {
            return author::SpriteVertex{16*x,16*y,static_cast<int>(z),u,v};
        };
        author::Material material{color,blend,{},write};
        if (reject) material.alpha.compare=author::Material::AlphaCompare::never;
        group.passes.emplace_back(author::ImageQuad{0,1,
            {v(l,t,left_z,0,0),v(r,t,right_z,16,0),v(l,b,left_z,0,16),v(r,b,right_z,16,16)},material,{}});
        need(hw::append_authored_scene(attachment,group),"paired depth author rejected");
    };
    append(1,4,0,60,h,0x345678,0x789abc,{1,0,0,1});
    append(1,20,0,32,h,0x987654,0x987654,{0,1,0,1},true,true); // alpha rejects both planes
    append(2,12,0,20,h,ceiling,ceiling,{0,1,0,1},false); // depth test succeeds, depth writes disabled
    append(2,40,0,48,h,ceiling,ceiling,{1,1,0,1}); // equality at saturation must retain high bits
    constexpr Draw probe{24,4,0x40f000u,0x90aabbcc,0,1,false,false,true,true};
    record(probe,3,PSMZ32);
    append(4,4,0,60,h,ceiling,ceiling,{0,0,1,1});
    auto overwrite=state(0,PSMCT24);
    overwrite.ctx[0].zbuf=0;
    overwrite.ctx[0].test=0x30000; // unconditional Z write
    constexpr unsigned replacement_z=0x1919,replacement_color=0x424251;
    auto sprite=make_sprite({0,0,w,h},replacement_color);
    for (auto &vertex:sprite) vertex.z=replacement_z;
    queue_state(overwrite,sprite,5);

    hw::scene_prepare({});
    ps2::tail_trace::source_frame=1;
    const auto enc=at1VkBeginEncoding(g_device);
    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    auto buf=make_buffer(3*bytes*plane_count,At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst);
    hw::scene_encode(enc,2);
    copy_native_planes(enc,buf,0);
    hw::scene_encode(enc,3);
    copy_native_planes(enc,buf,bytes*plane_count);
    hw::scene_encode(enc,5);
    copy_native_planes(enc,buf,2*bytes*plane_count);
    const auto commands=at1VkEncoderFinish(enc);
    at1VkSubmit(g_device,1,&commands);hw::scene_submitted();
    at1VkCommandBufferRelease(commands);at1VkEncoderRelease(enc);
    std::array<unsigned,3*plane_count*w*h> actual{};
    need(read_replay_buffer(buf,sizeof actual,actual.data()),"paired depth readback");
    at1VkBufferRelease(buf);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto i=y*w+x;
        const auto raw=actual[w*h+i],float_bits=actual[2*w*h+i];
        const float raster=std::bit_cast<float>(float_bits);
        const auto old_z=initial(y);
        const bool high=old_z>ceiling;
        const bool slope=!high && x>=4 && x<60;
        const bool yellow=x>=40 && x<48;
        const auto old_float=float(std::min(old_z,ceiling))/16777216.f;
        const auto expected_raw=raster==old_float ? old_z :
            unsigned(std::clamp(std::nearbyint(raster*16777216.f),0.f,16777215.f));
        need(raw==expected_raw,"authored depth projection lost exact bits");
        if (yellow) need(raster==float(ceiling)/16777216.f,"maximal authored depth mismatch");
        else if (slope) need(raster>float(0x345678u)/16777216.f &&
                            raster<float(0x789abcu)/16777216.f,"interpolated authored depth mismatch");
        else need(raster==old_float,"authored depth wrote outside a passing fragment");
        const auto expected_color=yellow ? 0x00ffffu :
            x>=12 && x<20 ? 0x00ff00u : slope ? 0x0000ffu : background(x,y)&0xffffffu;
        need((actual[i]&0xffffffu)==expected_color,"authored alpha/Z/ordering mismatch");
        const bool probe_hits=x>=probe.x && y>=probe.y &&
            (2*(x-probe.x)+1)*leg_y+(2*(y-probe.y)+1)*leg_x<2*leg_x*leg_y && raw<=probe.z;
        unsigned probe_color=0;
        for (unsigned shift:{0u,8u,16u})
            probe_color|=((((probe.color>>shift)&255u)+((expected_color>>shift)&255u))/2u)<<shift;
        need((actual[3*w*h+i]&0xffffffu)==(probe_hits ? probe_color : expected_color),
            "native exact comparison observed the wrong authored depth");
        need(actual[4*w*h+i]==raw && actual[5*w*h+i]==float_bits,"read-only consumer changed depth planes");
        need((actual[6*w*h+i]&0xffffffu)==replacement_color && actual[7*w*h+i]==replacement_z &&
             actual[8*w*h+i]==std::bit_cast<unsigned>(float(replacement_z)/16777216.f),
             "full native Z write failed to replace the preceding authored output");
    }
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()),sizeof actual);file.close();
    need(bool(file),"write both authored-depth checkpoint planes");
    std::cout<<"PASS paired authored-depth oracle, including ordered native depth reader and alpha failures\n";
}

void run_z(const char *output,std::string_view layout) {
    need(init(Mode::primary) && g_scale==1 && g_pc_scene,"production headless scene initialization");
    hw::scene_extent(w,h,w,h);
    const bool wide=layout.ends_with("-wide");
    if (wide) layout.remove_suffix(5);
    need(layout=="32" || layout=="24" || layout=="16" || layout=="16s","unsupported compare layout");
    const unsigned format=layout=="32" ? PSMZ32 : layout=="24" ? PSMZ24 : layout=="16" ? PSMZ16 : PSMZ16S;
    const unsigned mask=format==PSMZ32 ? ~0u : format==PSMZ24 ? 0xffffffu : 0xffffu;
    const auto source=format==PSMZ32 ? std::span<const Draw>(draws) : std::span<const Draw>(z16_draws);
    std::vector<Draw> sequence(source.begin(),source.end());
    for (auto &draw:sequence) {
        if (format==PSMZ24) draw.z+=0xff0000u;
        // The ordinary fixed material tests the native float attachment.
        // Keep the mixed-width control on the GS masked-comparison route.
        if (wide) draw.fixed=false;
    }
    const auto authored_at=sequence.size()-2;
    const auto initial=[=](unsigned y) {
        if (format==PSMZ32) return y<24 ? base : far_z;
        return y<24 ? mask-3 : wide ? far_z : mask;
    };
    seed_native_planes(PSMCT24,format,initial);
    record(sequence[0],0,format);
    const auto attachment=hw::scene_attachment();
    for (unsigned i=1;i<sequence.size();++i) {
        if (i==authored_at) {
            // A real opaque author writes an off-grid float. The production
            // synchronization rounds integer Z but does not rewrite that float.
            hw::scene_position(i);
            const auto owner=authored_write(attachment.depth);
            need(hw::scene_append(attachment.generation,owner,+[](At1VkEncoder enc,std::span<const void *const> work) noexcept {
                const auto &author=*static_cast<const ScopedDepthWrite *>(work.front());
                auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                depth.view=author.depth;
                depth.depthLoadOp=At1VkLoadOp_Load; depth.depthStoreOp=At1VkStoreOp_Store;
                auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT; desc.depthStencilAttachment=&depth;
                const auto pass=at1VkEncoderBeginRenderPass(enc,&desc);
                at1VkRenderPassSetScissorRect(pass,0,0,w,24); // preserve saturated raw Z below the cut
                at1VkRenderPassSetPipeline(pass,author.pipeline);
                at1VkRenderPassDraw(pass,3,1,0,0);
                at1VkRenderPassEnd(pass);
            },hw::SceneDepthAccess::may_write),"ordered off-grid authored depth");
        }
        record(sequence[i],i,format);
    }
    hw::scene_prepare();
    ps2::tail_trace::source_frame=1;
    auto enc=at1VkBeginEncoding(g_device);
    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    auto buf=make_buffer(2*bytes*plane_count,At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst);
    const auto snapshot=[&](unsigned checkpoint) {
        copy_native_planes(enc,buf,bytes*checkpoint*plane_count);
    };
    for (unsigned i=0;i<sequence.size();++i) {
        if (i==authored_at) snapshot(0);
        hw::scene_encode(enc,i);
    }
    snapshot(1);
    auto commands=at1VkEncoderFinish(enc);
    at1VkSubmit(g_device,1,&commands); hw::scene_submitted();
    at1VkCommandBufferRelease(commands);at1VkEncoderRelease(enc);
    std::array<unsigned,2*3*w*h> actual{};
    need(read_replay_buffer(buf,sizeof actual,actual.data()),"three attachment readback");
    at1VkBufferRelease(buf);
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()),sizeof actual); file.close();
    need(bool(file),"write three-plane depth oracle evidence");

    const auto sample_depth=[](unsigned depth) { return float(std::min(depth,0xffffffu))/16777216.f; };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned color=background(x,y), depth=initial(y);
        float fdepth=sample_depth(depth);
        const auto check=[&](unsigned checkpoint) {
            const std::array expected{color,depth,std::bit_cast<unsigned>(fdepth)};
            for (unsigned p=0;p<plane_count;++p) {
                const auto value=actual[(checkpoint*plane_count+p)*w*h+y*w+x];
                if (value==expected[p]) continue;
                std::cerr<<x<<','<<y<<" checkpoint "<<checkpoint<<" plane "<<p<<" actual="<<std::hex<<value
                         <<" expected="<<expected[p]<<'\n';
                throw std::runtime_error("CT24 depth compare oracle mismatch");
            }
        };
        for (unsigned i=0;i<sequence.size();++i) {
            if (i==authored_at) {
                check(0);
                if(y<24) { depth=0x200000u; fdepth=off_grid; }
            }
            const auto &s=sequence[i];
            const auto src_z=std::min(s.z,mask), old_z=depth&mask;
            if (x<s.x || y<s.y || (2*(x-s.x)+1)*leg_y+(2*(y-s.y)+1)*leg_x>=2*leg_x*leg_y ||
                src_z<old_z || (s.greater && src_z==old_z)) continue;
            const bool pass=!s.afail || s.color>>24>=64;
            if (!s.zmask && (pass || s.afail==2)) { depth=src_z; fdepth=sample_depth(depth); }
            if (pass || s.afail!=2) {
                unsigned c=s.color;
                if (s.blend) {
                    c=0;
                    for (unsigned shift:{0u,8u,16u}) c|=((((s.color>>shift)&255u)+((color>>shift)&255u))/2u)<<shift;
                }
                const auto mask=s.mask|0xff000000u;
                color=(c&~mask)|(color&mask);
            }
        }
        check(1);
    }
    std::cout<<"PASS native CT24/"<<"Z"<<layout<<(wide ? " wide seed" : "")
             <<"; 3072 exact samples/plane at each of two checkpoints\n";
}
}
}

int main(int argc,char **argv) try {
    if(argc!=4)throw std::runtime_error("usage: native-hw-z OUTPUT paired|sync baseline|saturated|mesh-only OR OUTPUT compare 32|24|16|16s (append -wide for a mixed-width seed)");
    const std::string_view route=argv[2],seed=argv[3];
    if(route=="compare")
        ps2::renderer::gpu::run_z(argv[1],seed);
    else ps2::renderer::gpu::run_paired_depth(argv[1],route=="paired",seed=="saturated",seed=="mesh-only");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
