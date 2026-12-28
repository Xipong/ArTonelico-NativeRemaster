#include "native_texture_opacity.hpp"
#include "sprite_texture_bounds.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string_view>

// Fail each allocation at the public coverage boundary in turn. The test
// observes retry behavior without depending on vector sizes or allocation order.
namespace allocation_probe {
bool active{},failed{};
std::size_t calls{},fail_at{};
void observe() {
    if(active && ++calls==fail_at) {failed=true;throw std::bad_alloc{};}
}
struct Scope {
    explicit Scope(std::size_t failure) {calls=0;fail_at=failure;failed=false;active=true;}
    ~Scope() {active=false;}
};
}
void *operator new(std::size_t size) {
    allocation_probe::observe();
    if(auto *p=std::malloc(size ? size : 1))return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size) {return ::operator new(size);}
[[gnu::noinline]] void operator delete(void *p) noexcept {std::free(p);}
void operator delete[](void *p) noexcept {::operator delete(p);}
void operator delete(void *p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void *p,std::size_t) noexcept {::operator delete(p);}

namespace hw=ps2::renderer::gpu::hw;
namespace image=hw::native_image;
namespace program=hw::texture_program;

static void require(bool condition,const char *message) {
    if(!condition) {std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}
}

static std::vector<std::uint8_t> packed(unsigned format,unsigned width,unsigned height) {
    const auto bits=image::bits_per_sample(format);
    std::vector<std::uint8_t> bytes((std::size_t(width)*height*bits+7)/8);
    for(unsigned i=0;i<width*height;++i) {
        // Include black, flagged and unflagged CT16 colors, all byte alphas,
        // and indices on both sides of each 64-entry index-set boundary.
        const auto value=bits==4 ? i%16 : bits==8 ? (i*37)%256 :
            i%11==0 ? 0u : (i*0x7f10203u)^(i<<15);
        if(bits==4)bytes[i/2]|=std::uint8_t(value<<(4*(i%2)));
        else for(unsigned byte=0;byte<bits/8;++byte)bytes[i*(bits/8)+byte]=std::uint8_t(value>>(8*byte));
    }
    return bytes;
}

static std::shared_ptr<const image::Palette> palette(image::Registry &registry,unsigned salt,unsigned format) {
    std::array<std::uint32_t,256> entries{};
    for(unsigned i=0;i<entries.size();++i)
        entries[i]=format==2 || format==0x0a ? (i*0x8111u+salt)&65535u :
            ((i*13u+salt)&255u)<<24|((i*0x10203u+salt)&0xffffffu);
    std::bitset<256> valid;valid.set();
    return registry.intern_palette(entries,valid);
}

static void formats() {
    image::Registry registry;
    program::Cache cache;
    const std::array formats{0u,0x30u,1u,0x31u,2u,0x0au,0x32u,0x3au,0x13u,0x1bu,0x14u,0x24u,0x2cu};
    unsigned object=1;
    for(auto format:formats)for(unsigned source_width:{1u,3u,17u}) {
        const unsigned source_height=19;
        const auto bytes=packed(format,source_width,source_height);
        const auto input=registry.upload({object++},{source_width,source_height,format},bytes);
        for(unsigned width:{1u,source_width})for(unsigned height:{1u,source_height-2,source_height}) {
            const auto pixels=cache.acquire(*input,width,height);
            for(unsigned clut:{0u,1u,2u,0x0au})for(unsigned texa:{0u,128u|(255u<<8),255u|(1u<<8)})
                for(bool aem:{false,true}) {
                    const auto colors=palette(registry,clut+texa,clut);
                    const auto map=program::mapping(colors.get(),clut,texa,aem);
                    const auto expected=image::decode(*input,colors.get(),
                        std::uint64_t(texa&255u)|(std::uint64_t(texa>>8)<<32),aem,width,height,clut);
                    require(bool(expected),"reference source is covered");
                    const auto summary=pixels->classify(map);
                    bool binary=false;
                    require(summary.alpha==hw::pc_material::alpha_range(*expected,&binary) && summary.binary==binary,
                        "program alpha differs from independently expanded pixels");
                    const bool uniform=std::ranges::all_of(*expected,[first=expected->front()](auto value) {
                        return ((value^first)&0xffffffu)==0;
                    });
                    require(summary.uniform_rgb_texel.has_value()==uniform &&
                        (!uniform || *summary.uniform_rgb_texel==expected->front()),
                        "uniform color proof differs from decoded first texel");
                    for(unsigned padding:{0u,3u}) {
                        const auto physical_w=width+padding,physical_h=height+padding;
                        const auto actual=pixels->expand(map,physical_w,physical_h);
                        for(unsigned y=0;y<physical_h;++y)for(unsigned x=0;x<physical_w;++x)
                            require(actual[std::size_t(y)*physical_w+x]==
                                (*expected)[std::size_t(std::min(y,height-1))*width+std::min(x,width-1)],
                                "program changed a source texel or padded mip edge");
                        const auto borrowed=pixels->borrow(physical_w,physical_h);
                        if(!borrowed.empty())require(std::ranges::equal(borrowed,*expected),"borrowed prefix changed pixels");
                    }
                }
        }
    }
}

