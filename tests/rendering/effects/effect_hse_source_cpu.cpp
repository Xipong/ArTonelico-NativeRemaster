#include "at1/hse_source.hpp"
#include "native_image_resources.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

namespace src = at1::hse_source;
namespace native_image = ps2::renderer::gpu::hw::native_image;
using Bytes = std::vector<std::uint8_t>;
static Bytes read(const char *file) {
    std::ifstream input(file,std::ios::binary);
    assert(input);
    return {std::istreambuf_iterator<char>(input),{}};
}

static void matches_native_clut(const src::IndexedImage &atlas) {
    auto pixels=std::make_shared<native_image::ImagePixels>();
    pixels->samples.assign(atlas.indices.begin(),atlas.indices.end());
    const native_image::Image image{
        .width=atlas.width, .height=atlas.height, .format=0x13,
        .pixels=std::move(pixels),
    };
    native_image::Palette palette;
    std::ranges::copy(atlas.palette,palette.entries.begin());
    palette.valid.set();
    constexpr src::Opacity opacity{0,255,127};
    constexpr auto texa=std::uint64_t(opacity.unflagged)|(std::uint64_t(opacity.flagged)<<32);
    const auto expected=native_image::decode(image,&palette,texa,true,atlas.width,atlas.height,0x02);
    assert(expected);
    std::vector<src::Pixel> actual(atlas.indices.size());
    assert(src::expand(atlas,opacity,actual));
    for (std::size_t i=0;i<actual.size();++i) {
        const auto color=(*expected)[i];
        const src::Pixel rgba{std::uint8_t(color),std::uint8_t(color>>8),
                             std::uint8_t(color>>16),std::uint8_t(color>>24)};
        assert(actual[i]==rgba);
    }
}

static void palette_encoding() {
    src::IndexedImage source;
    source.indices.resize(source.width*source.height);
    for (unsigned i=0;i<source.palette.size();++i)
        source.palette[i]=(i&31)|(((i*7)&31)<<5)|(((i*13)&31)<<10)|((i&32)?0x8000:0);
    source.palette[0]=0;
    source.palette[1]=0x8000;
    source.palette[2]=0xffff;
    for (unsigned i=0;i<source.indices.size();++i) source.indices[i]=i%256;
    matches_native_clut(source);
    const auto original=source;
    std::vector<src::Pixel> straight(source.indices.size()), premultiplied(straight.size());
    // Every 5-bit channel and every material alpha, including flagged black.
    // Compare against the previous straight expansion + upload conversion.
    for (unsigned alpha=0;alpha<256;++alpha) {
        const src::Opacity opacity{static_cast<std::uint8_t>(alpha),
            static_cast<std::uint8_t>(alpha+85),static_cast<std::uint8_t>(alpha+171)};
        assert(src::expand(source,opacity,straight));
        assert(src::expand(source,opacity,premultiplied,src::AlphaEncoding::premultiplied));
        for (unsigned i=0;i<straight.size();++i) {
            auto expected=straight[i];
            for (unsigned c=0;c<3;++c) expected[c]=(unsigned(expected[c])*expected[3]+127)/255;
            assert(premultiplied[i]==expected);
        }
        assert(straight[0][3]==opacity.zero && straight[1][3]==opacity.flagged);
    }
    assert(source.palette==original.palette && source.indices==original.indices);
    const auto sentinel=premultiplied;
    assert(!src::expand(source,{0,0,0},premultiplied,static_cast<src::AlphaEncoding>(255)));
    assert(premultiplied==sentinel);
    assert(!src::expand(source,{0,0,0},std::span(premultiplied).first(1),src::AlphaEncoding::premultiplied));
    assert(premultiplied==sentinel);
    source.indices.pop_back();
    assert(!src::expand(source,{0,0,0},premultiplied,src::AlphaEncoding::premultiplied));
    assert(premultiplied==sentinel);
    std::cout<<"TIM8: palette premultiplication matches straight expansion + upload for all channel/alpha values\n";
}

int main(int count,char **args) {
    palette_encoding();
    if (count==1) return 0;
    assert(count==7);
    const auto init=read(args[1]), special=read(args[2]), slots_file=read(args[3]);
    assert(slots_file.size()==64);
    std::array<std::int16_t,32> slots{};
    for (unsigned i=0;i<slots.size();++i)
        slots[i]=static_cast<std::int16_t>(slots_file[2*i]|(unsigned(slots_file[2*i+1])<<8));
    auto pose0=src::pose(init,19,slots), pose1=src::pose(init,22,slots), attack=src::pose(special,31,slots);
    assert(pose0 && pose1 && attack);
    assert(pose0->cel_count==23 && pose1->group==6 && pose0->parts.size()==19 && pose1->parts.size()==19);
    assert(attack->cel_count==32 && attack->group==17 && attack->duration==5 && attack->parts.size()==3);
    assert(pose0->parts[0].x==67 && pose1->parts[0].x==66 && pose1->parts[0].rotation==3894);
    const auto &p=attack->parts[0];
    const auto &last=attack->parts.back();
    assert(p.x==-30 && p.y==-74 && p.u==1 && p.v==1 && p.width==253 && p.height==199 && p.rotation==0);
    assert(p.x_scale==4096 && p.y_scale==4096 && last.x==286 && last.y==-3 && last.offset==p.offset+56);
    for (auto *pose: {&*pose0,&*pose1,&*attack}) {
        for (auto &part : pose->parts) {
            assert(part.u+part.width<=256 && part.v+part.height<=256);
            if (pose==&*attack) assert(part.image==3808);
            else assert(part.image==3805 || part.image==3806);
        }
    }
    for (int i=4;i<count;++i) {
        auto raw=read(args[i]);
        auto image=src::tim8(raw);
        assert(image && image->indices.size()==65536 && image->palette[0]==0);
        assert(std::equal(image->indices.begin(),image->indices.end(),raw.begin()+544));
        for (unsigned k=0;k<256;++k)
            assert(image->palette[k]==(raw[20+2*k]|(unsigned(raw[21+2*k])<<8)));
        matches_native_clut(*image);
        std::vector<src::Pixel> rgba(image->indices.size());
        auto probe=*image;
        probe.palette[1]=0x8000;
        probe.indices[0]=1;
        probe.indices[1]=0;
        assert(src::expand(probe,{9,255,73},rgba));
        assert((rgba[0]==src::Pixel{0,0,0,73} && rgba[1]==src::Pixel{0,0,0,9}));
        assert(!src::expand(probe,{0,0,0},std::span(rgba).first(1)));
        assert((rgba[0]==src::Pixel{0,0,0,73}));
        raw[16]^=1;
        assert(!src::tim8(raw));
    }
    auto broken=special;
    broken[p.offset+21]|=0xc0;
    broken[p.offset+22]|=0x07; // original source slot bits 14..18 now name unbound slot 31
    assert(!src::pose(broken,31,slots));
    broken=special; broken.pop_back();
    assert(!src::pose(broken,31,slots));
    assert(!src::pose(special,32,slots));
    std::cout<<"HSE: phase 0 cels 19/22 (19 parts each), phase 4 cel 31 (3 parts), original indexed TIM8 x3\n";
}
