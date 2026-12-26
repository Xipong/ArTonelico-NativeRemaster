#include "native_image_binding.hpp"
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
    if constexpr (std::endian::native==std::endian::little) {
        std::vector<std::uint32_t> movie{0x80123456,0x80654321};
        const auto *allocation=movie.data();
        const std::span<const std::uint8_t> bytes{reinterpret_cast<const std::uint8_t *>(allocation),8};
        const auto image=owner.upload({13}, {2,1,0},bytes,&movie);
        check(image && image->pixels->samples.data()==allocation, "movie publication copied its owned allocation");
        owner.release_object(13);
        equals(decode(*image,nullptr,0,false,2,1),{0x80123456,0x80654321},"retired movie lost its retained frame");
    }
    const ImageSource source{42, 3, 5};
    std::vector<std::uint8_t> payload{4, 3, 2, 1, 0xff, 0xfe, 0xfd, 0xfc};
    const auto old = owner.upload(source, {2, 1, 0}, payload);
    const auto original_save = owner.snapshot();
    check(old && old->revision, "source did not publish an image identity");
    check(owner.find(source) == old, "published resource cannot be found");
    check(owner.upload(source, {2, 1, 0}, payload) == old, "unchanged source was allocated again");
    payload[0] = 9;
    const auto changed = owner.upload(source, {2, 1, 0}, payload);
    check(changed && changed != old && changed->revision != old->revision,
          "changed contents did not publish a version of the same resource");
    equals(decode(*old, nullptr, 0, false, 2, 1), {0x01020304u, 0xfcfdfeffu}, "old draw lost its retained samples");
    equals(decode(*changed, nullptr, 0, false, 2, 1), {0x01020309u, 0xfcfdfeffu}, "new draw read stale samples");
    const auto other_part = owner.upload({42, 4, 5}, {2, 1, 0}, payload);
    const auto other_bank = owner.upload({42, 3, 6}, {2, 1, 0}, payload);
    const auto other_object = owner.upload({43, 3, 5}, {2, 1, 0}, payload);
    check(other_part->revision != changed->revision && other_bank->revision != changed->revision && other_object->revision != changed->revision &&
          other_part->revision != other_bank->revision, "independent authored resources share an identity");
    check(other_part->pixels==changed->pixels && other_bank->pixels==changed->pixels &&
          old->pixels!=changed->pixels, "logical aliases did not share exactly the same immutable texels");
    Texture original,alias;
    original.images[0]=changed; alias.images[0]=other_part;
    original.width=alias.width=2;original.height=alias.height=1;
    check(original.key()!=alias.key() && original.key(Texture::Identity::pixels)==alias.key(Texture::Identity::pixels),
          "decoded allocation identity crossed logical lifetime or missed equal pixels");
    --alias.width;
    check(original.key(Texture::Identity::pixels)!=alias.key(Texture::Identity::pixels),"two distinct crops shared a decoded allocation");
    owner.release(source);
    check(!owner.find(source), "released resource stayed live");
    const auto reloaded = owner.upload(source, {2, 1, 0}, payload);
    check(reloaded->revision != old->revision, "new source lifetime reused an old identity");
    owner.clear();
    const auto reset = owner.upload(source, {2, 1, 0}, payload);
    check(reset->revision != reloaded->revision && reset->revision != old->revision, "reset reused a retained identity");
    equals(decode(*old, nullptr, 0, false, 2, 1), {0x01020304u, 0xfcfdfeffu}, "reset modified a retained old frame");
    const auto saved=owner.snapshot();
    check(original_save.size()==1 && original_save.front().pixels==
          std::vector<std::uint8_t>{4,3,2,1,0xff,0xfe,0xfd,0xfc} &&
          saved.size()==1 && saved.front().pixels==payload,"checkpoint lost exact source revisions");
}