// Alpha endpoints alone cannot prove a uniform RGB value. Ignore the
// sentinel outside each crop, and observe a real outlier in its final row.
static void direct_crop_proofs() {
    image::Registry registry;
    const auto test=[&](unsigned format, std::array<unsigned,9> texels) {
        const auto bytes=image::bits_per_sample(format)/8;
        std::vector<std::uint8_t> data;
        for(auto texel:texels)for(unsigned b=0;b<bytes;++b)data.push_back(std::uint8_t(texel>>(8*b)));
        auto source=registry.upload({1},{3,3,format},data);
        for(unsigned height:{2u,3u})for(bool aem:{false,true}) {
            program::Pixels pixels(*source,2,height);
            const auto map=program::mapping(nullptr,0,0x8061u,aem);
            auto words=image::decode(*source,nullptr,0x8000000061ull,aem,2,height,0);
            require(bool(words),"direct crop reference missing");
            const auto summary=pixels.classify(map);
            bool binary=false;
            const auto uniform=std::ranges::all_of(*words,[first=words->front()](auto v){
                return !((v^first)&0xffffffu);
            });
            require(summary.alpha==hw::pc_material::alpha_range(*words,&binary) &&
                summary.binary==binary && summary.uniform_rgb_texel==
                    (uniform ? std::optional{words->front()} : std::nullopt),
                "direct crop leaked padded texels or lost its last distinct color or alpha class");
        }
    };
    test(0, {0xff010203,0x00010203,0x00445566,
             0x7f010203,0x80010203,0x00778899,
             0xff010203,0x01000000,0x00112233});
    test(1, {0x112233,0x112233,0,
             0x112233,0x112233,0,
             0x112233,0,0});
    test(2, {0x1234,0x9234,0,
             0x9234,0x1234,0,
             0,0x7fff,0});
}

static hw::qmap_alpha_support::Chart chart(unsigned width,unsigned height,unsigned mode) {
    hw::qmap_alpha_support::Chart result;
    result.extrema={-3.f,-2.f,float(width+2),float(height+1)};
    result.axes={hw::qmap_alpha_support::AddressAxis{std::bit_ceil(width),mode,2,width-2},
                 hw::qmap_alpha_support::AddressAxis{std::bit_ceil(height),mode,1,height-2}};
    return result;
}

static bool same(const std::optional<hw::qmap_alpha_support::AtlasFootprint> &a,
                 const std::optional<hw::qmap_alpha_support::AtlasFootprint> &b) {
    if(a.has_value()!=b.has_value())return false;
    if(!a)return true;
    if(a->count!=b->count)return false;
    for(unsigned i=0;i<a->count;++i)if(a->regions[i]!=b->regions[i])return false;
    return true;
}

