// Controlled source geometry, real native GPU/HW recording and pixel readback.
// No game assets, gameplay, swapchain presents or timing claims are involved.
#include "native_display_fixture.hpp"
#include "at1_qmap_records.hpp"
#include "render/gpu/scene/internal.hpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace {
unsigned visibility_dispatches{};
}
extern "C" void __real_at1VkEncoderDispatch(At1VkEncoder,const At1VkComputeDispatch *,std::size_t,
                                             const At1VkComputeUse *,std::size_t);
extern "C" void __wrap_at1VkEncoderDispatch(At1VkEncoder encoder,const At1VkComputeDispatch *dispatches,std::size_t count,
                                             const At1VkComputeUse *resources,std::size_t resource_count) {
    for (std::size_t i=0;i<count;++i)
        if (dispatches[i].pipeline==ps2::renderer::gpu::hw::g_gpu.world_indirect_compute) ++visibility_dispatches;
    __real_at1VkEncoderDispatch(encoder,dispatches,count,resources,resource_count);
}
namespace ps2::renderer {
std::uint64_t render_source_frame() noexcept { return 0; }
std::uint64_t input_source_frame() noexcept {return 1;}
}
namespace ps2::renderer::gpu {namespace {
using U=std::uint32_t;
std::uint64_t color_owner=0x701001u,depth_owner=0x702001u;
void need(bool value,const char *reason){if(!value)throw std::runtime_error(reason);}
std::vector<U> color_pixels(unsigned row_pitch) {
    flush_until(PresentationClock::time_point::max());wait_idle();
    const auto source=hw::scene_read_color(color_owner);
    need(bool(source),"native color owner");
    std::vector<U> linear;
    need(read_native_surface_pixels(source.color,source.width,source.height,At1VkImageAspect_Auto,linear),"native color readback");
    std::vector<U> output(std::size_t(row_pitch/4)*source.height);
    for(unsigned row=0;row<source.height;++row)
        std::copy_n(linear.data()+std::size_t(row)*source.width,source.width,output.data()+std::size_t(row)*(row_pitch/4));
    return output;
}
State target(unsigned width=640,unsigned height=448) {
    State s{};s.colclamp=1;s.prim=6;
    auto &c=s.ctx[0];c.frame=(0x1180u/32)|(10ull<<16);c.zbuf=(0x2000u/32)|(1ull<<32);
    c.native_color=color_owner;c.native_depth=depth_owner;c.native_width=width;c.native_height=height;
    c.xyoffset=(1728ull*16)|((1824ull*16)<<32);
    c.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    return s;
}
void publish_target(const State &s) {
    const auto &c=s.ctx[0];
    const auto psm=unsigned(c.frame>>24)&63u,zpsm=0x30u|(unsigned(c.zbuf>>24)&15u);
    hw::scene_surface_bindings({hw::SceneSurfaceBinding{c.native_color,c.native_depth,
        psm,zpsm,c.native_width,c.native_height},{}});
    hw::SceneBatch setup{};
    setup.width=c.native_width;setup.height=c.native_height;
    setup.color_format=psm;setup.depth_format=zpsm;
    setup.color_resource=c.native_color;setup.depth_resource=c.native_depth;setup.initialize_surfaces=true;
    hw::scene_display_target(setup);
}
std::vector<U> exact_depth(std::vector<U> *floating=nullptr) {
    wait_idle();
    const auto encoder=at1VkBeginEncoding(g_device);
    hw::scene_export_depth(encoder,color_owner);
    const auto command=at1VkEncoderFinish(encoder);
    need(command && at1VkSubmit(g_device,1,&command),"submit explicit native depth export");
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    const auto surface=hw::scene_read_surface(color_owner);
    need(bool(surface),"native depth owner");
    std::vector<U> pixels;
    need(read_native_surface_pixels(surface.integer,surface.color.width,surface.color.height,
        At1VkImageAspect_Auto,pixels),"native exact depth readback");
    if(floating) need(read_native_surface_pixels(surface.depth,surface.color.width,surface.color.height,
        At1VkImageAspect_Depth,*floating),"native D32 attachment readback");
    return pixels;
}
void stock_clear(const State &s,unsigned width,unsigned height) {
    std::array<Vertex,2> corners{};
    for(unsigned i=0;i<corners.size();++i) {
        auto &v=corners[i];
        v.x=(1728+i*width)*16;v.y=(1824+i*height)*16;
        v.a=128;v.q=1;v.f=255;
    }
    draw(s,corners.data(),int(corners.size()),{});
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
    for(unsigned axis=0;axis<3;++axis)camera.axes[axis][axis]=object.billboard[axis][axis]=1.f;
    object.anchor={0,0,0,1};
    return object;
}
void actor_rectangle_visibility() {
    constexpr unsigned width=64,height=32;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    const auto sample=[&](unsigned kind,unsigned &dispatches) {
        ++color_owner;++depth_owner;
        auto s=target(width,height);
        s.ctx[0].frame|=std::uint64_t(PSMCT24)<<24;
        s.ctx[0].zbuf=(0x2000u/32)|(10ull<<24);
        s.ctx[0].test=0x50000u;
        publish_target(s);
        auto clear=s;clear.ctx[0].test=0;stock_clear(clear,width,height);
        const auto before=visibility_dispatches;
        auto sprite=world_shape(0xb51001+kind,scene_source::WorldTopology::rectangle,{{48,4},{80,24}},0x80853311u);
        sprite.source.kind=kind;
        draw_world_geometry(s,sprite);
        sprite=world_shape(0xb51011+kind,scene_source::WorldTopology::rectangle,{{76,5},{88,24}},0x800040ffu);
        sprite.source.kind=kind;
        draw_world_geometry(s,sprite);
        auto colors=color_pixels(width*4);
        auto zs=exact_depth();
        dispatches=visibility_dispatches-before;
        need((colors[10*width+56]&0xffffffu)==0x853311u,"actor test draws the viewport-clipped sprite");
        need((colors[10*width+30]&0xffffffu)==0u && zs[10*width+30]==0u,
             "outside actor sprite does not touch the target");
        return std::pair{std::move(colors),std::move(zs)};
    };
    unsigned general{},actor{};
    const auto reference=sample(scene_source::qmap_rectangle,general);
    const auto actual=sample(scene_source::actor_sprite,actor);
    need(actual==reference,"actor roster preserves all color and raw depth pixels");
    if (hw::g_gpu.world_indirect_compute) {
        need(general!=0,"generic non-actor rectangle exercises separate visibility");
        need(actor==0,"authored actor rectangle does not dispatch visibility");
    }
    std::cout<<"PASS actor rectangle fixed roster: "<<general<<" → "<<actor<<" World visibility dispatches.\n";
}
void world_surface_pixels(unsigned scale) {
    constexpr unsigned width=64,height=32;
    native_scene_extent(width*scale,height*scale,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    ++color_owner;++depth_owner;
    auto s=target(width,height);
    s.ctx[0].tex0=(1ull<<14)|(6ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<35);
    publish_target(s);
    stock_clear(s,width,height);
    const auto rect=[](unsigned id,unsigned x,U color) {
        return world_shape(id,scene_source::WorldTopology::rectangle,
            {{float(x),4},{float(x+12),24}},color);
    };
    const auto copy=[&](unsigned id,unsigned x,unsigned sample_x) {
        auto object=rect(id,x,0x80808080u);
        object.prim|=16u|256u;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
        for(unsigned i=0;i<mesh->count;++i) mesh->vertices[i].uv={sample_x+0.5f,8.5f};
        object.geometry=mesh;
        return object;
    };
    const auto middle=copy(0xa10002,24,8),right=copy(0xa10003,44,28);
    const auto sample=[&](const auto &object) {
        draw_world_geometry(s,object,nullptr,{},nullptr,nullptr,color_owner);
    };
    constexpr U red=0x80452ca3u,green=0x8067b439u;
    draw_world_geometry(s,rect(0xa10001,4,red));
    sample(middle);
    sample(right);
    draw_world_geometry(s,rect(0xa10004,4,green));
    sample(middle);
    flush_all();
    const auto picture=hw::scene_picture({color_owner,width,height,1});
    need(picture.width==width*scale && picture.height==height*scale,"world surface extent");
    const auto pixels=color_pixels(picture.width*4);
    const auto pixel=[&](unsigned x) {return pixels[12*scale*picture.width+x*scale];};
    need(pixel(8)==green && pixel(28)==green && pixel(48)==red,
        "world materials must sample the ordered native surface generation");
    std::cout<<"PASS World self-sampling at "<<scale<<"x retains each ordered color generation\n";
}
void world_offscreen_surface_pixels() {
    constexpr unsigned width=64,height=32;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    ++color_owner;++depth_owner;
    auto source=target(width,height);
    const auto source_color=color_owner;
    publish_target(source);
    stock_clear(source,width,height);
    const auto rect=[](unsigned id,unsigned x,U color) {
        return world_shape(id,scene_source::WorldTopology::rectangle,
            {{float(x),4},{float(x+12),24}},color);
    };
    constexpr U red=0x80452ca3u,green=0x8067b439u;
    draw_world_geometry(source,rect(0xa20001,4,red));

    ++color_owner;++depth_owner;
    auto dest=target(width,height);
    dest.ctx[0].tex0=(1ull<<14)|(6ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<35);
    const unsigned psm=unsigned(dest.ctx[0].frame>>24)&63u;
    const unsigned zpsm=0x30u|(unsigned(dest.ctx[0].zbuf>>24)&15u);
    hw::scene_surface_binding({color_owner,depth_owner,psm,zpsm,width,height});
    hw::SceneBatch setup{};
    setup.width=width;setup.height=height;setup.color_format=psm;setup.depth_format=zpsm;
    setup.color_resource=color_owner;setup.depth_resource=depth_owner;setup.initialize_surfaces=true;
    hw::scene_display_target(setup);
    stock_clear(dest,width,height);
    const auto sample=[&](unsigned id,unsigned x) {
        auto object=rect(id,x,0x80808080u);
        object.prim|=16u|256u;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
        for(unsigned i=0;i<mesh->count;++i) mesh->vertices[i].uv={8.5f,8.5f};
        object.geometry=mesh;
        draw_world_geometry(dest,object,nullptr,{},nullptr,nullptr,source_color);
    };
    sample(0xa20002,4);
    sample(0xa20003,24);
    draw_world_geometry(source,rect(0xa20004,4,green));
    sample(0xa20005,44);
    flush_all();
    const auto pixels=color_pixels(width*4);
    need(pixels[12*width+8]==red && pixels[12*width+28]==red && pixels[12*width+48]==green,
        "multiple world readers keep the old offscreen image after its writer advances");
    std::cout<<"PASS World offscreen readers see their ordered color, including after a bank rewrite\n";
}
void atlas_kicks() {
    constexpr unsigned width=640,height=448,palette_a=0x3000,palette_b=0x3040,texture=0x3100,depth=0x1200;
    constexpr U z=0x5500;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    const auto upload=[](scene_source::ImageSource source,unsigned psm,unsigned w,unsigned h,const void *data,std::size_t bytes) {
        publish_image({{source.object,source.part,source.bank},w,h,psm,
            {static_cast<const std::uint8_t *>(data),bytes}});
    };
    constexpr scene_source::ImageSource indexed{0x600000u,0,0},direct{0x600200u,0,0};
    std::array<std::uint8_t,64> texels{};
    for(unsigned i=0;i<64;++i)texels[i]=(i%8==1 || i%8==2) && (i/8==1 || i/8==2);
    upload(indexed,PSMT8,8,8,texels.data(),sizeof texels);
    std::array<U,64> rgba{};
    for(unsigned i=0;i<64;++i)rgba[i]=texels[i] ? 0x800000ffu : 0x80ff0000u;
    upload(direct,PSMCT32,8,8,rgba.data(),sizeof rgba);
    for(unsigned palette:{palette_a,palette_b}) {
        std::array<U,256> colors{};colors[0]=0x80ff0000;colors[1]=palette==palette_a?0x800000ff:0x8000ff00;
        upload({0x600100u,1,unsigned(palette==palette_b)},PSMCT32,16,16,colors.data(),sizeof colors);
    }
    ++color_owner;++depth_owner;
    auto s=target();s.ctx[0].frame=10ull<<16;s.ctx[0].zbuf=depth/32u;
    publish_target(s);stock_clear(s,width,height);
    for(unsigned version=0;version<3;++version) {
        const bool paletted=version<2;
        const auto image_source=paletted ? indexed : direct;
        const unsigned ctx=version&1u;if(ctx)s.ctx[ctx]=s.ctx[0];
        auto &c=s.ctx[ctx];
        c.tex0=texture|(1ull<<14)|(3ull<<26)|(3ull<<30)|(1ull<<34);
        c.tex1=(1u<<5)|(1u<<6);c.alpha=0x44u;c.test=0x30000u;
        scene_source::PaletteSource palette{};
        if(paletted) {
            c.tex0|=(std::uint64_t(PSMT8)<<20)|(std::uint64_t(version?palette_b:palette_a)<<37);
            palette={{0x600100u,1,version},0,256,0,0,scene_source::PaletteSource::Order::index8};
            need(select_palette(palette),"owned source palette selection");
        }
        const at1::hud_source::TextureSource sample{c.tex0,image_source,palette};
        constexpr unsigned origins[]{32,96,176,240};
        for(unsigned kind=0;kind<4;++kind)for(bool resident:{false,true}) {
            const bool rectangle=kind==2,apron=kind==0,mirrored=kind==3;
            const unsigned x=origins[kind]+unsigned(resident)*32,y=24+version*20;
            s.prim=(rectangle?0x176u:0x174u)|(ctx<<9);
            Vertex stock[4]{};
            auto mesh=std::make_shared<scene_source::WorldGeometry>();
            mesh->revision=1;mesh->count=rectangle?2:4;
            mesh->topology=rectangle?scene_source::WorldTopology::rectangle:scene_source::WorldTopology::strip;
            scene_source::WorldDraw object;
            object.resource=object.instance=0x10000+version*0x1000+kind*0x100+unsigned(resident);
            object.lifetime=73;object.frame=1;object.geometry=mesh;object.tex0=c.tex0;object.prim=unsigned(s.prim);
            object.image_source=image_source;object.palette_source=palette;
            if(apron)object.atlas_cell=std::array{1,1,2,2};
            object.source.version=scene_source::qmap_version;
            object.source.kind=rectangle?scene_source::qmap_rectangle:scene_source::qmap_quad;
            auto &camera=object.source.camera;
            camera.identity=camera.generation=camera.sample=1;
            for(unsigned i=0;i<4;++i)camera.view[i][i]=camera.projection[i][i]=1.f;
            camera.view[3]={2,4,6,1};camera.projection[3][3]=2.f;
            camera.eye={-2,-4,-6,1};camera.bias_zoom={0,0,1,0};
            for(unsigned i=0;i<3;++i)camera.axes[i][i]=object.billboard[i][i]=1.f;
            object.anchor={4,4,4,1};
            object.tint=rectangle?0x40808080u:0x80808080u;object.fog=rectangle?173.f:255.f;
            for(unsigned i=0;i<mesh->count;++i) {
                const unsigned ix=rectangle?i:i&1,iy=rectangle?i:i>>1;
                const unsigned zi=z+version-(rectangle?2-2*i:0);
                auto &v=stock[i];
                v.x=(1728+x+ix*8)*16;v.y=(1824+y+iy*8)*16;v.z=zi;
                v.u=(mirrored ? 5-ix*3 : (apron||rectangle?1:0)+ix*(apron||rectangle?2:3))*16;
                v.v=(1+iy*2)*16;
                v.r=v.g=v.b=128;v.a=rectangle?64:128;v.f=rectangle?173:255;v.q=1.f;
                auto &local=mesh->vertices[i];
                local.local={float(2*(1728+x+ix*8)-6),float(2*(1824+y+iy*8)-8),float(2*zi-10),1};
                local.uv={float(v.u)/16.f,float(v.v)/16.f};local.rgba=0x80808080u;
            }
            if(mirrored && resident) {
                // A reversed U must still protect the high-contrast rows on V.
                constexpr std::array<std::int16_t,7> row{7,5,1,1,2,-5,2};
                const auto cell=at1_qmap_records::cell(reinterpret_cast<const std::uint8_t *>(row.data()));
                if(cell)object.atlas_cell=at1_qmap_records::atlas_bounds(*mesh,*cell);
            }
            if(resident) {draw_world_geometry(s,object);continue;}
            if(rectangle)draw(s,stock,2,sample);
            else for(unsigned i=0;i<2;++i) {
                auto reference=s;
                if(apron || mirrored)
                    reference.ctx[ctx].clamp=10u|(1ull<<4)|((mirrored?5ull:2ull)<<14)|(1ull<<24)|(2ull<<34);
                ++g_setup_generation;draw(reference,stock+i,3,sample);++g_setup_generation;
            }
        }
    }
    flush_all();
    const auto picture=hw::scene_picture({color_owner,width,height,1});
    need(picture.width==width && picture.height==height,"world scene target");
    constexpr auto pitch=width*4;
    const auto pixels=color_pixels(pitch);
    for(unsigned version=0;version<3;++version) {
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)for(unsigned left:{32u,96u,176u,240u}) {
            const auto at=(24+version*20+y)*width+x+left;
            need(pixels[at]==pixels[at+32],version==2 ? "direct atlas taps escaped the selected cell" : "indexed world differs from original material/coverage");
        }
        const auto center=(28+version*20)*width+39;
        need((pixels[center]&0xffffff)==(version==1?0xfe00u:0xfeu),"world palette or neighboring atlas cell sampled");
        const auto mirrored=(24+version*20)*width+272;
        need(pixels[mirrored]!=pixels[mirrored+7],"mirrored atlas test needs distinct visible columns");
        need(pixels[center-7]!=pixels[center-7+64],"arbitrary UV was incorrectly atlas-clamped");
    }
    const auto depths=exact_depth();
    for(unsigned version=0;version<3;++version)for(unsigned x:{36u,68u,100u,132u,180u,212u,244u,276u}) {
        const unsigned y=28+version*20;
        need(depths[y*width+x]==z+version,"resident world exact depth changed");
    }
    std::cout<<"PASS resident world material: source camera, arbitrary/cell UV, rectangle alpha, both contexts, immutable palettes, direct RGBA, exact depth\n";
}
void qmap_coplanar_surfaces(scene_source::WorldTopology topology,unsigned base) {
    constexpr unsigned width=64,height=32;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    ++color_owner;++depth_owner;
    auto state=target(width,height);
    state.ctx[0].zbuf=(0x2000u/32)|(2ull<<24); // writable Z16
    state.ctx[0].test=0x50000u; // GEQUAL
    publish_target(state);
    stock_clear(state,width,height);

    // Both strips lie on z = 200.125 + 0.375*y. Only the first has
    // integer endpoints. The second must win every tie in the overlap.
    using T=scene_source::WorldTopology;
    const auto surface=[&](unsigned id,float y,U color) {
        const float end=y+16;
        auto object=topology==T::fan ?
            world_shape(id,topology,{{4,y},{60,y},{60,end},{4,end}},color) :
            topology==T::triangles ?
            world_shape(id,topology,{{4,y},{60,y},{4,end},{4,end},{60,y},{60,end}},color) :
            world_shape(id,topology,{{4,y},{4,end},{32,y},{32,end},{60,y},{60,end}},color);
        object.prim=unsigned(topology);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
        for(unsigned i=0;i<mesh->count;++i) {
            auto &local=mesh->vertices[i].local;
            local[2]=2.f*(200.125f+0.375f*(local[1]*.5f-1824.f));
        }
        object.geometry=mesh;
        draw_world_geometry(state,object);
    };
    surface(base,5,0x800000ffu);
    surface(base+1,4,0x8000ff00u);
    flush_all();
    hw::scene_picture({color_owner,width,height,1});
    const auto color=color_pixels(width*4);
    const auto depth=exact_depth();
    for(unsigned y=5;y<20;++y)for(unsigned x=5;x<59;++x) {
        const auto i=y*width+x;
        need((color[i]&0xffffffu)==0xff00u,"coplanar Qmap surface lost a scanline");
        need(depth[i]==unsigned(200.125f+0.375f*(y+0.5f)),"Qmap surface rounded depth before interpolation");
    }
    std::cout<<"PASS coplanar Qmap topology "<<unsigned(topology)<<" preserves GEQUAL order and pixel depth\n";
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
    ++color_owner;++depth_owner;
    auto state=target(width,height);
    auto &layout=state.ctx[0];
    layout.frame=color_bp/32u|(1ull<<16)|(1ull<<24); // CT24
    layout.zbuf=depth_bp/32u; // Z32, writable
    layout.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    layout.test=0x50000u; // GEQUAL Z, no alpha test
    publish_target(state);
    hw::SceneSurfaceValue seed;
    seed.color_resource=color_owner;seed.depth_resource=depth_owner;
    seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
    seed.color.assign(width*height,0x80000000u);seed.integer.assign(z.begin(),z.end());
    seed.depth.resize(z.size());
    seed.exact_float=1;
    for(std::size_t i=0;i<z.size();++i)seed.depth[i]=std::bit_cast<U>(float(std::min(z[i],0xffffffu))/16777216.f);
    hw::scene_restore_surface_values({std::move(seed)});
    auto object=world_shape(0x900001,scene_source::WorldTopology::rectangle,
        {{4,4},{60,28}},0x80000000u|rgb);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
    for (unsigned i=0;i<mesh->count;++i) mesh->vertices[i].local[2]=float(2u*source_z);
    object.geometry=mesh;
    draw_world_geometry(state,object);
    flush_all();
    const auto picture=hw::scene_picture({color_owner,width,height,1});
    need(picture.width==width && picture.height==height,"native Z32 target extent");
    const auto rgba=color_pixels(width*4);
    constexpr unsigned row=16,left=12,right=48;
    need((rgba[row*width+right]&0xffffffu)==rgb,"World Z32 control passes against a smaller integer");
    need((rgba[row*width+left]&0xffffffu)==0,"World Z32 GEQUAL rejects a larger raw value even at the float ceiling");

    const auto depth_values=exact_depth();
    const auto raw_at=[&](unsigned column){return depth_values[row*width+column];};
    need(raw_at(left)==near_z && raw_at(right)==source_z,"World Z32 GEQUAL preserves or writes the exact raw value");
    layout.zbuf|=1ull<<24; // Interpret the same raw plane as Z24.
    layout.alpha=0x48u;
    auto masked=world_shape(0x900002,scene_source::WorldTopology::rectangle,
        {{4,4},{60,28}},0x80000000u|rgb);
    masked.prim|=64u;
    auto near_mesh=std::make_shared<scene_source::WorldGeometry>(*masked.geometry);
    for(unsigned i=0;i<near_mesh->count;++i) near_mesh->vertices[i].local[2]=96.f;
    masked.geometry=near_mesh;
    draw_world_geometry(state,masked);
    flush_all();
    hw::scene_picture({color_owner,width,height,1});
    const auto masked_pixels=color_pixels(width*4);
    const auto masked_depth=exact_depth();
    need((masked_pixels[row*width+left]&0xffffffu)==rgb && masked_depth[row*width+left]==48u,
        "World Z24 comparison masks the previous Z32 high bits");
    need((masked_pixels[row*width+right]&0xffffffu)==rgb && masked_depth[row*width+right]==source_z,
        "World Z24 comparison still rejects a larger in-range raw value");
    std::cout<<"PASS native World Z32 and masked Z24 GEQUAL around the Depth32Float ceiling\n";
}
void world_attachment_materials() {
    constexpr unsigned width=64,height=32;
    constexpr U initial_color=0x4c755a22u;
    native_scene_extent(width,height,width,height,false);
    ::at1::camera::publish_x_scale(1.f);
    ++color_owner;++depth_owner;
    auto s=target(width,height);
    auto &c=s.ctx[0];
    c.frame=1ull<<16 | 1ull<<24 | 0x0000ff00ull<<32; // CT24, preserve green and alpha
    c.zbuf=0x2000u/32u | 1ull<<24; // writable Z24
    c.test=1u | (5u<<1) | (64u<<4) | (2u<<12) | 0x50000u; // A>=64, ZB_ONLY, Z>=
    publish_target(s);
    hw::SceneSurfaceValue seed;
    seed.color_resource=color_owner;seed.depth_resource=depth_owner;
    seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
    seed.color.assign(width*height,initial_color);
    seed.integer.assign(width*height,0);
    seed.depth.assign(width*height,0);
    seed.exact_float=1;
    hw::scene_restore_surface_values({std::move(seed)});

    unsigned id=0x900100;
    const auto rectangle=[&](unsigned x,unsigned z,U rgba,bool blend) {
        auto object=world_shape(id++,scene_source::WorldTopology::rectangle,
            {{float(x),4},{float(x+12),28}},rgba);
        if(blend) object.prim|=64u;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
        for(unsigned i=0;i<mesh->count;++i) mesh->vertices[i].local[2]=float(2u*z);
        object.geometry=mesh;
        draw_world_geometry(s,object);
    };
    c.alpha=0x48u; // Cd + floor(Cs * As / 128)
    rectangle(4,200,0x407f10e0u,true);
    rectangle(4,240,0x20ff20ffu,true); // color untouched, Z advanced
    rectangle(4,220,0x40ff20ffu,true); // rejected by the depth-only update
    c.alpha=0x42u; // Cd - ceil(Cs * As / 128)
    rectangle(24,260,0x40811005u,true);
    rectangle(44,280,0x40551099u,false);
    rectangle(44,300,0x20ff20ffu,false);
    rectangle(44,290,0x40ff20ffu,false);
    c.alpha=0x48u;
    s.fogcol=0x202020u;
    auto overlap=world_shape(id++,scene_source::WorldTopology::triangles,
        {{18,4},{23,4},{18,28},{18,4},{23,4},{18,28}},0x40a0a0a0u);
    overlap.prim|=64u|32u; // ABE and FGE
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*overlap.geometry);
    for(unsigned i=0;i<mesh->count;++i) {
        mesh->vertices[i].local[2]=i<3 ? 640.f : 620.f;
        mesh->vertices[i].fog=128.f;
    }
    overlap.geometry=mesh;
    draw_world_geometry(s,overlap);
    flush_all();
    hw::scene_picture({color_owner,width,height,1});
    const auto rgba=color_pixels(width*4);
    std::vector<U> floating;
    const auto z=exact_depth(&floating);
    const auto check=[&](unsigned x,unsigned y,U color,U depth,const char *label) {
        const auto at=y*width+x;
        need(rgba[at]==color && z[at]==depth && floating[at]==std::bit_cast<U>(float(depth)/16777216.f),label);
    };
    check(8,16,0x4cb45a92u,240u,
        "World additive RGB and depth-only alpha failure");
    check(28,16,0x4c345a1fu,260u,
        "World reverse subtract rounds signed source and retains masked lanes");
    check(48,16,0x4c555a99u,300u,
        "World opaque RGB and depth-only alpha failure");
    check(20,10,0x4ca45a51u,320u,
        "World fogged addition respects depth order within a single overlapping mesh");
    check(1,16,initial_color,0u,
        "World attachment operations respect primitive coverage");
    std::cout<<"PASS World native attachment add, reverse subtract, opaque and RGB/Z masks (RGBA/R32/D32)\n";
}
int run(const char *folder) {
    g_options.widescreen=true;need(init(nullptr),"headless Vulkan init");
    auto info=At1VkDeviceInfo{};need(at1VkDeviceGetInfo(g_device,&info)==At1VkStatus_Success,"adapter identity");
    std::cout<<"adapter="<<std::string(info.device.data,info.device.length)<<" Vulkan"<<'\n';
    const ::at1::camera::AspectRatio aspects[]={{4,3},{16,10},{16,9},{21,9},{4,3}};
    unsigned index=0;
    for(const auto aspect:aspects) {
        const U height=288,width=height*aspect.width/aspect.height;
        const float scale=::at1::camera::x_scale(aspect);
        native_scene_extent(width,height,640,448,true,aspect);
        ::at1::camera::publish_x_scale(scale);
        auto s=target();
        publish_target(s);stock_clear(s,640,448);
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
        const auto picture=hw::scene_picture({color_owner,640,448,1});
        need(picture.width==width&&picture.height==height,"native source reaches the current target");
        const U pitch=(width*4+255)&~255u;
        const auto pixels=color_pixels(pitch);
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
    for(unsigned scale:{1u,2u})world_surface_pixels(scale);
    world_offscreen_surface_pixels();
    actor_rectangle_visibility();
    atlas_kicks();
    qmap_coplanar_surfaces(scene_source::WorldTopology::strip,0xa40001);
    qmap_coplanar_surfaces(scene_source::WorldTopology::fan,0xa40003);
    qmap_coplanar_surfaces(scene_source::WorldTopology::triangles,0xa40005);
    world_z32_compare_ceiling();
    world_attachment_materials();
    return 0;
}
}}
int main(int argc,char **argv)try {
    // Keep teardown before process-exit destruction of Vulkan-layer globals.
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer_lifetime;
    return argc==2?ps2::renderer::gpu::run(argv[1]):2;
}
catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
