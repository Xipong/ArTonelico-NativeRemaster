#include "native_image_views.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace ps2::renderer::gpu::hw::native_image;

static void check(bool result,const char *why) {
    if(!result) {std::cerr<<why<<'\n';std::exit(1);}
}
static std::vector<std::uint8_t> bytes(std::span<const std::uint32_t> words) {
    std::vector<std::uint8_t> result;
    for(auto word:words)for(unsigned i=0;i<4;++i)result.push_back(word>>(8*i));
    return result;
}
static std::vector<std::uint32_t> pixels(const TextureLease &texture,unsigned level=0) {
    check(texture && level<texture->levels,"missing sampled image");
    auto result=decode(*texture->images[level],texture->palette.get(),
        (texture->texa&255u)|(std::uint64_t(texture->texa>>8)<<32),texture->aem,
        1u+((texture->width-1)>>level),1u+((texture->height-1)>>level),
        texture->palette_format,texture->palette_first);
    check(result.has_value(),"admitted image cannot be sampled");
    return *result;
}
static void report(const TextureViews &views) {
    const auto &work=views.work();
    std::cout<<"views requests="<<work.requests<<" reused="<<work.reused
             <<" resolved="<<work.resolved<<" source_reads="<<work.source_reads
             <<" palette_builds="<<work.palette_builds<<'\n';
}

static void unrelated_publications() {
    Registry registry;
    TextureViews views(registry);
    const std::array expected{0x800000ffu,0x8000ff00u,0x80ff0000u,0x80123456u};
    const auto source=bytes(expected);
    registry.upload({1},{2,2,0},source);
    const TextureSelection selected{.image={1},.width=2,.height=2};
    const auto retained=views.resolve(selected);
    std::uint64_t old_generation=registry.image_generation(),global_rebuilds=1;
    for(unsigned frame=0;frame<256;++frame) {
        auto changed=source;changed[0]=frame;
        registry.upload({frame+2u},{2,2,0},changed);
        for(unsigned object=0;object<32;++object) {
            if(old_generation!=registry.image_generation()) {old_generation=registry.image_generation();++global_rebuilds;}
            check(views.resolve(selected)==retained,"unrelated publication rebuilt the selected image view");
        }
    }
    check(pixels(retained)==std::vector(expected.begin(),expected.end()),"reused material lost its texels");
    std::cout<<"global_generation_baseline_resolves="<<global_rebuilds<<'\n';
    report(views);
}

static void palette_and_mips() {
    Registry registry;
    TextureViews views(registry);
    std::array<std::uint32_t,256> palette;
    for(unsigned i=0;i<palette.size();++i)palette[i]=0x80000000u|i;
    registry.upload({1},{2,2,0x13},std::array<std::uint8_t,4>{0,1,2,3});
    registry.upload({2},{1,1,0x13},std::array<std::uint8_t,1>{7});
    registry.upload({3},{256,1,0},bytes(palette));
    TextureSelection selection{.image={1},.palette={{3},0,256,0,0,PaletteOrder::linear},
        .mips={SourceKey{2}},.width=2,.height=2,.format=0x13,.levels=2};
    const auto old=views.resolve(selection);
    check(pixels(old)==std::vector<std::uint32_t>{palette[0],palette[1],palette[2],palette[3]} &&
          pixels(old,1)==std::vector<std::uint32_t>{palette[7]},"source palette or mip selection changed");
    palette[1]=0x4000ff00;
    registry.upload({3},{256,1,0},bytes(palette));
    const auto changed_palette=views.resolve(selection);
    check(changed_palette!=old && pixels(changed_palette)[1]==palette[1] && pixels(old)[1]==0x80000001u,
          "changed palette escaped dependency tracking or altered the old scene");
    registry.upload({2},{1,1,0x13},std::array<std::uint8_t,1>{1});
    const auto changed_mip=views.resolve(selection);
    check(pixels(changed_mip,1)[0]==palette[1] && pixels(changed_palette,1)[0]==palette[7],
          "mip publication reused a stale view or mutated its retained predecessor");
    registry.release({3});
    check(!views.resolve(selection),"retired palette still entered a new draw");
    registry.upload({3},{256,1,0},bytes(palette));
    check(pixels(views.resolve(selection))==pixels(changed_mip),"reloaded palette did not re-admit its exact pixels");
    report(views);
}