static void linear_sprite_atlas() {
    using namespace native_sprite_sampling;
    std::array<std::uint32_t,hw::raster_word::count> setup{};
    setup[0]=2u|16u|16384u;
    setup[15]=8u|(8u<<8);
    hw::ScenePrimitive button;
    button.geometry=hw::ScenePrimitive::Rectangle{{413,20},{200,30}};
    button.stq[0]={8,488,1};
    button.stq[1]={3208,968,1};
    std::array<std::uint32_t,2> bounds{};
    constexpr std::array formats{0u,1u,2u,0xau,0x13u,0x14u,0x1bu,0x24u,0x2cu};
    for(unsigned format:formats) {
        setup[14]=format;
        require(linear_sprite_centers(setup.data(),button,bounds),
                "unit linear sprite lost its atlas footprint");
        auto draw=setup;
        Footprint{bounds,Chart::linear_centers}.apply(draw.data());
        require(draw[hw::raster_word::source_flags]==32u,"linear sprite must retain interpolation");
        // A 200x30 cell starts on row 30. The final subpixel must not
        // blend with row 60 or column 200, even with no transparent gutter.
        for(unsigned axis=0;axis<2;++axis) {
            const auto span=draw[hw::raster_word::chart+axis];
            const float lo=axis ? 30.5f : .5f,hi=axis ? 59.5f : 199.5f;
            const auto sample=[span](float uv) {
                return std::clamp(uv,float(span&65535u)+.5f,float(span>>16)+.5f);
            };
            require(sample(lo-.25f)==lo && sample(hi+.75f)==hi && sample(hi-.25f)==hi-.25f,
                    "atlas taps must stay in the cell and keep the last interior blend");
        }
    }

    // Mirrored coordinates may be encoded one repeat period higher. The
    // shader sees these UVs before addressing; the point path uses indices.
    auto mirror=button;
    mirror.stq[0][0]=455.5f*16;
    mirror.stq[1][0]=255.5f*16;
    auto reversed_mirror=mirror;
    reversed_mirror.geometry=hw::ScenePrimitive::Rectangle{{613,50},{-200,-30}};
    std::swap(reversed_mirror.stq[0],reversed_mirror.stq[1]);
    for(unsigned format:formats) {
        setup[14]=format;
        for(const auto *order:{&mirror,&reversed_mirror})
            require(linear_sprite_centers(setup.data(),*order,bounds) &&
                    bounds==std::array{256u|(455u<<16),30u|(59u<<16)},
                    "linear mirror lost its repeat period or depended on corner order");
    }
    auto point=setup;point[0]&=~16384u;
    require(linear_sprite_centers(point.data(),mirror,bounds,true) &&
            bounds==std::array{256u|(455u<<16),30u|(59u<<16)},
            "a mixed sampler with point MMAG needs original repeating UVs for both filters");
    std::array<unsigned,7> hd{768,512,0,0,256,256,4};
    require(replacement_page(setup.data(),hd),"non-uniform HD scale lost the full-page chart");
    auto scaled_chart=setup;
    Footprint{bounds,Chart::replacement_samples}.apply(scaled_chart.data());
    require(scaled_chart[hw::raster_word::source_flags]==4u &&
            scaled_chart[hw::raster_word::chart+1]==(256u|(455u<<16)) &&
            scaled_chart[hw::raster_word::chart+2]==(30u|(59u<<16)),
            "HD replacement must keep guest cells in the original repeat period");
    for(unsigned i:{2u,3u,4u,5u}) {
        auto crop=hd;crop[i]^=1u;
        require(!replacement_page(setup.data(),crop),"cropped art inherited full-page bounds");
    }
    std::array<std::int32_t,2> offset{};
    unsigned axes{};
    require(!linear_sprite_centers(point.data(),mirror,bounds) &&
            point_cells(point.data(),mirror,bounds,offset,axes) && axes==1 && bounds[0]==(199u<<16),
            "point mirror must reconstruct wrapped indices");
    mirror.stq[0][0]-=16;mirror.stq[1][0]-=16;
    require(!linear_sprite_centers(setup.data(),mirror,bounds),"real wrap crossing must survive");
    auto reverse=button;
    reverse.geometry=hw::ScenePrimitive::Rectangle{{613,50},{-200,-30}};
    std::swap(reverse.stq[0],reverse.stq[1]);
    require(linear_sprite_centers(setup.data(),reverse,bounds) &&
            bounds==std::array{199u<<16,30u|(59u<<16)},"corner order changed atlas bounds");
    auto fractional=button;
    fractional.geometry=hw::ScenePrimitive::Rectangle{{413,20.5f},{200,30}};
    auto scaled=button;scaled.stq[1][1]+=16;
    auto rendered=button;rendered.provenance=hw::kSceneRenderedTexture;
    auto region=setup;region[7]=2u<<26;region[19]=31u|(59u<<16);
    auto projective=setup;projective[0]&=~16u;
    require(!linear_sprite_centers(setup.data(),fractional,bounds) &&
            !linear_sprite_centers(setup.data(),scaled,bounds) &&
            !linear_sprite_centers(setup.data(),rendered,bounds) &&
            !linear_sprite_centers(region.data(),button,bounds) &&
            !linear_sprite_centers(projective.data(),button,bounds),
            "non-unit or independently addressed sprites must keep their authored sampler");
}

