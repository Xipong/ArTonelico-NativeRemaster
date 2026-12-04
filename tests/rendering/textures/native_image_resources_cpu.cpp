#include "native_texture_cache.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace ps2::renderer::gpu::hw::native_image;

static void check(bool result, const char *why) {
    if (!result) { std::cerr << why << '\n'; std::exit(1); }
}

static std::vector<std::uint8_t> words(std::span<const std::uint32_t> input, unsigned bytes = 4) {
    std::vector<std::uint8_t> result;
    for (auto value : input) for (unsigned byte = 0; byte < bytes; ++byte)
        result.push_back(static_cast<std::uint8_t>(value >> (byte * 8)));
    return result;
}

static void equals(const std::optional<std::vector<std::uint32_t>> &actual,
                   const std::vector<std::uint32_t> &expected, const char *why) {
    check(actual && *actual == expected, why);
}

static void lifetime() {
    Registry owner;
    const SourceKey source{42, 3, 5};
    std::vector<std::uint8_t> payload{4, 3, 2, 1, 0xff, 0xfe, 0xfd, 0xfc};
    const auto old = owner.upload(source, {2, 1, 0}, payload);
    const auto original_save = owner.snapshot();
    check(old && old->id && old->revision, "source did not publish an image identity");
    check(owner.find(source) == old, "published resource cannot be found");
    check(owner.upload(source, {2, 1, 0}, payload) == old, "unchanged source was allocated again");
    payload[0] = 9;
    const auto changed = owner.upload(source, {2, 1, 0}, payload);
    check(changed && changed != old && changed->id == old->id && changed->revision != old->revision,
          "changed contents did not publish a version of the same resource");
    equals(decode(*old, nullptr, 0, false, 2, 1), {0x01020304u, 0xfcfdfeffu}, "old draw lost its retained samples");
    equals(decode(*changed, nullptr, 0, false, 2, 1), {0x01020309u, 0xfcfdfeffu}, "new draw read stale samples");
    const auto other_part = owner.upload({42, 4, 5}, {2, 1, 0}, payload);
    const auto other_bank = owner.upload({42, 3, 6}, {2, 1, 0}, payload);
    const auto other_object = owner.upload({43, 3, 5}, {2, 1, 0}, payload);
    check(other_part->id != changed->id && other_bank->id != changed->id && other_object->id != changed->id &&
          other_part->id != other_bank->id, "independent authored resources share an identity");
    owner.release(source);
    check(!owner.find(source), "released resource stayed live");
    const auto reloaded = owner.upload(source, {2, 1, 0}, payload);
    check(reloaded->id != old->id, "new source lifetime reused an old identity");
    owner.clear();
    const auto reset = owner.upload(source, {2, 1, 0}, payload);
    check(reset->id != reloaded->id && reset->id != old->id, "reset reused a retained identity");
    equals(decode(*old, nullptr, 0, false, 2, 1), {0x01020304u, 0xfcfdfeffu}, "reset modified a retained old frame");
    const auto saved=owner.snapshot();
    check(original_save.size()==1 && original_save.front().pixels==
          std::vector<std::uint8_t>{4,3,2,1,0xff,0xfe,0xfd,0xfc} &&
          saved.size()==1 && saved.front().pixels==payload,"checkpoint lost exact source revisions");
}

static void padding() {
    Registry owner;
    const SourceKey key{11};
    std::vector<std::uint8_t> payload{0x21, 0x43, 0xa5, 0x77, 0x88};
    const auto first = owner.upload(key, {5, 1, 0x14}, payload);
    const auto first_save = owner.snapshot();
    check(first && first->samples == std::vector<std::uint32_t>{1, 2, 3, 4, 5}, "nibble order changed");
    payload[2] = 0xf5; payload[3] = 0; payload[4] = 0;
    check(owner.upload(key, {5, 1, 0x14}, payload) == first, "padding created an image version");
    payload[2] = 0xf6;
    const auto next = owner.upload(key, {5, 1, 0x14}, payload);
    check(next != first && next->samples.back() == 6 && first->samples.back() == 5, "meaningful final nibble ignored");
    check(first_save.at(0).pixels==std::vector<std::uint8_t>{0x21,0x43,0x05} &&
          owner.snapshot().at(0).pixels==std::vector<std::uint8_t>{0x21,0x43,0x06},
          "source bytes retained padding or lost their immutable revision");
    const auto reshaped = owner.upload(key, {1, 5, 0x14}, payload);
    check(reshaped != next && reshaped->id == next->id && reshaped->revision != next->revision,
          "changed resource shape reused the old version");
    const std::vector<std::uint8_t> rgb{1, 2, 3, 4, 5, 6, 9};
    const auto rgb_image = owner.upload({12}, {2, 1, 1}, rgb);
    auto padded_rgb = rgb; padded_rgb.back() = 0;
    check(owner.upload({12}, {2, 1, 1}, padded_rgb) == rgb_image, "RGB DMA padding changed native contents");
}

