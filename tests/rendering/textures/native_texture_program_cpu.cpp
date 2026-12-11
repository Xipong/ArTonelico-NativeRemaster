#include "native_texture_opacity.hpp"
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
    std::array<std::uint32_t,512> entries{};
    for(unsigned i=0;i<entries.size();++i)
        entries[i]=format==2 || format==0x0a ? (i*0x8111u+salt)&65535u :
            ((i*13u+salt)&255u)<<24|((i*0x10203u+salt)&0xffffffu);
    std::bitset<512> valid;valid.set();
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
                    const unsigned first=image::bits_per_sample(format)==4 ? 496 : 256;
                    const auto map=program::mapping(colors.get(),clut,first,texa,aem);
                    const auto expected=image::decode(*input,colors.get(),
                        std::uint64_t(texa&255u)|(std::uint64_t(texa>>8)<<32),aem,width,height,clut,first);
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

static void atlas() {
    image::Registry registry;
    program::Cache cache;
    auto support=std::make_shared<hw::TextureSupportCache>();
    constexpr unsigned width=17,height=13;
    const auto source=registry.upload({1},{width,height,0x13},packed(0x13,width,height));
    const auto pixels=cache.acquire(*source,width-2,height-1);
    std::array<std::uint32_t,512> colors{};
    for(unsigned i=0;i<colors.size();++i)colors[i]=(i%7 ? 128u : 0u)<<24|i;
    std::bitset<512> valid;valid.set();
    std::vector<hw::AtlasOpacity> retained;
    for(unsigned revision=0;revision<4;++revision) {
        // First three publications alter only RGB. The last changes coverage.
        for(auto &color:colors)color^=0x40;
        if(revision==3)colors[0]|=0x80000000u;
        const auto clut=registry.intern_palette(colors,valid);
        const auto mapping=program::mapping(clut.get(),0,0,0,false);
        const auto decoded=image::decode(*source,clut.get(),0,false,width-2,height-1);
        hw::AtlasOpacity oracle,candidate;
        const auto alpha=oracle.analyze(*decoded,width-2,height-1);
        candidate.bind(pixels,mapping,pixels->classify(mapping).alpha,support);
        require(alpha==pixels->classify(mapping).alpha,"atlas admission alpha differs");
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
    const auto mapping=program::mapping(colors.get(),2,0,0x8010,false);
    const auto expected=image::decode(*input,colors.get(),0x8000000010ull,false,15,7,2,0);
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

    // Sparse palettes reject only referenced indices, while an out-of-range
    // bank stays invalid even when the visible pixels use its first entry.
    const std::array<std::uint8_t,4> zero{};
    const auto sparse=registry.upload({2},{2,2,0x13},zero);
    const auto p=cache.acquire(*sparse,2,2);
    std::array<std::uint32_t,512> entries{};entries[0]=0x80112233;
    std::bitset<512> valid;valid.set(0);
    const auto partial=registry.intern_palette(entries,valid);
    require(p->classify(program::mapping(partial.get(),0,0,0,false)).alpha==
        hw::pc_material::AlphaRange::constant(128),"unused missing colors rejected a valid crop");
    for(unsigned offset:{1u,511u}) {
        bool rejected=false;
        try {p->classify(program::mapping(partial.get(),0,offset,0,false));}
        catch(const std::runtime_error &) {rejected=true;}
        require(rejected,"missing color or incomplete bank was admitted");
    }
}

static void allocation_retry() {
    image::Registry registry;
    constexpr unsigned width=15,height=12;
    const auto source=registry.upload({1},{17,13,0x13},packed(0x13,17,13));
    const auto colors=palette(registry,0,0);
    const auto mapping=program::mapping(colors.get(),0,0,0,false);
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
            try {candidate.range(0,0,width-1,height-1);}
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

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="formats")formats();
    else if(test=="atlas")atlas();
    else if(test=="lifetime")lifetime();
    else if(test=="allocation-retry")allocation_retry();
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}
