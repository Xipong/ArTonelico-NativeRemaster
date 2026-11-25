// Real GIF walker + GS register/vertex owners versus the typed retirement.
#include "gs_retire_draw_fixture.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_native_ui.hpp"
#include "at1_hud_packets.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>

namespace ps2::gs {
State g_state{};
std::uint64_t g_writes[128]{},g_primitives{};
std::uint32_t g_setup_generation{};
const char *g_gsseq=nullptr;
unsigned palette_reads=0;
namespace trace {
unsigned g_frame=0,g_number=0;
bool traced(unsigned){return false;}
bool g_any=false;
void observe_draw(const State&,int){throw std::runtime_error("unexpected draw tracing");}
}
namespace gpu {void load_clut(std::uint64_t,std::uint64_t){++palette_reads;}}
#define PS2_GPU
#include "number_retirement.inc"
#undef PS2_GPU
}
namespace ps2::gif {
#include "number_gif.inc"
}

int main() try {
    using namespace ps2::gs;
    namespace n=at1::battle_numbers;
    unsigned checks=0;
    const auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("number retirement check "+std::to_string(checks));};
    std::mt19937 random(1163);
    for (unsigned test=0;test<1024;++test) {
        const unsigned alpha=(test&2)?96:128;
        State initial{};
        auto *bytes=reinterpret_cast<unsigned char *>(&initial);
        for (unsigned i=0;i<sizeof initial;++i) bytes[i]=std::uint8_t(random());
        initial.count=test%4;
        n::Draw draw;
        draw.run_count=test%2?2:3;
        std::vector<std::uint64_t> packet;
        for (unsigned run=0;run<draw.run_count;++run) {
            auto &r=draw.runs[run];r.numeric=draw.run_count==2?run==1:run!=1;
            r.count=r.numeric?1+random()%6:1;
            r.tex0=(std::uint64_t(random())<<32|random())&((1ull<<61)-1);
            r.tex0|=std::uint64_t(test&1)<<61;
            const auto rgba=(alpha<<24)|(random()&0xffffffu);
            r.rgbaq=r.numeric?std::uint64_t(std::int64_t(std::int32_t(rgba))):std::uint64_t(random())<<32|rgba;
            for(unsigned j=0;j<r.count;++j) {
                auto &s=r.sprites[j];
                s.uv0=random()&0x3fff3fffu;s.uv1=random()&0x3fff3fffu;
                s.xyz0=std::uint64_t(random())<<32|random();s.xyz1=std::uint64_t(random())<<32|random();
            }
            if(r.numeric) {
                packet.insert(packet.end(),{0x1000000000008001ull,0xe,0x44,0x42,
                    0x3400000000008001ull,0xf160,0x156,r.tex0,r.rgbaq,0xdeadbeef,
                    0x4400000000008000ull|r.count,0x5353});
                for(unsigned j=0;j<r.count;++j) {
                    const auto &s=r.sprites[j];packet.insert(packet.end(),{s.uv0,s.xyz0,s.uv1,s.xyz1});
                }
            } else {
                const auto &s=r.sprites[0];
                packet.insert(packet.end(),{0x8400000000008001ull,0xf5353160,0x156,r.tex0,r.rgbaq,
                    s.uv0,s.xyz0,s.uv1,s.xyz1,0xdeadbeef});
            }
        }
        const auto reset=[&]{g_state=initial;std::fill_n(g_writes,128,3);g_primitives=27;g_setup_generation=41;legacy_draws=palette_reads=0;};
        reset();ps2::gif::Path path;ps2::gif::Sink sink;
        ps2::gif::walk(path,reinterpret_cast<const std::uint8_t *>(packet.data()),unsigned(packet.size()/2),sink);
        check(!path.active);
        const auto expected=g_state;
        check((expected.rgbaq>>32)==(alpha==128?0xffffffffu:0u));
        std::array<std::uint64_t,128> expected_writes;std::copy_n(g_writes,128,expected_writes.begin());
        const auto primitives=g_primitives,setup=std::uint64_t(g_setup_generation);
        const auto palettes=palette_reads,draws=legacy_draws;
        check(draws>=2 && draws<=13);
        reset();retire_battle_numbers(draw);
        check(!std::memcmp(&g_state,&expected,sizeof expected));
        check(std::equal(expected_writes.begin(),expected_writes.end(),g_writes));
        check(g_primitives==primitives && g_setup_generation==setup);
        check(palette_reads==palettes && !legacy_draws);
        // A subsequent ordinary sprite sees exactly the same retained state,
        // including sign RGBAQ upper bits, UV tail, Q and vertex queue lanes.
        const auto following=[&]{write(0,0x156);write(3,0x100010);write(5,0x73106d10);write(3,0x200020);write(5,0x73206d20);};
        following();const auto after=g_state;
        g_state=expected;following();
        check(!std::memcmp(&g_state,&after,sizeof after));
    }
    std::cout<<"{\"checks\":"<<checks<<",\"cases\":1024,\"opaque_cases\":512,\"faded_cases\":512,\"game_launched\":false}\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