static void padding() {
    Registry owner;
    const ImageSource key{11};
    std::vector<std::uint8_t> payload{0x21, 0x43, 0xa5, 0x77, 0x88};
    const auto first = owner.upload(key, {5, 1, 0x14}, payload);
    const auto first_save = owner.snapshot();
    for (unsigned i=0; i<5; ++i) check(first && first->sample(i)==i+1, "nibble order changed");
    payload[2] = 0xf5; payload[3] = 0; payload[4] = 0;
    check(owner.upload(key, {5, 1, 0x14}, payload) == first, "padding created an image version");
    payload[2] = 0xf6;
    const auto next = owner.upload(key, {5, 1, 0x14}, payload);
    check(next != first && next->sample(4) == 6 && first->sample(4) == 5, "meaningful final nibble ignored");
    check(first_save.at(0).pixels==std::vector<std::uint8_t>{0x21,0x43,0x05} &&
          owner.snapshot().at(0).pixels==std::vector<std::uint8_t>{0x21,0x43,0x06},
          "source bytes retained padding or lost their immutable revision");
    const auto reshaped = owner.upload(key, {1, 5, 0x14}, payload);
    check(next->pixels!=first->pixels && reshaped->pixels!=next->pixels,
          "a hash match hid a meaningful nibble or row-stride change");
    check(reshaped != next && owner.find(key)==reshaped && reshaped->revision != next->revision,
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

static void palette_selection() {
    Registry owner;
    std::array<std::uint32_t, 256> colors{};
    for (unsigned i = 0; i < colors.size(); ++i) colors[i] = 0x72000000 | i;
    const auto source = owner.upload({55}, {16, 16, 0}, words(colors));
    const auto full = owner.load_palette(*source, {{55}, 0, 256, 0, 0, PaletteOrder::index8});
    check(full && full->valid.all(), "full palette has missing colors");
    check(full->entries[0] == 0x72000000 && full->entries[7] == 0x72000007 &&
          full->entries[8] == 0x72000010 && full->entries[15] == 0x72000017 &&
          full->entries[16] == 0x72000008 && full->entries[24] == 0x72000018 && full->entries[255] == 0x720000ff,
          "CSM1 palette entry exchange changed visible colors");
    check(owner.load_palette(*source, {{55}, 0, 256, 0, 0, PaletteOrder::index8}) == full,
          "identical immutable palette allocated again");
    const auto partial = owner.load_palette(*source, {{55}, 496, 16, 2, 4, PaletteOrder::index4});
    check(partial && partial->valid.count() == 16 &&
          partial->entries[0] == 0x72000024 && partial->entries[7] == 0x7200002b &&
          partial->entries[8] == 0x72000034 && partial->entries[15] == 0x7200003b,
          "CSM1 sampled the wrong source rectangle");
    const auto linear = owner.load_palette(*source, {{55}, 508, 8, 7, 3, PaletteOrder::linear});
    check(linear && linear->valid.count() == 8 && linear->entries[0] == 0x72000073 &&
          linear->entries[7] == 0x7200007a, "CSM2 sampled the wrong row");
    check(!owner.load_palette(*source, {{55}, 512, 16, 0, 0, PaletteOrder::index4}), "invalid guest bank accepted");
    check(!owner.load_palette(*source, {{55}, 0, 16, 0, 0, PaletteOrder::index8}), "incomplete CSM1 8-bit palette");
    check(!owner.load_palette(*source, {{55}, 0, 16, 15, 15, PaletteOrder::linear}), "source beyond its image");
    check(!owner.load_palette(*source, {{55}, 0, 16, 0, 0xffffffffu, PaletteOrder::linear}), "column overflow");
    check(!owner.load_palette(*source, {{55}, 0, 16, 0xffffffffu, 0, PaletteOrder::index4}), "row overflow");
    check(!owner.load_palette(*source, {{55}, 0, 16, 0, 0, static_cast<PaletteOrder>(9)}), "unknown palette order");
    std::array<std::uint32_t, 512> guest{};
    guest[255] = 0xff012345;
    guest[256] = 0xff987654;
    const auto row = owner.upload({58}, {512, 1, 0}, words(guest));
    const auto wide = owner.load_palette(*row, {{58}, 0, 512, 0, 0, PaletteOrder::linear});
    check(wide && wide->valid.all() && wide->entries[255] == guest[255], "wide guest row lost visible colors");
    check(!owner.load_palette(*row, {{58}, 0, 512, 0, 1, PaletteOrder::linear}), "truncated guest row accepted");
    check(full->entries[8] == 0x72000010, "later palette load changed an existing lease");
    const auto indexed = owner.upload({56}, {1, 1, 0x14}, std::array<std::uint8_t, 1>{0});
    equals(decode(*indexed, partial.get(), 0, false, 1, 1), {0x72000024}, "source origin applied twice");
    const auto missing = owner.upload({57}, {1, 1, 0x13}, std::array<std::uint8_t, 1>{16});
    check(!decode(*missing, partial.get(), 0, false, 1, 1), "undefined palette entry was sampled");
}

static void palette_publications() {
    Registry owner;
    std::array<std::uint32_t,256> colors{};
    colors[3]=0x80402010;
    std::bitset<256> valid;
    valid.set(3);
    auto source=owner.intern_palette(colors,valid);
    auto alias=owner.intern_palette(colors,valid);
    const auto cached=source->contents.lock();
    std::weak_ptr<const Palette> published=source;
    source.reset();
    check(published.lock()==alias,"a live alias lost its shared palette publication");
    alias.reset();
    check(published.expired() && cached && cached->entries[3]==colors[3],
          "retaining decoded colors kept the retired CPU publication alive");
    auto next=owner.intern_palette(colors,valid);
    check(next.get()==cached.get() && next->revision==cached->revision && published.expired(),
          "republished colors changed identity or resurrected the old source lifetime");
}

static void indexed_colors() {
    Registry owner;
    std::array<std::uint32_t,256> entries{};
    for (unsigned i = 0; i < entries.size(); ++i) entries[i] = 0x81000000 | i;
    const auto palette = owner.intern_palette(entries, std::bitset<256>{}.set());
    const std::vector<std::uint8_t> indices{0, 8, 16, 128, 255};
    for (auto psm : {0x13u, 0x1bu}) {
        const auto image = owner.upload({psm}, {5, 1, psm}, indices);
        equals(decode(*image, palette.get(), 0, true, 5, 1),
               {0x81000000, 0x81000008, 0x81000010, 0x81000080, 0x810000ff}, "8-bit/high-lane index changed");
        equals(decode(*image, palette.get(), 0, true, 5, 1, 1),
               {0x81000000, 0x81000008, 0x81000010, 0x81000080, 0x810000ff}, "CPSM24 lost inherited raw alpha");
    }
    const auto source = owner.upload({99}, {256, 1, 0}, words(entries));
    const auto selected = owner.load_palette(*source, {{99}, 32, 16, 0, 32, PaletteOrder::linear});
    for (auto psm : {0x14u, 0x24u, 0x2cu}) {
        const std::vector<std::uint8_t> four{0x10, 0xfe, 0xa7};
        const auto image = owner.upload({psm}, {5, 1, psm}, four);
        equals(decode(*image, selected.get(), 0, true, 5, 1),
               {0x81000020, 0x81000021, 0x8100002e, 0x8100002f, 0x81000027}, "four-bit palette bank changed");
    }
    std::array<std::uint32_t,256> rgb5{};
    rgb5[0] = 0; rgb5[1] = 0x001f; rgb5[2] = 0x83e0; rgb5[3] = 0x7c00;
    const auto half = owner.intern_palette(rgb5, std::bitset<256>{}.set());
    const std::vector<std::uint8_t> four{0, 1, 2, 3};
    const auto image = owner.upload({88}, {4, 1, 0x13}, four);
    const std::uint64_t texa = 0x11u | (0x99ull << 32);
    for (auto cpsm : {2u, 0xau}) {
        equals(decode(*image, half.get(), texa, true, 4, 1, cpsm),
               {0, 0x110000f8, 0x9900f800, 0x11f80000}, "indexed RGB5/TEXA expansion changed");
    }
    entries[1] = 0x22334455;
    const auto updated = owner.intern_palette(entries, std::bitset<256>{}.set());
    check(updated->revision != palette->revision, "changed palette reused old identity");
    check(owner.upload({88}, {4, 1, 0x13}, four) == image, "palette update replaced unchanged indices");
    equals(decode(*image, updated.get(), 0, false, 4, 1),
           {0x81000000, 0x22334455, 0x81000002, 0x81000003}, "new material did not see palette update");
    equals(decode(*image, palette.get(), 0, false, 4, 1),
           {0x81000000, 0x81000001, 0x81000002, 0x81000003}, "old material lost frozen palette colors");

    // Crop from a larger, strided image.
    for (const auto psm : {0x13u, 0x24u}) {
        const unsigned colors = psm == 0x13u ? 256u : 16u;
        constexpr unsigned stride = 47, w = 33, h = 15;
        constexpr std::array<std::uint32_t, 4> fixed{0, 0x001f, 0x83e0, 0x7c00};
        constexpr std::array<std::uint32_t, 4> expanded{0, 0x110000f8, 0x9900f800, 0x11f80000};
        std::array<std::uint32_t,256> bank{};
        std::bitset<256> covered;
        for (unsigned j = 0; j < colors; ++j) {
            bank[j] = ((0x80u + j % 4) << 24) | fixed[j % 4];
            covered.set(j);
        }
        std::vector<std::uint8_t> bytes(psm == 0x13u ? stride * h : (stride * h + 1) / 2);
        std::vector<std::uint32_t> raw, expected;
        for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < stride; ++x) {
            const auto k = x < w ? (x * 7 + y * 13) % (colors - 1) : colors - 1;
            const auto off = y * stride + x;
            if (psm == 0x13u) bytes[off] = std::uint8_t(k);
            else bytes[off / 2] |= std::uint8_t(k << ((off % 2) * 4));
            if (x < w) {
                expected.push_back(expanded[k % 4]);
                raw.push_back(bank[k]);
            }
        }
        const auto src = owner.upload({psm}, {stride, h, psm}, bytes);
        const auto verify = [&](unsigned cpsm = 0x0a) {
            auto pal = owner.intern_palette(bank, covered);
            return decode(*src, pal.get(), texa, true, w, h, cpsm);
        };
        check(verify() == expected, "full-bank decode changed a cropped indexed texture");
        check(verify(1) == raw, "full CPSM24 bank lost inherited alpha");
        covered.reset(colors - 1);
        check(verify() == expected, "unused invalid palette index rejected a valid cropped texture");
        covered.reset(0);
        check(!verify(), "invalid selected index was used as a colour");
    }
}

static void invalidity() {
    Registry owner;
    const ImageSource key{0};
    const std::vector<std::uint8_t> one{0};
    const auto image = owner.upload(key, {1, 1, 0x13}, one);
    check(image != nullptr, "valid zero-valued source key was refused");
    std::array<std::uint32_t,256> entries{};
    entries[0] = 0xff123456; entries[200] = 0xdeadbeef;
    std::bitset<256> valid; valid.set(0);
    const auto palette = owner.intern_palette(entries, valid);
    entries[200] = 7;
    check(owner.intern_palette(entries, valid) == palette, "undefined palette garbage changed content identity");
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "defined palette entry refused");
    const auto invalid = owner.intern_palette(entries, {});
    check(!decode(*image, invalid.get(), 0, false, 1, 1), "undefined palette entry became a visible color");
    check(!decode(*image, nullptr, 0, false, 1, 1), "indexed image accepted no palette");
    check(!decode(*image, palette.get(), 0, false, 1, 1, 0x13), "indexed palette format accepted");
    check(!decode(*image, palette.get(), 0, false, 2, 1), "uncovered texture columns accepted");
    check(!decode(*image, palette.get(), 0, false, 1, 2), "uncovered texture rows accepted");
    check(!decode(*image, palette.get(), 0, false, 0, 1), "zero extent accepted");
    check(!owner.upload(key, {2, 1, 0}, one) && !owner.find(key), "truncated replacement left old binding live");
    const auto rebound = owner.upload(key, {1, 1, 0x13}, one);
    check(rebound->revision != image->revision, "invalidated source reused stale lifetime");
    check(!owner.upload({9}, {0xffffffffu, 0xffffffffu, 0}, one), "overflowing source extent accepted");
    check(!owner.upload(key, {1, 1, 0x7f}, one) && !owner.find(key), "unknown storage format retained old binding");
    check(!owner.upload({9}, {0, 1, 0}, one), "zero-size upload accepted");
    check(!owner.load_palette(*image, {{}, 0, 1, 0, 0, PaletteOrder::linear}), "indexed palette source accepted");
    for (unsigned k = 0; k < 300; ++k) { entries[1] = k; owner.intern_palette(entries, std::bitset<256>{}.set()); }
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "palette interning reclaimed a retained material");
    owner.clear();
    const auto after_reset = owner.intern_palette(palette->entries, palette->valid);
    check(after_reset->revision != palette->revision, "palette reset reused a retained identity");
    equals(decode(*image, palette.get(), 0, false, 1, 1), {0xff123456}, "palette reset invalidated a retained frame");
}

