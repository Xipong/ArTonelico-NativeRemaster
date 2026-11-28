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
    for(unsigned i=0;i<64;++i) texels[i]=(i%8==1 || i%8==2);
    upload(texture,PSMT8,8,8,texels.data(),sizeof(texels));
    const auto palette=[&](unsigned bp,U color) {
        std::array<U,256> colors{};
        colors[0]=0x80ff0000;colors[1]=color;
        upload(bp,PSMCT32,16,16,colors.data(),sizeof(colors));
    };
    palette(palette_a,0x800000ff);palette(palette_b,0x8000ff00);
    auto s=target();s.ctx[0].frame=10ull<<16;s.ctx[0].zbuf=depth/32u;
    need(draw_native_geometry(s,box(unsigned(at1_geometry::Family::offscreen),0,0,width,height,0x80000000,1,false)),
        "clear indexed atlas target");
    atlas_dma::Cell cell{1,1,2,2};
    unsigned first_clut=0;
    for(unsigned version=0;version<2;++version) {
        hw::scene_motion_capture(version!=0);
        const unsigned ctx=version;
        if(ctx) s.ctx[ctx]=s.ctx[0];
        auto &c=s.ctx[ctx];
        const unsigned pb=version?palette_b:palette_a;
        c.tex0=texture | (1ull<<14) | (std::uint64_t(PSMT8)<<20) | (3ull<<26) |
            (3ull<<30) | (1ull<<34) | (std::uint64_t(pb)<<37);
        c.tex1=(1u<<5)|(1u<<6); c.alpha=0x44u;c.test=0x30000u;
        s.prim=0x174u|(ctx<<9);
        load_clut(c.tex0,0);
        if(!version) first_clut=g_clut_slot;
        else need(g_clut_slot!=first_clut,"test did not change palette slots");
        const atlas_dma::Kick witness{cell,c.tex0,unsigned(s.prim)};
        for(bool apron:{false,true}) {
          const auto *binding=apron?&witness:nullptr;
          std::optional<atlas_dma::Scope> scope;
          if(binding)scope.emplace(*binding);
          for(bool typed:{false,true}) {
            const unsigned base_x=(typed?64u:32u)+(apron?0u:64u),base_y=24+version*20;
            atlas_dma::Proof source{};
            source.motion={81,(atlas_dma::epoch.load()<<32)|1u};
            auto &qmap=source.source;
            qmap.version=scene_source::qmap_version;qmap.kind=scene_source::qmap_quad;
            auto &camera=qmap.camera;
            camera.identity=camera.generation=camera.sample=1;
            for(unsigned i=0;i<4;++i) camera.view[i][i]=camera.projection[i][i]=1.f;
            camera.view[3]={2,4,6,1};
            camera.projection[3][3]=2.f;
            camera.eye={-2,-4,-6,1};camera.bias_zoom={0,0,1,0};
            for(unsigned i=0;i<3;++i) camera.axes[i][i]=qmap.billboard[i][i]=1.f;
            qmap.anchor={4,4,4,1}; // V*anchor = {6,8,10,1}, followed by a divide by W=2.
            for(unsigned i=0;i<4;++i)
                qmap.local[i]={float(2*(1728+base_x+(i&1)*8)-6),
                    float(2*(1824+base_y+(i>>1)*8)-8),float(2*(z+version)-10),1.f};
            const std::array<std::uint8_t,atlas_dma::quad_bytes> source_storage{};
            atlas_dma::quad_kick::Packet tracked(source,source_storage.data()+16);
            for(unsigned order=0;order<2;++order) {
                Vertex stock[3]{};
                for(unsigned i=0;i<3;++i) {
                    const unsigned k=order+i;
                    auto &v=stock[i];
                    v.x=(1728+base_x+(k&1)*8)*16;v.y=(1824+base_y+(k>>1)*8)*16;
                    v.z=z+version;v.u=(unsigned(apron)+(k&1)*(3-unsigned(apron)))*16;v.v=(1+(k>>1)*2)*16;
                    v.r=v.g=v.b=v.a=128;v.f=255;v.q=1.f;
                }
                if (!typed) {
                    if(apron)draw_atlas_cell_u(s,stock,3,cell);
                    else draw(s,stock,3);
                    continue;
                }
                const auto before=g_batch.prims.size();
                if(!order) {
                    auto shifted=source;
                    shifted.source.camera.projection[3][0]+=4.f;
                    atlas_dma::quad_kick::Packet other(shifted,source_storage.data()+16);
                    const atlas_dma::quad_kick::Armed wrong_camera(other,order);
                    need(!draw_native_qmap_kick(s,stock,3,binding,other.claim.endpoint) &&
                         g_batch.prims.size()==before,"mismatched camera claimed the old atlas triangle");
                }
                const atlas_dma::quad_kick::Armed armed(tracked,order);
                need(atlas_dma::quad_kick::active,"typed atlas scope setup");
                const auto &endpoint=tracked.claim.endpoint;
                auto unowned=witness;unowned.cell.right++;
                need(!draw_native_qmap_kick(s,stock,3,&unowned,endpoint) && g_batch.prims.size()==before,
                    "unowned atlas cell accepted");
                if(apron) {
                    stock[0].u+=1;
                    need(!draw_native_qmap_kick(s,stock,3,binding,endpoint) && g_batch.prims.size()==before,
                        "unsupported cell sampler accepted");
                    stock[0].u-=1;
                }
                need(draw_native_qmap_kick(s,stock,3,binding,endpoint),"exact atlas camera kick was not recorded");
                const auto *record=g_batch.prims.data()+g_batch.prims.size()-kPrimWords;
                const auto *setup=g_batch.setups.data()+record[0]*kSetupWords;
                need(record[24]==z+version && setup[18]==(apron?(1u|2u<<16):0u) && setup[22]==g_clut_slot,
                    "typed atlas record lost exact Z, cell or live palette slot");
                if(version) {
                    need(!g_batch.motion.empty(),"motion capture lost the accepted atlas kick");
                    const auto &mark=g_batch.motion.back();
                    need(mark.primitive==g_batch.prims.size()/kPrimWords-1 && mark.shape==order &&
                        mark.part==endpoint.part && mark.lifetime==endpoint.lifetime,
                        "ordered atlas kick lost its motion identity");
                } else need(g_batch.motion.empty(),"untracked atlas kick allocated a motion entry");
            }
          }
        }
        for(bool apron:{false,true}) {
            const unsigned x=apron?288:256,y=24+version*20;
            atlas_dma::Proof proof{};
            proof.motion={83,(atlas_dma::epoch.load()<<32)|1u};
            proof.apron=apron;proof.cell=cell;
            auto &q=proof.source; auto &camera=q.camera;
            q.kind=scene_source::qmap_quad;q.version=scene_source::qmap_version;
            camera.identity=camera.generation=camera.sample=1;
            for(unsigned i=0;i<4;++i)camera.view[i][i]=camera.projection[i][i]=1.f;
            camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
            for(unsigned i=0;i<3;++i)camera.axes[i][i]=q.billboard[i][i]=1.f;
            q.anchor={0,0,0,1};
            Vertex stock[4]{};
            for(unsigned i=0;i<4;++i) {
                const unsigned sx=1728+x+(i&1)*8,sy=1824+y+(i>>1)*8;
                q.local[i]={float(sx),float(sy),float(z+version),1.f};
                auto &v=stock[i];
                v.x=sx*16;v.y=sy*16;v.z=z+version;
                v.u=(unsigned(apron)+(i&1)*(3-unsigned(apron)))*16;v.v=(1+(i>>1)*2)*16;
                v.r=v.g=v.b=v.a=128;v.f=255;v.q=1.f;
            }
            const auto before=g_batch.prims.size(),frontier=g_commands.size(),marks=g_batch.motion.size();
            const auto serial=g_setup_serials;
            const auto *lock=apron?&witness:nullptr;
            const auto unchanged=[&] {
                return g_batch.prims.size()==before && g_commands.size()==frontier && g_setup_serials==serial;
            };
            ++stock[3].x;
            need(!replace_native_qmap_quad(s,stock,lock,proof) && unchanged(),"fourth Qmap point split the transaction");
            --stock[3].x;
            if(apron) {
                ++stock[3].u;
                need(!replace_native_qmap_quad(s,stock,lock,proof) && unchanged(),"late sampler refusal mutated the atlas");
                --stock[3].u;
            }
            need(replace_native_qmap_quad(s,stock,lock,proof) && g_batch.prims.size()==before+2*kPrimWords,
                 "native atlas quad was not accepted as a whole");
            if(version)for(unsigned i=0;i<2;++i) {
                const auto &m=g_batch.motion[marks+i];
                need(m.shape==i && m.part==proof.motion.part && m.lifetime==proof.motion.lifetime,
                     "whole Qmap quad lost one of its ordered identities");
            }
        }
        // Two independent author points, not the diagonal of a rebuilt
        // triangle strip. Compare the stock RECT under the same half alpha,
        // texel/palette state and last-vertex depth.
        s.prim=0x176u|(ctx<<9);
        for(bool typed:{false,true}) {
            const unsigned base_x=typed?208u:176u,base_y=24+version*20;
            scene_source::Qmap rect{};
            rect.version=scene_source::qmap_version;rect.kind=scene_source::qmap_rectangle;
            auto &camera=rect.camera;
            camera.identity=camera.generation=camera.sample=1;
            for(unsigned i=0;i<4;++i)camera.view[i][i]=camera.projection[i][i]=1.f;
            camera.view[3]={2,4,6,1};
            camera.projection[3][3]=2.f;
            for(unsigned i=0;i<3;++i)rect.billboard[i][i]=1.f;
            rect.anchor={4,4,4,1};
            Vertex stock[2]{};
            for(unsigned i=0;i<2;++i) {
                const unsigned z_at=z+version-2+2*i;
                rect.local[i]={float(2*(1728+base_x+i*8)-6),float(2*(1824+base_y+i*8)-8),
                    float(2*z_at-10),1.f};
                auto &v=stock[i];
                v.x=(1728+base_x+i*8)*16;v.y=(1824+base_y+i*8)*16;
                v.z=z_at;v.u=(1+i*2)*16;v.v=(1+i*2)*16;v.r=v.g=v.b=128;v.a=64;v.f=173;v.q=1.f;
            }
            if(!typed) {draw(s,stock,2);continue;}
            std::array<Reg128,2> corners;
            need(field_camera::qmap_rect_corners(rect,corners),"RECT shared camera projection refused");
            at1_geometry::Draw draw{};
            draw.header={unsigned(s.prim),c.tex0,1.f,at1_geometry::world|at1_geometry::source_plane,
                2,unsigned(at1_geometry::Family::qmap),{}};
            for(unsigned i=0;i<2;++i) {
                const auto &p=corners[i];const auto &v=stock[i];
                need(p.w[0]==v.x && p.w[1]==v.y && p.w[2]==v.z && p.w[3]==2,"shared camera RECT differs");
                draw.vertices[i]={float(p.w[0])/16.f,float(p.w[1])/16.f,p.w[2],0x40808080,
                    float(v.u),float(v.v),1.f,v.f};
            }
            need(replace_native_geometry_kick(s,draw),"camera RECT did not reach native raster");
        }
    }
    flush_all();
    hw::scene_motion_capture(false);
    const auto picture=hw::scene_picture({0,10,0,0,0,width,height,0,false,false});
    need(picture.width==width && picture.height==height,"atlas scene target");
    constexpr auto pitch=width*4;
    auto raw=make_buffer(std::uint64_t(pitch)*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(raw,pitch);submit();
    const auto pixels=read_pixels(raw,std::uint64_t(pitch)*height);wgpuBufferRelease(raw);
    for(unsigned version=0;version<2;++version) {
        for(unsigned y=0;y<8;++y) for(unsigned x=0;x<8;++x) {
            const auto start=(24+version*20+y)*width+x;
            need(pixels[start+32]==pixels[start+64],"typed/indexed atlas pixels differ from stock cell");
            need(pixels[start+96]==pixels[start+128],"typed arbitrary UV differs from stock wrap/filter");
            need(pixels[start+256]==pixels[start+96] && pixels[start+288]==pixels[start+32],
                 "whole quad changed color or atlas sampling");
            need(pixels[start+176]==pixels[start+208],"typed camera RECT differs from stock alpha/CLUT");
        }
        const auto center=(28+version*20)*width+32+7;
        need((pixels[center]&0xffffff)==(version?0xfe00u:0xfeu),"wrong palette or neighboring cell sampled");
        need(pixels[center-7]!=pixels[center-7+64],"plain UV was clamped to the atlas cell");
        need((pixels[center-7+144+4]&0xffffff)!=0,"paired RECTs did not produce visible blended pixels");
    }
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    hw::export_dirty_surfaces(encoder);
    auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
    std::vector<U> memory,clut;
    U scale=0;
    read_state(memory,scale,clut);
    need(scale==1,"exact atlas depth readback density");
    for(unsigned version=0;version<2;++version) for(unsigned x:{36u,68u,100u,132u,180u,212u,260u,292u}) {
        const unsigned y=28+version*20;
        const auto offset=depth*256+(x/64+y/32*10)*8192+g_offz32[y%32][x%64];
        need(memory[offset/4]==z+version,"typed or stock atlas exact depth was lost");
    }
    std::cout<<"PASS typed atlas, whole Qmap quad and source RECT: source camera, arbitrary and cell UV, both contexts, live CLUT and exact color/depth\n";
}
void floor_fan_transactions() {
    constexpr unsigned width=640,height=448,depth=0x1200,tex=0x3100;
    const auto set_chart=[&](::at1::camera::AspectRatio aspect) {
        native_scene_extent(width,height,width,height,aspect!=::at1::camera::classic_aspect,{},false,aspect);
        ::at1::camera::publish_x_scale(::at1::camera::x_scale(aspect));
    };
    set_chart({4,3});
    State upload{};
    upload.bitbltbuf=(std::uint64_t(tex)<<32)|(1ull<<48);
    upload.trxreg=4ull|(4ull<<32);
    std::array<U,16> texels{};
    for(unsigned i=0;i<texels.size();++i)texels[i]=0x80000000u|((i*57&127)<<8)|(i*21&127);
    image_begin(upload);image_data(reinterpret_cast<const std::uint8_t *>(texels.data()),sizeof(texels));
    auto s=target();
    auto &ctx=s.ctx[0];
    ctx.frame=10ull<<16;ctx.zbuf=depth/32u;ctx.test=0x30000u;
    ctx.tex0=tex|(1ull<<14)|(2ull<<26)|(2ull<<30)|(1ull<<34);
    ctx.alpha=0x44;
    s.prim=0x5d; // STQ textured fan, IIP+ABE
    constexpr auto color=0x60808080u;
    const auto build_fan=[&](float shift) {
        at1_geometry::Draw d{};
        d.header={unsigned(s.prim),ctx.tex0,1.f,at1_geometry::world|at1_geometry::source_plane,
                  5,unsigned(at1_geometry::Family::floor),{}};
        d.motion_part=0x464c4401600000ull;d.motion_lifetime=17;
        const std::array<std::array<float,2>,5> xy{{{0,0},{16,0},{18,9},{13,18},{0,16}}};
        for(unsigned i=0;i<xy.size();++i)
            d.vertices[i]={1728+shift+xy[i][0],1824+72+xy[i][1],0x1200+i,color,
                           xy[i][0]/18.f,xy[i][1]/18.f,1.f+0.1f*i,255};
        return d;
    };
    need(draw_native_geometry(s,box(unsigned(at1_geometry::Family::offscreen),0,0,width,height,0x800f0f0f,1,false)),
         "floor fan clear");
    const auto old_path=[&](const at1_geometry::Draw &comparison) {
        for(unsigned i=2;i<comparison.header.count;++i) {
            auto tri=comparison;
            tri.header.prim=(tri.header.prim&~7u)|3u;
            tri.header.count=3;
            tri.vertices[1]=comparison.vertices[i-1];tri.vertices[2]=comparison.vertices[i];
            tri.motion_part|=i-2;
            need(replace_native_geometry_kick(s,tri),"original per-kick fixture refused");
        }
    };
    old_path(build_fan(44));

    auto valid=build_fan(96);
    auto partial=valid;
    partial.vertices[4].q=std::numeric_limits<float>::quiet_NaN();
    auto wide_only=valid;
    constexpr std::array<int,5> wide_x{-46,32,32,-16,-49};
    constexpr std::array<int,5> wide_y{104,108,118,129,121};
    for(unsigned i=0;i<5;++i) {
        wide_only.vertices[i].x=1728+wide_x[i];
        wide_only.vertices[i].y=1824+wide_y[i];
    }
    const auto commands=g_commands.size(),prims=g_batch.prims.size(),motion=g_batch.motion.size();
    const auto generation=g_setup_generation,serial=g_setup_serials;
    const auto unchanged=[&] {
        return g_batch.prims.size()==prims && g_batch.motion.size()==motion &&
               g_commands.size()==commands && g_setup_generation==generation && g_setup_serials==serial;
    };
    need(!replace_native_field_fan(s,partial) && unchanged(),"late invalid floor corner changed frontier");
    need(!replace_native_field_fan(s,wide_only) && unchanged(),"late outside floor triangle changed frontier");
    set_chart({16,9});wide_only.header.x_scale=.75f;
    auto last=at1_geometry::Shape{unsigned(s.prim&~7u)|3u,3,
        {wide_only.vertices[0],wide_only.vertices[3],wide_only.vertices[4]}};
    subtract_source_origin(last,ctx);
    PreparedNativeRaster probe;
    std::uint32_t setup[kSetupWords];
    make_setup(s,s.prim,setup);
    need(!prepare_native_kick(last,ctx,s.prim,probe) && hw::scene_unclipped_visible(setup,probe.words,0,nullptr),
         "final triangle is supposed to have only widescreen coverage");
    auto invisible=wide_only;
    invisible.vertices[0].x=1728-180;
    invisible.vertices[3].x=1728-170;
    invisible.vertices[4].x=1728-172;
    need(!replace_native_field_fan(s,invisible) && unchanged(),"beyond-aperture final triangle partly claimed");
    set_chart({4,3});wide_only.header.x_scale=1.f;

    auto alias=s;
    alias.ctx[0].tex0=ctx.tex0&~0x3fffull; // texture overlaps color
    auto aliased=valid;aliased.header.tex0=alias.ctx[0].tex0;
    need(!replace_native_field_fan(alias,aliased) && unchanged(),"feedback floor fan changed frontier");

    // Late refusal must not advance an unrelated earlier fragmented image.
    State pending{};
    pending.bitbltbuf=(0x3500ull<<32)|(1ull<<48);
    pending.trxreg=4ull|(1ull<<32);
    std::array<std::uint8_t,16> bytes{};
    image_begin(pending);image_data(bytes.data(),1);image_data(bytes.data()+1,bytes.size()-1);
    need(g_image.active && g_image.pending.size()==bytes.size(),"missing fan IMAGE fixture");
    need(!replace_native_field_fan(s,wide_only) && unchanged() && !g_image.done &&
         g_image.pending.size()==bytes.size(),"late refusal changed the earlier IMAGE frontier");
    // Clear this isolated fixture before the subsequent order comparison.
    g_image={};

    hw::scene_motion_capture(true);
    need(replace_native_field_fan(s,valid),"ordinary floor fan refused");
    const auto n=unsigned(valid.header.count-2);
    need(g_batch.prims.size()==prims+n*kPrimWords && g_batch.motion.size()==motion+n &&
         g_setup_serials==serial+1,"floor fan did not record all triangles with one setup");
    for(unsigned i=0;i<n;++i) {
        const auto &mark=g_batch.motion[motion+i];
        need(mark.primitive==prims/kPrimWords+i && mark.shape==0 &&
             mark.part==(valid.motion_part|i) && mark.lifetime==valid.motion_lifetime,
             "floor fan changed ordered triangle identity");
    }
    auto decoration=build_fan(144);
    decoration.header.family=unsigned(at1_geometry::Family::decor);
    decoration.motion_part|=1ull<<29;
    const auto before_decor=g_batch.prims.size();
    need(!replace_native_field_fan(s,decoration) && g_batch.prims.size()==before_decor,
         "non-quad decoration partially recorded");
    decoration.header.count=4;
    old_path(decoration);
    for(unsigned i=0;i<4;++i)decoration.vertices[i].x+=52;
    const auto dec_start=g_batch.prims.size(),dec_motion=g_batch.motion.size();
    need(replace_native_field_fan(s,decoration) && g_batch.prims.size()==dec_start+2*kPrimWords &&
         g_batch.motion.size()==dec_motion+2 && g_batch.motion[dec_motion+1].part==(decoration.motion_part|1),
         "decoration quad did not advance as a complete ordered unit");
    flush_all();
    hw::scene_motion_capture(false);
    const auto picture=hw::scene_picture({0,10,0,0,0,width,height,0,false,false});
    need(picture.width==width&&picture.height==height,"floor fan screen");
    constexpr auto pitch=width*4;
    auto raw=make_buffer(std::uint64_t(pitch)*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(raw,pitch);submit();
    const auto pixels=read_pixels(raw,std::uint64_t(pitch)*height);wgpuBufferRelease(raw);
    unsigned changed=0;
    for(unsigned y=72;y<91;++y)for(unsigned x=0;x<20;++x) {
        const auto a=pixels[y*width+44+x], b=pixels[y*width+96+x];
        need(a==b,"floor fan color differs from ordered individual kicks");
        need(pixels[y*width+144+x]==pixels[y*width+196+x],"decoration quad color changed");
        changed+=a!=0x800f0f0f;
    }
    need(changed>120,"floor fan did not draw a visible texture");
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    hw::export_dirty_surfaces(enc);
    auto work=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&work);
    wgpuCommandBufferRelease(work);wgpuCommandEncoderRelease(enc);
    std::vector<U> memory,clut;U sample_scale=0;read_state(memory,sample_scale,clut);
    need(sample_scale==1,"floor depth density");
    const auto z=[&](unsigned x,unsigned y) {
        return memory[(depth*256+(x/64+y/32*10)*8192+g_offz32[y%32][x%64])/4];
    };
    for(unsigned y=72;y<91;++y)for(unsigned x=0;x<20;++x) {
        need(z(44+x,y)==z(96+x,y),"floor fan changed packed depth");
        need(z(144+x,y)==z(196+x,y),"decoration quad changed packed depth");
    }
    need(z(147,76)!=0,"decoration depth was not recorded");
    need(z(47,76)!=0,"floor fan depth is absent");
    set_chart({16,9});wide_only.header.x_scale=.75f;
    auto reference=wide_only;
    for(unsigned i=0;i<5;++i)reference.vertices[i].y+=60;
    need(replace_native_field_fan(s,wide_only),"mixed-aperture floor fan did not transfer");
    for(unsigned i=2;i<reference.header.count;++i) {
        auto tri=reference;
        tri.header.prim=(tri.header.prim&~7u)|3u;
        tri.header.count=3;
        tri.vertices[1]=reference.vertices[i-1];tri.vertices[2]=reference.vertices[i];
        tri.motion_part|=i-2;
        if(replace_native_geometry_kick(s,tri)) continue;
        Vertex old[3]{};
        for(unsigned k=0;k<3;++k) {
            auto &v=old[k]; const auto &p=tri.vertices[k];
            v.x=unsigned(p.x*16.f);v.y=unsigned(p.y*16.f);v.z=p.z;
            v.r=p.rgba&255;v.g=(p.rgba>>8)&255;v.b=(p.rgba>>16)&255;v.a=p.rgba>>24;
            v.s=p.u;v.t=p.v;v.q=p.q;v.f=p.fog;
        }
        draw(s,old,3); // one stock fallback for the fully wide-only triangle
    }
    // A complete mirrored panorama is two ordinary source triangles plus
    // two wide-only triangles. The unmarked source shares the ordered
    // renderer's aperture, but does not invent any motion identity.
    auto panorama=build_fan(0);
    panorama.header.count=4;panorama.header.x_scale=.75f;
    panorama.header.family=unsigned(at1_geometry::Family::backdrop);
    for(unsigned i=0;i<4;++i) {
        panorama.vertices[i].x=(i==0 || i==3)?1712.f:1744.f;
        panorama.vertices[i].y=(i<2)?2024.f:2048.f;
        panorama.vertices[i].u=(i==0 || i==3)?0.f:1.f;
        panorama.vertices[i].v=(i<2)?0.f:1.f;
        panorama.vertices[i].q=1.f;
    }
    auto malformed=panorama;malformed.vertices[3].x+=1.f;
    auto mirror_generation=g_setup_generation,mirror_serial=g_setup_serials;
    auto prev_batch=g_batch.prims.size();auto prev_commands=g_commands.size();
    need(!replace_native_field_fan(s,malformed,true) && g_batch.prims.size()==prev_batch &&
         g_commands.size()==prev_commands && g_setup_generation==mirror_generation && g_setup_serials==mirror_serial,
         "invalid mirror committed its earlier normal triangles");
    need(replace_native_field_fan(s,panorama,true),"marked mirrored panorama refused");
    auto unmarked=panorama;unmarked.motion_lifetime=unmarked.motion_part=0;
    unmarked.header.x_scale=1.f; // markless source does not assert producer aspect
    for(unsigned i=0;i<4;++i)unmarked.vertices[i].y+=64.f;
    need(replace_native_field_fan(s,unmarked,true),"unmarked mirrored panorama refused");
    // Reference is the previous ordered normal+reflected GS path.
    for(bool mirror:{false,true})for(unsigned i=2;i<4;++i) {
        auto tri=panorama;
        tri.header.prim=(tri.header.prim&~7u)|3u;tri.header.count=3;
        tri.vertices[1]=panorama.vertices[i-1];tri.vertices[2]=panorama.vertices[i];
        tri.motion_part|=(mirror?8u:0u)+i-2;
        for(unsigned k=0;k<3;++k) {
            auto &p=tri.vertices[k];p.y+=128.f;
            if(mirror)p.x=2.f*panorama.vertices[0].x-p.x;
        }
        if(replace_native_geometry_kick(s,tri))continue;
        Vertex old[3]{};
        for(unsigned k=0;k<3;++k) {
            auto &v=old[k];const auto &p=tri.vertices[k];
            v.x=unsigned(p.x*16.f);v.y=unsigned(p.y*16.f);v.z=p.z;
            v.r=p.rgba&255;v.g=(p.rgba>>8)&255;v.b=(p.rgba>>16)&255;v.a=p.rgba>>24;
            v.s=p.u;v.t=p.v;v.q=p.q;v.f=p.fog;
        }
        draw(s,old,3);
    }
    flush_all();
    const auto wide_picture=hw::scene_picture({0,10,0,0,0,width,height,0,false,false});
    need(wide_picture.width==width && wide_picture.height==height,"floor fan wide screen");
    auto transfer=make_buffer(std::uint64_t(pitch)*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));hw::scene_seal(transfer,pitch);submit();
    const auto wide_pixels=read_pixels(transfer,std::uint64_t(pitch)*height);wgpuBufferRelease(transfer);
    unsigned side=0;
    for(unsigned y=103;y<132;++y)for(unsigned x=41;x<108;++x) {
        const auto a=wide_pixels[y*width+x],b=wide_pixels[(y+60)*width+x];
        need(a==b,"whole fan changed ordinary or wide-only triangle pixels");
        if(x<79)side+=(a&0x00ffffffu)!=0;
    }
    need(side>100,"wide-only fan lacked visible pixels to compare");
    unsigned mirrored=0;
    for(unsigned y=200;y<224;++y)for(unsigned x=42;x<94;++x) {
        const auto a=wide_pixels[y*width+x];
        need(a==wide_pixels[(y+64)*width+x] && a==wide_pixels[(y+128)*width+x],
             "complete mirror changed the original ordered raster");
        if(x<68)mirrored+=(a&0x00ffffffu)!=0;
    }
    need(mirrored>200,"mirrored region lacks visible output");
    std::cout<<"PASS whole field fan: floor, decor and reflected panorama material order, canonical+wide color, packed depth, motion keys and complete refusal\n";
}
int run(const char *folder) {
    build_tables();g_options.widescreen=true;need(init(Mode::primary),"headless WGPU init");
    need(atlas_dma::quad_kick::camera_enabled.load(std::memory_order_relaxed) &&
         !atlas_dma::quad_lifetimes::enabled.load(std::memory_order_relaxed),
         "native camera should be active before motion capture is enabled");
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
    floor_fan_transactions();
    const auto report=std::string(folder)+"/native-stages.json";auto *f=std::fopen(report.c_str(),"wb");need(f&&at1_scene_capture::write_report(f),"stage audit output");std::fclose(f);
    return 0;
}
}}
int main(int argc,char **argv)try {return argc==2?ps2::gs::gpu::run(argv[1]):2;}
catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
