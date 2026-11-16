// Verbatim production write cases, vertex/kick and native retirement below.
// Raster callback records legacy draws; no actual framebuffer/GPU in this gate.
#include "gs/gs.hpp"
#include "at1_native_ui.hpp"
#include "at1_native_packets.hpp"
#include "gs/gpu/at1_native_ui_bridge.hpp"
#include <array>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
namespace ps2::gs {
State g_state{}; std::uint64_t g_writes[128]{},g_primitives{};
std::uint32_t g_setup_generation{};
const char *g_gsseq=nullptr;
unsigned legacy_draws=0;
bool cpu_raster(){return true;}
unsigned palette_reads=0;
std::uint32_t read_pixel(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t){++palette_reads;return 0;}
namespace trace { unsigned g_frame=0,g_number=0;bool traced(unsigned){return false;} bool g_any=false;bool draw(const State &,int){return true;} }
namespace raster { void draw(const State &,const Vertex*,int){++legacy_draws;} }
#include "native_caption_retire.inc"
std::uint64_t g_native_ui_accepted=0,g_native_ui_refused=0;
namespace external { bool selected(){return false;} }
namespace gif { bool native_ui_render_ready(){return true;} bool native_packet_render_ready(){return true;} }
namespace gpu {
bool accepted=true;unsigned calls=0;State before{};
std::vector<State> ordered_before;unsigned ordered_index=0;
bool draw_native_ui(const State &s,const at1::native_ui::Canvas&){
    ++calls;const auto &expected=ordered_before.empty()?before:ordered_before.at(ordered_index++);if(std::memcmp(&s,&expected,sizeof s))throw std::runtime_error("retirement before GPU acceptance");return accepted;
}
}
#define PS2_GPU
#include "native_caption_render.inc"
#undef PS2_GPU
}
namespace ps2::gif {
#include "native_caption_gif.inc"
}
int main(){try{
    using namespace ps2::gs;unsigned checks=0;auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("caption retire "+std::to_string(checks));};
    std::mt19937 random(114704);
    auto xyz=[](unsigned x,unsigned y,unsigned z){return std::uint64_t(x)|(std::uint64_t(y)<<16)|(std::uint64_t(z)<<32);};
    at1::native_ui::Canvas c;c.x=10;c.y=20;c.width=50;c.height=20;c.rgba.resize(1000,0x80ffffff);c.textured_state=true;
    for(unsigned n=0;n<1024;++n){
        State initial;auto *bytes=reinterpret_cast<unsigned char*>(&initial);
        for(unsigned i=0;i<sizeof initial;++i)bytes[i]=std::uint8_t(random());
        initial.count=n%4;
        std::array<std::uint64_t,128> initial_writes;for(auto &v:initial_writes)v=random();
        auto reset=[&]{g_state=initial;std::copy(initial_writes.begin(),initial_writes.end(),g_writes);g_primitives=934;g_setup_generation=511;legacy_draws=palette_reads=0;};
        auto &t=c.texture_tail;
        t.tex0=(std::uint64_t(random())<<32|random())&((1ull<<61)-1);
        t.rgbaq=std::uint64_t(random())<<32|((1+random()%128)<<24)|(random()&0xffffffu);
        t.uv0=random()&0x3fff3fffu;t.uv1=random()&0x3fff3fffu;
        const auto depth=random();t.xyz0=xyz(1728*16+1,1824*16+2,depth);t.xyz1=xyz(1728*16+801,1824*16+322,depth);
        check(at1::native_ui::valid(c));reset();
        std::uint64_t packet[]{1ull|(1ull<<15)|(1ull<<58)|(8ull<<60),0xf5353160,
            0x156,t.tex0,t.rgbaq,t.uv0,t.xyz0,t.uv1,t.xyz1,random()};
        ps2::gif::Path path;ps2::gif::Sink sink;
        ps2::gif::walk(path,reinterpret_cast<const std::uint8_t*>(packet),5,sink);
        check(!path.active);State expected=g_state;std::array<std::uint64_t,128>writes;std::copy_n(g_writes,128,writes.begin());
        check(legacy_draws==1&&palette_reads==0);auto primitives=g_primitives,gen=std::uint64_t(g_setup_generation);
        reset();retire_native_texture(c);
        check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);
        check(legacy_draws==0&&palette_reads==0);
        // Actual DMA-side registry + actual GIF walker + actual GPU consumer
        // and GS retirement, with controlled raster acceptance only.
        at1::native_packets::reset();at1::native_packets::Message message;
        auto bytes80=std::span<const std::uint8_t,80>(reinterpret_cast<const std::uint8_t*>(packet),80);
        check(at1::native_packets::stage(0,bytes80,c));check(at1::native_packets::seal(0,bytes80,message));
        reset();gpu::before=initial;gpu::before.q=1.0f;gpu::accepted=true;
        at1::native_ui::packet_consumer::consume.store(consume_native_packet);
        ps2::gif::Path native_path;ps2::gif::NativeSink native_sink;native_sink.path=3;native_sink.native_batch=message.packet.data();native_sink.native_claims=std::span(message.claims).first(message.claim_count);
        ps2::gif::walk(native_path,message.packet.data(),5,native_sink);
        check(!native_path.active && native_path.loop==1 && native_path.reg==0);
        check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);
        check(legacy_draws==0&&palette_reads==0);
        at1::native_ui::Canvas stale;check(!at1::native_packets::take(message.claims[0].token,std::span<const std::uint8_t,80>(message.packet.data(),80),stale));
        // Three true native retirements within one uninterrupted actual GIF
        // walk, each seeing the original predecessor's full GS state.
        std::array<std::uint8_t,240> batch{};
        for(unsigned i=0;i<3;++i)std::copy(bytes80.begin(),bytes80.end(),batch.begin()+i*80);
        reset();gpu::ordered_before.clear();gpu::ordered_index=0;ps2::gif::Path original_multi;ps2::gif::Sink original_sink;
        for(unsigned i=0;i<3;++i){auto before=g_state;before.q=1.0f;gpu::ordered_before.push_back(before);
            ps2::gif::walk(original_multi,batch.data()+i*80,5,original_sink);}
        expected=g_state;std::copy_n(g_writes,128,writes.begin());primitives=g_primitives;gen=g_setup_generation;
        check(legacy_draws==3);at1::native_packets::reset();
        for(unsigned i=0;i<3;++i)check(at1::native_packets::stage(i*80,bytes80,c));
        check(at1::native_packets::seal(0,batch,message));check(message.claim_count==3);
        reset();ps2::gif::Path native_multi;native_sink.native_batch=message.packet.data();native_sink.native_claims=std::span(message.claims).first(message.claim_count);
        ps2::gif::walk(native_multi,message.packet.data(),15,native_sink);
        check(gpu::ordered_index==3);check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);check(legacy_draws==0&&palette_reads==0);
        gpu::ordered_before.clear();

    }
    auto good=c;
    auto reject=[&](auto mutate){auto bad=good;mutate(bad);check(!at1::native_ui::valid(bad));};
    reject([](auto &v){v.sprite_state=true;});reject([](auto &v){v.glyph_mode=true;});
    for(unsigned cld=1;cld<8;++cld)reject([&](auto &v){v.texture_tail.tex0|=std::uint64_t(cld)<<61;});
    reject([](auto &v){v.texture_tail.rgbaq&=~0xff000000ull;});
    reject([](auto &v){v.texture_tail.rgbaq|=0xff000000ull;});
    reject([](auto &v){v.texture_tail.uv0|=1ull<<63;});reject([](auto &v){v.texture_tail.uv1|=1ull<<14;});
    reject([](auto &v){v.texture_tail.xyz1=v.texture_tail.xyz0;});
    reject([](auto &v){v.texture_tail.xyz1^=1ull<<32;});
    g_state={};g_state.prmodecont=1;auto &ctx=g_state.ctx[0];ctx.alpha=0x44;ctx.zbuf=1ull<<32;
    ctx.frame=10ull<<16;ctx.xyoffset=1728*16ull|(1824*16ull<<32);ctx.scissor=639ull<<16|447ull<<48;ctx.tex0=c.texture_tail.tex0;
    gpu::native_ui_bridge::Target target;check(gpu::native_ui_bridge::admit(g_state,c,target));
    auto safe=g_state;
    auto reject_state=[&](auto mutate){auto bad=safe;mutate(bad);check(!gpu::native_ui_bridge::admit(bad,c,target));};
    reject_state([](auto &s){s.ctx[0].tex0^=1;});reject_state([](auto &s){s.ctx[0].alpha=0;});
    reject_state([](auto &s){s.pabe=1;});reject_state([](auto &s){s.ctx[0].fba=1;});
    reject_state([](auto &s){s.ctx[0].test=1;});reject_state([](auto &s){s.ctx[0].test=0x4000;});
    reject_state([](auto &s){s.ctx[0].zbuf=0;});reject_state([](auto &s){s.ctx[0].test=1<<16;});
    g_state=safe;gpu::before=g_state;gpu::accepted=false;auto original_state=g_state;
    check(!render_native_ui(c));check(!std::memcmp(&original_state,&g_state,sizeof g_state));
    gpu::accepted=true;check(render_native_ui(c));check(g_state.prim==0x156&&g_state.count==0&&g_state.q==1.0f);
    gpu::before=g_state;const auto calls=gpu::calls;trace::g_any=true;
    check(!render_native_ui(c)&&gpu::calls==calls);trace::g_any=false;g_gsseq="1";
    check(!render_native_ui(c)&&gpu::calls==calls);g_gsseq=nullptr;
    std::cout<<"{\"checks\":"<<checks<<",\"state_bytes\":"<<sizeof(State)<<",\"gpu_executed\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
