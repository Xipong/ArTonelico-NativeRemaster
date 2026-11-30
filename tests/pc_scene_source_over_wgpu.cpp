// Linux offscreen fixture; use the complete production PC scene encoder.
#include "hwdraw.cpp"
#include "source_over_inputs.inc"
#include <bit>
#include <iostream>
#include <stdexcept>

namespace ps2::gs::gpu::hw {
namespace {
void check(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
struct Device {
    At1HalContext instance{};
    At1HalAdapter adapter{};
    At1HalDevice device{};
    At1HalQueue queue{};
    std::atomic<unsigned> errors{};

    Device() {
        check(at1HalAbiVersion() == 2, "expected project direct HAL implementation");
        instance = at1HalCreateContext(nullptr);
        At1HalAdapterOptions options = AT1_HAL_ADAPTER_OPTIONS_INIT;
        options.backendType = At1HalBackendType_Vulkan;
        options.forceFallbackAdapter = AT1_HAL_TRUE;
        adapter = at1HalSelectAdapter(instance, &options);
        check(adapter, "offscreen Vulkan adapter");
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        at1HalAdapterGetInfo(adapter, &info);
        check(info.backendType == At1HalBackendType_Vulkan && info.adapterType == At1HalAdapterType_CPU, "expected software Vulkan");
        std::cout << "adapter=" << std::string(info.device.data, info.device.length) << '\n';
        at1HalAdapterInfoFreeMembers(info);
        auto desc = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1 = this;
        desc.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType, At1HalStringView m, void *p) {
            ++static_cast<Device *>(p)->errors;
            std::cerr << std::string(m.data, m.length) << '\n';
        };
        device = at1HalOpenDevice(adapter, &desc);
        check(device, "offscreen device");
        queue = at1HalDeviceGetQueue(device);
    }
    At1HalBuffer upload(const void *data, std::size_t bytes) const {
        const auto out = buffer(bytes, At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst);
        at1HalQueueWriteBuffer(queue, out, 0, data, bytes);
        return out;
    }
    At1HalBuffer buffer(std::size_t bytes, At1HalBufferUsage usage) const {
        auto b = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        b.size = bytes; b.usage = usage;
        return at1HalDeviceCreateBuffer(device, &b);
    }
    void save(At1HalBuffer b, std::size_t bytes, const std::string &path) const {
        At1HalMapAsyncStatus status = At1HalMapAsyncStatus_Aborted;
        auto map = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        map.userdata1 = &status;
        map.callback = [](At1HalMapAsyncStatus s, At1HalStringView, void *p) { *static_cast<At1HalMapAsyncStatus *>(p) = s; };
        at1HalBufferMapAsync(b, At1HalMapMode_Read, 0, bytes, map);
        at1HalDevicePoll(device, true, nullptr);

        check(status == At1HalMapAsyncStatus_Success, "RGBA readback");
        std::ofstream file(path, std::ios::binary);
        file.write(static_cast<const char *>(at1HalBufferGetConstMappedRange(b, 0, bytes)), bytes);
        check(bool(file), "RGBA write");
        at1HalBufferUnmap(b);
    }
};

// Synthetic destination-dependent states, submitted through the real native
// encoder. No pre-composited image or mock material function is used.
void exact_materials(const Device &gpu, const std::string &work, unsigned width,
                     unsigned height, bool wide, unsigned pitch) {
    scene_extent(width,height,640,448,wide);
    std::array<unsigned,200> setups{};
    std::array<unsigned,140> prim{};
    ps2::gs::State st{};
    auto &c=st.ctx[0];
    st.colclamp=1;
    c.frame=0x0a0000; c.scissor=639ull<<16 | 447ull<<48;
    c.zbuf=1ull<<32;
    make_setup(st,6,setups.data());
    for (unsigned i=1;i<5;++i) std::copy_n(setups.data(),40,setups.data()+40*i);
    auto *blend=setups.data()+40;
    blend[0]|=8; blend[7]=0x54u<<12; // (Cs-Cd)*Ad+Cd, destination alpha
    auto *masked=setups.data()+80;
    masked[0]|=128|256; masked[4]=0x0f; // DATE high bit, preserve low red nibble
    auto *date=setups.data()+120;
    date[0]|=128|256; // now rejects, preceding alpha was 0x20
    auto *wrap=setups.data()+160;
    wrap[0]=(wrap[0]|8)&~2048u; wrap[7]=0x68u<<12; wrap[9]=255;
    for (unsigned i=1;i<5;++i) {
        const auto *s=setups.data()+i*40;
        check(classify(s,true).ok && classify(s,true).native_compose, "native exact classification");
    }
    const auto sprite=[&](unsigned slot,float x,float y,float w,float h,unsigned rgba) {
        auto *r=prim.data()+slot*28; r[0]=slot; r[1]=1; r[11]=0xff00; r[13]=rgba;
        r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);
        r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);
    };
    sprite(0,0,0,640,448,0x40906020u);
    auto *triangle=prim.data()+28; triangle[0]=1; triangle[1]=0; triangle[11]=0xffffff;
    triangle[12]=triangle[13]=triangle[14]=0xc02080c0u;
    const float xy[]{100,100,500,100,320,400};
    for (unsigned i=0;i<6;++i) triangle[4+i]=std::bit_cast<unsigned>(xy[i]);
    sprite(2,270,190,110,80,0x2045a7dbu);
    sprite(3,270,190,110,80,0xff112233u);
    sprite(4,300,210,40,40,0x80808080u);
    SceneBatch batch{};
    batch.prims=prim.data();batch.prim_count=5;
    batch.setups=setups.data();batch.setup_count=5;
    batch.fbw=10;batch.fpsm=0;batch.maxx=639;batch.maxy=447;
    scene_batch(batch,false);
    const auto picture=scene_picture({0,10,0,0,0,640,448,0,false,false,8001},true,true);
    check(picture.width==width,picture.reason);
    unsigned copies=0;
    for (const auto &op:live::LV.ops) if (op.kind==live::LOp::Copy) ++copies;
    check(copies==4,"one destination snapshot per dependent primitive");
    const auto bytes=std::size_t(pitch)*height;
    auto readback=gpu.buffer(bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    scene_seal(readback,pitch);scene_prepare(nullptr);
    auto encoder=at1HalBeginEncoding(gpu.device,nullptr);
    check(!scene_encode(encoder,0,nullptr,nullptr),"exact material pending compute");
    auto commands=at1HalEncoderFinish(encoder,nullptr);
    at1HalSubmit(gpu.queue,1,&commands);
    const auto file=work+"/native-material.rgba";
    gpu.save(readback,bytes,file);
    std::ifstream input(file,std::ios::binary);
    const auto sample=[&](unsigned x,unsigned y,unsigned expected) {
        const auto px=unsigned((wide ? 0.75*x+80.0 : double(x))*width/640.0);
        const auto py=unsigned(double(y)*height/448.0);
        unsigned value=0;
        input.seekg(std::size_t(py)*pitch+px*4);input.read(reinterpret_cast<char*>(&value),4);
        if (!input || value != expected) {
            std::cerr << "native material (" << x << ',' << y << ") read 0x" << std::hex
                      << value << ", expected 0x" << expected << '\n';
            check(false,"native exact material readback");
        }
    };
    sample(30,30,0x40906020u);
    sample(220,140,0xc0587070u);
    sample(280,200,0x2045a7d0u);
    sample(320,230,0x8044a6cfu);
    scene_submitted();
    at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);at1HalBufferRelease(readback);
}