static void atlas() {
    linear_sprite_atlas();
    // At 1:1 the mirrored strip samples width..1, never the neighboring
    // texel zero. Swapping both corners must not change its footprint.
    // At half-pixel placement and 2:1 minification the samples are the
    // odd texels in both directions. Check both edges at each width.
    using native_sprite_sampling::point_span;
    for (unsigned width=1;width<512;++width) {
        const float w=float(width);
        const auto mirrored=1u|(width<<16);
        require(point_span(0,w,w*16,0)==mirrored && point_span(w,-w,0,w*16)==mirrored,
                "mirrored point sprite must exclude the next atlas cell in both corner orders");
        const auto odd=1u|((2*width-1)<<16);
        require(point_span(.5f,w,0,w*32)==odd && point_span(w+.5f,-w,w*32,0)==odd,
                "fractional sprite placement changed the first or last sampled texel");
    }

    std::array<std::uint32_t,44> setup{};
    setup[0]=2u|16u|16384u;
    setup[14]=0x13;
    setup[15]=10u|(10u<<8);
    const auto base=setup;
    auto stretched=base;
    native_sprite_sampling::apply_sprite_cell(stretched.data(),24u|(48u<<16),208u|(232u<<16),false);
    require(stretched[18]==(24u|(47u<<16)) && stretched[19]==(208u|(231u<<16)) &&
            (stretched[7]>>24)==10,"stretched tile must constrain both bilinear taps");
    // TEX1 with MXL=0 can switch between two filters on the same
    // level. Preserve the choice and the complete original cell.
    for(bool hd:{false,true})for(bool linear_mag:{false,true})for(bool minify:{false,true}) {
        const auto tex1=1ull|(linear_mag ? 1ull<<5 : 1ull<<6)|(minify ? 16ull<<32 : 0ull);
        const auto policy=ps2::renderer::material_program::sampler_policy(tex1);
        auto mixed=base;
        if(!linear_mag)mixed[0]&=~16384u;
        mixed[hw::raster_word::mip_policy]=policy;
        native_sprite_sampling::apply_sprite_cell(mixed.data(),24u|(48u<<16),208u|(232u<<16),hd);
        const auto chart=hw::raster_word::chart+unsigned(hd);
        require(policy && mixed[hw::raster_word::mip_policy]==policy &&
                mixed[hw::raster_word::source_flags]==(hd?4u:32u) &&
                mixed[chart]==(24u|(47u<<16)) && mixed[chart+1]==(208u|(231u<<16)),
                "mixed-filter sprite lost its cell or altered the sampler");
    }
    auto chain=base;
    chain[hw::raster_word::mip_policy]=ps2::renderer::material_program::sampler_policy((2ull<<2)|(5ull<<6));
    const auto original=chain;
    native_sprite_sampling::apply_sprite_cell(chain.data(),24u|(48u<<16),208u|(232u<<16),false);
    require(chain==original,"real mip chains must retain authored addressing");
    for(bool hd:{false,true}) {
        auto mirror=base;
        mirror[15]=8u|(7u<<8);
        native_sprite_sampling::apply_sprite_cell(mirror.data(),256u|(320u<<16),70u|(128u<<16),hd);
        const auto chart=hw::raster_word::chart+unsigned(hd);
        require(mirror[hw::raster_word::source_flags]==(hd?4u:32u) &&
                mirror[chart]==(256u|(319u<<16)) && mirror[chart+1]==(70u|(127u<<16)),
                "repeated HUD tile must not collapse horizontally or wrap into row zero");
    }
    auto crossing=base;
    native_sprite_sampling::apply_sprite_cell(crossing.data(),1000u|(1040u<<16),70u|(128u<<16),false);
    require(crossing==base,"independent atlas policy cannot replace a true wrap");
    native_sprite_sampling::apply_atlas_cell(setup.data(),{992,992,1023,1023});
    std::array<unsigned,4> taps{};
    require(native_sprite_sampling::atlas_opacity_taps(setup.data(),{992,992,1024,1024},taps) &&
            taps==std::array{992u,992u,1023u,1023u},"last cell must not wrap on either axis");
    for(unsigned axis=0;axis<2;++axis)for(unsigned mode:{2u,3u}) {
        auto special=base;
        const auto shift=24+2*axis;
        special[7]=mode<<shift;
        special[18+axis]=999u|(1010u<<16);
        native_sprite_sampling::apply_atlas_cell(special.data(),{992,992,1023,1023});
        require(((special[7]>>shift)&3u)==mode && special[18+axis]==(999u|(1010u<<16)) &&
                special[19-axis]==(992u|(1023u<<16)),"independent atlas address policy");
    }
    for(unsigned policy:{0u,1u,2u,3u}) {
        auto unchanged=base;
        if(policy==1)unchanged[hw::raster_word::mip_policy]=1;
        if(policy==2)unchanged[0]&=~16384u;
        if(policy==3)unchanged[0]&=~16u;
        const auto prior=unchanged;
        native_sprite_sampling::apply_atlas_cell(unchanged.data(),{992,992,1023,policy ? 1023 : 1024});
        require(unchanged==prior,"invalid cell, mip, point and projective UV retain authored addressing");
    }

    image::Registry registry;
    program::Cache cache;
    auto support=std::make_shared<hw::TextureSupportCache>();
    constexpr unsigned width=17,height=13;
    const auto source=registry.upload({1},{width,height,0x13},packed(0x13,width,height));
    const auto pixels=cache.acquire(*source,width-2,height-1);
    std::array<std::uint32_t,256> colors{};
    for(unsigned i=0;i<colors.size();++i)colors[i]=(i%7 ? 128u : 0u)<<24|i;
    std::bitset<256> valid;valid.set();
    std::vector<hw::AtlasOpacity> retained;
    for(unsigned revision=0;revision<4;++revision) {
        // First three publications alter only RGB. The last changes coverage.
        for(auto &color:colors)color^=0x40;
        if(revision==3)colors[0]|=0x80000000u;
        const auto clut=registry.intern_palette(colors,valid);
        const auto mapping=program::mapping(clut.get(),0,0,false);
        const auto decoded=image::decode(*source,clut.get(),0,false,width-2,height-1);
        hw::AtlasOpacity oracle,candidate;
        const auto alpha=oracle.analyze(*decoded,width-2,height-1);
        candidate.bind(pixels,mapping,pixels->classify(mapping).alpha,support);
        require(alpha==pixels->classify(mapping).alpha,"atlas admission alpha differs");
        // The first texel becomes visible only in the last palette revision.
        // A neighbouring row must not fill a transparent margin in this cell.
        require(candidate.transparent_margin(0,0,4,1,false)==(revision==3 ? 0u : 1u) &&
                candidate.transparent_margin(0,0,4,1,true)==0 &&
                candidate.transparent_margin(0,0,10,1,true)==1 &&
                candidate.transparent_margin(0,0,4,2,false)==0 &&
                candidate.transparent_margin(0,0,1,1,false)==0,
                "panorama margin must follow cell bounds, side and live palette");
        {
            allocation_probe::Scope no_spatial_allocations(1);
            // These taps touch every tile, including the cropped edge
            // tiles, even though neither rectangle is the entire atlas.
            require(candidate.range(0,0,width-3,height-2)==alpha &&
                candidate.range(1,1,width-4,height-3)==alpha &&
                !allocation_probe::calls,"whole atlas proof demanded tile storage");
        }

        for(unsigned top=0;top<height-1;top+=3)for(unsigned left=0;left<width-2;left+=3)
            for(unsigned bottom=top;bottom<height-1;bottom+=5)for(unsigned right=left;right<width-2;right+=5)
                require(candidate.range(left,top,right,bottom)==oracle.range(left,top,right,bottom),
                    "lazy tile alpha range changed atlas coverage");
        for(unsigned mode=0;mode<4;++mode)
            require(same(candidate.support(chart(width-2,height-1,mode)),
                         oracle.support(chart(width-2,height-1,mode))),
                    "lazy support changed wrapped or clipped bilinear footprint");
        retained.push_back(std::move(candidate));
    }
    const auto work=support->work();
    require(work.planes==2 && work.hits==2 && work.scanned_texels==2*(width-2)*(height-1),
        "RGB-only palette updates rebuilt spatial alpha support");
    require(cache.work().scanned_texels==(width-2)*(height-1),"palette updates rescanned source index usage");
    std::printf("atlas: source_texels=%llu support_texels=%llu planes=%llu reused=%llu\n",
        (unsigned long long)cache.work().scanned_texels,(unsigned long long)work.scanned_texels,
        (unsigned long long)work.planes,(unsigned long long)work.hits);
}

