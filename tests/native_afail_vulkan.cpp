// Real scene consumer, with the three actual render attachments read back.
#include "native_scene_consumer_vulkan.cpp"

#include <bit>
#include <fstream>


namespace {
constexpr unsigned w = 64, h = 48;
constexpr unsigned plane_count = 3;
}

namespace ps2::renderer::gpu {
namespace {
constexpr unsigned near_z = 0x00345678, far_z = 0xa0000123;
constexpr unsigned leg_x = 14, leg_y = 5;
constexpr unsigned background(unsigned x, unsigned y) { return 0x8b302000 + x + 0x100 * y; }
constexpr unsigned initial_z(unsigned y) { return y < 24 ? near_z : far_z; }

template<class Depth>
void seed_native_planes(unsigned color_format,unsigned depth_format,Depth depth) {
    hw::scene_surface_bindings({hw::SceneSurfaceBinding{fixture_color,fixture_depth,color_format,depth_format,w,h},{}});
    hw::SceneSurfaceValue seed;
    seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
    seed.width=seed.logical_w=w;seed.height=seed.logical_h=h;seed.scale=seed.exact_float=1;
    seed.color.resize(w*h);seed.integer.resize(w*h);seed.depth.resize(w*h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto i=y*w+x;seed.color[i]=background(x,y);seed.integer[i]=depth(y);
        seed.depth[i]=std::bit_cast<unsigned>(float(std::min(depth(y),0xffffffu))/16777216.f);
    }
    hw::scene_restore_surface_values({std::move(seed)});
}

auto materialize_native_planes(At1VkEncoder encoder,unsigned width,unsigned height) {
    hw::scene_export_depth(encoder,fixture_color);
    const auto surface=hw::scene_read_surface(fixture_color);
    need(bool(surface) && surface.color.width==width && surface.color.height==height,"read named native color and depth owner");
    return std::array{surface.color.color,surface.integer,surface.depth};
}

void copy_native_planes(At1VkEncoder encoder,At1VkBuffer output,std::uint64_t offset=0,
                        unsigned width=w,unsigned height=h) {
    const auto textures=materialize_native_planes(encoder,width,height);
    for(unsigned i=0;i<textures.size();++i) {
        auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
        if(i==2)from.aspect=At1VkTextureAspect_DepthOnly;
        auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;
        to.layout={offset+std::uint64_t(width)*height*sizeof(unsigned)*i,width*4,height};
        const At1VkExtent3D size{width,height,1};
        at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
    }
}

struct Stamp {
    unsigned x, y, color, z, afail;
    bool greater = false;
    unsigned alpha_rise = 0;
};

void triangle(const Stamp &s,unsigned at,unsigned scan_mask=0,unsigned scissor_left=0) {
    auto gs = state(0, PSMCT32);
    gs.scanmsk=scan_mask;
    gs.ctx[0].scissor|=scissor_left;
    gs.prim = s.alpha_rise ? 3u|8u : 3u; // Gouraud or flat triangle
    gs.ctx[0].zbuf = 0; // unmasked native Z32
    gs.ctx[0].test = (s.greater ? 0x70000u : 0x50000u) | (s.afail << 12) | (64u << 4) | (5u << 1) | 1u;
    if (!s.afail) gs.ctx[0].test = 0x50000; // ordinary Z32 seed, not a whole-surface clear
    std::array<Vertex, 3> v{};
    for (unsigned i = 0; i < v.size(); ++i) {
        v[i].x = 16 * (s.x + (i == 1 ? leg_x : 0));
        v[i].y = 16 * (s.y + (i == 2 ? leg_y : 0));
        v[i].z = s.z;
        v[i].q = 1;
        v[i].r = s.color; v[i].g = s.color >> 8; v[i].b = s.color >> 16; v[i].a = (s.color >> 24) + (i==1 ? s.alpha_rise : 0);
    }
    queue_vertices(gs,v,at);
}

// An earlier color or depth remains observable wherever later writes do not
// cover, do not pass their Z test, or only replace color.
void retained_screen_overwrite_pixels() {
    struct Layer { Stamp stamp; unsigned scan_mask{},left{}; };
    constexpr Layer layers[]{
        {{4,2,0x81112131,10,1}}, {{4,2,0x82223242,20,1},2},
        {{4,11,0x83334353,10,1}}, {{7,11,0x84445464,20,1}}, {{7,11,0x85556575,30,1},0,12},
        {{4,21,0x86667686,40,1}}, {{4,21,0x87778797,70,1}}, {{4,21,0x208898a8,90,1}},
        {{4,21,0x2199a9b9,85,1}}, {{4,21,0x88aabaca,70,1,true}}, {{4,21,0x89bbcbdb,69,1}},
        {{4,31,0x8accdcec,120,1}}, {{4,31,0x8bddecfc,110,1}}, {{4,31,0x8ceeff10,120,1}},
        {{4,31,0x8def1020,120,1,true}},
    };
    hw::scene_position(0);
    hw::scene_reset(true);
    hw::scene_extent(w,h,w,h);
    auto clear=state(0,PSMCT32);
    clear.ctx[0].zbuf=0;
    clear.ctx[0].test=0x30000; // unconditional color and Z=0 over the entire target
    // A physical producer writes the freshly initialized bank before this
    // composition requests zero. Both its RGBA and Z must be observable.
    initialize_fixture_target(clear);
    auto image=std::make_shared<::at1::hd::Image>();
    image->width=w;image->height=h;image->format=4;image->blocks=std::vector<std::uint32_t>(w*h,0x7c1428u);
    hw::scene_surface_rgb24(fixture_color,w,h,std::move(image));
    triangle({42,4,0xe1375359u,500,0},1);
    auto zero=make_sprite({0,0,w,h},0);
    for (auto &v:zero) v.a=0;
    queue_state(clear,zero,2);
    for (unsigned i=0;i<std::size(layers);++i)
        triangle(layers[i].stamp,i+3,layers[i].scan_mask,layers[i].left);
    hw::scene_prepare();
    const auto encoder=at1VkBeginEncoding(g_device);
    std::array<unsigned,3*w*h> pixels{},before_clear{};
    const auto usage=At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst;
    const auto buffer=make_buffer(sizeof pixels,usage),before=make_buffer(sizeof before_clear,usage);
    hw::scene_encode(encoder,1);
    copy_native_planes(encoder,before);
    hw::scene_encode(encoder,~0u);
    copy_native_planes(encoder,buffer);
    const auto commands=at1VkEncoderFinish(encoder);
    need(commands && at1VkSubmit(g_device,1,&commands),"submit retained Screen coverage");
    at1VkCommandBufferRelease(commands);at1VkEncoderRelease(encoder);
    hw::scene_submitted();
    need(read_replay_buffer(buffer,sizeof pixels,pixels.data()),"read retained Screen coverage");
    need(read_replay_buffer(before,sizeof before_clear,before_clear.data()),"read intervening physical writes");
    at1VkBufferRelease(before);at1VkBufferRelease(buffer);
    constexpr auto touched=4*w+42;
    need((before_clear[0]&0xffffffu)==0x7c1428u && before_clear[touched]==0xe1375359u &&
         before_clear[touched+w*h]==500 && before_clear[touched+2*w*h]==std::bit_cast<unsigned>(500.f/16777216.f),
         "the intervening RGB upload and depth writer reached the physical surface");
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned color=0,depth=0;
        for (const auto &layer:layers) {
            const auto &stamp=layer.stamp;
            if (x<layer.left || x<stamp.x || y<stamp.y ||
                (2*(x-stamp.x)+1)*leg_y+(2*(y-stamp.y)+1)*leg_x>=2*leg_x*leg_y ||
                (layer.scan_mask>=2 && (y&1)==(layer.scan_mask&1)) ||
                stamp.z<depth || (stamp.greater && stamp.z==depth)) continue;
            color=stamp.color;
            if ((color>>24)>=64) depth=stamp.z;
        }
        const auto i=y*w+x;
        need(pixels[i]==color && pixels[i+w*h]==depth &&
             pixels[i+2*w*h]==std::bit_cast<unsigned>(float(depth)/16777216.f),
             "Screen overwrite lost a row, scissor edge, color-only write or ordered Z");
    }
    std::puts("PASS retained Screen overwrites: scan masks, scissor, overlapping coverage, descending and tied Z, color-only writes.");
}

void run_afail(const char *output) {
    need(init(Mode::primary) && g_scale == 1 && g_pc_scene, "production headless scene initialization");
    hw::scene_extent(w, h, w, h);

    // A native checkpoint establishes three independent attachment planes.
    // High integer Z values remain distinguishable after float saturation.
    seed_native_planes(PSMCT32,PSMZ32,initial_z);
    std::vector<Stamp> stamps{{0, 0, 0xd719c345, near_z, 0}};
    for (unsigned band = 0; band < 6; ++band) {
        const unsigned y = 2 + band * 8, base = initial_z(y), mode = band % 3 + 1;
        stamps.push_back({4, y, 0x9ee13271, base + 1, mode}); // alpha pass: write both
        stamps.push_back({10, y, 0x2cf87e44, base + 2, mode}); // alpha fail: mode-specific writes
        stamps.push_back({16, y, 0xbb2b7719, base + 1, mode}); // reject over the failed AFAIL2 write
        stamps.push_back({22, y, 0x1ad5418c, base, mode, true}); // reject even at equal exact Z
        stamps.push_back({28, y, 0xd7227ab4, base, mode}); // GEQUAL admits equal exact Z
    }
    // Each triangle straddles AREF. Its flat neighbours may specialize, but
    // this interpolated alpha still has to choose its writes per fragment.
    for (unsigned mode=1;mode<=3;++mode)
        stamps.push_back({46,2+8*(mode-1),0x20375531,near_z+4,mode,false,112});
    triangle(stamps.front(), 0);
    for (unsigned i = 1; i < stamps.size(); ++i) triangle(stamps[i], i);
    const auto attachment = hw::scene_attachment();
    need(attachment.generation && attachment.color && attachment.depth, "ordinary seed did not select a native target");

    hw::scene_prepare();
    auto encoder = at1VkBeginEncoding(g_device);
    for (unsigned i = 0; i < stamps.size(); ++i)
        hw::scene_encode(encoder, i);

    constexpr std::size_t plane_bytes = w * h * sizeof(unsigned);
    const auto buf = make_buffer(plane_bytes * plane_count, At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst);
    copy_native_planes(encoder,buf);
    const auto commands = at1VkEncoderFinish(encoder);
    at1VkSubmit(g_device, 1, &commands);
    hw::scene_submitted();
    at1VkCommandBufferRelease(commands);
    at1VkEncoderRelease(encoder);

    std::array<unsigned, 3 * w * h> actual{};
    need(read_replay_buffer(buf, sizeof actual, actual.data()), "native attachment readback");
    at1VkBufferRelease(buf);

    // Independent pixel oracle: coverage at sample centres, followed by
    // the GS attachment write truth table. No edge can hit the diagonal
    // exactly (leg_x is even and leg_y is odd).
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
        unsigned color = background(x, y), depth = initial_z(y);
        for (const auto &s : stamps) {
            if (x < s.x || y < s.y ||
                (2 * (x - s.x) + 1) * leg_y + (2 * (y - s.y) + 1) * leg_x >= 2 * leg_x * leg_y ||
                s.z < depth || (s.greater && s.z == depth)) continue;
            const auto alpha=(s.color>>24)+s.alpha_rise*(2*(x-s.x)+1)/(2*leg_x);
            const auto rgba=(s.color&0xffffffu)|(alpha<<24);
            if (alpha>=64 || !s.afail) { color=rgba; depth=s.z; }
            else if (s.afail==1) color=rgba;
            else if (s.afail == 2) depth = s.z;
            else if (s.afail == 3) color = (color & 0xff000000u) | (s.color & 0xffffffu);
        }
        const auto index = y * w + x;
        const std::array expected{color, depth, std::bit_cast<unsigned>(float(std::min(depth, 0xffffffu)) / 16777216.f)};
        for (unsigned plane = 0; plane < plane_count; ++plane) {
            const auto pixel = actual[plane * w * h + index];
            if (pixel != expected[plane]) {
                std::cerr << "pixel " << x << ',' << y << " plane " << plane << " got 0x" << std::hex << pixel
                          << " expected 0x" << expected[plane] << '\n';
                throw std::runtime_error("native AFAIL differs from pixel oracle");
            }
        }
    }
    std::ofstream file(output, std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()), sizeof actual);
    file.close();
    need(bool(file), "write three-plane oracle evidence");
    std::cout << "PASS AFAIL1/2/3: " << stamps.size() - 1 << " ordered triangles; all "
              << w * h << " RGBA8, R32Uint and Depth32Float pixels match oracle\n";
}
}
}

#ifndef AT1_NATIVE_AFAIL_HELPERS
int main(int argc, char **argv) try {
    if (argc != 2) throw std::runtime_error("usage: native-afail OUTPUT");
    ps2::renderer::gpu::run_afail(argv[1]);
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
#endif
