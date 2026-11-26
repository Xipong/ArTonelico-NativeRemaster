// Replay private, recorded retail GS draws through the production GPU owner.
// Resident texture/CLUT data and the window-system boundary are test inputs.
#include "gs/gpu/gpu.cpp"
#include "at1/effect_author.hpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); } // extracted from gs.cpp for the offscreen device
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
constexpr U ow = 2560, oh = 1440, width = 640, height = 448;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }

void draw_packet(std::istream &in) {
    State st{};
    auto &c = st.ctx[0];
    unsigned n;
    in >> st.prim >> c.xyoffset >> c.scissor >> c.tex0 >> c.tex1 >> c.clamp >> c.alpha >> c.test >> c.frame >> c.zbuf
       >> st.texa >> st.pabe >> c.fba >> st.colclamp >> st.scanmsk >> n;
    require(in.good() && !(st.prim & 512) && (n == 2 || n == 3), "packet header");
    Vertex v[3]{};
    for (unsigned j = 0; j < n; ++j) {
        auto &p = v[j]; U r,g,b,a,f,s,t,q;
        in >> p.x >> p.y >> p.z >> p.u >> p.v >> r >> g >> b >> a >> s >> t >> q >> f;
        require(in.good(), "vertex record");
        p.r=r; p.g=g; p.b=b; p.a=a; p.f=f; p.s=std::bit_cast<float>(s); p.t=std::bit_cast<float>(t); p.q=std::bit_cast<float>(q);
    }
    st.prmodecont = 1;
    ++g_setup_generation; // raw trace captures complete effective draw state, not register deltas
    draw(st,v,n);
}

void native_canvases() {
    State state{};
    auto &c = state.ctx[0];
    state.prmodecont = 1;
    c.frame = (0x1180u / 32u) | (10ull << 16) | (1ull << 24);
    c.xyoffset = 1728ull * 16 | (1824ull * 16 << 32);
    const auto clip = [&](U l, U t, U r, U b) {
        c.scissor = l | (std::uint64_t(r) << 16) | (std::uint64_t(t) << 32) | (std::uint64_t(b) << 48);
    };
    // Dense caption with inside/outside scissor, varied coverage and hidden RGB.
    at1::native_ui::Canvas dense{149, 11, 4, 4, {}, 4};
    for (U y = 0; y < 16; ++y) for (U x = 0; x < 16; ++x) {
        const auto alpha = (x + y) % 3 == 0 ? 0u : x % 2 ? 128u : 73u;
        dense.rgba.push_back((alpha << 24) | (227u << 16) | (y * 13u << 8) | x * 9u);
    }
    clip(150, 12, 152, 14);
    require(draw_native_ui(state, dense), "dense scene canvas refused");
    // 96-sample native glyph at its original source origin, with inert legacy
    // widescreen metadata and ink crossing both spatial-tile boundaries. This
    // grows scratch while the dense canvas still owns the earlier generation.
    at1::native_ui::Canvas caption{89, 8, 34, 34, {}, 4};
    auto ink = std::make_shared<at1::native_ui::HighGlyph>();
    ink->fill(0xff);
    caption.glyphs.push_back({5, 4, 14, {{}, 24, ink}});
    caption.glyphs.push_back({7, 18, 14, {{}, 24, ink}});
    caption.glyph_mode = true;
    caption.glyph_opacity = 97;
    clip(0, 0, width - 1, height - 1);
    require(draw_native_ui(state, caption), "high scene canvas refused");
}