static void ordered_upload() {
    Registry owner;
    constexpr ImageSource key{1,0,0};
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
    check(barriers==1 && first->sample(0)==4 && second->sample(0)==5 && owner.find(key)==second,
          "changed contents were not published after the ordering barrier");

    const auto unrelated=owner.upload({2,0,0},layout,bytes);
    const auto before_retire=[&] {
        ++barriers;
        check(owner.find(key)==second,"retirement did not preserve the old revision up to the barrier");
    };
    check(!owner.release_object_ordered(99,before_retire) && barriers==1,
          "retiring a missing object closed an ordered draw batch");
    check(owner.release_object_ordered(1,before_retire) && barriers==2 && !owner.find(key) &&
          owner.find({2,0,0})==unrelated && second->sample(0)==5,"retirement crossed an owner or invalidated a recorded lease");
    const auto before_reject=[&] {
        ++barriers;
        check(owner.find({2,0,0})==unrelated,"invalid upload retired its image before the ordering barrier");
    };
    check(!owner.upload_ordered({2,0,0},{1,1,0x7f},bytes,before_reject) && barriers==3 &&
          !owner.find({2,0,0}) && unrelated->sample(0)==5,"invalid upload lost ordered retirement");
}

static void resumable_upload() {
    Registry owner;
    constexpr ImageSource key{77};
    constexpr Upload layout{1025,513,0x14};
    const auto count=layout.width*layout.height;
    std::vector<std::uint8_t> bytes((count+1)/2,0x21);
    const auto first=owner.upload(key,layout,bytes);
    bytes.back()=0xf4;
    {
        auto interrupted=owner.begin_upload(key,layout,bytes,[] {});
        check(!interrupted.advance(),"large source comparison never yielded");
    }
    check(owner.find(key)==first && first->sample(count-1)==1,"cancelled source leaked staged texels");
    const auto *allocation=bytes.data();
    auto replacement=owner.begin_upload(key,layout,bytes,[] {},nullptr,&bytes);
    unsigned turns=0;
    while(!replacement.advance()) {
        ++turns;
        check(owner.find(key)==first,"an unfinished image replaced the retained source");
    }
    const auto next=replacement.result();
    check(turns && next->complete() && next->sample(count-1)==4 &&
          next->sample(count-2)==2 && next->source_bytes().back()==4,
          "partial decode lost its cursor or padding mask");
    check(next->source_bytes().data()==allocation && next->pixels->samples.empty(),
          "indexed FIFO transfer allocated a second image plane");
    const auto alias=owner.upload({78},layout,next->source_bytes());
    check(alias->pixels==next->pixels,"independent source could not reuse the completed pixel revision");
}