int run(int argc, char **argv) {
    check(argc == 7, "usage: fixture WORK WIDTH HEIGHT WIDE CLIP ALPHA");
    Device gpu;
    ps2::gs::build_tables();
    std::vector<unsigned> tables;
    ps2::gs::swizzle_tables(tables);
    // Source-packet TEX0 selects a 128x128 PSMT8 atlas at 0x2fc0 (TBW=2).
    // Art and palette entries here are deterministic fixture data, not retail.
    for (unsigned y = 0; y < 128; ++y) for (unsigned x = 0; x < 128; ++x)
        ps2::gs::g_memory[0x2fc000 + y / 64 * 8192 + ps2::gs::g_off8[y % 64][x]] = (x / 4 + y / 4 * 9) & 255;
    std::array<unsigned, 1024> clut{};
    for (unsigned i = 1; i < 256; ++i)
        if (i % 7) clut[i] = (i & 1 ? 0x8000u : 0u) | ((i * 3 & 31) << 10) | ((i * 7 & 31) << 5) | (i * 11 & 31);
    // Group 0 is used by the unchanged canvas startup pipeline, not by the test draws.
    std::array<At1HalBindGroupLayoutEntry, 8> entries;
    for (unsigned i = 0; i < entries.size(); ++i) {
        auto &e = entries[i]; e = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e.binding = i; e.visibility = At1HalShaderStage_Compute;
        e.buffer.type = i == 2 ? At1HalBufferBindingType_Uniform : (i == 1 || i == 3 || i == 6) ? At1HalBufferBindingType_ReadOnlyStorage : At1HalBufferBindingType_Storage;
    }
    auto desc = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    desc.entries = entries.data(); desc.entryCount = entries.size();
    Context ctx{gpu.device, gpu.queue, gpu.upload(ps2::gs::g_memory, sizeof ps2::gs::g_memory),
        gpu.upload(tables.data(), tables.size() * 4), gpu.upload(clut.data(), sizeof clut),
        at1HalDeviceCreateBindGroupLayout(gpu.device, &desc), 1, kFixtureSourceMemoryShader};
    check(scene_init(ctx), "production PC scene init");
    const unsigned width = std::stoul(argv[2]), height = std::stoul(argv[3]), pitch = (width * 4 + 255) & ~255u;
    const bool wide = std::stoul(argv[4]), clip = std::stoul(argv[5]);
    const unsigned alpha = std::stoul(argv[6]);
    // Frame 8000, primitives 617 and 618 (field interaction marker): actual
    // XY/UV endpoints, TEX0/TEX1/TEXA, alpha equation and vertex RGBA/fog.
    const unsigned xyuv[2][8]{{32384,32472,33216,33400,17,865,577,1489},
                              {32512,32536,33088,33112,1,385,385,769}};
    for (int mode = -1; mode < 2; ++mode) {
        scene_extent(width, height, 640, 448, wide);
        std::array<unsigned, 80> setup{};
        ps2::gs::State st{};
        auto &c = st.ctx[0];
        st.colclamp = 1; st.texa = 0x8000008080ull;
        c.frame = mode < 0 ? 0x10a0000 : 0x0a0000; // CT32 witness exposes unblended alpha.
        c.scissor = 639ull << 16 | 447ull << 48;
        c.zbuf = 0x10a000118ull;
        make_setup(st, 6, setup.data());
        c.tex0 = 0x20158705dd30afc0ull; c.tex1 = 0x60; c.alpha = 0x8000000044ull; c.test = 0x30000;
        if (clip) c.scissor = 304ull | 330ull << 16 | 198ull << 32 | 240ull << 48;
        make_setup(st, mode < 0 ? 0x176 : 0x136, setup.data() + 40);
        std::array<unsigned, 84> prim{};
        const auto sprite = [&](unsigned slot, unsigned si, const float (&value)[8], unsigned rgba) {
            auto *r = prim.data() + slot * 28;
            r[0] = si; r[1] = 1; r[11] = 0xff00; r[13] = rgba;
            const unsigned at[8]{4,5,6,7,15,16,18,19};
            for (unsigned i = 0; i < 8; ++i) r[at[i]] = std::bit_cast<unsigned>(value[i]);
            r[20] = std::bit_cast<unsigned>(1.f);
            r[24] = si ? 16777215 : 0;
        };
        sprite(0, 0, {0,0,640,448,0,0,0,0}, mode < 0 ? 0x009f4c1e : 0u);
        for (unsigned slot = 1; slot <= (mode < 0 ? 2u : 1u); ++slot) {
            const auto &p = xyuv[mode < 0 ? slot - 1 : mode];
            sprite(slot, 1, {(p[0]-27648)/16.f,(p[1]-29184)/16.f,(p[2]-p[0])/16.f,(p[3]-p[1])/16.f,
                             float(p[4]),float(p[5]),float(p[6]),float(p[7])}, alpha << 24 | 0x808080u);
        }
        SceneBatch batch{};
        batch.prims = prim.data(); batch.prim_count = mode < 0 ? 3 : 2;
        batch.setups = setup.data(); batch.setup_count = 2; batch.fbw = 10; batch.fpsm = setup[3];
        batch.maxx = 639; batch.maxy = 447;
        scene_batch(batch, false);
        SceneDisplay display{0,10,batch.fpsm,0,0,640,448,0,false,false,8000};
        const auto picture = scene_picture(display, true, true);
        check(picture.width == width, picture.reason);
        unsigned copies = 0, copied = 0;
        for (const auto &op : live::LV.ops) if (op.kind == live::LOp::Copy) {
            ++copies; copied += op.rect[2] * op.rect[3];
        }
        std::cout << "mode=" << mode << " copies=" << copies << " copied_pixels=" << copied << '\n';
        const auto readback = gpu.buffer(std::size_t(pitch) * height, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
        scene_seal(readback, pitch);
        scene_prepare(nullptr);
        auto encoder = at1HalBeginEncoding(gpu.device, nullptr);
        check(!scene_encode(encoder, 0, nullptr, nullptr), "pending compute pass");
        auto commands = at1HalEncoderFinish(encoder, nullptr);
        at1HalSubmit(gpu.queue, 1, &commands);
        gpu.save(readback, std::size_t(pitch) * height, std::string(argv[1]) + '/' + std::to_string(mode) + ".rgba");
        scene_submitted();
        at1HalCommandBufferRelease(commands); at1HalEncoderRelease(encoder); at1HalBufferRelease(readback);
    }
    exact_materials(gpu,argv[1],width,height,wide,pitch);
    check(!gpu.errors, "uncaptured GPU validation error");
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu::hw

int main(int argc, char **argv) try {
    return ps2::gs::gpu::hw::run(argc, argv);
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 2;
}