// Two real draw records amid the retained battle frame. Controlled texels
// use the same eight-word descriptor as the normal replacement planner.
void draw_rgba8_probe(bool enhanced, U format = 4) {
    State s{};
    s.prim = 3u | (1u << 4) | (1u << 8);
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.frame = 0x8cu | (10ull << 16) | (1ull << 24);
    c.zbuf = 1ull << 32;
    c.xyoffset = 1728ull * 16 | (1824ull * 16 << 32);
    c.scissor = (639ull << 16) | (447ull << 48);
    c.tex0 = 0x3d00u | (1ull << 14) | (4ull << 26) | (4ull << 30) | (1ull << 34);
    c.tex1 = (1ull << 5) | (1ull << 6);
    c.clamp = 5;
    const auto point = [](U x, U y, U tx, U ty) {
        Vertex v{};
        v.x = (1728+x)*16; v.y = (1824+y)*16;
        v.u = tx*16; v.v = ty*16;
        v.r = v.g = v.b = v.a = 128;
        return v;
    };
    const auto ul=point(120,80,4,4), ur=point(172,80,12,4);
    const auto ll=point(120,118,4,12), lr=point(172,118,12,12);
    const Vertex a[] = {ul, ur, ll}, b[] = {ur, lr, ll};
    ++g_setup_generation;
    draw(s,a,3);
    draw(s,b,3);
    if (!enhanced) { flush_all(); return; }
    require(g_batch.prims.size()==2*kPrimWords && g_batch.setups.size()==kSetupWords,"RGBA8 probe batch shape");
    std::array<U,32*32> pixels;
    for (U y=0; y<32; ++y) for (U x=0; x<32; ++x)
        pixels[y*32+x] = 0x80b00000u | ((40u+4u*y)<<8) | (20u+6u*x);
    const U image = arena_append(pixels.data(),sizeof pixels);
    const U meta[] = {image,32,32,4,4,8,8,format};
    const U descriptor = arena_append(meta,sizeof meta);
    const auto &q = g_batch;
    const hw::SceneBatch batch{q.prims.data(),2,q.setups.data(),1,q.fbp,q.fbw,q.fpsm,q.zbp,q.zpsm,q.zte,q.zwrite,
                              q.minx,q.miny,q.maxx,q.maxy,nullptr,0,frame_count()};
    hw::scene_position(static_cast<U>(g_commands.size()));
    hw::scene_batch(batch,false,descriptor,{g_arena.data(),g_arena.size()});
    reset_batch();
}

// Half-texel endpoints model the original atlas digits and both gauge
// directions. Subpixel placement and stretch exercise the GS endpoints;
// the authored 1:1 sprite must keep every atlas column before native projection.
constexpr U point_atlas = 0x3d80u;
void draw_point_atlas_probes() {
    State s{};
    s.prim = 0x116;
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.frame = 0x8cu | (10ull << 16) | (1ull << 24);
    c.zbuf = 1ull << 32;
    c.xyoffset = 1728ull * 16 | (1824ull * 16 << 32);
    c.scissor = (639ull << 16) | (447ull << 48);
    c.tex0 = point_atlas | (1ull << 14) | (0x1bull << 20) | (4ull << 26) | (4ull << 30) | (3ull << 34);
    const auto vertex = [](float x, float y, float u, float v) {
        Vertex p{};
        p.x = U((1728 + x) * 16); p.y = U((1824 + y) * 16);
        p.u = U(u * 16); p.v = U(v * 16);
        p.r = p.g = p.b = p.a = 128;
        return p;
    };
    const auto sprite = [&](const Vertex &a, const Vertex &b) {
        const Vertex vertices[] = {a, b};
        draw(s, vertices, 2);
    };
    ++g_setup_generation;
    sprite(vertex(180,140,1.5,1.5), vertex(189,153,10.5,14.5));
    sprite(vertex(211.25,142.375,13.5,14.5), vertex(217.75,151.625,4.5,0.5));
    sprite(vertex(244.75,151.625,13.5,0.5), vertex(222.125,142.375,0.5,14.5));
    sprite(vertex(250.125,140.25,8.5,8.5), vertex(280.875,150.25,10.5,2.5));
    s.prim = 0x156;
    c.tex0 = point_atlas | (4ull << 14) | (0x1bull << 20) | (8ull << 26) | (7ull << 30) | (1ull << 34);
    ++g_setup_generation;
    sprite(vertex(295.25,141,2.5,3.5), vertex(307.25,150,14.5,12.5));
    flush_all();
}

void readback(WGPUBuffer from, std::size_t bytes, auto consume) {
    WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Aborted;
    auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.userdata1 = &status;
    cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) { *static_cast<WGPUMapAsyncStatus *>(p) = s; };
    wgpuBufferMapAsync(from,WGPUMapMode_Read,0,bytes,cb);
    wgpuDevicePoll(g_device,true,nullptr);
    wgpuInstanceProcessEvents(g_instance);
    require(status == WGPUMapAsyncStatus_Success, "readback map");
    const auto *data = static_cast<const char *>(wgpuBufferGetConstMappedRange(from,0,bytes));
    require(data, "readback range");
    consume(data);
    wgpuBufferUnmap(from);
}

