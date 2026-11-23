#include "at1/hse_source.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

namespace src = at1::hse_source;
using Bytes = std::vector<std::uint8_t>;
static Bytes read(const char *file) {
    std::ifstream input(file,std::ios::binary);
    assert(input);
    return {std::istreambuf_iterator<char>(input),{}};
}

int main(int count,char **args) {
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
        std::vector<src::Pixel> rgba(image->indices.size());
        assert(src::expand(*image,{0,255,127},rgba));
        for (unsigned k=0;k<rgba.size();++k) {
            const unsigned at=20+2*raw[544+k];
            const unsigned c=raw[at]|(unsigned(raw[at+1])<<8);
            const auto chan=[](unsigned a) { return std::uint8_t((a&31)*8+(a&31)/4); };
            const std::uint8_t a=c>=32768?127:c?255:0;
            assert((rgba[k]==src::Pixel{chan(c),chan(c>>5),chan(c>>10),a}));
        }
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