static void interpretations() {
    Registry registry;
    TextureViews views(registry);
    registry.upload({1},{2,1,2},std::array<std::uint8_t,4>{0,0,31,128});
    TextureSelection selection{.image={1},.width=2,.height=1,.format=2,.texa=0x8040};
    const auto first=views.resolve(selection);
    check(pixels(first)==std::vector<std::uint32_t>{0x40000000u,0x800000f8u},"CT16 TEXA changed");
    selection.aem=true;
    const auto transparent=views.resolve(selection);
    check(pixels(transparent)==std::vector<std::uint32_t>{0,0x800000f8u},"AEM did not create its own interpretation");
    selection.texa=0x2020;
    const auto faded=views.resolve(selection);
    check(pixels(faded)==std::vector<std::uint32_t>{0,0x200000f8u} && pixels(first)[0]==0x40000000u,
          "alpha interpretation reused another view");
    selection.width=1;
    check(pixels(views.resolve(selection))==std::vector<std::uint32_t>{0},"crop was not retained separately");
    selection.width=3;
    check(!views.resolve(selection),"out-of-bounds crop was admitted");
    selection.width=2;selection.levels=8;
    check(!views.resolve(selection),"unsupported mip count was admitted");
    report(views);
}

static void retirement_and_restore() {
    Registry registry;
    TextureViews views(registry);
    const auto source=bytes(std::array{0x80123456u});
    registry.upload({1},{1,1,0},source);
    registry.upload({2},{1,1,0},source);
    TextureSelection selection{.image={1},.width=1,.height=1};
    auto held=views.resolve(selection);
    const auto saved=registry.snapshot();
    registry.release({1});
    check(!views.resolve(selection) && pixels(held)[0]==0x80123456u,"retirement broke frame lifetime");
    registry.upload({1},{1,1,0},source);
    const auto reloaded=views.resolve(selection);
    check(reloaded!=held && reloaded->images[0]->id!=held->images[0]->id,
          "new source lifetime reused its old publication");
    registry.restore(saved);
    const auto restored=views.resolve(selection);
    check(restored!=reloaded && pixels(restored)==pixels(held),"checkpoint restore kept stale source identity");
    const auto old_view=std::weak_ptr(held);
    held.reset();
    // Drop the pixel interning history as well. The weak view index retains
    // no Texture. Independent retained scenes stay readable after this clear.
    registry.clear();views.clear();
    check(old_view.expired() && pixels(restored)[0]==0x80123456u,
          "view admission retained retired source pixels or lost a live scene");
    check(!views.resolve(selection),"reset left a stale selection usable");
    report(views);
}

static void reused_storage_lifetime() {
    Registry registry;
    TextureViews views(registry);
    const auto source=bytes(std::array{0x80112233u});
    TextureSelection selection{.image={1},.width=1,.height=1};
    for(unsigned epoch=0;epoch<300;++epoch) {
        registry.upload({1},{1,1,0},source);
        const auto current=views.resolve(selection);
        check(pixels(current)==std::vector<std::uint32_t>{0x80112233u},"recycled source returned stale pixels");
        registry.release({1});
        check(!views.resolve(selection),"a still-held image kept its source readiness alive");
    }
    report(views);
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="unrelated-publications")unrelated_publications();
    else if(test=="palette-and-mips")palette_and_mips();
    else if(test=="interpretations")interpretations();
    else if(test=="retirement-and-restore")retirement_and_restore();
    else if(test=="reused-storage-lifetime")reused_storage_lifetime();
    else return 2;
    std::cout<<"PASS "<<test<<'\n';
}