void dump(WGPUBuffer from, std::size_t bytes, const std::string &name) {
    readback(from, bytes, [&](const char *data) {
        std::ofstream f(name,std::ios::binary); f.write(data,bytes); require(bool(f),"readback write");
    });
}

void title_strips(const native_video::SceneExtent &size) {
    constexpr U bp[] = {0x3600,0x3800}, bw = width / 64;
    const auto color = [](U strip, U row) { return (strip ? 181u : 57u) | ((32u+row*6u)<<8) | (75u<<16); };
    const U samples = g_scale*g_scale;
    // One GS page row per image. Upload only these two texture footprints.
    std::vector<U> texels(width * 32 * samples);
    for (U strip=0; strip<2; ++strip) {
        for (U y=0; y<32; ++y) for (U x=0; x<width; ++x) {
            const auto word = (address32(bp[strip],bw,x,y)-bp[strip]*256)/4;
            std::fill_n(texels.data()+word*samples,samples,color(strip,y));
        }
        wgpuQueueWriteBuffer(g_queue,g_vram,std::uint64_t(bp[strip])*256*samples,texels.data(),texels.size()*4);
        // These synthetic writes bypass ImageWrite; attest exactly their complete CT24 RGB blocks.
        for (U block=bp[strip]; block<bp[strip]+bw*32; ++block)
            g_scene_rgb_uploads.uploaded_block(block, false);
    }

    State s{};
    s.prmodecont = s.colclamp = 1;
    s.texa = 128;
    auto &c = s.ctx[0];
    c.frame = 0x8cu | (10ull << 16) | (1ull << 24);
    c.zbuf = 1ull << 32;
    c.xyoffset = 1728ull * 16 | (1824ull * 16 << 32);
    c.scissor = (639ull << 16) | (447ull << 48);
    const auto vertex = [](U x,U y,U u,U v) {
        Vertex p{};
        p.x = (1728+x)*16; p.y = (1824+y)*16; p.u=u; p.v=v;
        p.r = p.g = p.b = p.a = 128;
        return p;
    };
    const auto sprite = [&](U y,U h,U v) {
        const Vertex pair[] = {vertex(0,y,8,v),vertex(width,y+h,width*16+8,v+h*16)};
        ++g_setup_generation;
        draw(s,pair,2);
    };
    s.prim = 6;
    sprite(0,height,0);
    s.prim = 0x116;
    for (U i=0; i<3; ++i) {
        c.tex0 = bp[i%2] | (std::uint64_t(bw)<<14) | (1ull<<20) | (10ull<<26) | (5ull<<30) | (1ull<<34) | (1ull<<35);
        sprite(i*32,32,i == 2 ? 16*16+8 : 8); // Third strip has an authored repeat within its covered GS cells.
    }
    flush_all();
    const auto picture = hw::scene_picture({0x1180,bw,1,0,0,width,height,0,false,false,720},true);
    require(picture.width == size.width && picture.height == size.height && picture.sprites == 3,
            "title strips not admitted by production batching");
    const U pitch = (size.width * 4 + 255) & ~255u;
    const auto bytes = std::uint64_t(pitch) * size.height;
    const auto raw = make_buffer(bytes,WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));
    hw::scene_seal(raw,pitch);
    submit();

    U protected_rows{}, repeat_rows{};
    readback(raw,bytes,[&](const char *data) {
        for (U y=0; y<size.height; ++y) {
            const double pos = (y+0.5)*height/size.height;
            if (pos >= 96) break;
            const U strip = U(pos)/32;
            const double v = pos-strip*32+0.5+(strip == 2 ? 16 : 0);
            if (std::abs(v-std::round(v)) < 0.01) continue; // vendor-dependent interpolation ties
            const U texel = U(v);
            const U row = strip < 2 ? std::min(texel,31u) : texel%32;
            for (const U x : {size.width/4,size.width/2,3*size.width/4}) {
                U pixel{};
                std::memcpy(&pixel,data+std::size_t(y)*pitch+x*4,4);
                if ((pixel & 0xffffffu) != color(strip%2,row)) {
                    std::cerr << "title strip=" << strip << " row=" << y << " expected texel=" << row
                              << " actual RGB=0x" << std::hex << (pixel & 0xffffffu) << std::dec << '\n';
                    require(false,"title strip edge or authored repeat sampled the wrong row");
                }
            }
            protected_rows += strip < 2 && texel == 32;
            repeat_rows += strip == 2 && texel >= 32;
        }
    });
    wgpuBufferRelease(raw);
    require(protected_rows && repeat_rows,"did not exercise both edge and repeat");
    std::cout << "PASS title strips " << size.width << 'x' << size.height << ": " << protected_rows
              << " protected fringe rows, " << repeat_rows << " authored repeat rows\n";
}