static void lifetime() {
    image::Registry registry;
    program::Cache cache;
    auto input=registry.upload({1},{17,9,0x14},packed(0x14,17,9));
    std::weak_ptr<const image::Image> publication=input;
    auto first=cache.acquire(*input,15,7);
    auto colors=palette(registry,0,2);
    const auto mapping=program::mapping(colors.get(),2,0x8010,false);
    const auto expected=image::decode(*input,colors.get(),0x8000000010ull,false,15,7,2);
    registry.clear();input.reset();colors.reset();
    require(publication.expired(),"cached texel program retains a retired logical publication");
    require(first->expand(mapping,15,7)==*expected,"retirement destroyed immutable program input");
    auto later=registry.upload({1},{17,9,0x14},packed(0x14,17,9));
    auto current=cache.acquire(*later,15,7);
    require(current!=first && current->expand(mapping,15,7)==*expected,
        "new immutable storage inherited old publication identity or changed pixels");
    auto crop=cache.acquire(*later,14,7);
    require(crop->expand(mapping,14,7).size()==98 && crop!=current,"distinct crop reused the previous stride");
    cache.clear();
    require(first->expand(mapping,15,7)==*expected,"reset invalidated a retained render input");

    // Sparse palettes reject only referenced indices.
    const std::array<std::uint8_t,4> zero{};
    const auto sparse=registry.upload({2},{2,2,0x13},zero);
    const auto p=cache.acquire(*sparse,2,2);
    std::array<std::uint32_t,256> entries{};entries[0]=0x80112233;
    std::bitset<256> valid;valid.set(0);
    const auto partial=registry.intern_palette(entries,valid);
    require(p->classify(program::mapping(partial.get(),0,0,false)).alpha==
        hw::pc_material::AlphaRange::constant(128),"unused missing colors rejected a valid crop");
    // Omitting one entry at any bit position must affect only images that
    // actually reference it.
    std::array<std::uint8_t,256> indices{};
    for(unsigned i=0;i<indices.size();++i)indices[i]=std::uint8_t(i);
    const auto full=cache.acquire(*registry.upload({3},{16,16,0x13},indices),16,16);
    entries.fill(0x80112233u);
    valid.set();
    for(unsigned hole=0;hole<indices.size();++hole) {
        valid.reset(hole);
        const auto palette=registry.intern_palette(entries,valid);
        const auto map=program::mapping(palette.get(),0,0,false);
        bool rejected=false;
        try {full->classify(map);} catch(const std::runtime_error &) {rejected=true;}
        require(rejected,"a complete index set sampled an invalid palette entry");
        indices[hole]=std::uint8_t(hole+1);
        const auto subset=cache.acquire(*registry.upload({4},{16,16,0x13},indices),16,16);
        const auto proof=subset->classify(map);
        require(proof.binary && proof.uniform_rgb_texel==0x80112233u &&
            proof.alpha==hw::pc_material::AlphaRange::constant(128),
            "an unused invalid palette entry changed color or opacity");
        indices[hole]=std::uint8_t(hole);
        valid.set(hole);
    }
}

