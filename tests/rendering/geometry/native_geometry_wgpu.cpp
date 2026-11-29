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
void stock_clear(const State &s,unsigned width,unsigned height) {
    std::array<Vertex,2> corners{};
    for(unsigned i=0;i<corners.size();++i) {
        auto &v=corners[i];
        v.x=(1728+i*width)*16;v.y=(1824+i*height)*16;
        v.a=128;v.q=1;v.f=255;
    }
    draw(s,corners.data(),int(corners.size()));
}
scene_source::WorldDraw world_shape(unsigned id,scene_source::WorldTopology topology,
                                  std::initializer_list<std::array<float,2>> points,U rgba) {
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->topology=topology;mesh->count=unsigned(points.size());
    unsigned i=0;
    for(const auto &point:points) {
        auto &v=mesh->vertices[i++];
        v.local={2*(1728+point[0]),2*(1824+point[1]),400,1};v.rgba=rgba;
    }
    scene_source::WorldDraw object;
    object.resource=object.instance=id;object.lifetime=73;object.frame=1;object.geometry=mesh;
    const bool rectangle=topology==scene_source::WorldTopology::rectangle;
    object.prim=rectangle?6:3;
    object.source.version=scene_source::qmap_version;
    object.source.kind=rectangle?scene_source::qmap_rectangle:scene_source::qmap_quad;
    auto &camera=object.source.camera;
    camera.identity=camera.generation=camera.sample=1;
    for(unsigned axis=0;axis<4;++axis)camera.view[axis][axis]=camera.projection[axis][axis]=1.f;
    camera.projection[3][3]=2.f;camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
    for(unsigned axis=0;axis<3;++axis)camera.axes[axis][axis]=object.source.billboard[axis][axis]=1.f;
    object.source.anchor={0,0,0,1};
    return object;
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
    stock_clear(s,width,height);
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
            scene_source::WorldDraw object;
            object.resource=object.instance=0x10000+version*0x1000+kind*0x100+unsigned(resident);
            object.lifetime=73;object.frame=1;object.geometry=mesh;object.tex0=c.tex0;object.prim=unsigned(s.prim);
            if(apron)object.atlas_cell=std::array{1,1,2,2};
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
void world_z32_compare_ceiling() {
    constexpr unsigned width=64,height=32,color_bp=0x3b00,depth_bp=0x3c00;
    constexpr U near_z=0x01000020u,far_z=0x00fffffeu,source_z=0x00ffffffu;
    constexpr U rgb=0x00de6425u;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    std::array<U,width*height> z{};
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
        z[y*width+x]=x<width/2 ? near_z : far_z;
    State image{};
    image.bitbltbuf=(std::uint64_t(depth_bp)<<32)|(1ull<<48)|(0x30ull<<56);
    image.trxreg=width|(std::uint64_t(height)<<32);
    image_begin(image);
    image_data(reinterpret_cast<const std::uint8_t *>(z.data()),sizeof z);

    auto state=target();
    auto &layout=state.ctx[0];
    layout.frame=color_bp/32u|(1ull<<16)|(1ull<<24); // CT24
    layout.zbuf=depth_bp/32u; // Z32, writable
    layout.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    layout.test=0x50000u; // GEQUAL Z, no alpha test
    auto object=world_shape(0x900001,scene_source::WorldTopology::rectangle,
        {{4,4},{60,28}},0x80000000u|rgb);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
    for (unsigned i=0;i<mesh->count;++i) mesh->vertices[i].local[2]=float(2u*source_z);
    object.geometry=mesh;
    draw_world_geometry(state,object);
    flush_all();
    const auto picture=hw::scene_picture({color_bp,1,1,0,0,width,height,0,false,false});
    need(picture.width==width && picture.height==height,"native Z32 target extent");
    const auto read=make_buffer(width*height*4,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(read,width*4);submit();
    const auto rgba=read_pixels(read,width*height*4);
    wgpuBufferRelease(read);
    constexpr unsigned row=16,left=12,right=48;
    need((rgba[row*width+right]&0xffffffu)==rgb,"World Z32 control passes against a smaller integer");
    need((rgba[row*width+left]&0xffffffu)==0,"World Z32 GEQUAL rejects a larger raw value even at the float ceiling");

    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);hw::export_dirty_surfaces(encoder);
    const auto work=wgpuCommandEncoderFinish(encoder,nullptr);wgpuQueueSubmit(g_queue,1,&work);
    wgpuCommandBufferRelease(work);wgpuCommandEncoderRelease(encoder);
    std::vector<U> memory,clut;U scale=0;read_state(memory,scale,clut);
    const auto raw_at=[&](unsigned column){return memory[(depth_bp*256+g_offz32[row][column])/4];};
    need(scale==1 && raw_at(left)==near_z && raw_at(right)==source_z,"World Z32 GEQUAL preserves or writes the exact raw value");
    std::cout<<"PASS canonical World Z32 GEQUAL around the Depth32Float ceiling\n";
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
        stock_clear(s,640,448);
        constexpr U colors[]={0x800000ff,0x8000ff00,0x80ff0000,0x8000ffff,0x80ff00ff,0x80ffff00,0x80ffffff,0x808080ff};
        unsigned id=0x20000+index*0x100;
        const auto rectangle=[&](float left,float top,float right,float bottom,U rgba) {
            draw_world_geometry(s,world_shape(id++,scene_source::WorldTopology::rectangle,{{left,top},{right,bottom}},rgba));
        };
        for(unsigned i=0;i<8;++i) rectangle(250.f,20.f+50*i,390.f,45.f+50*i,colors[i]);
        rectangle(300,5,340,10,0x80ffffff);
        rectangle(-32,4,-16,10,0x8000ffff);
        for(unsigned i=0;i<5;++i)rectangle(295,12,345,16,i==4?0x8000ff00:0x800000ff);
        // A clipped persistent triangle crosses both sides of the native
        // aperture. Its local vertices remain available at every aspect.
        draw_world_geometry(s,world_shape(id++,scene_source::WorldTopology::triangles,
            {{-2500,440},{2500,440},{320,421}},0x800000ff));
        flush_all();
        const auto picture=hw::scene_picture({0x1180,10,0,0,0,640,448,0,false,false});
        need(picture.width==width&&picture.height==height,"native source reaches the current target");
        const U pitch=(width*4+255)&~255u;
        const auto bytes=std::uint64_t(pitch)*height;
        auto raw=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(raw,pitch);submit();
        auto pixels=read_pixels(raw,bytes);wgpuBufferRelease(raw);
        for(unsigned i=0;i<8;++i){
            const U x=width/2,y=U((32.5+50*i)*height/448);
            need((pixels[std::size_t(y)*(pitch/4)+x]&0xffffff)==(colors[i]&0xffffff),"resident world draw missing from pixels");
        }
        const U kick_y=U(7.*height/448);
        need((pixels[std::size_t(kick_y)*(pitch/4)+width/2]&0xffffff)==0xffffff,
            "center rectangle missing from the renderer");
        if (scale<1) {
            const auto side_x=U((0.5+(-24./640-0.5)*scale)*width);
            need((pixels[std::size_t(kick_y)*(pitch/4)+side_x]&0xffffff)==0xffff,
                "resident world did not cover the side aperture");
        }
        const U spill_y=U(14.*height/448);
        need((pixels[std::size_t(spill_y)*(pitch/4)+width/2]&0xffffff)==0xff00,"overlapping world objects changed draw order");
        const U x=width/2,y=U(435.*height/448);
        need((pixels[std::size_t(y)*(pitch/4)+x]&0xffffff)==0xff,"clipped resident triangle missing from pixels");
        const auto path=std::string(folder)+"/native-"+std::to_string(index++)+".rgba";
        std::ofstream f(path,std::ios::binary);for(U row=0;row<height;++row)f.write(reinterpret_cast<const char*>(pixels.data()+row*(pitch/4)),width*4);need(bool(f),"pixel evidence output");
        std::cout<<"PASS resident-world-pixels "<<width<<'x'<<height<<" projection="<<scale<<" recorded="<<picture.triangles<<'\n';
    }
    indexed_atlas_kicks();
    world_z32_compare_ceiling();
    const auto report=std::string(folder)+"/native-stages.json";auto *f=std::fopen(report.c_str(),"wb");need(f&&at1_scene_capture::write_report(f),"stage audit output");std::fclose(f);
    return 0;
}
}}
int main(int argc,char **argv)try {return argc==2?ps2::gs::gpu::run(argv[1]):2;}
catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
