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

    // Exercise the production local→world transform and actual plane clip.
    // A translated world quad crosses X=0; a resumed edge must preserve
    // the same intersection/UV order and the shared output camera.
    constexpr unsigned record=0x170000,frame=0x180000,plane=0x190000;
    const scene_source::Matrix corners{{{-8,-2,4,1},{2,-2,4,1},{2,2,4,1},{-8,2,4,1}}};
    const scene_source::Matrix tex{{{0,0,1,0},{1,0,1,0},{1,1,1,0},{0,1,1,0}}};
    std::memcpy(PS2_RAM+record+176,corners.data(),64);
    std::memcpy(PS2_RAM+record+16,tex.data(),64);
    const auto put=[](unsigned addr,float f){st32(addr,std::bit_cast<unsigned>(f));};
    put(plane+16,1);put(0xa77bc4,0.00001f);put(0xa77bc8,-0.00001f);put(0xa77bcc,1);
    struct FloorClipResult {std::array<Reg128,12> lanes;at1_scene_lists::field_motion::Topology edges;};
    const auto one_floor=[&](bool pause) {
        Cpu floor{};set32(floor.r[16],address+16);set32(floor.r[18],address);
        field_camera::load_floor_basis(floor);
        floor.vu0.vf[0].w[3]=0x3f800000;
        for(unsigned i=0;i<4;++i) {
            at1_scene_lists::detail::FloorLocalCorner local;
            local.to_clip_input(floor,record,i,frame);
        }
        set32(floor.r[4],frame+192);set32(floor.r[5],frame+512);
        set32(floor.r[6],plane);set32(floor.r[7],plane+16);set32(floor.r[8],4);
        set32(floor.r[9],frame+32);set32(floor.r[10],frame+352);
        set32(floor.r[29],frame);set32(floor.r[31],0x157a70);
        st32(frame+840,0);
        at1_scene_lists::field_motion::clip={&floor,frame,record,1,0,0,0,1,1.f,{}};
        floor_yield=pause;floor.budget=pause?-100:10000;
        at1_scene_lists::clip_field_plane(floor,0x15884c,0);
        if(pause) {
            assert(floor.pc==(0x1588bc|kUnwind));
            floor.budget=10000;at1_scene_lists::clip_field_plane(floor,0x1588bc,0);
        }
        assert(floor.pc==0x157a70 && floor.r[2].w[0]==4);
        FloorClipResult result{};
        auto &out=result.lanes;
        std::memcpy(out.data(),PS2_RAM+frame+192,64);
        std::memcpy(out.data()+4,PS2_RAM+frame+512,64);
        unsigned on_plane=0,preserved=0;
        for(unsigned i=0;i<4;++i) {
            const auto x=std::bit_cast<float>(out[i].w[0]);
            if(std::abs(x)<0.0001f)++on_plane;
            if(x==-4.f)++preserved;
            field_camera::project_column<20,5,false>(floor.vu0,out[i]);
            field_camera::finish_qmap_corner(floor.vu0,floor.vu0.vf[0].w[3]);
            out[8+i]=floor.vu0.vf[6];
        }
        assert(on_plane==2 && preserved==2);
        result.edges=at1_scene_lists::field_motion::clip.topology;
        assert(std::popcount(result.edges[0])==4);
        at1_scene_lists::field_motion::clip={};
        return result;
    };
    const auto ordinary=one_floor(false),resumed=one_floor(true);
    assert(!std::memcmp(ordinary.lanes.data(),resumed.lanes.data(),sizeof ordinary.lanes) &&
           ordinary.edges==resumed.edges);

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
