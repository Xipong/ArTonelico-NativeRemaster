// Actual native swizzle/CLUT execution is the compatibility oracle; native
// ownership reads only the separately published immutable source resource.
#define AT1_HD_HELPERS_ONLY
#include "native_hd_cpu.cpp"
#include "native_image_binding.hpp"

namespace {
namespace owned=ps2::gs::gpu::hw::native_image;
using namespace hdtest;
owned::Texture material(const Source &source,owned::Registry &registry,unsigned object) {
    owned::Texture result;
    const auto psm=unsigned((source.request.tex0>>20)&63),width=1u<<((source.request.tex0>>26)&15),height=1u<<((source.request.tex0>>30)&15);
    result.images[0]=registry.upload({0xc800000000000000ull|object,0,0},{width,height,psm},source.bytes);
    result.width=width;result.height=height;
    result.texa=unsigned(source.request.texa&255)|unsigned((source.request.texa>>24)&0xff00u);
    result.aem=source.request.texa&0x8000u;
    const auto count=ps2::gs::gpu::replacement::palette_entries(psm);
    if (count) {
        result.palette_format=source.cpsm;
        result.palette_first=count==16 ? (source.csa&15u)*16 : 0;
        std::array<std::uint32_t,512> entries{};std::bitset<512> valid;
        for (unsigned i=0;i<count;++i) {
            const auto entry=result.palette_first+i;
            entries[entry]=word(g_clut,source.request.slot*512+entry);valid.set(entry);
        }
        result.palette=registry.intern_palette(entries,valid);
    }
    return result;
}
void fixture(const std::filesystem::path &root,unsigned psm,unsigned tw,unsigned th,
             std::uint64_t clamp,unsigned cpsm,unsigned csa,unsigned csm,unsigned serial) {
    const auto path=root/std::to_string(serial);std::filesystem::create_directories(path);
    save(path/"1-00000000.dds",dds(4,4));
    g_hd.configure(path.string());
    auto source=hdtest::source(psm,tw,th,clamp,cpsm,csa,csm);
    feed_source(source);
    std::string legacy_key;
    g_hd.lookup(source.request,&legacy_key);
    check(!legacy_key.empty(),"native HD key oracle rejected a supported coherent source");
    owned::Registry registry;
    auto texture=material(source,registry,serial);
    const auto region=ps2::gs::gpu::replacement::source_region(source.request.tex0,source.request.clamp);
    const at1::hd::TextureRect required{region.x,region.y,region.width?region.width:texture.width,
                                      region.height?region.height:texture.height};
    const auto same_snapshot=[](const auto &a,const auto &b) {
        return a && b && a->width==b->width && a->height==b->height &&
            a->source_width==b->source_width && a->source_height==b->source_height &&
            a->source_rect==b->source_rect && a->pixels==b->pixels &&
            a->source.layer==b->source.layer && a->art_profile==b->art_profile;
    };
    const auto original=g_hd.snapshot(source.request,required);
    check(same_snapshot(original,g_hd.snapshot_native(source.request,texture,required)),
          "immutable native snapshot differs from actual legacy source conversion");
    std::string native_key;
    g_hd.lookup_native(source.request,texture,&native_key);
    check(native_key==legacy_key,"immutable source key changed PCSX2 raw-block/region/palette bytes");
    if (psm!=PSMCT32) check(native_key==expected(source),"native key differs from independently executed index/CLUT oracle");

    save(path/(legacy_key+".dds"),dds(16,16));g_hd.configure(path.string());
    // This consumer has original-HUD tracking disabled. Changing its pack
    // deliberately clears the legacy shadow, so republish the reference
    // input before asking it for the independently decoded DDS snapshot.
    feed_source(source);
    const auto replaced=g_hd.snapshot(source.request,required);
    auto foreign=source;for (auto &byte:foreign.bytes) byte^=0x5bu;
    feed_source(foreign);
    std::string foreign_key;g_hd.lookup(foreign.request,&foreign_key);
    check(foreign_key!=legacy_key,"foreign texture fixture did not change the reused legacy placement");
    auto selected=g_hd.lookup_native(source.request,texture,&native_key);
    check(selected && selected->key==legacy_key && native_key==legacy_key,
          "native HD replacement followed foreign pixels at an old GS address");
    auto relocated=source.request;
    relocated.tex0^=0x2a55ull|(5ull<<14)|(1111ull<<37);
    relocated.slot=1777;
    check(g_hd.lookup_native(relocated,texture)==selected,"native HD selection used stale address or palette-slot state");
    relocated.texa^=0x93ull|(0x72ull<<32)|0x8000ull;
    check(same_snapshot(replaced,g_hd.snapshot_native(relocated,texture,required)),
          "native DDS snapshot consulted foreign placement, mutable slot or request TEXA");
    g_hd.reset();
    check(g_hd.lookup_native(source.request,texture)==selected,"native HD lease depended on coherent shadow pages after reset");
    check(same_snapshot(replaced,g_hd.snapshot_native(source.request,texture,required)),
          "native DDS snapshot depended on known shadow pixels after reset");
    auto next=material(foreign,registry,serial);
    g_hd.lookup_native(foreign.request,next,&native_key);
    check(native_key==foreign_key && native_key!=legacy_key && g_hd.lookup_native(source.request,texture)==selected,
          "new image revision replaced the key of a retained native material");
    if (texture.palette) {
        auto invalid=texture;
        auto known=texture.palette->valid;known.reset(texture.palette_first);
        invalid.palette=registry.intern_palette(texture.palette->entries,known);
        check(!g_hd.lookup_native(source.request,invalid,&native_key) && native_key.empty(),
              "native HD filled a missing immutable palette entry from legacy CLUT");
    }
    auto mip=source.request;mip.mipmapped=true;
    check(!g_hd.lookup_native(mip,texture,&native_key) && native_key.empty(),
          "native HD silently substituted a base-only key for a mip chain");
}
void palette_lifetime(const std::filesystem::path &root) {
    const auto path=root/"palette-lifetime";std::filesystem::create_directories(path);
    save(path/"1-00000000.dds",dds(4,4));
    auto source=hdtest::source(PSMT8,5,5);feed_source(source);
    owned::Registry registry;auto texture=material(source,registry,1000);
    bool cold=true;
    at1::hd::Consumer consumer([&](auto psm,auto bp,auto bw,auto x,auto y) {
        check(cold,"stable native source requested its block codec after a palette-only change");
        return hd_locate(psm,bp,bw,x,y);
    });
    consumer.configure(path.string());
    std::string first,second;
    consumer.lookup_native(source.request,texture,&first);
    check(!first.empty(),"native palette-lifetime fixture did not establish its source key");
    cold=false;
    for (unsigned revision=0;revision<24;++revision) {
        auto entries=texture.palette->entries;entries[0]^=1;
        texture.palette=registry.intern_palette(entries,texture.palette->valid);
        consumer.lookup_native(source.request,texture,&second);
        check(!second.empty() && second!=first && second.substr(0,second.find('-'))==first.substr(0,first.find('-')),
              "native palette change replaced unchanged image content or retained stale selected colours");
        first=second;
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"owned fixture path required");fake::init();
        const std::filesystem::path root(argv[1]);unsigned cases=0;
        for (unsigned psm:{PSMCT32,PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) {
            for (const auto &dimensions:{std::pair{2u,2u},std::pair{5u,5u},std::pair{6u,5u}})
                fixture(root,psm,dimensions.first,dimensions.second,0,0,0,0,++cases);
            for (auto clamp:{2ull|(3ull<<4)|(13ull<<14)|(2ull<<2)|(5ull<<24)|(17ull<<34),
                             (2ull<<2)|(17ull<<34)})
                fixture(root,psm,5,5,clamp,0,0,0,++cases);
        }
        for (unsigned cpsm:{0u,1u,2u,10u}) for (unsigned csm:{0u,1u})
            fixture(root,PSMT4,5,4,0,cpsm,3,csm,++cases);
        palette_lifetime(root);
        std::printf("NATIVE_HD_OWNED_SOURCE PASS cases=%u raw_blocks=CT32,T4,T8 palette=CT32,CT24,CT16,CT16S retained_owners=1 real_gpu=NOT_RUN\n",cases);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"NATIVE_HD_OWNED_SOURCE FAIL %s\n",error.what());return 1;
    }
}