static void direct_colors() {
    Registry owner;
    const std::uint64_t texa = 0x40u | (0x91ull << 32);
    const std::array<std::uint32_t, 3> rgb{0, 0x563412, 0xffffff};
    for (auto psm : {1u, 0x31u}) {
        const auto image = owner.upload({psm}, {3, 1, psm}, words(rgb, 3));
        equals(decode(*image, nullptr, texa, false, 3, 1), {0x40000000, 0x40563412, 0x40ffffff}, "CT24 alpha expansion");
        equals(decode(*image, nullptr, texa, true, 3, 1), {0, 0x40563412, 0x40ffffff}, "CT24 black transparency");
    }
    const std::array<std::uint32_t, 8> rgb5{0, 1, 0x20, 0x400, 0x7fff, 0x8000, 0x8001, 0xffff};
    const std::vector<std::uint32_t> expected{0x40000000, 0x40000008, 0x40000800, 0x40080000,
        0x40f8f8f8, 0x91000000, 0x91000008, 0x91f8f8f8};
    for (auto psm : {2u, 0xau, 0x32u, 0x3au}) {
        const auto image = owner.upload({psm}, {4, 2, psm}, words(rgb5, 2));
        equals(decode(*image, nullptr, texa, false, 4, 2), expected, "RGB5 or TEXA alpha changed");
        auto transparent = expected; transparent[0] = 0;
        equals(decode(*image, nullptr, texa, true, 4, 2), transparent, "AEM changed a nonblack/alpha-one texel");
        equals(decode(*image, nullptr, texa, false, 2, 2),
               {0x40000000, 0x40000008, 0x40f8f8f8, 0x91000000}, "covered extent lost the source row pitch");
    }
    const std::array<std::uint32_t, 3> rgba{0x01020304, 0x80000000, 0xff123456};
    for (auto psm : {0u, 0x30u}) {
        const auto image = owner.upload({psm}, {3, 1, psm}, words(rgba));
        equals(decode(*image, nullptr, texa, true, 3, 1), {rgba.begin(), rgba.end()}, "direct RGBA alpha was rescaled");
    }
}