static void publication_receipts() {
    Registry owner;
    const ImageSource source{42,3,5};
    auto bytes=words(std::array{0x80010203u,0x80405060u});
    const auto old=owner.upload(source,{2,1,0},bytes);
    const auto observed=owner.observe(source);
    check(observed.image==old && observed.receipt.current(),"published source was not observed");
    check(!owner.observe({999}).receipt.current(),"missing source certified a publication");
    owner.upload({43},{2,1,0},bytes);
    check(observed.receipt.current(),"unrelated source revoked a live binding");
    owner.upload(source,{2,1,0},bytes);
    check(observed.receipt.current(),"identical source bytes revoked their publication");
    bytes[0]=9;
    const auto changed=owner.upload(source,{2,1,0},bytes);
    check(!observed.receipt.current() && observed.image==old && old->sample(0)==0x80010203u,
          "replacement retained the old receipt or mutated the retained image");
    const auto current=owner.observe(source);
    check(current.image==changed && current.receipt.current(),"new publication did not receive its own receipt");
    owner.release_object(43);
    check(current.receipt.current(),"foreign object retirement revoked the selected source");
    owner.release_object(42);
    check(!current.receipt.current() && changed->sample(0)==0x80010209u,
          "logical retirement either retained readiness or destroyed old pixels");
    owner.upload(source,{2,1,0},bytes);
    const auto reloaded=owner.observe(source);
    check(reloaded.receipt.current() && !current.receipt.current(),"reloaded pixels resurrected an old receipt");
    const auto saved=owner.snapshot();
    owner.restore(saved);
    check(!reloaded.receipt.current() && owner.observe(source).receipt.current(),"restore reused source readiness");
    const auto restored=owner.observe(source);
    check(!owner.upload(source,{2,1,0x7f},bytes) && !restored.receipt.current(),
          "rejected source publication retained an admitted binding");

    constexpr Upload layout{1025,513,0x14};
    std::vector<std::uint8_t> large((layout.width*layout.height+1)/2,0x21);
    owner.upload(source,layout,large);
    const auto pending=owner.observe(source);
    large.back()=4;
    {
        auto cancelled=owner.begin_upload(source,layout,large,[] {});
        check(!cancelled.advance() && pending.receipt.current(),"staging revoked the still-current source");
    }
    check(pending.receipt.current(),"cancelled publication revoked its original");
    auto upload=owner.begin_upload(source,layout,large,[] {});
    while(!upload.advance())check(pending.receipt.current(),"incomplete publication revoked the original");
    check(!pending.receipt.current() && pending.image->sample(0)==1,
          "completed publication did not revoke only its old readiness");
    const auto final=owner.observe(source);
    owner.clear();
    check(!final.receipt.current() && final.image->sample(0)==1,"reset broke retained pixels or left readiness");
}

