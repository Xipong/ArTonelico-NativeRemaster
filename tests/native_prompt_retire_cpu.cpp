// Verbatim production write cases, vertex/kick and native retirement below.
// Raster callback records legacy draws; no actual framebuffer/GPU in this gate.
#include "gs/gs.hpp"
#include "at1_native_ui.hpp"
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
namespace trace { bool g_any=false;bool draw(const State &,int){return true;} }
namespace raster { void draw(const State &,const Vertex*,int){++legacy_draws;} }
#include "native_prompt_retire.inc"
std::uint64_t g_native_ui_accepted=0,g_native_ui_refused=0;
namespace external { bool selected(){return false;} }
namespace gif { bool native_ui_render_ready(){return true;} }
namespace gpu {
bool accepted=true;unsigned calls=0;State before{};
bool draw_native_ui(const State &s,const at1::native_ui::Canvas&,const char ** = nullptr){
    ++calls;if(std::memcmp(&s,&before,sizeof s))throw std::runtime_error("retirement before GPU acceptance");return accepted;
}
}
#define PS2_GPU
#include "native_prompt_render.inc"
#undef PS2_GPU
}
namespace ps2::gif {
#include "native_prompt_gif.inc"
}
int main(){try{
    using namespace ps2::gs;unsigned checks=0;auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("retire "+std::to_string(checks));};
    std::mt19937 random(5581);
    for(unsigned n=1;n<=352;++n) for(unsigned count=0;count<4;++count){
        State initial;auto *bytes=reinterpret_cast<unsigned char*>(&initial);
        for(unsigned i=0;i<sizeof initial;++i)bytes[i]=std::uint8_t(random());
        initial.count=count;
        std::array<std::uint64_t,128> initial_writes;for(auto &v:initial_writes)v=random();
        auto reset=[&]{g_state=initial;std::copy(initial_writes.begin(),initial_writes.end(),g_writes);g_primitives=934;g_setup_generation=511;legacy_draws=0;};
        at1::native_ui::Canvas c;c.sprite_state=true;
        c.sprite_tail={111,222,333,444,unsigned(random()),n,unsigned(1+random()%128)};const auto &t=c.sprite_tail;
        auto xyz=[&](unsigned x,unsigned y){return std::uint64_t(x+1728*16)|(std::uint64_t(y+1824*16)<<16)|(std::uint64_t(t.depth)<<32);};
        reset();
        std::vector<std::uint64_t> packet{n|(1ull<<15)|(1ull<<58)|(4ull<<60),0x5510};
        for(unsigned i=0;i<n;++i){packet.push_back(0x146);packet.push_back(0xffffffu|(std::uint64_t(t.opacity)<<24));
            packet.push_back(xyz(i==n-1?t.x0:i,i==n-1?t.y0:i));packet.push_back(xyz(i==n-1?t.x1:i+1,i==n-1?t.y1:i+2));}
        ps2::gif::Path path;ps2::gif::Sink sink;
        ps2::gif::walk(path,reinterpret_cast<const std::uint8_t*>(packet.data()),unsigned(packet.size()/2),sink);
        check(!path.active);
        State expected=g_state;std::array<std::uint64_t,128>writes;std::copy_n(g_writes,128,writes.begin());
        check(legacy_draws==n);auto primitives=g_primitives,gen=std::uint64_t(g_setup_generation);
        reset();retire_native_sprite(c);
        check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);
        check(legacy_draws==0); // state retirement never rasterizes a second copy
    }
    // Negative witness: PRE in the old REGLIST tag really is ignored.
    g_state={};g_state.prim=0x156;
    std::uint64_t old[]{1|(1ull<<15)|(1ull<<46)|(0x146ull<<47)|(1ull<<58)|(3ull<<60),0x551,0x80ffffff,0,16,0};
    ps2::gif::Path old_path;ps2::gif::Sink old_sink;
    ps2::gif::walk(old_path,reinterpret_cast<const std::uint8_t*>(old),3,old_sink);
    check(g_state.prim==0x156);
    check(native_sprite_ready());g_gsseq="1";check(!native_sprite_ready());g_gsseq=nullptr;trace::g_any=true;check(!native_sprite_ready());
    trace::g_any=false;
    at1::native_ui::Canvas canvas;canvas.sprite_state=true;canvas.sprite_tail={0,0,16,16,123,2,64};
    g_state={};g_state.prim=0x156;g_state.count=2;gpu::before=g_state;
    gpu::accepted=false;auto original_state=g_state;
    check(!render_native_ui(canvas));check(!std::memcmp(&original_state,&g_state,sizeof g_state));
    gpu::accepted=true;check(render_native_ui(canvas));check(g_state.prim==0x146&&g_state.count==0&&g_state.q==1.0f);
    gpu::before=g_state;const auto calls=gpu::calls;trace::g_any=true;
    check(!render_native_ui(canvas)&&gpu::calls==calls);trace::g_any=false;g_gsseq="1";
    check(!render_native_ui(canvas)&&gpu::calls==calls);g_gsseq=nullptr;
    std::cout<<"{\"checks\":"<<checks<<",\"state_bytes\":"<<sizeof(State)<<",\"gpu_executed\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