static void palette_inheritance() {
    Registry owner;
    std::array<std::uint32_t, 512> initial{};
    for (unsigned i = 0; i < initial.size(); ++i) initial[i] = 0x81000000 | i;
    const auto parent = owner.intern_palette(initial, std::bitset<512>{}.set());
    std::array<std::uint32_t, 256> colors{};
    for (unsigned i = 0; i < colors.size(); ++i) colors[i] = 0x72000000 | i;
    const auto source = owner.upload({55}, {16, 16, 0}, words(colors));
    const auto full = owner.load_palette(parent, *source, {0, 256, 0, 0, PaletteOrder::csm1_8});
    check(full && full->valid.all(), "palette load lost inherited validity");
    check(full->entries[0] == 0x72000000 && full->entries[7] == 0x72000007 &&
          full->entries[8] == 0x72000010 && full->entries[15] == 0x72000017 &&
          full->entries[16] == 0x72000008 && full->entries[24] == 0x72000018 && full->entries[255] == 0x720000ff,
          "CSM1 palette entry exchange changed visible colors");
    for (unsigned i = 256; i < 512; ++i) check(full->entries[i] == initial[i], "full lower load erased inherited upper entries");
    check(parent->entries == initial, "palette load mutated the parent's retained colors");
    check(owner.load_palette(parent, *source, {0, 256, 0, 0, PaletteOrder::csm1_8}) == full,
          "identical immutable palette allocated again");
    const auto partial = owner.load_palette(full, *source, {496, 16, 4, 2, PaletteOrder::csm1_4});
    check(partial && partial->entries[496] == 0x72000024 && partial->entries[503] == 0x7200002b &&
          partial->entries[504] == 0x72000034 && partial->entries[511] == 0x7200003b,
          "partial CSM1 patch sampled the wrong source rectangle");
    for (unsigned i = 0; i < 496; ++i) check(partial->entries[i] == full->entries[i], "partial palette load destroyed another bank");
    const auto wrapped = owner.load_palette(partial, *source, {508, 8, 3, 7, PaletteOrder::linear});
    check(wrapped && wrapped->entries[508] == 0x72000073 && wrapped->entries[511] == 0x72000076 &&
          wrapped->entries[0] == 0x72000077 && wrapped->entries[3] == 0x7200007a &&
          wrapped->entries[4] == partial->entries[4], "CSM2 row or wrapped palette destination changed");
    check(!owner.load_palette(full, *source, {0, 16, 0, 0, PaletteOrder::csm1_8}), "accepted incomplete CSM1 8-bit palette");
    check(!owner.load_palette(full, *source, {0, 16, 15, 15, PaletteOrder::linear}), "accepted palette source beyond its image");
    check(!owner.load_palette(full, *source, {0, 16, 0xffffffffu, 0, PaletteOrder::linear}), "palette coordinate overflow accepted");
    check(!owner.load_palette(full, *source, {0, 16, 0, 0, static_cast<PaletteOrder>(9)}), "unknown palette order accepted");
    check(full->entries[8] == 0x72000010, "refused palette update changed an existing lease");
    const auto new_bank = owner.load_palette({}, *source, {32, 16, 0, 0, PaletteOrder::csm1_4});
    const std::vector<std::uint8_t> one{0};
    const auto indexed = owner.upload({56}, {1, 1, 0x14}, one);
    equals(decode(*indexed, new_bank.get(), 0, false, 1, 1, 0, 32), {0x72000000},
           "first partial palette did not define its selected bank");
    check(!decode(*indexed, new_bank.get(), 0, false, 1, 1), "first partial palette invented unwritten inherited entries");
}