static void ordered_retire_batch() {
    constexpr auto mask=ps2::at1_tim2_transfer::kNativeSourceBit;
    const auto payload=words(std::array{0x80112233u});
    constexpr ImageSource guest{16},guest_bank{16,1,7},guest_other{32};
    constexpr ImageSource keep{mask|1},keep_bank{mask|1,1,7};
    constexpr ImageSource drop{UINT64_MAX,1,0xffff};
    const std::array keys{guest,guest_bank,guest_other,keep,keep_bank,drop};
    Registry actual;
    for(const auto key:keys)
        check(bool(actual.upload(key,{1,1,0},payload)),"retirement seed upload");
    const auto old=actual.observe(guest_bank),live=actual.observe(keep_bank),retired=actual.observe(drop);
    const std::array<std::uint64_t,3> single{guest_other.object,guest_other.object,48u};
    check(actual.release_objects(single) && !actual.find(guest_other) &&
          old.receipt.current() && live.receipt.current() && retired.receipt.current(),
          "explicit retirement changed an unrelated source");
    check(!actual.release_objects(single),"duplicate or absent explicit IDs report a false invalidation");
    const std::array<std::uint64_t,5> reset{drop.object,guest.object,0,drop.object,0};
    check(actual.release_objects(reset),"mixed reset missed live sources");
    check(!actual.find(guest) && !actual.find(guest_bank) && !actual.find(drop) &&
          actual.find(keep)==actual.observe(keep).image && !old.receipt.current() &&
          !retired.receipt.current() && live.receipt.current() && actual.find(keep_bank)==live.image &&
          old.image->sample(0)==0x80112233u && retired.image->sample(0)==0x80112233u,
          "guest reset or explicit native release crossed a lease boundary");
    const std::array<std::uint64_t,1> guests{0};
    check(!actual.release_objects(guests) && !actual.release_objects({}),
          "missing guest or empty batch reported a false invalidation");
    check(bool(actual.upload(guest_bank,{1,1,0},payload)) && actual.observe(guest_bank).receipt.current() &&
          !old.receipt.current(),"republishing the address resurrected a revoked receipt");
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const std::string_view test = argv[1];
    if (test == "lifetime") lifetime();
    else if (test == "padding") padding();
    else if (test == "direct-colors") direct_colors();
    else if (test == "palette-selection") {palette_selection();palette_publications();}
    else if (test == "indexed-colors") indexed_colors();
    else if (test == "invalidity") invalidity();
    else if (test == "ordered-upload") {ordered_upload();resumable_upload();}
    else if (test == "publication-receipts") publication_receipts();
    else if (test == "retire-batch") ordered_retire_batch();
    else return 2;
    std::cout << "PASS " << test << '\n';
}
