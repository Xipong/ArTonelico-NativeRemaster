#include "at1_qmap_atlas.hpp"
#include "at1_field_pointer.hpp"
#include "at1_scene_lists.hpp"
#include <cassert>
#include <cstdio>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char *) {std::abort();}
bool floor_yield{};
bool preempt(Cpu &) {return std::exchange(floor_yield,false);}
void bad_entry(Cpu &,unsigned) {std::abort();}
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

    // Both retail callers execute the same pinned VF16..VF23 load block.
    // Check every CPU bit, including nonmatching argument layouts, ordinary
    // watch mode, scratch memory, and a publication with a stale +960.
    const auto compare_floor=[&](unsigned chart,unsigned model) {
        Cpu body{},candidate{};
        set32(body.r[16],model);set32(body.r[18],chart);
        for(unsigned i=0;i<32;++i)for(unsigned j=0;j<4;++j)
            body.vu0.vf[i].w[j]=0xea510000u+(i<<4)+j;
        body.r[15].d[1]=0xa533;body.budget=17;
        candidate=body;
        for(unsigned i=0;i<4;++i)ld128((model+16*i)&~15u,body.vu0.vf[16+i]);
        set32(body.r[15],chart+960);
        for(unsigned i=0;i<4;++i)ld128((body.r[15].w[0]+16*i)&~15u,body.vu0.vf[20+i]);
        field_camera::load_floor_basis(candidate);
        assert(!std::memcmp(&candidate,&body,sizeof body));
    };
    compare_floor(address,address+16);
    compare_floor(address,address+144);
    compare_floor(address+1,address+17);
    g_watch_on=true;compare_floor(address,address+16);g_watch_on=false;
    compare_floor(kScratchpadBase,kScratchpadBase+16);
    st32(address+960,0x80000000u);
    compare_floor(address,address+16);
    std::memcpy(PS2_RAM+address+960,P.data(),64);

    // The floor keeps authored local geometry resident. Pose and tint are
    // instance state, including when a yielding material callback resumes
    // from the serialized guest frame rather than a host-only pending map.
    constexpr unsigned record=0x170000,frame=0x180000;
    const scene_source::Matrix corners{{{-8,-2,4,1},{2,-2,4,1},{2,2,4,1},{-8,2,4,1}}};
    const scene_source::Matrix tex{{{0,0,1,0},{1,0,1,0},{1,1,1,0},{0,1,1,0}}};
    std::memcpy(PS2_RAM+record+176,corners.data(),64);
    std::memcpy(PS2_RAM+record+16,tex.data(),64);
    st8(record+336,4);
    for(unsigned lane=0;lane<4;++lane)st32(record+4*lane,128);
    Cpu floor{};set32(floor.r[16],address+16);set32(floor.r[18],address);
    set32(floor.r[29],frame);
    field_camera::load_floor_basis(floor);
    at1_scene_lists::detail::begin_floor_draw(floor,record,address);
    const auto first=at1_scene_lists::detail::floor_draw(floor,record);
    assert(first.geometry && first.geometry->count==4);
    for(unsigned vertex=0;vertex<4;++vertex) {
        assert(first.geometry->vertices[vertex].local==corners[vertex]);
        assert(first.geometry->vertices[vertex].uv[0]==tex[vertex][0]);
        assert(first.geometry->vertices[vertex].uv[1]==tex[vertex][1]);
    }
    const auto saved_model=first.model;
    field_camera::floor_pose={};
    st32(record,64); // changed tint never dirties the vertex resource
    const auto resumed=at1_scene_lists::detail::floor_draw(floor,record);
    assert(resumed.geometry==first.geometry && resumed.model==saved_model && resumed.tint!=first.tint);
    st32(record+176,std::bit_cast<unsigned>(-9.f));
    const auto changed=at1_scene_lists::detail::floor_draw(floor,record);
    assert(changed.geometry!=first.geometry && first.geometry->vertices[0].local[0]==-8.f);

    // The resident renderer receives the authored fan count. An unused
    // fourth corner cannot enter the triangle's local geometry.
    st32(record+176+3*16,0x7fc00000u);
    st8(record+336,3);
    const auto triangle=at1_scene_lists::detail::floor_draw(floor,record);
    assert(triangle.geometry && triangle.geometry->count==3 &&
           triangle.geometry->topology==scene_source::WorldTopology::fan);
    assert(triangle.geometry->vertices[0].local[0]==-9.f &&
           triangle.geometry->vertices[1].local==corners[1] &&
           triangle.geometry->vertices[2].local==corners[2] &&
           triangle.geometry->vertices[3].local[0]==0.f);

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
