// Frozen public DDS names were captured from 65ec92e before the packed backend
// was removed. These literals preserve texture-pack output independently of
// the new block codec; no old backend is linked into this fixture.
#include "native_hd_fixture.hpp"
#include <array>

namespace {
using namespace hdtest;
constexpr std::array<const char *,30> filename_keys{
    "5d13e9dc0b0c8117-00000880",
    "c4795e5ae655064a-00001540",
    "f3ad122d2eed0934-00001580",
    "4edfea29704a3206-r11x13-00001540",
    "dba2ff77bd372476-r0x18-00001540",
    "bddf04583cff6deb-55bae58f291a76a9-00000893",
    "e8b7a79bbf75ee30-55bae58f291a76a9-00001553",
    "5a8d0b27da91f4fd-55bae58f291a76a9-00001593",
    "83e65a53debaa46f-55bae58f291a76a9-r11x13-00001553",
    "e8b7a79bbf75ee30-55bae58f291a76a9-r0x18-00001553",
    "e8b911b0699727ba-8b16ca5b31b4cbb1-00000894",
    "1c21ce41937e861a-8b16ca5b31b4cbb1-00001554",
    "c49e0724be57b0f5-8b16ca5b31b4cbb1-00001594",
    "83481acfc0033db7-8b16ca5b31b4cbb1-r11x13-00001554",
    "1c21ce41937e861a-8b16ca5b31b4cbb1-r0x18-00001554",
    "eec7e0441d6f32f8-55bae58f291a76a9-0000089b",
    "156416eb854b569d-55bae58f291a76a9-0000155b",
    "3450c4cc57289954-55bae58f291a76a9-0000159b",
    "ece6e060603f9968-55bae58f291a76a9-r11x13-0000155b",
    "a2f62ca2d2944381-55bae58f291a76a9-r0x18-0000155b",
    "f44bf9a502c9d23d-8b16ca5b31b4cbb1-000008a4",
    "c613cc2b7f4b08f3-8b16ca5b31b4cbb1-00001564",
    "d1f65dc11db1e08a-8b16ca5b31b4cbb1-000015a4",
    "f4ead7ffd0b2e889-8b16ca5b31b4cbb1-r11x13-00001564",
    "521b2c340d56b6d4-8b16ca5b31b4cbb1-r0x18-00001564",
    "e89c38cc16cb1915-8b16ca5b31b4cbb1-000008ac",
    "24c16e1ade3319c6-8b16ca5b31b4cbb1-0000156c",
    "1508c0d7be431b4d-8b16ca5b31b4cbb1-000015ac",
    "5394366dd3ff3cb2-8b16ca5b31b4cbb1-r11x13-0000156c",
    "b88523bf352d4854-8b16ca5b31b4cbb1-r0x18-0000156c",
};
void fixture(const std::filesystem::path &root,unsigned format,unsigned tw,unsigned th,
             std::uint64_t clamp,unsigned cpsm,unsigned csa,unsigned csm,unsigned serial) {
    const auto path=root/std::to_string(serial);std::filesystem::create_directories(path);
    save(path/"1-00000000.dds",dds(4,4));
    at1::hd::Consumer consumer;consumer.configure(path.string());
    auto value=source(format,tw,th,clamp,cpsm,csa,csm,serial);
    const auto &texture=value.texture;
    std::string first;
    consumer.lookup_native(value.request,texture,&first);
    check(!first.empty(),"immutable source produced no DDS key");
    if (serial<=filename_keys.size())
        check(first==filename_keys[serial-1],"native source changed a frozen DDS filename");
    const auto original=consumer.snapshot_native(value.request,texture);
    check(bool(original),"native source snapshot unavailable");
    save(path/(first+".dds"),dds(16,16));consumer.configure(path.string());
    auto selected=consumer.lookup_native(value.request,texture);
    const auto replaced=consumer.snapshot_native(value.request,texture);
    check(selected && replaced && selected->key==first && replaced->width==16 && replaced->height==16,
          "native source did not select its replacement");
    auto relocated=value.request;
    relocated.tex0^=0x2a55ull|(5ull<<14)|(1111ull<<37);
    relocated.texa^=0x93ull|(0x72ull<<32)|0x8000ull;
    check(consumer.lookup_native(relocated,texture)==selected,
          "replacement selection depended on discarded placement or mutable request alpha");
    consumer.reset();
    check(consumer.lookup_native(value.request,texture)==selected,
          "consumer reset invalidated a retained source owner");
    check(consumer.snapshot_native(value.request,texture)->pixels==replaced->pixels,
          "consumer reset changed retained replacement pixels");
    owned::Registry registry;
    auto changed=value.bytes;for (auto &byte:changed) byte^=0x5b;
    auto next=image(registry,value.request,changed,serial);
    next.palette=texture.palette;next.palette_format=texture.palette_format;next.palette_first=texture.palette_first;
    std::string next_key;consumer.lookup_native(value.request,next,&next_key);
    check(!next_key.empty() && next_key!=first && consumer.lookup_native(value.request,texture)==selected,
          "new revision replaced a retained source material");
    registry.clear();
    check(consumer.lookup_native(value.request,texture)==selected && original->pixels.size()>0,
          "source retirement damaged an immutable image or snapshot");
    if (texture.palette) {
        auto incomplete=texture;auto valid=texture.palette->valid;valid.reset(texture.palette_first);
        incomplete.palette=registry.intern_palette(texture.palette->entries,valid);
        check(!consumer.lookup_native(value.request,incomplete,&next_key) && next_key.empty(),
              "incomplete palette borrowed missing values from another owner");
    }
    auto mip=value.request;mip.mipmapped=true;
    check(!consumer.lookup_native(mip,texture,&next_key) && next_key.empty(),
          "base-only key was used for an unsupported mip chain");
}
void palette_lifetime(const std::filesystem::path &root) {
    const auto path=root/"palette-lifetime";std::filesystem::create_directories(path);
    save(path/"1-00000000.dds",dds(4,4));
    auto value=source(PSMT8,5,5);
    owned::Registry registry;at1::hd::Consumer consumer;consumer.configure(path.string());
    std::string first,second;consumer.lookup_native(value.request,value.texture,&first);
    check(!first.empty(),"palette lifetime fixture missing source key");
    const auto retained=value.texture;
    for (unsigned revision=0;revision<24;++revision) {
        auto entries=value.texture.palette->entries;entries[0]^=1;
        value.texture.palette=registry.intern_palette(entries,value.texture.palette->valid);
        consumer.lookup_native(value.request,value.texture,&second);
        check(!second.empty() && second!=first && second.substr(0,second.find('-'))==first.substr(0,first.find('-')),
              "palette edit changed image hash or retained stale palette colors");
        first=second;
    }
    registry.clear();consumer.reset();
    consumer.lookup_native(value.request,retained,&second);
    check(second==filename_keys[6],"palette retirement changed the retained material key");
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"owned fixture path required");
        const std::filesystem::path root(argv[1]);unsigned cases=0;
        for (unsigned format:{PSMCT32,PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) {
            for (const auto &dimensions:{std::pair{2u,2u},std::pair{5u,5u},std::pair{6u,5u}})
                fixture(root,format,dimensions.first,dimensions.second,0,0,0,0,++cases);
            for (const auto clamp:{2ull|(3ull<<4)|(13ull<<14)|(2ull<<2)|(5ull<<24)|(17ull<<34),
                                  (2ull<<2)|(17ull<<34)})
                fixture(root,format,5,5,clamp,0,0,0,++cases);
        }
        for (unsigned cpsm:{0u,1u,2u,10u}) for (unsigned csm:{0u,1u})
            fixture(root,PSMT4,5,4,0,cpsm,3,csm,++cases);
        palette_lifetime(root);
        std::printf("NATIVE_HD_OWNED_SOURCE PASS cases=%u frozen_filename_keys=30 retained_owners=1 real_gpu=NOT_RUN\n",cases);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"NATIVE_HD_OWNED_SOURCE FAIL %s\n",error.what());return 1;
    }
}