static void indexed_colors() {
    Registry owner;
    std::array<std::uint32_t, 512> entries{};
    for (unsigned i = 0; i < entries.size(); ++i) entries[i] = 0x81000000 | i;
    const auto palette = owner.intern_palette(entries, std::bitset<512>{}.set());
    const std::vector<std::uint8_t> indices{0, 8, 16, 128, 255};
    for (auto psm : {0x13u, 0x1bu}) {
        const auto image = owner.upload({psm}, {5, 1, psm}, indices);
        equals(decode(*image, palette.get(), 0, true, 5, 1),
               {0x81000000, 0x81000008, 0x81000010, 0x81000080, 0x810000ff}, "8-bit/high-lane index changed");
        equals(decode(*image, palette.get(), 0, true, 5, 1, 1),
               {0x81000000, 0x81000008, 0x81000010, 0x81000080, 0x810000ff}, "CPSM24 lost inherited raw alpha");
    }
    for (auto psm : {0x14u, 0x24u, 0x2cu}) {
        const std::vector<std::uint8_t> four{0x10, 0xfe, 0xa7};
        const auto image = owner.upload({psm}, {5, 1, psm}, four);
        equals(decode(*image, palette.get(), 0, true, 5, 1, 0, 32),
               {0x81000020, 0x81000021, 0x8100002e, 0x8100002f, 0x81000027}, "four-bit palette bank changed");
    }
    std::array<std::uint32_t, 512> rgb5{};
    rgb5[0] = 0; rgb5[1] = 0x001f; rgb5[2] = 0x83e0; rgb5[3] = 0x7c00;
    const auto half = owner.intern_palette(rgb5, std::bitset<512>{}.set());
    const std::vector<std::uint8_t> four{0, 1, 2, 3};
    const auto image = owner.upload({88}, {4, 1, 0x13}, four);
    const std::uint64_t texa = 0x11u | (0x99ull << 32);
    for (auto cpsm : {2u, 0xau}) {
        equals(decode(*image, half.get(), texa, true, 4, 1, cpsm),
               {0, 0x110000f8, 0x9900f800, 0x11f80000}, "indexed RGB5/TEXA expansion changed");
    }
    entries[1] = 0x22334455;
    const auto updated = owner.intern_palette(entries, std::bitset<512>{}.set());
    check(updated->id != palette->id && updated->revision != palette->revision, "changed palette reused old identity");
    check(owner.upload({88}, {4, 1, 0x13}, four) == image, "palette update replaced unchanged indices");
    equals(decode(*image, updated.get(), 0, false, 4, 1),
           {0x81000000, 0x22334455, 0x81000002, 0x81000003}, "new material did not see palette update");
    equals(decode(*image, palette.get(), 0, false, 4, 1),
           {0x81000000, 0x81000001, 0x81000002, 0x81000003}, "old material lost frozen palette colors");

    // Crop from a larger, strided image through a bank at nonzero offset.
    for (const auto psm : {0x13u, 0x24u}) {
        const unsigned colors = psm == 0x13u ? 256u : 16u;
        constexpr unsigned stride = 48, w = 33, h = 15, base = 256;
        constexpr std::array<std::uint32_t, 4> fixed{0, 0x001f, 0x83e0, 0x7c00};
        constexpr std::array<std::uint32_t, 4> expanded{0, 0x110000f8, 0x9900f800, 0x11f80000};
        std::array<std::uint32_t, 512> bank{};
        std::bitset<512> covered;
        for (unsigned j = 0; j < colors; ++j) {
            bank[base + j] = ((0x80u + j % 4) << 24) | fixed[j % 4];
            covered.set(base + j);
        }
        std::vector<std::uint8_t> bytes(psm == 0x13u ? stride * h : stride * h / 2);
        std::vector<std::uint32_t> raw, expected;
        for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < stride; ++x) {
            const auto k = x < w ? (x * 7 + y * 13) % (colors - 1) : colors - 1;
            const auto off = y * stride + x;
            if (psm == 0x13u) bytes[off] = std::uint8_t(k);
            else bytes[off / 2] |= std::uint8_t(k << ((off % 2) * 4));
            if (x < w) {
                expected.push_back(expanded[k % 4]);
                raw.push_back(bank[base + k]);
            }
        }
        const auto src = owner.upload({psm}, {stride, h, psm}, bytes);
        const auto verify = [&](unsigned cpsm = 0x0a) {
            auto pal = owner.intern_palette(bank, covered);
            return decode(*src, pal.get(), texa, true, w, h, cpsm, base);
        };
        check(verify() == expected, "full-bank decode changed a cropped indexed texture");
        check(verify(1) == raw, "full CPSM24 bank lost inherited alpha");
        covered.reset(base + colors - 1);
        check(verify() == expected, "unused invalid palette index rejected a valid cropped texture");
        covered.reset(base);
        check(!verify(), "invalid selected index was used as a colour");
    }
}

static void invalidity() {
    Registry owner;
    const SourceKey key{0};
    const std::vector<std::uint8_t> one{0};
    const auto image = owner.upload(key, {1, 1, 0x13}, one);
    check(image != nullptr, "valid zero-valued source key was refused");
    std::array<std::uint32_t, 512> entries{};
    entries[0] = 0xff123456; entries[400] = 0xdeadbeef;
    std::bitset<512> valid; valid.set(0);
    const auto palette = owner.intern_palette(entries, valid);
    entries[400] = 7;
    check(owner.intern_palette(entries, valid) == palette, "undefined palette garbage changed content identity");
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "defined palette entry refused");
    const auto invalid = owner.intern_palette(entries, {});
    check(!decode(*image, invalid.get(), 0, false, 1, 1), "undefined palette entry became a visible color");
    check(!decode(*image, nullptr, 0, false, 1, 1), "indexed image accepted no palette");
    check(!decode(*image, palette.get(), 0, false, 1, 1, 0x13), "indexed palette format accepted");
    check(!decode(*image, palette.get(), 0, false, 1, 1, 0, 0xffffffffu), "palette entry overflow accepted");
    check(!decode(*image, palette.get(), 0, false, 2, 1), "uncovered texture columns accepted");
    check(!decode(*image, palette.get(), 0, false, 1, 2), "uncovered texture rows accepted");
    check(!decode(*image, palette.get(), 0, false, 0, 1), "zero extent accepted");
    check(!owner.upload(key, {2, 1, 0}, one) && !owner.find(key), "truncated replacement left old binding live");
    const auto rebound = owner.upload(key, {1, 1, 0x13}, one);
    check(rebound->id != image->id, "invalidated source reused stale lifetime");
    check(!owner.upload({9}, {0xffffffffu, 0xffffffffu, 0}, one), "overflowing source extent accepted");
    check(!owner.upload(key, {1, 1, 0x7f}, one) && !owner.find(key), "unknown storage format retained old binding");
    check(!owner.upload({9}, {0, 1, 0}, one), "zero-size upload accepted");
    check(!owner.load_palette({}, *image, {0, 1, 0, 0, PaletteOrder::linear}), "indexed palette source accepted");
    for (unsigned k = 0; k < 300; ++k) { entries[1] = k; owner.intern_palette(entries, std::bitset<512>{}.set()); }
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "palette interning reclaimed a retained material");
    owner.clear();
    const auto after_reset = owner.intern_palette(palette->entries, palette->valid);
    check(after_reset->id != palette->id, "palette reset reused a retained identity");
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "palette reset invalidated a retained frame");
}

