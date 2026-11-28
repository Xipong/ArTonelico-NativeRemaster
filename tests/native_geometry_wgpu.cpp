// Controlled source geometry, real native GPU/HW recording and pixel readback.
// No game assets, gameplay, swapchain presents or timing claims are involved.
#include "geometry_gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace ps2::gs {void build_tables();}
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
    const auto report=std::string(folder)+"/native-stages.json";auto *f=std::fopen(report.c_str(),"wb");need(f&&at1_scene_capture::write_report(f),"stage audit output");std::fclose(f);
    return 0;
}
}}
int main(int argc,char **argv)try {return argc==2?ps2::gs::gpu::run(argv[1]):2;}
catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
