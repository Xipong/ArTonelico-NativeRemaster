#include "at1_qmap_atlas.hpp"
#include "at1_field_pointer.hpp"
#include <cassert>
#include <cstdio>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char *) {std::abort();}
bool preempt(Cpu &) {std::abort();}
std::uint8_t slow_ld8(unsigned){std::abort();}
std::uint16_t slow_ld16(unsigned){std::abort();}
std::uint32_t slow_ld32(unsigned){std::abort();}
std::uint64_t slow_ld64(unsigned){std::abort();}
void slow_ld128(unsigned,Reg128 &){std::abort();}
void slow_st8(unsigned,std::uint8_t){std::abort();}
void slow_st16(unsigned,std::uint16_t){std::abort();}
void slow_st32(unsigned,std::uint32_t){std::abort();}
void slow_st64(unsigned,std::uint64_t){std::abort();}
void slow_st128(unsigned,const Reg128 &){std::abort();}
}
using namespace ps2;
int main(){
    constexpr unsigned address=0x130000, source=0x140000, slot=0x150000;
    const scene_source::Matrix I{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const scene_source::Matrix P{{{2,0,0,0},{0,3,0,0},{2048,2048,0,1},{0,0,4096,0}}};
    auto O=I; O[3][0]=4;
    std::memcpy(PS2_RAM+address+16,O.data(),64);
    std::memcpy(PS2_RAM+address+80,I.data(),64);
    std::memcpy(PS2_RAM+address+144,P.data(),64);
    st32(slot+1344,address);
    field_camera::current_epoch();
    field_camera::cameras[0]={address,source,{.identity=(std::uint64_t(address)<<32)|source,.generation=1,.sample=22,.view=I,.projection=P}};
    Cpu c{};set32(c.r[16],slot);
    at1_qmap_atlas::prepare_field_world_camera(c);
    const auto *cam=field_camera::world_matrix(address);
    assert(cam && !std::memcmp(cam->data(),P.data(),64) && c.budget==-65);
    assert(std::memcmp(cam->data(),PS2_RAM+address+208,64)!=0);
    using namespace at1_field_pointer;
    constexpr unsigned stack=0x160000;
    set32(c.r[29],stack);
    st32(stack+32,draw_done_pc);
    st32(camera_slot,address);
    const auto ram=Ram{PS2_RAM,kRamSize};
    Image raw{}, qualified{};
    assert(camera_capture(c,ram,raw) && camera_capture(c,ram,qualified,cam));
    assert(raw.camera==address && raw.matrix==qualified.matrix);

    st32(address+208,0);
    assert(field_camera::world_matrix(address)==cam);
    st32(address+960,0);
    assert(!field_camera::world_matrix(address));
    field_camera::cameras[0].camera.sample++;
    std::memcpy(PS2_RAM+address+960,P.data(),64);
    assert(!field_camera::world_matrix(address));
    at1_qmap_atlas::prepare_field_world_camera(c);
    assert(field_camera::world_matrix(address)==cam);
    g_watch_on=true;assert(!field_camera::world_matrix(address));g_watch_on=false;
    field_camera::cut(source);assert(!field_camera::world_matrix(address));
    puts("typed world matrix matches original composer; per-object basis, stale sample, watcher and cut guards pass");
}