static void allocation_retry() {
    image::Registry registry;
    constexpr unsigned width=15,height=12;
    const auto source=registry.upload({1},{17,13,0x13},packed(0x13,17,13));
    const auto colors=palette(registry,0,0);
    const auto mapping=program::mapping(colors.get(),0,0,false);
    const auto decoded=image::decode(*source,colors.get(),0,false,width,height);
    hw::AtlasOpacity oracle;
    const auto alpha=oracle.analyze(*decoded,width,height);
    auto support=std::make_shared<hw::TextureSupportCache>();
    unsigned failures=0;
    bool completed=false;
    for(std::size_t failure=1;failure<32;++failure) {
        program::Cache cache;
        const auto pixels=cache.acquire(*source,width,height);
        hw::AtlasOpacity candidate;
        candidate.bind(pixels,mapping,alpha,support);
        bool threw=false;
        {
            allocation_probe::Scope probe(failure);
            try {candidate.range(0,0,width-2*program::Pixels::tile,height-1);}
            catch(const std::bad_alloc &) {threw=true;}
        }
        require(threw==allocation_probe::failed,"coverage failed outside the injected allocation");
        // Retry the same consumer, including every partially admitted owner.
        // Both whole-image and smaller regions must retain exact tile bounds.
        require(candidate.range(0,0,width-1,height-1)==oracle.range(0,0,width-1,height-1),
            "allocation retry changed whole-image coverage");
        for(unsigned top=0;top<height;top+=3)for(unsigned left=0;left<width;left+=3)
            for(unsigned bottom=top;bottom<height;bottom+=5)for(unsigned right=left;right<width;right+=5)
                require(candidate.range(left,top,right,bottom)==oracle.range(left,top,right,bottom),
                    "allocation retry changed partial atlas coverage");
        if(!threw) {completed=true;break;}
        ++failures;
    }
    require(completed && failures,"coverage allocation failure sweep did not complete");
    std::printf("allocation-retry: failures=%u\n",failures);
}