// Run the production decoder with observable HAL texture storage.
struct At1HalDeviceImpl {};
struct At1HalQueueImpl {};
struct At1HalSamplerImpl {};
struct At1HalTextureImpl {
    std::vector<std::vector<std::uint32_t>> mips;
    std::uint64_t bytes{};
    unsigned refs=1;
};
struct At1HalTextureViewImpl { At1HalTexture texture; };
static unsigned allocations;
static std::uint64_t live_texture_bytes,peak_texture_bytes;

At1HalBool at1HalDeviceHasFeature(At1HalDevice,At1HalFeatureName) { return false; }
At1HalSampler at1HalDeviceCreateSampler(At1HalDevice,const At1HalSamplerDescriptor *) {
    return new At1HalSamplerImpl;
}
void at1HalSamplerRelease(At1HalSampler sampler) { delete sampler; }
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *desc) {
    check(desc->format==At1HalTextureFormat_RGBA8Unorm,"native decode allocated a different format");
    auto texture=std::make_unique<At1HalTextureImpl>();
    texture->mips.resize(desc->mipLevelCount);
    for(unsigned i=0;i<desc->mipLevelCount;++i) {
        const auto width=std::max(1u,desc->size.width>>i);
        const auto height=std::max(1u,desc->size.height>>i);
        auto &mip=texture->mips[i];
        mip.resize(std::size_t(width)*height);
        texture->bytes+=mip.size()*sizeof(mip.front());
    }
    ++allocations;
    live_texture_bytes+=texture->bytes;
    peak_texture_bytes=std::max(peak_texture_bytes,live_texture_bytes);
    return texture.release();
}
At1HalTextureView at1HalTextureCreateView(At1HalTexture texture,const At1HalTextureViewDescriptor *) {
    ++texture->refs;
    return new At1HalTextureViewImpl{texture};
}
void at1HalTextureRelease(At1HalTexture texture) {
    if(!--texture->refs) {
        live_texture_bytes-=texture->bytes;
        delete texture;
    }
}
void at1HalTextureViewRelease(At1HalTextureView view) {
    at1HalTextureRelease(view->texture);
    delete view;
}
At1HalBool at1HalQueueWriteRgba8MipChain(At1HalDevice,At1HalTexture texture,
        std::uint32_t count,const At1HalRgba8MipData *mips) {
    check(count==texture->mips.size(),"native upload did not cover the mip chain");
    for(unsigned i=0;i<count;++i) {
        auto &target=texture->mips[i];
        check(mips[i].wordCount==target.size(),"native upload did not cover the sampled image");
        std::copy_n(mips[i].pixels,mips[i].wordCount,target.begin());
    }
    return true;
}

static void decoder_reuse() {
    At1HalDeviceImpl device;
    At1HalQueueImpl queue;
    ps2::renderer::gpu::hw::TextureDecoder decoder;
    check(decoder.init(&device,&queue), "decoder init failed");
    Registry owner;
    std::array<std::uint8_t,1> indices{0};
    std::array<std::uint8_t,4> colors{7,0,0,128};
    const auto indexed=owner.upload({1,0,0},{1,1,0x13},indices);
    const auto make=[&] {
        auto image=owner.upload({2,0,0},{1,1,0},colors);
        Texture view;
        view.width=view.height=1;
        view.images[0]=indexed;
        view.palette=owner.load_palette({},*image,{0,1,0,0,PaletteOrder::linear});
        return decoder.acquire(view);
    };
    const auto first=make();
    const auto allocated=allocations;
    check(make()==first && allocations==allocated, "unchanged palette triggered decode/upload after view was released");
    colors[0]=9;
    const auto changed=make();
    check(changed!=first && allocations>allocated, "changed palette reused stale pixels");
    check(first->texture->mips.front().front()==0x80000007u &&
          changed->texture->mips.front().front()==0x80000009u,
          "changing the palette mutated a recorded image or decoded the wrong pixels");
    colors[0]=7;
    check(make()==first, "repeated palette contents did not reuse the original decode");
}

