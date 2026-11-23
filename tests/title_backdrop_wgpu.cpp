// Offscreen production GS/PC raster; optional authenticated retail input.
#include "gs/gpu/gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
constexpr unsigned w=640,h=448;
constexpr unsigned foreground=0xef1307;
void require(bool ok,const char *reason) { if (!ok) throw std::runtime_error(reason); }
void fill(std::vector<std::uint8_t> &rgb, bool foreground, bool tiles = false) {
    rgb.resize(w*h*3);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto tile_offset = ((y / 16 * 40 + x / 16) * 256 + y % 16 * 16 + x % 16) * 3;
        auto *p=rgb.data()+(tiles ? tile_offset : (y*w+x)*3);
        p[0]=foreground?200:50; p[1]=foreground?80:100; p[2]=foreground?20:y/2;
    }
}
std::uint32_t pixel(const std::vector<std::uint32_t> &p,unsigned x,unsigned y,unsigned pitch=w) { return p[y*pitch+x]&0xffffffu; }
void write_ppm(const std::string &name,const std::vector<std::uint32_t> &pixels,unsigned width,unsigned height) {
    std::ofstream out(name,std::ios::binary);
    out << "P6\n" << width << ' ' << height << "\n255\n";
    std::vector<char> rgb(pixels.size()*3);
    for(std::size_t i=0;i<pixels.size();++i) for(unsigned c=0;c<3;++c)
        rgb[3*i+c]=static_cast<char>(pixels[i]>>(8*c));
    out.write(rgb.data(),rgb.size());
    require(bool(out),"write requested private comparison image");
}
void classic_title_banks(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    constexpr unsigned bank_a=0, bank_b=0x1180;
    g_options.widescreen=false;
    g_surface_width=853; g_surface_height=479;
    g_render_percent=125;
    const auto fit=native_video::fit(g_surface_width,g_surface_height,false);
    const auto size=native_video::scene_extent(fit.width,fit.height,g_render_percent);
    require(fit.x>0 && size.width!=w*g_scale && size.height!=h*g_scale,"independent 4:3 fixture lattice");
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    WGPUBindGroupLayoutEntry entries[]{WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].visibility=WGPUShaderStage_Fragment;
    entries[0].buffer.type=WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].binding=1; entries[1].visibility=WGPUShaderStage_Fragment;
    entries[1].buffer.type=WGPUBufferBindingType_Uniform;
    auto layout=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layout.entryCount=std::size(entries); layout.entries=entries;
    g_blit_layout=wgpuDeviceCreateBindGroupLayout(g_device,&layout);
    require(g_blit_layout && g_blit_params,"offscreen scanout resources");
    const auto begin=[&] {
        hw::scene_reset();
        native_scene_extent(size.width,size.height,w,h,false);
    };
    const auto background=[&](unsigned bank, const auto &image) {
        at1_title_backdrop::Plan plan;
        plan.count=1; plan.direct=true; plan.frame_page=bank/32;
        plan.layers[0]={image,0x80808080};
        require(prepare_title(State{},plan),"authenticated neutral title replay");
    };
    const auto fade=[&](unsigned bank) {
        State s{}; s.prim=0x156; s.prmodecont=s.colclamp=1; s.texa=128;
        auto &c=s.ctx[0];
        c.frame=0x10a0000u | bank/32;
        c.scissor=639ull<<16 | 447ull<<48;
        c.tex0=0x3000ull | (10ull<<14) | (1ull<<20) | (10ull<<26) | (5ull<<30);
        c.alpha=0x44;
        at1_title_backdrop::Plan plan;
        plan.count=2; plan.tex0=c.tex0;
        plan.layers[0]={b,0x80808080}; plan.layers[1]={a,0x40808080};
        require(prepare_title(s,plan),"authenticated title fade preparation");
        Vertex v[2]{};
        v[0].u=v[0].v=8; v[1].x=w*16; v[1].y=32*16; v[1].u=w*16+8; v[1].v=520;
        for (const auto &layer:plan.layers) {
            for (auto &p:v) {p.r=128;p.g=128;p.b=128;p.a=layer.rgba>>24;}
            require(draw_title_sprite(s,v,2),"authenticated title fade layer in order");
        }
    };
    const auto sprite=[&](unsigned bank, unsigned x, unsigned y, unsigned x1, unsigned y1, unsigned color=foreground) {
        State s{}; s.prim=6; s.prmodecont=s.colclamp=1;
        s.ctx[0].frame=0x10a0000u | bank/32;
        s.ctx[0].scissor=639ull<<16 | 447ull<<48;
        Vertex v[2]{};
        v[0].x=x; v[0].y=y; v[1].x=x1; v[1].y=y1;
        for (auto &p:v) {p.r=color&255;p.g=(color>>8)&255;p.b=(color>>16)&255;p.a=128;}
        ++g_setup_generation; draw(s,v,2);
        flush_all();
    };
    const auto seal=[&](unsigned bank, unsigned frame, bool expect, bool movie=false, bool gs=false) {
        const DisplaySource source{bank,10,1,0,0,w,h,false,{},movie,gs};
        std::uint32_t blit[8]{w*g_scale,h*g_scale,0,0,0,unsigned(fit.width),unsigned(fit.height),0};
        bool wide=false;
        flush_all();
        require(seal_pc_scene(source,fit,blit,frame,false,wide)==expect,"classic title selected wrong source/bank");
        submit();
        std::vector<std::uint32_t> samples;
        if (!expect) return samples;
        require(blit[0]==size.width && blit[1]==size.height && blit[5]==unsigned(fit.width) &&
                blit[6]==unsigned(fit.height) && !wide && (blit[7]&kBlitScene),"actual 4:3 target and viewport");
        samples.resize(std::size_t(blit[3])*blit[1]);
        require(read_back(g_scene_pixels,samples.size()*4,samples.data()),"read sealed native color before resize");
        return samples;
    };
    const auto stride=static_cast<unsigned>(scene_copy_pitch(size)/4);
    const auto rgb=[&](const auto &p,unsigned x,unsigned y) { return pixel(p,x,y,stride); };
    begin();
    background(bank_a,a);
    sprite(bank_a,16*16,16*16,24*16,24*16);
    background(bank_b,b);
    fade(bank_b);
    sprite(bank_b,100*16,100*16,110*16,110*16);
    const auto shown_a=seal(bank_a,10,true);
    sprite(bank_b,200*16+8,30*16,214*16,44*16);
    const auto shown_b=seal(bank_b,11,true);
    require((rgb(shown_a,2,2)&0xffff)==0x6432 && (rgb(shown_b,2,2)&0xffff)==0x5a7d &&
            rgb(shown_b,104*size.width/w,104*size.height/h)==foreground,"exact A/B colors and earlier B foreground");
    const auto edge=static_cast<unsigned>((200.5*size.width/w)+0.5);
    const auto y=38*size.height/h;
    require((rgb(shown_b,edge-1,y)&0xffff)==0x5a7d && rgb(shown_b,edge,y)==foreground,
            "fractional foreground edge is rasterized at native sample centers");
    seal(bank_a,12,false); // the previous seal was B; it cannot answer A

    begin(); background(bank_a,a); background(bank_b,b);
    State upload{}; upload.bitbltbuf=10ull<<48; upload.trxreg=1ull|(1ull<<32); // CT32 aliases bank A
    const std::uint32_t replacement=0x31415926;
    image_begin(upload); image_data(reinterpret_cast<const std::uint8_t *>(&replacement),sizeof replacement);
    seal(bank_a,20,false);
    require(rgb(seal(bank_b,21,true),2,2)==0x1450c8,"an alias to A did not revoke intact B");

    begin(); background(bank_a,a); background(bank_b,b);
    seal(bank_a,30,false,true); // original FMV producer veto, including mixed source
    seal(bank_b,31,false); // after the transition neither classic bank may resurrect
    begin(); sprite(bank_a,0,0,w*16,h*16); sprite(bank_a,16,16,48,48);
    seal(bank_a,40,false); // unrelated accepted sprites cannot supply the title proof
    begin(); background(bank_a,a);
    hw::scene_extent(size.width-1,size.height,w,h,false);
    seal(bank_a,50,false);
    std::cout << "PASS classic title scanout: two native 4:3 banks, ordered fractional edge, alias/film/previous-picture/resize refusals\n";

    // Exercise the actual GS draws and the hardware scene seal independently
    // of the simple dense compute owner or authenticated title substitutions.
    const auto native_compute = std::exchange(g_raster_native, nullptr);
    g_dense_classic = {};
    const auto startup=[&](unsigned frame) {
        begin();
        g_raster_seal = {};
        seal(bank_a,frame,false,false,true); // a layout alone has no pixels
    };
    const auto draw_banks=[&] {
        sprite(bank_a,0,0,w*16,h*16,0x765432);
        sprite(bank_a,16*16+8,16*16,24*16,24*16);
        sprite(bank_b,0,0,w*16,h*16,0x123456);
        sprite(bank_b,96*16,96*16,112*16,112*16);
    };
    startup(60);
    draw_banks();
    const auto startup_a=seal(bank_a,61,true,false,true);
    sprite(bank_b,200*16+8,30*16,214*16,44*16);
    const auto startup_b=seal(bank_b,62,true,false,true);
    const auto startup_edge=static_cast<unsigned>(16.5*size.width/w+0.5);
    const auto startup_y=20*size.height/h;
    require(rgb(startup_a,2,2)==0x765432 && rgb(startup_b,2,2)==0x123456 &&
            rgb(startup_a,startup_edge-1,startup_y)==0x765432 && rgb(startup_a,startup_edge,startup_y)==foreground &&
            rgb(startup_b,104*size.width/w,104*size.height/h)==foreground && rgb(startup_b,edge,y)==foreground,
            "clear-owned sprites on both exact banks, including the late fractional B draw");
    seal(bank_b,63,false); // an unclassified seal must not borrow the classified retained pixels

    startup(70); draw_banks();
    image_begin(upload); image_data(reinterpret_cast<const std::uint8_t *>(&replacement),sizeof replacement);
    seal(bank_a,71,false,false,true); // an unmirrored RGB write revokes only A
    require(rgb(seal(bank_b,72,true,false,true),2,2)==0x123456,"classic raster keeps the disjoint B");

    startup(80); draw_banks();
    seal(bank_a,81,false,true,true);
    seal(bank_b,82,false,false,true); // a movie stamp drops the prepared generation

    startup(90); sprite(bank_a,16*16,16*16,24*16,24*16);
    seal(bank_a,91,false,false,true); // no full overwrite; cannot claim unknown background
    g_raster_native = native_compute;
    std::cout << "PASS classic raster scanout: exact sprite banks, late draw, unknown source, alias, movie and no-clear refusals\n";
}
int replay(const char *source_path,const char *output_dir,bool historical_pc=false) {
    build_tables(); require(init(Mode::primary),"headless GPU");
    require(wgpuGetVersion()==0x1d000101,"pinned WebGPU ABI");
    require(g_scale==1 || g_scale==4,"controlled canonical lattice");
    auto resident = WGPU_BUFFER_DESCRIPTOR_INIT;
    resident.size = 4u << 20;
    resident.usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
    g_texture_resident.buffer = wgpuDeviceCreateBuffer(g_device,&resident);
    g_texture_resident.capacity = resident.size;
    require(g_texture_resident.buffer,"offscreen resident cache");
    // Headless init did not expect a resident source; rebuild the arena with
    // CopySrc, as production does when a target enables residency at init.
    g_data_size = 0;
    std::vector<std::uint8_t> original_a,original_b,a,b;
    fill(original_a,false);fill(original_b,true);fill(a,false,true);fill(b,true,true);
    State s{};
    constexpr unsigned frame_page=140;
    const DisplaySource source{frame_page*32,10,1,0,0,w,h,false,{}};
    std::vector<std::uint32_t> baseline,canonical;
    unsigned dw{},dh{};
    // Real legacy packed upload into page 140 using the original DSTY 448.
    State transfer{};
    transfer.bitbltbuf=(10ull<<48)|(1ull<<56);
    transfer.trxpos=448ull<<48;
    transfer.trxreg=w|(std::uint64_t(h)<<32);
    image_begin(transfer);image_data(original_a.data(),original_a.size());
    require(display(source,baseline,dw,dh)&&dw==w*g_scale&&dh==h*g_scale,"legacy full transfer");
    // Seed the entire destination to different pixels, so missed writes cannot pass parity.
    image_begin(transfer);image_data(original_b.data(),original_b.size());
    require(display(source,canonical,dw,dh)&&pixel(canonical,13*g_scale,40*g_scale,dw)!=pixel(baseline,13*g_scale,40*g_scale,dw),"poison control");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    g_pc_scene=hw::scene_init(ctx);require(g_pc_scene,"PC renderer");
    constexpr unsigned ow=2*w,oh=2*h,pitch=ow*4;
    hw::scene_extent(ow,oh,w,h);
    at1_title_backdrop::Plan plan;
    plan.layers[0]={a,0x80808080};plan.count=1;plan.direct=true;plan.frame_page=frame_page;
    require(prepare_title(s,plan),"native neutral");
    require(display(source,canonical,dw,dh),"native neutral canonical readback");
    if (baseline != canonical) {
        const auto i = std::mismatch(baseline.begin(),baseline.end(),canonical.begin()).first-baseline.begin();
        std::cerr << "first neutral mismatch at " << i%dw << ',' << i/dw << ": " << std::hex
                  << baseline[i] << " -> " << canonical[i] << '\n';
        throw std::runtime_error("neutral canonical upload parity");
    }

    // Restart the native picture with neutral color, then retain the actual
    // GS state of two ordered whole layers with an offset and tint.
    require(prepare_title(s,plan),"new native neutral");
    s.prim=0x156;s.prmodecont=s.colclamp=1;s.texa=128;
    auto &c=s.ctx[0];
    c.tex0=0x3000ull|(10ull<<14)|(1ull<<20)|(10ull<<26)|(5ull<<30);
    c.frame=frame_page|(10ull<<16)|(1ull<<24);c.alpha=0x44;c.scissor=(639ull<<16)|(447ull<<48);
    c.tex1=0x60; // native continuous bilinear, same min/mag filter
    plan.direct=false;plan.tex0=c.tex0;plan.x=3*16;plan.y=4*16;plan.count=2;
    plan.layers[1]={b,0x40408080};
    require(prepare_title(s,plan),"transition admission");
    Vertex v[2]{};
    v[0].x=plan.x;v[0].y=plan.y;v[0].u=v[0].v=8;
    v[1].x=v[0].x+w*16;v[1].y=v[0].y+32*16;v[1].u=w*16+8;v[1].v=520;
    for (unsigned i=0;i<plan.count;++i) {
        const auto clr=plan.layers[i].rgba;
        for (auto &p:v) {p.r=clr;p.g=clr>>8;p.b=clr>>16;p.a=clr>>24;}
        require(draw_title_sprite(s,v,2),"title packet-to-whole dispatch");
    }
    require(!draw_title_sprite(s,v,2),"finite title lease");
    const auto title_state=s;
    const auto title_left=v[0], title_right=v[1];
    // Ordinary menu item after the backdrop; never render it inside the title pass.
    s.prim=6;s.ctx[0].tex0=0;
    v[0].x=v[0].y=30*16;v[1].x=v[1].y=60*16;
    for (auto &p:v) {p.r=7;p.g=19;p.b=239;p.a=128;}
    ++g_setup_generation;draw(s,v,2);emit_all();
    unsigned picture=0;
    const auto read_scene=[&](unsigned materials, auto &&check) {
        const auto ready=hw::scene_picture({source.fbp,source.fbw,source.psm,0,0,w,h,0,false,false,++picture},true,true);
        require(ready.width==ow&&ready.height==oh&&ready.rgba8_draws==materials,"native whole materials");
        const auto rb=make_buffer(pitch*oh,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(rb,pitch);submit();
        WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;cb.mode=WGPUCallbackMode_AllowProcessEvents;cb.userdata1=&status;
        cb.callback=[](WGPUMapAsyncStatus m,WGPUStringView,void *out,void *){*static_cast<WGPUMapAsyncStatus *>(out)=m;};
        wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,pitch*oh,cb);wgpuDevicePoll(g_device,true,nullptr);wgpuInstanceProcessEvents(g_instance);
        require(status==WGPUMapAsyncStatus_Success,"PC RGBA readback");
        const auto *pixels=static_cast<const std::uint32_t *>(wgpuBufferGetConstMappedRange(rb,0,pitch*oh));
        check([&](unsigned x,unsigned y){return pixels[y*ow+x]&0xffffffu;});
        wgpuBufferUnmap(rb);
        wgpuBufferRelease(rb);
    };
    read_scene(3,[&](const auto &at){
        require(at(80,80)==0xef1307,"menu in front");
        require(at(1,1)==0x006432,"offset title preserves prior scene outside geometry");
        for (const unsigned y:{67u,68u,69u}) {
            const auto p=at(200,y);
            require((p&0xffff)==0x5a7d && (p>>16)>=12 && (p>>16)<=13,"ordered 0x40 blend/tint across former strip edge");
        }
    });
    require(g_title_backdrop.direct==2 && g_title_backdrop.two==1 && g_title_backdrop.layers==4 &&
            g_title_backdrop.hit==2 && g_title_backdrop.miss==2,"per-branch and content telemetry");
    require(g_title_io[1].host==1 && g_title_io[1].fills==1 && g_title_io[1].reads==1 &&
            g_title_io[2].host==1 && g_title_io[2].fills==1 && g_title_io[2].reads==0,
            "actual cold host, resident fill, and same-submit dedup counts");

    // Settle to the same resident art at full opacity, with source offset/tint.
    // Fifty-percent blue modulation leaves a known ramp through all 13 former
    // strip boundaries on the 2x continuous PC raster (not a stripe clamp).
    hw::scene_reset();
    State black{};
    black.prim=6; black.prmodecont=black.colclamp=1;
    black.ctx[0].frame=title_state.ctx[0].frame;
    black.ctx[0].scissor=title_state.ctx[0].scissor;
    Vertex clear[2]{};
    clear[1].x=w*16; clear[1].y=h*16;
    clear[0].a=clear[1].a=128;
    ++g_setup_generation; draw(black,clear,2); emit_all();
    s=title_state; v[0]=title_left; v[1]=title_right;
    plan.count=1; plan.layers[0]={a,0x80408080};
    require(prepare_title(s,plan),"one-layer title admission");
    for(auto &p:v) {p.r=128;p.g=128;p.b=64;p.a=128;}
    require(draw_title_sprite(s,v,2),"one-layer title submission");
    read_scene(1,[&](const auto &at){
        for (unsigned i=1;i<14;++i) {
            const auto edge=2*(4+32*i);
            for (unsigned y=edge-3;y<=edge+3;++y) {
                const auto p=at(200,y), blue=p>>16;
                require((p&0xffff)==0x6432 && blue+1>=8*i && blue<=8*i+1,
                        "opaque tinted ramp crosses an old strip boundary without wrapping");
            }
        }
    });
    require(g_title_backdrop.one==1 && g_title_backdrop.layers==5 && g_title_backdrop.miss==2 &&
            g_title_io[1].host==1 && g_title_io[2].host==1,
            "effect-only change never uploads unchanged pixels");

    // Sample the beginning, middle and end of the retail four-units-per-draw
    // fade, then its fully opaque renderer branch. Move the backdrop between
    // samples as a separate geometry control; do not bake motion or tint into
    // the pixels. Compare every former strip join against the color ramp,
    // not the previous frame, which could hide a persistent seam.
    const unsigned phases[]={4,32,64,96,120,128};
    for (unsigned phase=0; phase<std::size(phases); ++phase) {
        const unsigned alpha=phases[phase], xshift=3+phase, yshift=4+phase;
        hw::scene_reset();
        ++g_setup_generation;draw(black,clear,2);emit_all();
        s=title_state;
        plan.count=alpha<128 ? 2 : 1;
        plan.layers[0]={a,0x80808080};
        plan.layers[1]={b,(alpha<<24)|0x00408080};
        if (plan.count==1) plan.layers[0]=plan.layers[1];
        plan.x=xshift*16;plan.y=yshift*16;
        require(prepare_title(s,plan),"animated title phase admitted");
        v[0]=title_left;v[1]=title_right;
        v[0].x=plan.x;v[0].y=plan.y;
        v[1].x=plan.x+w*16;v[1].y=plan.y+32*16;
        for (unsigned i=0;i<plan.count;++i) {
            const auto color=plan.layers[i].rgba;
            for (auto &p:v) {p.r=color;p.g=color>>8;p.b=color>>16;p.a=color>>24;}
            require(draw_title_sprite(s,v,2),"animated title emitted in authored order");
        }
        read_scene(plan.count,[&](const auto &at){
            require(at(1,1)==0,"animated offset does not leak outside the backdrop");
            for (unsigned i=1;i<14;++i) {
                const unsigned edge=2*(yshift+32*i);
                for (unsigned y=edge-3;y<=edge+3;++y) {
                    const auto p=at(200,y);
                    const int blue=static_cast<int>(p>>16);
                    const int ramp=static_cast<int>(16*i);
                    const int expected=ramp+((10-ramp)*int(alpha)>>7);
                    require((p&255)==50+(150*alpha>>7) && ((p>>8)&255)==100+((-20*int(alpha))>>7) &&
                            blue>=expected-2 && blue<=expected+2,
                            "animated source-over color matches ramp on both sides of every former strip");
                }
            }
        });
    }
    require(g_title_backdrop.one==2 && g_title_backdrop.two==6 && g_title_backdrop.layers==16 &&
            g_title_backdrop.miss==2 && g_title_io[1].host==1 && g_title_io[2].host==1,
            "no host texture uploads over the animated sequence");

    auto parity_tiles = std::span<const std::uint8_t>(a);
    auto parity_rows = std::span<const std::uint8_t>(original_a);
    std::vector<std::uint8_t> retail_tiles,retail_rows;
    if(source_path) {
        retail_tiles.resize(w*h*3);
        std::ifstream in(source_path,std::ios::binary);
        in.read(reinterpret_cast<char *>(retail_tiles.data()),retail_tiles.size());
        require(in && in.peek()==EOF,"exactly 640x448 RGB24, row-major 16x16 tiles");
        retail_rows.resize(retail_tiles.size());
        for(unsigned y=0;y<h;++y) for(unsigned tile=0;tile<w/16;++tile) {
            const auto from=((y/16)*(w/16)+tile)*16*16*3+(y%16)*16*3;
            std::memcpy(retail_rows.data()+y*w*3+tile*16*3,retail_tiles.data()+from,16*3);
        }
        parity_tiles=retail_tiles;
        parity_rows=retail_rows;
    }
    const unsigned parity_material = source_path ? 3 : 1;
    // Compare the same owned pixels through the original (reused CT24
    // scratch, 14 XY/UV strips) and replacement paths on the GS lattice.
    // Unlike the analytical ramp, both sides execute production upload,
    // blend, texture sample, raster and display. No title state is changed.
    const auto draw_opaque = [&](bool whole, bool filtered, unsigned dx, unsigned dy, unsigned blue, bool pc=false) {
        hw::scene_reset();
        ++g_setup_generation; draw(black,clear,2); emit_all();
        State draw_state=title_state;
        draw_state.ctx[0].tex1=filtered ? 0x60 : 0;
        auto part=transfer;
        part.bitbltbuf |= 0x3000ull<<32;
        part.trxpos=0;
        part.trxreg=w|(32ull<<32);
        auto opaque=plan;
        opaque.count=1; opaque.x=dx*16; opaque.y=dy*16;
        opaque.layers[0]={parity_tiles,0x80008080u|(blue<<16)};
        Vertex p[]{title_left,title_right};
        for (auto &edge:p) {edge.r=edge.g=edge.a=128; edge.b=blue;}
        p[0].x=opaque.x; p[1].x=opaque.x+w*16;
        p[0].y=opaque.y; p[1].y=opaque.y+32*16;
        if (whole) {
            require(prepare_title(draw_state,opaque),"one-layer parity admission");
            require(draw_title_sprite(draw_state,p,2),"one-layer parity whole draw");
        } else {
            for (unsigned i=0;i<14;++i) {
                image_begin(part);
                image_data(parity_rows.data()+i*32*w*3,32*w*3);
                ++g_setup_generation; draw(draw_state,p,2);
                p[0].y+=32*16; p[1].y+=32*16;
            }
        }
        // Same independently authored foreground (new color, unchanged bounds).
        Vertex menu[2]{};
        menu[0].x=menu[0].y=30*16; menu[1].x=menu[1].y=60*16;
        for (auto &edge:menu) {edge.r=7;edge.g=19;edge.b=239;edge.a=128;}
        ++g_setup_generation; draw(black,menu,2);
        std::vector<std::uint32_t> pixels;
        if(pc) {
            emit_all();
            read_scene(whole?1:0,[&](const auto &at){
                pixels.resize(ow*oh);
                for(unsigned y=0;y<oh;++y) for(unsigned x=0;x<ow;++x) pixels[y*ow+x]=at(x,y);
            });
            require(pixel(pixels,80,80,ow)==0xef1307,"PC foreground still above opaque backdrop");
            return pixels;
        }
        require(display(source,pixels,dw,dh) && dw==w*g_scale && dh==h*g_scale,"opaque parity GS readback");
        for (auto &sample:pixels) sample&=0xffffffu;
        require(pixel(pixels,40*g_scale,40*g_scale,dw)==0xef1307,"foreground still above opaque backdrop");
        return pixels;
    };
    for (const auto filtered : {false,true}) {
        const auto strips=draw_opaque(false,filtered,7,11,77);
        const auto whole=draw_opaque(true,filtered,7,11,77);
        if(output_dir) {
            const auto prefix=std::string(output_dir)+ (filtered ? "/linear-" : "/point-");
            write_ppm(prefix+"original.ppm",strips,dw,dh);
            write_ppm(prefix+"whole.ppm",whole,dw,dh);
        }
        require(strips==whole,"shifted/tinted original 14 strips must match the whole layer");
    }
    if(historical_pc) {
        const auto strips=draw_opaque(false,false,7,11,77,true);
        const auto whole=draw_opaque(true,false,7,11,77,true);
        const auto prefix=std::string(output_dir)+"/pc-point-";
        write_ppm(prefix+"old-unclamped.ppm",strips,ow,oh);
        write_ppm(prefix+"whole.ppm",whole,ow,oh);
        // Independent point-sampling oracle for the complete image (not the
        // padded stripe). At 2x the PC centers are .25/.75 logical pixels;
        // half-texel UV phase resolves to floor((physical_offset+1)/2).
        constexpr unsigned dx=7,dy=11,s=2,first_join=s*(dy+32),last_join=s*(dy+h-32);
        unsigned near_joins=0, elsewhere=0, whole_errors=0;
        for(unsigned y=0;y<oh;++y) for(unsigned x=0;x<ow;++x) {
            std::uint32_t expected=0;
            if(x>=s*dx && y>=s*dy) {
                const auto sx=std::min(w-1,(x-s*dx+1)/s), sy=std::min(h-1,(y-s*dy+1)/s);
                const auto *rgb=parity_rows.data()+(sy*w+sx)*3;
                expected=rgb[0]|(std::uint32_t(rgb[1])<<8)|((std::uint32_t(rgb[2])*77/128)<<16);
            }
            if(x>=60 && x<120 && y>=60 && y<120) expected=0xef1307;
            if(pixel(whole,x,y,ow)!=expected) ++whole_errors;
            if(pixel(strips,x,y,ow)==expected) continue;
            const auto row=y>=s*dy ? (y-s*dy)%(s*32) : 0;
            if((y>=first_join && row<=1) || (y>=s*dy && y<last_join && row>=s*32-2)) ++near_joins;
            else ++elsewhere;
        }
        std::cout << "PC historical point control: original errors near joins="<<near_joins
                  <<" elsewhere="<<elsewhere<<" whole errors="<<whole_errors<<'\n';
        require(near_joins>0 && elsewhere==0 && whole_errors==0,"historical PC seams before, exact continuous point image after");
    }
    require(g_title_io[parity_material].host==1,"overriding tint/offset/filter does not re-upload the retained source");
    classic_title_banks(a,b);
    std::cout << "PASS one-layer RGB parity against the original 14-strip GS draws at all covered pixels\n";
    std::cout << "PASS neutral parity, ordered native title layers and foreground, single tinted offset and six fade samples at all seams; GS scale " << g_scale << '\n';
    return 0;
}
}
}
int main(int argc,char **argv) {
    try {
        if(argc==1) return ps2::gs::gpu::replay(nullptr,nullptr);
        if(argc==3) return ps2::gs::gpu::replay(argv[1],argv[2]);
        if(argc==4 && std::string_view(argv[3])=="historical-pc") return ps2::gs::gpu::replay(argv[1],argv[2],true);
        return 2;
    } catch(const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