static void palette_coverage() {
    image::Registry registry;
    program::PaletteCache cache;
    std::array<std::uint32_t,256> entries{};
    std::bitset<256> valid;
    std::array<std::uint8_t,256> indices{};
    for(unsigned i=0;i<indices.size();++i) {
        indices[i]=std::uint8_t(i);
        entries[i]=i%2 ? 0x80112233u : 0x00112233u;
        valid.set(i);
    }
    const auto full=cache.acquire(registry.intern_palette(entries,valid),0,0,false);
    const auto classify=[&](const program::Mapping &mapping,auto samples) {
        const auto width=unsigned(samples.size());
        const auto image=registry.upload({1},{width,1,0x13},samples);
        return program::Pixels(*image,width,1).classify(mapping);
    };
    const auto even=classify(full,indices);
    std::swap(indices[0],indices[255]);
    const auto odd=classify(full,indices);
    require(even.alpha==hw::pc_material::AlphaRange{0,128,true} && odd.alpha==even.alpha &&
        even.binary && odd.binary && even.uniform_rgb_texel==0x00112233u && odd.uniform_rgb_texel==0x80112233u,
        "shared bank replaced the crop's first alpha with another texel's alpha");

    // One valid index at either side of each word boundary.
    constexpr std::array<std::uint8_t,8> sparse{1,63,64,127,128,191,192,255};
    valid.reset();
    for(auto i:sparse)valid.set(i);
    entries[255]=0xff445566u;
    const auto subset=cache.acquire(registry.intern_palette(entries,valid),0,0,false);
    // The global occupancy scan must respect the source stride, low/high
    // nibble phase, and crop edge, even when late rows saturate the mask.
    for(const auto format:{0x13u,0x14u})for(const auto source_w:{33u,65u,257u}) {
        constexpr unsigned source_h=21;
        const unsigned cap=format==0x13u ? 256u : 16u;
        std::vector<std::uint8_t> bytes((source_w*source_h*(format==0x13u ? 8u : 4u)+7)/8);
        for(unsigned i=0;i<source_w*source_h;++i) {
            const auto idx=(i*37u+(i/source_w>14 ? 1u : 0u))%(cap-(i/source_w<15 ? 1u : 0u));
            if(format==0x13u)bytes[i]=std::uint8_t(idx);
            else bytes[i/2]|=std::uint8_t(idx<<(4*(i%2)));
        }
        const auto image=registry.upload({2},{source_w,source_h,format},bytes);
        for(const auto width:{1u,source_w-2,source_w})for(const auto height:{1u,15u,source_h}) {
            program::IndexSet expected;
            unsigned scanned_rows=height;
            for(unsigned y=0;y<height;++y) {
                for(unsigned x=0;x<width;++x)expected.add(image->sample(y*source_w+x));
                if(expected.full() || (format==0x14u && expected.words[0]==0xffffu)) {
                    scanned_rows=y+1;
                    break; // exhaustive oracle: there is no other valid index
                }
            }
            program::Cache program_cache;
            require(program_cache.acquire(*image,width,height)->used()==expected,
                "packed crop occupancy changed index set");
            require(program_cache.work().scanned_texels==std::uint64_t(width)*scanned_rows,
                "packed crop did not stop scanning at, or count, the first complete mask");
        }
    }

    require(cache.work().entries==256+sparse.size(),"counted undefined colors as resolved");
    const auto all=classify(subset,sparse);
    require(!all.binary && !all.uniform_rgb_texel && all.alpha==hw::pc_material::AlphaRange{0,255,true},
        "sparse palette dropped a referenced outlier at the end of the bank");
    const auto crop=classify(subset,std::array<std::uint8_t,3>{1,63,191});
    require(crop.binary && crop.uniform_rgb_texel==0x80112233u &&
        crop.alpha==hw::pc_material::AlphaRange::constant(128),
        "an unused palette entry changed a smaller crop's color or alpha");
    bool rejected=false;
    try {classify(subset,std::array<std::uint8_t,2>{1,65});}
    catch(const std::runtime_error &) {rejected=true;}
    require(rejected,"sparse palette admitted a missing index");
}

