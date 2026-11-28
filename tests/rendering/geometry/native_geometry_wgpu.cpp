// Controlled source geometry, real native GPU/HW recording and pixel readback.
// No game assets, gameplay, swapchain presents or timing claims are involved.
#include "geometry_gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace ps2::gs {void build_tables();extern std::uint32_t g_offz32[32][64];}
namespace ps2::gs::gpu {namespace {
using U=std::uint32_t;
void need(bool value,const char *reason){if(!value)throw std::runtime_error(reason);}
std::vector<U> read_pixels(WGPUBuffer from,std::uint64_t bytes) {
    auto status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;cb.mode=WGPUCallbackMode_AllowProcessEvents;cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*){*static_cast<WGPUMapAsyncStatus*>(p)=s;};
    wgpuBufferMapAsync(from,WGPUMapMode_Read,0,bytes,cb);wgpuDevicePoll(g_device,true,nullptr);wgpuInstanceProcessEvents(g_instance);
    need(status==WGPUMapAsyncStatus_Success,"native readback mapping");
    const auto *p=static_cast<const U*>(wgpuBufferGetConstMappedRange(from,0,bytes));need(p,"native readback bytes");
    std::vector<U> out(p,p+bytes/4);wgpuBufferUnmap(from);return out;
}
State target() {
    State s{};s.prmodecont=1;s.colclamp=1;s.prim=6;
    auto &c=s.ctx[0];c.frame=(0x1180u/32)|(10ull<<16);c.zbuf=(0x2000u/32)|(1ull<<32);
    c.xyoffset=(1728ull*16)|((1824ull*16)<<32);c.scissor=(639ull<<16)|(447ull<<48);
    return s;
}
at1_geometry::Draw box(unsigned family,float left,float top,float right,float bottom,U rgba,float scale,bool world) {
    at1_geometry::Draw d{};d.header.prim=6;d.header.count=2;d.header.family=family;d.header.x_scale=scale;
    d.header.flags=world?at1_geometry::world:0;
    d.vertices[0]={left,top,0x12345678,rgba,0,0,1,255};d.vertices[1]={right,bottom,0x12345678,rgba,0,0,1,255};return d;
}
void indexed_atlas_kicks() {
    constexpr unsigned width=640,height=448,palette_a=0x3000,palette_b=0x3040,texture=0x3100,depth=0x1200;
    constexpr U z=0x5500;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    const auto upload=[](unsigned bp,unsigned psm,unsigned w,unsigned h,const void *data,std::size_t bytes) {
        State image{};
        image.bitbltbuf=std::uint64_t(bp)<<32 | 1ull<<48 | std::uint64_t(psm)<<56;
        image.trxreg=w | std::uint64_t(h)<<32;
        image_begin(image);image_data(static_cast<const std::uint8_t *>(data),bytes);
    };
    std::array<std::uint8_t,64> texels{};
    for(unsigned i=0;i<64;++i)texels[i]=(i%8==1 || i%8==2);
    upload(texture,PSMT8,8,8,texels.data(),sizeof texels);
    for(unsigned palette:{palette_a,palette_b}) {
        std::array<U,256> colors{};colors[0]=0x80ff0000;colors[1]=palette==palette_a?0x800000ff:0x8000ff00;
        upload(palette,PSMCT32,16,16,colors.data(),sizeof colors);
    }
    auto s=target();s.ctx[0].frame=10ull<<16;s.ctx[0].zbuf=depth/32u;
    need(draw_native_geometry(s,box(unsigned(at1_geometry::Family::offscreen),0,0,width,height,0x80000000,1,false)),
        "clear indexed world target");
    for(unsigned version=0;version<2;++version) {
        const unsigned ctx=version;if(ctx)s.ctx[ctx]=s.ctx[0];
        auto &c=s.ctx[ctx];
        c.tex0=texture|(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(3ull<<26)|(3ull<<30)|
            (1ull<<34)|(std::uint64_t(version?palette_b:palette_a)<<37);
        c.tex1=(1u<<5)|(1u<<6);c.alpha=0x44u;c.test=0x30000u;
        load_clut(c.tex0,0);
        for(unsigned kind=0;kind<3;++kind)for(bool resident:{false,true}) {
            const bool rectangle=kind==2,apron=kind==0;
            const unsigned x=(kind==0?32:kind==1?96:176)+unsigned(resident)*32,y=24+version*20;
            s.prim=(rectangle?0x176u:0x174u)|(ctx<<9);
            Vertex stock[4]{};
            auto mesh=std::make_shared<scene_source::WorldGeometry>();
            mesh->revision=1;mesh->count=rectangle?2:4;
            mesh->topology=rectangle?scene_source::WorldTopology::rectangle:scene_source::WorldTopology::strip;
            mesh->clamp_cell=apron;mesh->sample_bounds={1,1,2,2};
            scene_source::WorldDraw object;
            object.resource=object.instance=0x10000+version*0x1000+kind*0x100+unsigned(resident);
            object.lifetime=73;object.frame=1;object.geometry=mesh;object.tex0=c.tex0;object.prim=unsigned(s.prim);
            object.source.version=scene_source::qmap_version;
            object.source.kind=rectangle?scene_source::qmap_rectangle:scene_source::qmap_quad;
            auto &camera=object.source.camera;
            camera.identity=camera.generation=camera.sample=1;
            for(unsigned i=0;i<4;++i)camera.view[i][i]=camera.projection[i][i]=1.f;
            camera.view[3]={2,4,6,1};camera.projection[3][3]=2.f;
            camera.eye={-2,-4,-6,1};camera.bias_zoom={0,0,1,0};
            for(unsigned i=0;i<3;++i)camera.axes[i][i]=object.source.billboard[i][i]=1.f;
            object.source.anchor={4,4,4,1};
            object.tint=rectangle?0x40808080u:0x80808080u;object.fog=rectangle?173.f:255.f;
            for(unsigned i=0;i<mesh->count;++i) {
                const unsigned ix=rectangle?i:i&1,iy=rectangle?i:i>>1;
                const unsigned zi=z+version-(rectangle?2-2*i:0);
                auto &v=stock[i];
                v.x=(1728+x+ix*8)*16;v.y=(1824+y+iy*8)*16;v.z=zi;
                v.u=((apron||rectangle?1:0)+ix*(apron||rectangle?2:3))*16;v.v=(1+iy*2)*16;
                v.r=v.g=v.b=128;v.a=rectangle?64:128;v.f=rectangle?173:255;v.q=1.f;
                auto &local=mesh->vertices[i];
                local.local={float(2*(1728+x+ix*8)-6),float(2*(1824+y+iy*8)-8),float(2*zi-10),1};
                local.uv={float(v.u)/16.f,float(v.v)/16.f};local.rgba=0x80808080u;
            }
            if(resident) {draw_world_geometry(s,object);continue;}
            if(rectangle)draw(s,stock,2);
            else for(unsigned i=0;i<2;++i) {
                auto reference=s;
                if(apron)reference.ctx[ctx].clamp=2u|(1ull<<4)|(2ull<<14);
                ++g_setup_generation;draw(reference,stock+i,3);++g_setup_generation;
            }
        }
    }
    flush_all();
    const auto picture=hw::scene_picture({0,10,0,0,0,width,height,0,false,false});
    need(picture.width==width && picture.height==height,"world scene target");
    constexpr auto pitch=width*4;
    auto raw=make_buffer(std::uint64_t(pitch)*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(raw,pitch);submit();
    const auto pixels=read_pixels(raw,std::uint64_t(pitch)*height);wgpuBufferRelease(raw);
    for(unsigned version=0;version<2;++version) {
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)for(unsigned left:{32u,96u,176u}) {
            const auto at=(24+version*20+y)*width+x+left;
            need(pixels[at]==pixels[at+32],"resident world differs from original material/coverage");
        }
        const auto center=(28+version*20)*width+39;
        need((pixels[center]&0xffffff)==(version?0xfe00u:0xfeu),"world palette or neighboring atlas cell sampled");
        need(pixels[center-7]!=pixels[center-7+64],"arbitrary UV was incorrectly atlas-clamped");
    }
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);hw::export_dirty_surfaces(encoder);
    auto commands=wgpuCommandEncoderFinish(encoder,nullptr);wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
    std::vector<U> memory,clut;U scale=0;read_state(memory,scale,clut);need(scale==1,"world exact depth density");
    for(unsigned version=0;version<2;++version)for(unsigned x:{36u,68u,100u,132u,180u,212u}) {
        const unsigned y=28+version*20;
        const auto offset=depth*256+(x/64+y/32*10)*8192+g_offz32[y%32][x%64];
        need(memory[offset/4]==z+version,"resident world exact depth changed");
    }
    std::cout<<"PASS resident world material: source camera, arbitrary/cell UV, rectangle alpha, both contexts, live CLUT, exact depth\n";
}
int run(const char *folder) {
    build_tables();g_options.widescreen=true;need(init(Mode::primary),"headless WGPU init");
    auto info=WGPU_ADAPTER_INFO_INIT;need(wgpuAdapterGetInfo(g_adapter,&info)==WGPUStatus_Success,"adapter identity");
    std::cout<<"adapter="<<std::string(info.device.data,info.device.length)<<" backend="<<int(info.backendType)<<'\n';wgpuAdapterInfoFreeMembers(info);
    hw::Context context{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kSourceMemoryShader};
    need(g_pc_scene=hw::scene_init(context),"native HW init");
    at1_scene_capture::configure(true);
    const ::at1::camera::AspectRatio aspects[]={{4,3},{16,10},{16,9},{21,9},{4,3}};
    unsigned index=0;
    for(const auto aspect:aspects) {
        const U height=288,width=height*aspect.width/aspect.height;
        const float scale=::at1::camera::x_scale(aspect);
        native_scene_extent(width,height,640,448,true,{},false,aspect);
        ::at1::camera::publish_x_scale(scale);
        auto s=target();
        need(draw_native_geometry(s,box(unsigned(at1_geometry::Family::offscreen),0,0,640,448,0x80000000,scale,false)),"native clear ingress");
        constexpr U colors[]={0x800000ff,0x8000ff00,0x80ff0000,0x8000ffff,0x80ff00ff,0x80ffff00,0x80ffffff,0x808080ff};
        constexpr unsigned families[]={0,1,2,3,5,6,7,8}; // no claim about the unmigrated HiP author
        for(unsigned i=0;i<8;++i) {
            const auto d=box(families[i],250.f,20.f+50*i,390.f,45.f+50*i,colors[i],scale,true);
            need(draw_native_geometry(s,d),"native family ingress");
        }
        // A substitutable source-plane kick gets a receipt only after its
        // primitive enters the ordered batch. Ordinary off-scissor material
        // belongs to the unchanged GS draw, including its wide-only output.
        const auto source_sprite=[&](float l,float t,float r,float b,U color) {
            auto d=box(unsigned(at1_geometry::Family::qmap),l+1728,t+1824,r+1728,b+1824,color,scale,true);
            d.header.flags|=at1_geometry::source_plane;
            return d;
        };
        const auto typed=source_sprite(300,5,340,10,0x80ffffff);
        const auto before_kick=g_batch.prims.size();
        need(replace_native_geometry_kick(s,typed) && g_batch.prims.size()==before_kick+kPrimWords,
            "accepted typed kick did not record exactly one primitive");
        auto split=typed;
        split.header.count=4;
        split.vertices[2]=split.vertices[0];split.vertices[3]=split.vertices[1];
        need(!replace_native_geometry_kick(s,split) && g_batch.prims.size()==before_kick+kPrimWords,
            "multi-shape replacement partially appended");
        const auto outside=source_sprite(-32,4,-16,10,0x8000ffff);
        const auto before_fallback=g_commands.size();
        need(!replace_native_geometry_kick(s,outside) && g_batch.prims.size()==before_kick+kPrimWords &&
            g_commands.size()==before_fallback,"off-scissor typed kick claimed work or changed geometry");
        if (!index) {
            // A real IMAGE fragment is waiting for the next admitted draw.
            // A well-formed but fully clipped replacement may not publish it.
            State image{};
            image.bitbltbuf=(0x3500ull<<32)|(1ull<<48);
            image.trxreg=4ull|(1ull<<32);
            image_begin(image);
            constexpr std::array<std::uint8_t,16> texels{
                0,0,0,128, 1,2,3,128, 4,5,6,128, 7,8,9,128};
            image_data(texels.data(),1); // a subpixel fragment cannot upload
            image_data(texels.data()+1,texels.size()-1);
            need(g_image.active && g_image.pending.size()==texels.size(),"missing pending image fixture");
            const auto generation=g_setup_generation, serials=g_setup_serials;
            const auto commands=g_commands.size(), prims=g_batch.prims.size();
            at1_geometry::Draw floor{};
            floor.header={3,0,scale,at1_geometry::world|at1_geometry::source_plane,
                          3,unsigned(at1_geometry::Family::floor),{}};
            floor.vertices[0]=outside.vertices[0];
            floor.vertices[1]=outside.vertices[1];
            floor.vertices[2]=outside.vertices[1]; floor.vertices[2].y+=6;
            need(!replace_native_geometry_kick(s,floor),"clipped image-adjacent floor kick accepted");
            need(g_image.active && g_image.pending.size()==texels.size() && !g_image.done &&
                 g_setup_generation==generation && g_setup_serials==serials &&
                 g_commands.size()==commands && g_batch.prims.size()==prims,
                 "refused typed kick published a pending image or mutated the ordered setup");
            flush_image();
            need(!g_image.active && g_image.done==4 && g_image.pending.empty(),
                 "pending image no longer completes in its explicit owner");
        }
        Vertex stock[2]{};
        for(unsigned i=0;i<2;++i) {
            const auto &v=outside.vertices[i];
            stock[i].x=unsigned(v.x*16);stock[i].y=unsigned(v.y*16);stock[i].z=v.z;
            stock[i].r=v.rgba&255;stock[i].g=(v.rgba>>8)&255;stock[i].b=(v.rgba>>16)&255;
            stock[i].a=v.rgba>>24;stock[i].q=v.q;stock[i].f=v.fog;
        }
        draw(s,stock,2); // only the unowned branch emits the original kick
        // One draw crosses the inline/spill boundary. Layout and command
        // order both matter: five overlapping opaque sprites must end green.
        auto sprites=box(unsigned(at1_geometry::Family::decor),295,12,345,16,0x800000ff,scale,true);
        sprites.header.count=10;
        for(unsigned i=1;i<5;++i) {
            sprites.vertices[2*i]=sprites.vertices[0];
            sprites.vertices[2*i+1]=sprites.vertices[1];
        }
        sprites.vertices[8].rgba=sprites.vertices[9].rgba=0x8000ff00;
        need(draw_native_geometry(s,sprites),"native geometry spill ingress");
        // Reject a mixed line transaction before submitting even its first
        // ordinary shape. Check the live command and primitive frontier.
        auto rejected=box(unsigned(at1_geometry::Family::decor),10,4,16,5,0x80ffffff,scale,true);
        rejected.header.prim=1;
        rejected.header.count=4;
        rejected.vertices[2]=rejected.vertices[0];
        rejected.vertices[3]=rejected.vertices[1];
        rejected.vertices[3].x=200000.f;
        const auto prims=g_batch.prims.size(), commands=g_commands.size();
        need(!draw_native_geometry(s,rejected) && g_batch.prims.size()==prims && g_commands.size()==commands,
            "unsupported late shape changed the ordered draw frontier");
        // Malformed data also fails before mutating setup or recording any of
        // its earlier valid vertices. The same validation gates both entry points.
        const auto setup=g_setup_generation;
        const auto untouched=[&]{
            return g_setup_generation==setup && g_batch.prims.size()==prims && g_commands.size()==commands;
        };
        auto malformed=typed;
        malformed.vertices[1].q=std::numeric_limits<float>::quiet_NaN();
        need(!replace_native_geometry_kick(s,malformed) && untouched(),"invalid typed kick affected the frontier");
        malformed=sprites;
        malformed.vertices[9].u=std::numeric_limits<float>::infinity();
        need(!draw_native_geometry(s,malformed) && untouched(),"invalid late sprite affected the frontier");
        malformed=sprites;
        malformed.header.count=at1_geometry::max_vertices+1;
        need(!draw_native_geometry(s,malformed) && untouched(),"overlong typed command affected the frontier");
        // Signed coordinates outside the old 16-bit raster still cross the
        // native viewport. Large near-plane output exercises double clipping.
        at1_geometry::Draw triangle{};triangle.header={3,0,scale,at1_geometry::world,3,unsigned(at1_geometry::Family::vfx)};
        triangle.vertices[0]={-3.8e11f,440,12345,0x800000ff,0,0,1,255};
        triangle.vertices[1]={5.4e9f,440,12345,0x800000ff,0,0,1,255};
        triangle.vertices[2]={320,421,12345,0x800000ff,0,0,1,255};
        s.prim=triangle.header.prim;need(draw_native_geometry(s,triangle),"native triangle ingress");flush_all();
        const auto picture=hw::scene_picture({0x1180,10,0,0,0,640,448,0,false,false});
        need(picture.width==width&&picture.height==height,"native source reaches the current target");
        const U pitch=(width*4+255)&~255u;
        const auto bytes=std::uint64_t(pitch)*height;
        auto raw=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(raw,pitch);submit();
        auto pixels=read_pixels(raw,bytes);wgpuBufferRelease(raw);
        for(unsigned i=0;i<8;++i){
            const U x=width/2,y=U((32.5+50*i)*height/448);
            need((pixels[std::size_t(y)*(pitch/4)+x]&0xffffff)==(colors[i]&0xffffff),"native family draw missing from pixels");
        }
        const U kick_y=U(7.*height/448);
        need((pixels[std::size_t(kick_y)*(pitch/4)+width/2]&0xffffff)==0xffffff,
            "accepted source-plane kick did not reach the renderer");
        if (scale<1) {
            const auto side_x=U((0.5+(-24./640-0.5)*scale)*width);
            need((pixels[std::size_t(kick_y)*(pitch/4)+side_x]&0xffffff)==0xffff,
                "ordinary wide fallback did not render the refused kick");
        }
        const U spill_y=U(14.*height/448);
        need((pixels[std::size_t(spill_y)*(pitch/4)+width/2]&0xffffff)==0xff00,"native spill geometry changed the draw order");
        const U x=width/2,y=U(435.*height/448);
        need((pixels[std::size_t(y)*(pitch/4)+x]&0xffffff)==0xff,"near-plane native triangle missing from pixels");
        const auto path=std::string(folder)+"/native-"+std::to_string(index++)+".rgba";
        std::ofstream f(path,std::ios::binary);for(U row=0;row<height;++row)f.write(reinterpret_cast<const char*>(pixels.data()+row*(pitch/4)),width*4);need(bool(f),"pixel evidence output");
        std::cout<<"PASS typed-native-pixels "<<width<<'x'<<height<<" projection="<<scale<<" recorded="<<picture.triangles<<'\n';
    }
    indexed_atlas_kicks();
    const auto report=std::string(folder)+"/native-stages.json";auto *f=std::fopen(report.c_str(),"wb");need(f&&at1_scene_capture::write_report(f),"stage audit output");std::fclose(f);
    return 0;
}
}}
int main(int argc,char **argv)try {return argc==2?ps2::gs::gpu::run(argv[1]):2;}
catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