#include "pc_scene_direct_clut.inc"
#include "pc_scene_locale_clut.inc"
#include "pc_scene_native_clut.inc"

int replay(char **argv) {
    g_options.widescreen = true;
    build_tables();
    require(init(Mode::primary), "headless device/painter init");
    if (std::string_view(argv[1]) == "--locale-clut-reuse") { locale_clut::run(); return 0; }
    g_render_percent = std::stoi(argv[2]);
    const auto rect = native_video::fit(ow,oh,true);
    const auto size = native_video::scene_extent(rect.width,rect.height,g_render_percent);
    const bool strips = std::string_view(argv[1]) == "--title-strips";
    // The seam is in the PC scene's independent output lattice, so the
    // headless one-sample backing grid is enough for this regression.
    const bool palettes = std::string_view(argv[1]) == "--direct-clut" || std::string_view(argv[1]) == "--native-clut";
    require(g_scale == (strips || palettes ? 1u : g_render_percent == 100 ? 4u : 5u), "canonical scale");
    // Supply the presentation attachment offscreen; this is the same scene
    // setup the windowed production owner requests, with no HWND or swapchain.
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    require(g_pc_scene = hw::scene_init(ctx), "hwdraw init");
    native_scene_extent(size.width,size.height,width,height,true);
    if (std::string_view(argv[1]) == "--native-clut") { native_clut_case::run(); return 0; }
    if (palettes) { direct_clut(); return 0; }
    if (strips) { title_strips(size); return 0; }
    std::vector<U> pal(512);
    for (U i=0;i<pal.size();++i) pal[i]=(0x40+i%65)<<24|((i*71)&255)<<16|((i*137)&255)<<8|((i*47)&255);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,pal.data(),pal.size()*4);
    const U samples = g_scale*g_scale;
    std::vector<U> mem(1048576*samples);
    for (U i=0;i<1048576;++i) std::fill_n(mem.data()+i*samples,samples,((i^(i>>6)^(i>>13))&255)*0x01010101u);
    for (U y=0; y<16; ++y) for (U x=0; x<16; ++x) {
        const U word = address32(point_atlas,1,x,y) / 4;
        for (U j=0; j<samples; ++j) mem[word*samples+j] = ((y*16+x) << 24) | (mem[word*samples+j] & 0xffffffu);
    }
    wgpuQueueWriteBuffer(g_queue,g_vram,0,mem.data(),mem.size()*4);
    const auto draw_retail = [&] {
        std::ifstream packets(argv[1]); U count{}; packets >> count;
        require(count==635,"trace extent");
        for (U i=0;i<count;++i) {
            draw_packet(packets);
            if (i==count/2) { flush_all(); submit(); } // ownership must survive submit rollover
        }
        flush_all();
    };
    draw_retail();
    const DisplaySource src{0x1180,10,1,0,0,width,height,false,{}};
    const auto picture = hw::scene_picture({src.fbp,src.fbw,src.psm,0,0,width,height,0,false,false});
    require(picture.width==size.width && picture.height==size.height && picture.triangles>=450,"retail frame not admitted by production batching");
    const U pitch = (size.width * 4 + 255) & ~255u;
    const auto bytes = std::uint64_t(pitch) * size.height;
    const auto base = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));
    hw::scene_seal(base, pitch);
    native_canvases();
    const auto at = field_base(0);
    push_display(src,display_params(src,at));

    auto shader = WGPU_SHADER_SOURCE_WGSL_INIT; shader.code=view(kBlitShader);
    auto md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain=&shader.chain;
    auto module=wgpuDeviceCreateShaderModule(g_device,&md);
    auto color = WGPU_COLOR_TARGET_STATE_INIT; color.format=WGPUTextureFormat_RGBA8Unorm;
    auto frag = WGPU_FRAGMENT_STATE_INIT; frag.module=module; frag.entryPoint=view("fs"); frag.targetCount=1; frag.targets=&color;
    auto rp = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT; rp.vertex.module=module; rp.vertex.entryPoint=view("vs"); rp.fragment=&frag;
    g_blit=wgpuDeviceCreateRenderPipeline(g_device,&rp);
    g_blit_layout=wgpuRenderPipelineGetBindGroupLayout(g_blit,0);
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    auto dummy=WGPU_TEXTURE_DESCRIPTOR_INIT;
    dummy.size={1,1,1}; dummy.format=WGPUTextureFormat_RGBA8Unorm;
    dummy.usage=WGPUTextureUsage_TextureBinding;
    g_blit_dummy=wgpuDeviceCreateTexture(g_device,&dummy);
    g_blit_dummy_view=wgpuTextureCreateView(g_blit_dummy,nullptr);
    g_surface_width=ow; g_surface_height=oh;
    U words[8]={width*g_scale,height*g_scale,at,0,0,ow,oh,native_video::presentation_options(0,true)};
    bool target_wide=true;
    require(g_picture.pc_scene = seal_pc_scene(src,rect,words,1,true,target_wide),"production scanout did not seal PC scene");
    require(words[0]==size.width && words[1]==size.height && words[3]==pitch/4 && !words[4] && (words[7]&kBlitScene),"blit ABI");
    std::memcpy(post::g_blit,words,sizeof words); post::g_blit_pending=true;
    auto td = WGPU_TEXTURE_DESCRIPTOR_INIT; td.size={ow,oh,1}; td.dimension=WGPUTextureDimension_2D; td.format=color.format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
    auto surface=wgpuDeviceCreateTexture(g_device,&td);
    auto target=wgpuTextureCreateView(surface,nullptr);
    submit(target); // production encoder selects and consumes the retained PC scene
    require(!hw::scene_picture({src.fbp,src.fbw,src.psm,0,0,width,height,0,false,false}).width,"sealed scene reused mutable source");
    auto raw=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto screen=make_buffer(ow*oh*4,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    if (g_picture.texture_scene) {
        const auto &sealed=g_scene_texture.texture;
        require(sealed.color && sealed.width==size.width && sealed.height==size.height,"retained native texture");
        auto source=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; source.texture=sealed.color;
        auto destination=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=raw; destination.layout.bytesPerRow=pitch;
        const WGPUExtent3D extent{size.width,size.height,1};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&source,&destination,&extent);
    } else {
        wgpuCommandEncoderCopyBufferToBuffer(enc,g_scene_pixels,0,raw,0,bytes);
    }
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=surface;
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=screen; to.layout.bytesPerRow=ow*4; to.layout.rowsPerImage=oh;
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&td.size);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr); wgpuQueueSubmit(g_queue,1,&cmd);
    dump(base,bytes,std::string(argv[3])+"-base.rgba");
    dump(raw,bytes,std::string(argv[3])+"-raw.rgba"); dump(screen,ow*oh*4,std::string(argv[3])+"-screen.rgba");
    draw_retail();
    native_canvases();
    const auto owner = [&] {
        return hw::scene_picture({src.fbp,src.fbw,src.psm,0,0,width,height,0,false,false});
    };
    const auto keep = [&](const std::string &suffix, U expected_replacements) {
        const auto ready = owner();
        require(ready.width==size.width && ready.height==size.height &&
                ready.rgba8_draws==expected_replacements,"RGBA8 probe PC scene ownership");
        hw::scene_position(static_cast<U>(g_commands.size()));
        hw::scene_seal(raw,pitch);
        submit();
        dump(raw,bytes,std::string(argv[3])+suffix);
    };
    draw_rgba8_probe(false);
    keep("-stock-probe.rgba",0);
    // The new submit can replace the allocation cached by a render group.
    std::vector<U> padding(g_data_size / sizeof(U));
    arena_append(padding.data(),padding.size()*sizeof(U));
    draw_rgba8_probe(true);
    keep("-rgba8-probe.rgba",2);
    draw_point_atlas_probes();
    keep("-point-atlas.rgba",2);
    draw_rgba8_probe(true,3);
    require(!owner().width,"unsupported replacement unexpectedly sealed a PC scene");
    std::cout << "PASS retail draw replay " << size.width << 'x' << size.height << " triangles=" << picture.triangles << '\n';
    return 0;
}
}
}
int main(int argc,char **argv) {
    try { if (argc != 4) return 2; return ps2::gs::gpu::replay(argv); }
    catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
