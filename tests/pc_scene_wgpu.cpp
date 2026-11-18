// Replay private, recorded retail GS draws through the production GPU owner.
// Resident texture/CLUT data and the window-system boundary are test inputs.
#include "gs/gpu/gpu.cpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>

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
    // 96-sample native glyph, with a fractional wide X origin and a glyph
    // crossing both spatial-tile boundaries. This canvas grows the scratch
    // allocation while the dense canvas still owns the earlier generation.
    at1::native_ui::Canvas caption{89, 8, 34, 34, {}, 4};
    auto ink = std::make_shared<at1::native_ui::HighGlyph>();
    ink->fill(0xff);
    caption.glyphs.push_back({5, 4, 14, {{}, 24, ink}});
    caption.glyphs.push_back({7, 18, 14, {{}, 24, ink}});
    caption.glyph_mode = caption.wide_pc = true;
    caption.glyph_opacity = 97;
    clip(0, 0, width - 1, height - 1);
    require(draw_native_ui(state, caption), "high scene canvas refused");
}

void dump(WGPUBuffer from, std::size_t bytes, const std::string &name) {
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
    std::ofstream f(name,std::ios::binary); f.write(data,bytes); require(bool(f),"readback write");
    wgpuBufferUnmap(from);
}

int replay(char **argv) {
    g_options.widescreen = true;
    require(init(Mode::primary), "headless device/painter init");
    g_render_percent = std::stoi(argv[2]);
    const auto rect = native_video::fit(ow,oh,true);
    const auto size = native_video::scene_extent(rect.width,rect.height,g_render_percent);
    require(g_scale == (g_render_percent == 100 ? 4u : 5u), "canonical scale");
    // Supply the presentation attachment offscreen; this is the same scene
    // setup the windowed production owner requests, with no HWND or swapchain.
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_scratch,g_cache,g_layout,{},kUpload,kLoadClut,kRaster,kDecode,kSnapshot,g_scale,nullptr,bytes_of_vram(),kGsShader};
    require(g_pc_scene = hw::scene_init(ctx), "hwdraw init");
    hw::scene_extent(size.width,size.height,width,height);
    std::vector<U> pal(512);
    for (U i=0;i<pal.size();++i) pal[i]=(0x40+i%65)<<24|((i*71)&255)<<16|((i*137)&255)<<8|((i*47)&255);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,pal.data(),pal.size()*4);
    const U samples = g_scale*g_scale;
    std::vector<U> mem(1048576*samples);
    for (U i=0;i<1048576;++i) std::fill_n(mem.data()+i*samples,samples,((i^(i>>6)^(i>>13))&255)*0x01010101u);
    wgpuQueueWriteBuffer(g_queue,g_vram,0,mem.data(),mem.size()*4);
    std::ifstream packets(argv[1]); U count{}; packets >> count;
    require(count==635,"trace extent");
    for (U i=0;i<count;++i) {
        draw_packet(packets);
        if (i==count/2) { flush_all(); submit(); } // ownership must survive submit rollover
    }
    flush_all();
    const DisplaySource src{0x1180,10,1,0,0,width,height,false,{}};
    const auto picture = hw::scene_picture({src.fbp,src.fbw,src.psm,0,0,width,height,0,false,false});
    require(picture.width==size.width && picture.height==size.height && picture.triangles>=450,"retail frame not admitted by production batching");
    const U pitch = (size.width * 4 + 255) & ~255u;
    const auto bytes = std::uint64_t(pitch) * size.height;
    const auto base = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    hw::live_position(static_cast<U>(g_commands.size()));
    hw::scene_seal(base, pitch);
    native_canvases();
    const auto at = field_base(0);
    push_display(src,at,display_params(src,at));

    auto shader = WGPU_SHADER_SOURCE_WGSL_INIT; shader.code=view(kBlitShader);
    auto md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain=&shader.chain;
    auto module=wgpuDeviceCreateShaderModule(g_device,&md);
    auto color = WGPU_COLOR_TARGET_STATE_INIT; color.format=WGPUTextureFormat_RGBA8Unorm;
    auto frag = WGPU_FRAGMENT_STATE_INIT; frag.module=module; frag.entryPoint=view("fs"); frag.targetCount=1; frag.targets=&color;
    auto rp = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT; rp.vertex.module=module; rp.vertex.entryPoint=view("vs"); rp.fragment=&frag;
    g_blit=wgpuDeviceCreateRenderPipeline(g_device,&rp);
    g_blit_layout=wgpuRenderPipelineGetBindGroupLayout(g_blit,0);
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    g_surface_width=ow; g_surface_height=oh;
    U words[8]={width*g_scale,height*g_scale,at,0,0,ow,oh,native_video::presentation_options(0,true)};
    require(g_picture.pc_scene = seal_pc_scene(src,rect,words),"production scanout did not seal PC scene");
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
    wgpuCommandEncoderCopyBufferToBuffer(enc,g_scene_pixels,0,raw,0,bytes);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=surface;
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=screen; to.layout.bytesPerRow=ow*4; to.layout.rowsPerImage=oh;
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&td.size);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr); wgpuQueueSubmit(g_queue,1,&cmd);
    dump(base,bytes,std::string(argv[3])+"-base.rgba");
    dump(raw,bytes,std::string(argv[3])+"-raw.rgba"); dump(screen,ow*oh*4,std::string(argv[3])+"-screen.rgba");
    std::cout << "PASS retail draw replay " << size.width << 'x' << size.height << " triangles=" << picture.triangles << '\n';
    return 0;
}
}
}
int main(int argc,char **argv) {
    try { if (argc != 4) return 2; return ps2::gs::gpu::replay(argv); }
    catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
