// Headless source-memory contract. Only the direct bridge control below
// borrows the runtime device and ABI buffers; other cases use gpu.hpp.
#include "gs/gpu/gpu.cpp"
#include "gs/gpu/native_texture_cache.hpp"
#include "at1/effect_author.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace ps2::gs { void fixture_build_tables(); }

namespace { unsigned compute_passes; } // headless fixture submits synchronously

extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(
    WGPUCommandEncoder, const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(
    WGPUCommandEncoder encoder, const WGPUComputePassDescriptor *desc) {
    ++compute_passes;
    return __real_wgpuCommandEncoderBeginComputePass(encoder, desc);
}

namespace ps2::gs::gpu {
void fixture_bridge_plane_order() {
    using namespace hw::native_memory;
    constexpr std::uint32_t bp=44u*32u, zbp=350u*32u;
    constexpr std::uint32_t old_rgb=0x4576a389, new_rgba=0xad2136a9, exact_z=0xba6530f1;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={1,1,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto make=[&](WGPUTextureFormat format,std::uint32_t data) {
        td.format=format;
        const auto t=wgpuDeviceCreateTexture(g_device,&td);
        auto dest=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dest.texture=t;
        auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;bytes.bytesPerRow=4;bytes.rowsPerImage=1;
        wgpuQueueWriteTexture(g_queue,&dest,&data,4,&bytes,&td.size);
        return std::pair{t,wgpuTextureCreateView(t,nullptr)};
    };
    const auto a=make(WGPUTextureFormat_RGBA8Unorm,old_rgb);
    const auto b=make(WGPUTextureFormat_RGBA8Unorm,new_rgba);
    const auto z=make(WGPUTextureFormat_R32Uint,exact_z);
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    Layout l{bp,1,PSMCT24,zbp,PSMZ32,1,1,1,1,g_scale,false,true,false};
    bridge.record(l,a.first,a.second,z.first,z.second);
    l.fpsm=PSMCT32;
    bridge.record(l,b.first,b.second,z.first,z.second);
    l.fpsm=PSMCT24;l.color=false;l.depth=true;
    bridge.record(l,a.first,a.second,z.first,z.second);

    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("native decoder init failed");
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto decode=[&](unsigned base,unsigned psm) {
        std::array<std::uint32_t,60> setup{};
        setup[12]=base;setup[13]=1;setup[14]=psm;
        fmt_words(psm,base,1,setup.data()+25);
        return decoder.decode(encoder,setup.data(),hw::texture_import::epoch,bridge.sources());
    };
    const auto color=decode(bp,PSMCT32), depth=decode(zbp,PSMZ32);
    // Record texture reads first; no packed framebuffer publication can
    // supply these values. Export must agree with that independent consumer.
    if(!bridge.export_dirty(encoder,g_queue,g_vram,g_tables) ||
        bridge.export_dirty(encoder,g_queue,g_vram,g_tables))
        throw std::runtime_error("bridge dirty planes exported an unexpected number of times");
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
    for(const auto &tex:{a,b,z}) {wgpuTextureViewRelease(tex.second);wgpuTextureRelease(tex.first);}
    const auto check=[&](WGPUBuffer buffer,std::uint64_t offset,std::uint32_t want,const char *label) {
        std::uint32_t got{};
        if(!read_back(buffer,4,&got,offset) || got!=want) {
            std::fprintf(stderr,"%s: got %#010x, expected %#010x\n",label,got,want);
            throw std::runtime_error(label);
        }
    };
    check(color->pixels,0,new_rgba,"texture alias missed later CT32 owner");
    check(depth->pixels,0,exact_z,"texture alias lost exact Z32 bits");
    for(unsigned i=0;i<g_scale*g_scale;++i) {
        check(g_vram,(bp*256u)*g_scale*g_scale+i*4u,new_rgba,"older CT24 dirt overwrote newer CT32 RGB");
        check(g_vram,(zbp*256u+tables[2048])*g_scale*g_scale+i*4u,exact_z,"packed Z32 lost exact bits");
    }
}

void fixture_partial_alias_import() {
    using namespace hw::native_memory;
    constexpr unsigned bp=44*32u, zbp=350*32u;
    constexpr std::array<std::uint32_t,2> old{0x00765432,0x00abcdef};
    constexpr std::array<std::uint32_t,2> later{0xb9123456,0xe9654321};
    constexpr std::uint32_t updated=0xb9fecda8;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={2,1,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto make=[&](WGPUTextureFormat format,const auto &data) {
        td.format=format;
        const auto t=wgpuDeviceCreateTexture(g_device,&td);
        auto dest=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dest.texture=t;
        auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;bytes.bytesPerRow=sizeof(data);bytes.rowsPerImage=1;
        wgpuQueueWriteTexture(g_queue,&dest,data.data(),sizeof(data),&bytes,&td.size);
        return std::pair{t,wgpuTextureCreateView(t,nullptr)};
    };
    const auto a=make(WGPUTextureFormat_RGBA8Unorm,old);
    const auto b=make(WGPUTextureFormat_RGBA8Unorm,later);
    const auto refreshed=make(WGPUTextureFormat_RGBA8Unorm,old);
    const auto z=make(WGPUTextureFormat_R32Uint,old);
    const auto before_z=make(WGPUTextureFormat_R32Uint,old);
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    Layout l{bp,1,PSMCT24,zbp,PSMZ32,2,1,2,1,g_scale,false,true,false};
    bridge.record(l,a.first,a.second,z.first,z.second);
    l.fpsm=PSMCT32;
    bridge.record(l,b.first,b.second,z.first,z.second);

    const auto submit=[](WGPUCommandEncoder enc) {
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    };
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    if(!bridge.export_dirty(enc,g_queue,g_vram,g_tables))
        throw std::runtime_error("missing native export before packed transfer");
    submit(enc);
    // Transfer updates only the first RGB, leaving its high byte and the
    // adjacent texel to the later CT32 view. CT24's physical view is refreshed
    // by the same masked import as a retained native target after a transfer.
    const std::array<std::uint32_t,4> samples{updated,updated,updated,updated};
    wgpuQueueWriteBuffer(g_queue,g_vram,bp*256u*g_scale*g_scale,samples.data(),g_scale*g_scale*4u);
    Coverage coverage;
    coverage.mark(bp*64u,0x00ffffffu);
    bridge.source_write(coverage);
    enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    l.fpsm=PSMCT24;l.partial=true;
    bridge.import_surface(enc,g_queue,g_vram,g_tables,l,refreshed.second,z.second,a.second,before_z.second,&coverage);
    bridge.record(l,refreshed.first,refreshed.second,z.first,z.second,false);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("native decoder init failed");
    std::array<std::uint32_t,60> setup{};
    setup[12]=bp;setup[13]=1;setup[14]=PSMCT32;setup[15]=1;
    fmt_words(PSMCT32,bp,1,setup.data()+25);
    const auto decoded=decoder.decode(enc,setup.data(),hw::texture_import::epoch,bridge.sources());
    submit(enc);
    for(const auto &tex:{a,b,refreshed,z,before_z}) {wgpuTextureViewRelease(tex.second);wgpuTextureRelease(tex.first);}
    for(unsigned x=0;x<2;++x) {
        std::uint32_t got{};
        const auto want=x ? later[x] : updated;
        if(!read_back(decoded->pixels,4,&got,x*4u) || got!=want) {
            std::fprintf(stderr,"CT32 texel %u: got %#010x, expected %#010x\n",x,got,want);
            throw std::runtime_error("partial import republished stale alias bits");
        }
    }
}

void fixture_packed_texture_import() {
    constexpr unsigned base=320*32, mip=base+32;
    constexpr unsigned data=0xa3019b6eu, smaller=0x87313824u;
    constexpr unsigned palette_bias=0x9fbc7031u;
    const auto write=[&](unsigned bp,unsigned value) {
        const std::array<std::uint32_t,4> samples{value,~value,~value,~value};
        wgpuQueueWriteBuffer(g_queue,g_vram,bp*256u*g_scale*g_scale,samples.data(),g_scale*g_scale*4u);
    };
    write(base,data);write(mip,smaller);write(base+64,0);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("packed texture decoder init failed");
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto first_pass=compute_passes;
    const auto decode=[&](unsigned psm,unsigned bp,bool levels=false) {
        std::array<std::uint32_t,60> s{};
        s[0]=32768u; // AEM
        s[12]=bp;s[13]=1;s[14]=psm;s[15]=levels?0x101u:0;
        s[17]=2; // CSA only for 4-bit index formats
        s[20]=0x721bu;s[22]=g_clut_slot;
        if(levels) {s[52]=3;s[53]=mip|(1u<<14);}
        fmt_words(psm,bp,1,s.data()+25);
        return decoder.decode(enc,s.data(),hw::texture_import::epoch);
    };
    const auto ct32=decode(PSMCT32,base,true), ct24=decode(PSMCT24,base), aem=decode(PSMCT24,base+64);
    const auto indexed=decode(PSMT8H,base), low=decode(PSMT4HL,base), high=decode(PSMT4HH,base);
    const auto passes=compute_passes-first_pass;
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    const auto check=[](WGPUBuffer pixels,unsigned at,std::uint32_t want) {
        std::uint32_t got{};
        if(!read_back(pixels,4,&got,at*4u) || got!=want) {
            std::fprintf(stderr,"native texture texel %u: got %#010x, expected %#010x\n",at,got,want);
            throw std::runtime_error("packed native texture value changed");
        }
    };
    check(ct32->pixels,0,data);check(ct32->pixels,4,smaller);
    check(ct24->pixels,0,0x1b019b6eu);check(aem->pixels,0,0);
    check(indexed->pixels,0,palette_bias+0xa3u*0x10203u);
    check(low->pixels,0,palette_bias+(32+3)*0x10203u);
    check(high->pixels,0,palette_bias+(32+10)*0x10203u);
    std::printf("six packed texture imports used %u compute passes\n",passes);
    if(passes!=6) throw std::runtime_error("packed texture import performed a separate RGBA conversion pass");
}
} // namespace ps2::gs::gpu

namespace {
using namespace ps2::gs;
using namespace ps2::gs::gpu;
using U = std::uint32_t;

// PSMCT32 at (0,0) and (1,0) occupies the first two words of a page.
// Use a nonzero page to catch word/byte, destination-offset and SCALE errors.
constexpr U page = 0x2000, target = 44 * page, dest = 91 * page;
constexpr U sentinel = 0x6d583412, ink = 0x7952be8e, next = 0x6633a5c2;
constexpr U first = 0x4387cd16, second = 0x2681e56a;
constexpr U poison = 0xa5a5a5a5;

void need(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
void equal(U actual, U expected, const char *message) {
    if (actual != expected) {
        std::fprintf(stderr, "%s: got %#010x, expected %#010x\n", message, actual, expected);
        throw std::runtime_error(message);
    }
}

struct Mirror {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kMemorySize, 0xa5);
    U word(U offset) const {
        U value;
        std::memcpy(&value, bytes.data() + offset, sizeof value);
        return value;
    }
    void check(U offset, U expected, const char *message) const {
        equal(word(offset), expected, message);
        equal(word(offset + 4), expected, message);
    }
    void check_range(U offset, U size) const {
        equal(word(offset - 4), poison, "CPU write before requested range");
        equal(word(offset + size), poison, "CPU write after requested range");
    }
};

std::vector<U> state_words(U color) {
    std::vector<U> words(kMemorySize / 4, sentinel);
    words[target / 4] = words[target / 4 + 1] = color;
    return words;
}

std::vector<U> palette(U bias) {
    std::vector<U> colors(512);
    for (U i = 0; i < colors.size(); ++i) colors[i] = bias + i * 0x10203u;
    return colors;
}

void sprite(U color, U psm = PSMCT32, U fbmsk = 0, bool open_depth = false) {
    State s{};
    s.prim = 6; // untextured sprite
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.frame = (target / page) | (1ull << 16) | (std::uint64_t(psm) << 24) | (std::uint64_t(fbmsk) << 32);
    c.zbuf = open_depth ? (0x01000000u | 350u) : 1ull << 32;
    c.test = open_depth ? 0x30000 : 0; // Z test ALWAYS, seed a real authored depth target
    c.scissor = (63ull << 16) | (31ull << 48);
    std::array<Vertex, 2> v{};
    for (auto &p : v) {
        p.r = color; p.g = color >> 8; p.b = color >> 16; p.a = color >> 24; p.q = 1;
    }
    v[1].x = 2 * 16;
    v[1].y = 1 * 16;
    ++g_setup_generation;
    draw(s, v.data(), v.size());
}

void upload(U address, U color, U width = 2) {
    State s{};
    s.bitbltbuf = (std::uint64_t(address / 256) << 32) | (1ull << 48);
    s.trxreg = width | (1ull << 32);
    const U words[]{color, color};
    image_begin(s);
    image_data(reinterpret_cast<const std::uint8_t *>(words), width * 4);
}

void copy(U source, U destination) {
    State s{};
    s.bitbltbuf = source / 256 | (1ull << 16) | (std::uint64_t(destination / 256) << 32) | (1ull << 48);
    s.trxreg = 2 | (1ull << 32);
    local_copy(s);
}

void sync_download() {
    Mirror mirror;
    // Warm and re-read the exact bank/page that the draw will dirty.
    download(mirror.bytes.data(), target, page);
    mirror.check(target, sentinel, "initial download");
    sprite(ink);
    // No submit or display intervenes: sync download must flush and export.
    download(mirror.bytes.data(), target, page);
    mirror.check(target, ink, "sync download after queued draw");
    equal(mirror.word(target + 8), sentinel, "untouched CT32 cell");
    mirror.check_range(target, page);
    sprite(next);
    wait_idle(); // now dirty native bits from a prior submission, with no pending draw
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, next, "sync download after submitted draw");
}

void async_download() {
    Mirror old, latest;
    sprite(ink);
    wait_idle(); // there must still be a physical readback despite an empty CPU tape
    need(download_async(old.bytes.data(), target, page, 101), "first async read not admitted");
    need(!finish_download(102), "wrong serial finished an existing ticket");
    old.check(target, poison, "async mirror written before matching finish");
    sprite(next);
    wait_idle();
    reset_downloads(false); // soft reset preserves the existing ticket only
    need(finish_download(101), "first async read did not complete after soft reset");
    old.check(target, ink, "old async ticket saw newer draw");
    old.check_range(target, page);
    need(!finish_download(101), "async ticket delivered twice");
    need(download_async(latest.bytes.data(), target, page, 102), "next async read not admitted");
    need(finish_download(102), "next async read did not complete");
    latest.check(target, next, "next async ticket did not see the newer draw");
    latest.check_range(target, page);
}

void cache_after_native_author(bool async) {
    namespace author = ::at1::effect_author;
    Mirror mirror;
    sprite(ink, PSMCT32, 0, true);
    download(mirror.bytes.data(), target, page);
    mirror.check(target, ink, "before the native-only writer");
    // The authored path schedules directly on the native attachment tape.
    // No packed primitive or upload is needed to make the cached page stale.
    const auto white = std::make_shared<author::RgbaImage>(author::RgbaImage{1, 1, {{255, 255, 255, 255}}});
    author::Group group;
    group.surfaces = {{{0, 0, 64, 32}}};
    group.images = {{1, author::Image::Rgba{white}, 1, false}};
    const auto v = [](int x, int y, int u, int v) { return author::SpriteVertex{16*x, 16*y, 200, u, v}; };
    group.passes.emplace_back(author::ImageQuad{0, 1, {v(0,0,0,0), v(2,0,16,0), v(0,1,0,16), v(2,1,16,16)},
        {{0,1,0,1}, author::Material::Blend::source_over, {}, false}, {}});
    need(draw_authored_scene(group), "native-only writer refused");
    if (async) {
        need(download_async(mirror.bytes.data(), target, page, 501), "native-only async readback refused");
        need(finish_download(501), "native-only async readback did not finish");
    } else {
        download(mirror.bytes.data(), target, page);
    }
    // Non-page readback bypasses page reuse and proves the producer actually
    // wrote the tested texels, even if the page-sized operation returned old bytes.
    Mirror control;
    download(control.bytes.data(), target, 8);
    equal(control.word(target) & 0xffffffu, 0x00ff00u, "native-only writer did not draw the first green cell");
    equal(control.word(target + 4) & 0xffffffu, 0x00ff00u, "native-only writer did not draw the second green cell");
    mirror.check(target, control.word(target), "page readback ignored pending native-only writer");
}

void upload_copy() {
    Mirror mirror;
    const auto passes_before = compute_passes;
    const auto uploads_before = g_dispatches[kUpload];
    const auto reads_before = g_dispatches[kCopyRead], writes_before = g_dispatches[kCopyWrite];
    upload(target, first);
    copy(target, dest);
    upload(target, second);
    download(mirror.bytes.data(), dest, 8);
    const auto transfer_passes = compute_passes - passes_before;
    mirror.check(dest, first, "local copy must see older upload, not the later overwrite");
    mirror.check_range(dest, 8);
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, second, "source must contain the later upload");
    need(g_dispatches[kUpload] - uploads_before == 2 && g_dispatches[kCopyRead] - reads_before == 1 &&
         g_dispatches[kCopyWrite] - writes_before == 1, "ordered transfer dispatches changed");
    std::printf("four ordered transfer dispatches used %u compute pass(es)\n", transfer_passes);
    need(transfer_passes == 1, "clean packed-memory transfers should share one compute pass");
}

void native_copy_upload() {
    Mirror mirror;
    constexpr U green_mask = 0x0000ff00;
    constexpr U drawn = (sentinel & (0xff000000u | green_mask)) | (ink & (0x00ffffffu & ~green_mask));
    sprite(ink, PSMCT24, green_mask);
    copy(target, dest);
    // Update just one of the two cells in the same native attachment. The
    // sibling and the earlier local copy must still have the render's value.
    upload(target, second, 1);
    download(mirror.bytes.data(), dest, 8);
    mirror.check(dest, drawn, "local copy missed the dirty native draw or lost masked channels");
    download(mirror.bytes.data(), target, 8);
    equal(mirror.word(target), second, "one-cell host write was lost");
    equal(mirror.word(target + 4), drawn, "one-cell host write damaged sibling");
}

void restore_state() {

    auto expected = state_words(first);
    auto expected_palette = palette(0x326ba701);
    const auto old_palette = palette(0x9fbc7031);
    Mirror canceled, mirror;
    sprite(ink, PSMCT24);
    std::vector<U> saved, saved_palette;
    U scale = 0;
    read_state(saved, scale, saved_palette);
    need(scale > 0 && saved.size() == expected.size() * scale * scale, "bad saved grid size");
    for (U sample = 0; sample < scale * scale; ++sample) {
        equal(saved[target / 4 * scale * scale + sample], (sentinel & 0xff000000) | (ink & 0xffffff),
              "read_state failed to export CT24 RGB or preserve the high byte");
    }
    need(saved_palette == old_palette, "initial CLUT read_state mismatch");
    need(download_async(canceled.bytes.data(), target, page, 201), "restore cancellation ticket not admitted");
    write_state(expected, 1, expected_palette);
    need(!finish_download(201), "restore did not cancel the old ticket");
    canceled.check(target, poison, "restore delivered an obsolete async ticket");
    download(mirror.bytes.data(), target, page);
    mirror.check(target, first, "CPU read after restore saw stale surface");
    read_state(saved, scale, saved_palette);
    need(saved_palette == expected_palette, "restored CLUT mismatch");
    for (std::size_t w = 0; w < expected.size(); ++w)
        for (U sample = 0; sample < scale * scale; ++sample)
            equal(saved[w * scale * scale + sample], expected[w], "restored packed word mismatch");
    // A partial draw is the first new native producer after load. It must
    // import the restored destination's green channel, not the old attachment.
    constexpr U green_mask = 0x0000ff00;
    sprite(next, PSMCT24, green_mask);
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, (first & (0xff000000 | green_mask)) | (next & (0xffffff & ~green_mask)),
                 "post-load CT24 draw lost restored green or CT32 high byte");
}
} // namespace

int main(int argc, char **argv) {
    try {
        need(argc == 2, "expected a case name");
        const std::string_view name(argv[1]);
        fixture_build_tables();
        need(init(Mode::primary), "headless GPU init failed");
        write_state(state_words(sentinel), 1, palette(0x9fbc7031));
        if (name == "sync") sync_download();
        else if (name == "async") async_download();
        else if (name == "authored-sync") cache_after_native_author(false);
        else if (name == "authored-async") cache_after_native_author(true);
        else if (name == "upload-copy") upload_copy();
        else if (name == "native-copy-upload") native_copy_upload();
        else if (name == "restore") restore_state();
        else if (name == "bridge-plane-order") fixture_bridge_plane_order();
        else if (name == "partial-alias-import") fixture_partial_alias_import();
        else if (name == "packed-texture-import") fixture_packed_texture_import();
        else need(false, "unknown case");
        wait_idle();
        std::printf("PASS %s\n", argv[1]);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s: %s\n", argc == 2 ? argv[1] : "fixture", e.what());
        return 1;
    }
}