// A movie/texture revision can be replaced while its old draw remains alive.
// Exercise both directly uploadable rows and shapes that must be repacked.
static void direct_upload() {
    At1HalDeviceImpl device;
    At1HalQueueImpl queue;
    ps2::renderer::gpu::hw::TextureDecoder decoder;
    check(decoder.init(&device,&queue),"decoder init failed");
    for(auto format:{0u,0x30u}) {
        Registry owner;
        const std::array<std::uint32_t,9> texels{
            0x018a2301,0x10203040,0x7fabcdef,0xb0ffffff,0x80000000,0xdeddbbcc,
            0x00010203,0xfffffffa,0x10203141};
        // Misaligned transfer start plus trailing DMA padding.
        auto payload=words(texels);
        payload.insert(payload.begin(),0xf3);payload.push_back(0xf4);
        const auto src=std::span(payload).subspan(1);
        Texture t;
        t.images[0]=owner.upload({7},{3,3,format},src);
        t.width=3;t.height=2;
        const auto old=decoder.acquire(t);
        const auto &mip=old->texture->mips.front();
        check(std::equal(mip.begin(),mip.end(),texels.begin(),texels.begin()+6) &&
              old->alpha.minimum==1 && old->alpha.maximum==0xde,"direct prefix used padding or hidden rows");
        // Padded level 0 and unpadded level 1 in the same submission.
        t.levels=2;t.width=t.height=3;
        const std::array<std::uint32_t,4> lower{0x0f244887,0x11223344,0x104172bc,0xc0ad23f4};
        t.images[1]=owner.upload({8},{2,2,format},words(lower));
        const auto whole=decoder.acquire(t);
        const std::vector<std::uint32_t> padded{
            texels[0],texels[1],texels[2],texels[2],texels[3],texels[4],texels[5],texels[5],
            texels[6],texels[7],texels[8],texels[8],texels[6],texels[7],texels[8],texels[8]};
        check(whole->texture->mips[0]==padded && std::ranges::equal(whole->texture->mips[1],lower),
              "mixed mip chain lost padding or crossed a backing allocation");
        t.levels=1;t.width=2;t.height=3;
        const auto crop=decoder.acquire(t);
        check(crop->texture->mips[0]==std::vector<std::uint32_t>{
              texels[0],texels[1],texels[3],texels[4],texels[6],texels[7]},"horizontal crop lost its source stride");
        const auto before=owner.snapshot();
        t.levels=1;t.width=3;t.height=2;
        payload[1]^=0xff;
        t.images[0]=owner.upload({7},{3,3,format},src);
        check(decoder.acquire(t)->texture->mips[0][0]==(texels[0]^0xffu) && mip.front()==texels[0],
              "published draw changed when the source was replaced");
        owner.restore(before);
        t.images[0]=owner.find({7});
        check(decoder.acquire(t)->texture->mips[0]==mip,"restored source bytes differ from held draw");
    }
}

static void decoder_eviction() {
    At1HalDeviceImpl device;
    At1HalQueueImpl queue;
    ps2::renderer::gpu::hw::TextureDecoder decoder;
    check(decoder.init(&device,&queue), "decoder init failed");
    constexpr unsigned size=1024;
    Registry owner;
    std::vector<std::uint8_t> indices(size*size,0);
    const auto indexed=owner.upload({1,0,0},{size,size,0x13},indices);
    const auto view=[&](unsigned color) {
        Texture t;
        t.images[0]=indexed;t.width=t.height=size;
        std::array<std::uint32_t,512> entries{};
        entries[0]=color;
        std::bitset<512> covered;covered.set(0);
        t.palette=owner.intern_palette(entries,covered);
        return decoder.acquire(t);
    };
    const auto first=view(0);
    constexpr std::uint64_t budget=96ull<<20;
    const auto capacity=budget/first->bytes;
    for(unsigned n=1;n<capacity;++n)view(n);
    check(view(0)==first,"warming the oldest still-cached texture missed");
    const auto before=decoder.cache_usage();
    peak_texture_bytes=live_texture_bytes;
    view(capacity);
    check(peak_texture_bytes<=budget,"idle victim still allocated at replacement allocation");
    check(decoder.cache_usage().budget_evictions>before.budget_evictions,
          "additional sampled image did not release an unused cached texture");
    check(view(0)==first,"recent use did not protect the texture from eviction");
    const auto count=allocations;
    view(1);
    check(allocations>count,"least-recently-used texture remained cached");
}