static void palette_programs() {
    image::Registry registry;
    program::PaletteCache cache;
    auto colors=palette(registry,17,2);
    const auto first=cache.acquire(colors,2,0x8010,false);
    for(unsigned draw=0;draw<64;++draw) {
        const auto repeated=cache.acquire(colors,0x0a,0x8010,false);
        require(repeated.palette==first.palette,"identical palette interpretation rebuilt colors per texture");
    }
    require(cache.work().entries==256 && cache.work().programs==1 && cache.work().hits==64,
        "shared palette converted entries more than once");
    for(unsigned format:{0u,1u,2u,0x0au})
        for(unsigned texa:{0u,0x8010u,0xff80u})for(bool aem:{false,true}) {
            const auto mapped=cache.acquire(colors,format,texa,aem);
            const auto bytes=packed(0x14,17,9);
            const auto source=registry.upload({1},{17,9,0x14},bytes);
            const program::Pixels pixels(*source,15,7);
            const auto expected=image::decode(*source,colors.get(),
                std::uint64_t(texa&255u)|(std::uint64_t(texa>>8)<<32),aem,15,7,format);
            require(bool(expected) && pixels.expand(mapped,15,7)==*expected,
                "shared palette changed bank, TEXA, AEM or packed source pixels");
        }
    const auto raw=cache.acquire(colors,0,0,false);
    require(cache.acquire(colors,1,0xffff,true).palette==raw.palette,
        "irrelevant raw-palette TEXA or compatible format rebuilt colors");
    require(cache.acquire(colors,2,0x8010,false).palette!=cache.acquire(colors,2,0x8011,false).palette,
        "distinct CT16 alpha interpretation reused colors");
    std::weak_ptr<const image::Palette> publication=colors;
    const auto entries=colors->entries;
    const auto valid=colors->valid;
    const auto retained=cache.acquire(colors,2,0x8010,false);
    colors.reset();
    require(publication.expired(),"palette program pinned a retired logical CLUT publication");
    colors=registry.intern_palette(entries,valid);
    require(cache.acquire(colors,2,0x8010,false).palette==retained.palette,
        "republished interned contents lost their converted palette program");
    cache.clear();
    require(retained.palette->rgba[0]==program::expand16(entries[0],16,128,false),
        "cache reset rewrote an already published palette mapping");

    image::Registry other_registry;
    auto other=palette(other_registry,33,2);
    const auto original=cache.acquire(colors,2,0x8010,false);
    const auto different=cache.acquire(other,2,0x8010,false);
    require(original.palette!=different.palette && original.palette->rgba!=different.palette->rgba,
        "different immutable owners with local identity numbers aliased a palette");
    auto direct=std::make_shared<image::Palette>();
    direct->entries=entries;direct->valid=valid;
    std::weak_ptr<const image::Palette> uninterned=direct;
    const auto direct_mapping=cache.acquire(direct,2,0x8010,false);
    direct.reset();
    require(uninterned.expired(),"direct caller palette gained a hidden publication owner");
    for(unsigned revision=0;revision<1024;++revision)
        cache.acquire(palette(registry,revision,2),2,0x8010,false);
    require(cache.work().retained_bytes+sizeof(cache)<=(256u<<10),
        "palette retention exceeded its finite host byte budget");
    require(original.palette->rgba[0]==program::expand16(entries[0],16,128,false) &&
            direct_mapping.palette->rgba==original.palette->rgba,
        "palette eviction destroyed the colors of a live material");

    // A failed cold conversion may not evict an admitted interpretation.
    const auto resident=cache.acquire(colors,0,0,false);
    bool threw=false;
    {
        allocation_probe::Scope probe(1);
        try {cache.acquire(colors,2,0xff01,true);}
        catch(const std::bad_alloc &) {threw=true;}
    }
    require(threw && allocation_probe::failed,"palette failure injection did not reach cold allocation");
    require(cache.acquire(colors,0,0,false).palette==resident.palette,
        "failed palette admission replaced a resident program");
    const auto retried=cache.acquire(colors,2,0xff01,true);
    require(retried.palette->rgba[0]==program::expand16(entries[0],1,255,true),
        "palette allocation retry published incomplete colors");
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="formats"){formats();direct_crop_proofs();}
    else if(test=="atlas")atlas();
    else if(test=="lifetime")lifetime();
    else if(test=="allocation-retry")allocation_retry();
    else if(test=="palette-programs")palette_programs();
    else if(test=="palette-coverage")palette_coverage();
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}
