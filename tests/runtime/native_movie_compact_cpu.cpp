#include "at1_fmv_hooks.hpp"
#include "ps2/generated.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t frame_count(){return 1;}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128 &){std::abort();}
void slow_st128(unsigned,const Reg128 &){std::abort();}
}
using namespace ps2;
namespace movie=ps2::renderer::at1_fmv;
static bool decorate;
namespace ps2::renderer::at1_fmv {
const subtitles::Movie *active_subtitles(unsigned record,unsigned picture,unsigned rate) noexcept {
    if(!decorate)return nullptr;
    assert(record==35 && picture!=subtitles::no_picture);
    static const auto movie=[&] {
        subtitles::Movie track{};
        track.record=record;track.rate=rate;track.frames=picture+1;track.width=640;track.height=448;
        subtitles::Patch patch{};
        patch.first=picture;patch.end=picture+1;patch.x=5;patch.y=7;patch.w=patch.h=1;
        static constexpr std::array<std::uint8_t,2> texel{0,255};patch.la=texel;
        patch.opacity=std::span(texel).last(1);track.patches.push_back(std::move(patch));
        return track;
    }();
    return &movie;
}
}
namespace {
struct Frame {
    unsigned width,height,view_width,view_height;
    std::vector<std::uint32_t> words;
};
std::vector<Frame> queued;
unsigned current_width,current_height;
void retire(Cpu &,std::uint64_t id){assert(id==movie::image_descriptor);}
bool full(Cpu &,unsigned,const at1_tim2_transfer::Upload &value) {
    assert(value.valid());
    std::vector<std::uint32_t> words(value.pixels.size()/sizeof(std::uint32_t));
    std::memcpy(words.data(),value.pixels.data(),value.pixels.size());
    queued.push_back({value.width,value.height,value.width,value.height,std::move(words)});
    return true;
}
bool compact(Cpu &,unsigned,movie::native::CompactPixels &&payload) {
    assert(payload.valid());
    assert(payload.width==current_width && payload.height==current_height);
    queued.push_back({payload.width,payload.height,payload.layout.width,payload.layout.height,std::move(payload.words)});
    return true;
}
constexpr unsigned loop=0x1e10000,object=loop+208,decoded=0x1400000,display=0xade9c0;
std::vector<Frame> publish(bool small,unsigned width,unsigned source_height,unsigned upload_height,unsigned clip,
                           bool captions,unsigned count) {
    decorate=captions;movie::native::image={};queued.clear();
    movie::native::submit_pixels.store(small?compact:nullptr);
    at1_tim2_transfer::submit.store(full);
    current_width=width;current_height=std::min(upload_height,clip);
    st32(loop+32,decoded);st32(loop+192,0x14d034);st32(0x592ac0,captions?35:0);
    st32(object+88,24000);st32(object+112,9000);st16(display+54,clip);
    for(unsigned i=0;i<width*source_height;++i)st32(decoded+i*4,0x80123456u^(i*0x10307u));
    Cpu c{};set32(c.r[30],loop);set32(c.r[19],object);set32(c.r[20],display);
    set32(c.r[22],width);set32(c.r[18],source_height);set32(c.r[21],upload_height);
    for(unsigned n=0;n<count;++n) {
        st32(decoded+n*4,0x80203040u^n);
        movie::initialize_native_descriptor(c);
        movie::begin_native(c);
    }
    assert(queued.size()==count);return std::exchange(queued,{});
}
void failed_publication() {
    movie::native::image={};queued.clear();decorate=false;
    const auto source=scene_source::ImageSource{movie::image_descriptor,0,0};
    at1_tim2_transfer::invalidate(movie::image_descriptor);
    movie::native::submit_pixels.store(+[](Cpu &,unsigned,movie::native::CompactPixels &&payload) {
        assert(payload.valid());return false;
    });
    Cpu c{};set32(c.r[30],loop);set32(c.r[19],object);set32(c.r[20],display);
    set32(c.r[22],640);set32(c.r[18],448);set32(c.r[21],448);
    st32(loop+32,decoded);st16(display+54,448);st32(loop+192,0);
    const auto attempt=[&] {
        movie::initialize_native_descriptor(c);
        const auto tex0=ld64(movie::image_descriptor+32);
        bool failed=false;
        try {movie::begin_native(c);}catch(const std::runtime_error &) {failed=true;}
        assert(failed && queued.empty() && ld64(movie::image_descriptor+32)==tex0);
    };
    attempt();assert(!at1_tim2_transfer::published(source));
    current_width=640;current_height=448;
    movie::native::submit_pixels.store(compact);
    movie::begin_native(c);
    assert(at1_tim2_transfer::published(source) && queued.size()==1);
    queued.clear();
    movie::native::submit_pixels.store(+[](Cpu &,unsigned,movie::native::CompactPixels &&payload) {
        assert(payload.valid());return false;
    });
    attempt();assert(at1_tim2_transfer::published(source));
}
std::size_t retained(const std::vector<Frame> &frames) {
    std::size_t bytes=0;for(auto const& f:frames)bytes+=f.words.capacity()*4;return bytes;
}
}
int main(int argc,char **argv){
    assert(argc==2);std::ifstream input(argv[1],std::ios::binary);
    input.seekg(0x1000);input.read(reinterpret_cast<char *>(g_ram+0x100000),9938616);
    assert(input);at1_tim2_transfer::retire.store(retire);
    for(unsigned width:{16u,160u,320u,640u,1024u})for(unsigned sh:{224u,448u})
        for(unsigned uh:{sh/2,sh})for(unsigned clip:{sh/2,sh}) {
            if(width==1024 && sh!=448)continue;
            const auto captions=width==640 && sh==448 && uh==448 && clip==448;
            auto a=publish(false,width,sh,uh,clip,captions,3);
            auto b=publish(true,width,sh,uh,clip,captions,3);
            for(unsigned i=0;i<a.size();++i) {
                movie::native::expand_compact_pixels(b[i].words,b[i].width,b[i].height,b[i].view_width,b[i].view_height);
                assert(a[i].words==b[i].words);
            }
        }
    auto uncaptioned=publish(false,640,448,448,448,false,1);
    auto captioned=publish(false,640,448,448,448,true,1);
    assert(uncaptioned[0].words!=captioned[0].words);
    auto old=publish(false,640,448,448,448,true,31);
    auto now=publish(true,640,448,448,448,true,31);
    std::cout<<"movie queued 31: "<<retained(old)<<" -> "<<retained(now)<<" B\n";
    assert(retained(old)==31u*1024*512*4 && retained(now)==31u*640*448*4);
    for(unsigned i=0;i<31;++i) {
        movie::native::expand_compact_pixels(now[i].words,now[i].width,now[i].height,now[i].view_width,now[i].view_height);
        assert(old[i].words==now[i].words);
    }
    failed_publication();
    movie::native::CompactPixels bad{{{movie::image_descriptor,0,0},1024,512,0,{}},640,448,{}};
    assert(!bad.valid());
    bad.words.resize(640*448);assert(bad.valid());
    bad.layout.source.object+=320;assert(!bad.valid());
    std::cout<<"PASS compact movie publication: exact visible, alpha, subtitle, edge padding, clipped and queued frames\n";
}