static void ordered_upload() {
    Registry owner;
    constexpr SourceKey key{1,0,0};
    constexpr Upload layout{1,1,0x14};
    std::array<std::uint8_t,2> bytes{0xa4,0xff};
    const auto first=owner.upload(key,layout,bytes);
    unsigned barriers=0;
    const auto before_change=[&] {
        ++barriers;
        check(owner.find(key)==first,"prior draw did not observe its old revision");
    };
    bytes={0xf4,0};
    check(owner.upload_ordered(key,layout,bytes,before_change)==first && barriers==0,
          "unobservable transfer padding closed an ordered draw batch");
    bytes[0]=0xf5;
    const auto second=owner.upload_ordered(key,layout,bytes,before_change);
    check(barriers==1 && first->samples[0]==4 && second->samples[0]==5 && second->id==first->id,
          "changed contents were not published after the ordering barrier");

    const auto unrelated=owner.upload({2,0,0},layout,bytes);
    const auto before_retire=[&] {
        ++barriers;
        check(owner.find(key)==second,"retirement did not preserve the old revision up to the barrier");
    };
    check(!owner.release_object_ordered(99,before_retire) && barriers==1,
          "retiring a missing object closed an ordered draw batch");
    check(owner.release_object_ordered(1,before_retire) && barriers==2 && !owner.find(key) &&
          owner.find({2,0,0})==unrelated && second->samples[0]==5,"retirement crossed an owner or invalidated a recorded lease");
    check(!owner.release_if_ordered([](SourceKey source){return source.object==1;},before_retire) && barriers==2,
          "empty filtered retirement closed an ordered draw batch");
}

// Optional component timing, not a gameplay test. The sink above performs
// an actual host copy but does not measure HAL/driver/GPU execution.
static void benchmark_changed_ct32() {
    using namespace std::chrono;
    constexpr unsigned w=1024,h=512,warm=16,count=96;
    Registry owner;At1HalDeviceImpl device;At1HalQueueImpl queue;
    ps2::renderer::gpu::hw::TextureDecoder decoder;
    check(decoder.init(&device,&queue),"decoder init failed");
    std::vector<std::uint8_t> data(4*w*h);
    for(unsigned i=0;i<data.size();++i)data[i]=static_cast<std::uint8_t>((i*1664525u+1013904223u)>>17);
    std::uint64_t checksum=0;std::array<double,count> times;
    for(unsigned frame=0;frame<warm+count;++frame) {
        data[0]=static_cast<std::uint8_t>(frame);
        const auto start=steady_clock::now();
        Texture view;view.width=w;view.height=h;view.images[0]=owner.upload({42},{w,h,0},data);
        auto value=decoder.acquire(view);
        const auto stop=steady_clock::now();
        if(frame>=warm)times[frame-warm]=duration<double,std::micro>(stop-start).count();
        checksum+=value->texture->mips.front().front();checksum+=value->texture->mips.front().back();
        checksum+=value->alpha.minimum+value->alpha.maximum;
    }
    std::sort(times.begin(),times.end());
    std::cout<<"1024x512 CT32 publish+acquire (CPU sink) median_us="<<times[count/2]
             <<" p95_us="<<times[count*95/100]<<" checksum="<<checksum<<'\n';
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const std::string_view test = argv[1];
    if (test == "bench-changed-ct32") benchmark_changed_ct32();
    else if (test == "lifetime") lifetime();
    else if (test == "padding") padding();
    else if (test == "direct-colors") direct_colors();
    else if (test == "palette-inheritance") palette_inheritance();
    else if (test == "indexed-colors") indexed_colors();
    else if (test == "invalidity") invalidity();
    else if (test == "direct-upload") direct_upload();
    else if (test == "decoder-reuse") decoder_reuse();
    else if (test == "ordered-upload") ordered_upload();
    else if (test == "decoder-eviction") decoder_eviction();
    else return 2;
    std::cout << "PASS " << test << '\n';
}
