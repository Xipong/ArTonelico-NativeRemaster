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
void dispatch(Cpu &,unsigned,unsigned) {std::abort();}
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
namespace {
std::vector<scene_source::WorldDraw> field_draws;
unsigned field_tails{};
bool capture_field(Cpu &,unsigned,const scene_source::WorldDraw &draw) {
    field_draws.push_back(draw);return true;
}
bool capture_field_tail(Cpu &,unsigned,const scene_source::MaterialTail &tail) {
    assert(!(tail.mask&scene_source::material_tex0));++field_tails;return true;
}
}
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

    // The complete floor/direct submission boundaries retain the authored
    // texture-manager descriptor and completed palette selection, even when
    // the same GS upload destinations and the requested bank change later.
    constexpr unsigned texture_slot=19,descriptor=0xadeae0+320*texture_slot;
    constexpr std::uint64_t tex0=0x211u|(2ull<<14)|(0x13ull<<20)|(5ull<<26)|(5ull<<30)|
        (0x1234ull<<37)|(2ull<<51)|(1ull<<55)|(3ull<<56);
    st16(descriptor+16,2);st16(descriptor+304,9);st16(descriptor+306,3);
    st64(descriptor+32,tex0);st32(0xc26534,11);
    st16(record+340,texture_slot);st8(record+338,0);
    at1_geometry::world_submit.store(capture_field);at1_geometry::world_material.store(capture_field_tail);
    const auto publish_floor=[&] {
        auto candidate=floor;set32(candidate.r[22],record);set32(candidate.r[21],0xade9c0);
        at1_scene_lists::render_field_polygon(candidate,0x157c00,0);
    };
    publish_floor();
    assert(field_draws.size()==1 && field_draws.back().geometry==triangle.geometry);
    const auto initial=field_draws.back();
    assert((initial.image_source==scene_source::ImageSource{descriptor,0,0}));
    assert((initial.palette_source.image==scene_source::ImageSource{descriptor,1,3}));
    assert(initial.palette_source.row==11 && initial.palette_source.first==48 && initial.palette_source.count==256);
    assert(initial.palette_source.order==scene_source::PaletteSource::Order::linear && *initial.tex0==tex0);
    const auto moved_tex0=tex0^(0x1a5u|(0x61ull<<37));
    st64(descriptor+32,moved_tex0);st16(descriptor+304,99);st16(descriptor+306,8);st32(0xc26534,29);
    publish_floor();
    assert(field_draws.back().image_source==initial.image_source && field_draws.back().geometry==initial.geometry);
    assert(field_draws.back().palette_source.image.bank==8 && field_draws.back().palette_source.row==29);
    assert(initial.palette_source.image.bank==3 && initial.palette_source.row==11 && *initial.tex0==tex0);

    constexpr unsigned strip_record=0x174000,direct_frame=0x190000;
    std::memcpy(PS2_RAM+strip_record+80,corners.data(),64);
    for(unsigned i=0;i<4;++i) {
        st32(strip_record+16+16*i,i*16);st32(strip_record+20+16*i,i*32);st32(strip_record+4*i,128);
    }
    st16(strip_record+144,texture_slot);st8(strip_record+147,0);
    const auto camera_sample=field_camera::cameras[0].camera.sample;
    for(const auto flow:{at1_scene_lists::decor_fan,at1_scene_lists::backdrop_fan,
                        at1_scene_lists::decor_strip,at1_scene_lists::backdrop_strip}) {
        Cpu direct{};set32(direct.r[29],direct_frame);st32(direct_frame,address);st32(direct_frame+4,0);
        set32(direct.r[flow.data_reg],flow.fixed ? strip_record : record);
        set32(direct.r[flow.display_reg],0xade9c0);
        at1_scene_lists::render_field_direct(direct,flow.flush,0,flow);
        const auto first=field_draws.back();
        assert(first.image_source==initial.image_source && first.palette_source.image.bank==8 && first.palette_source.row==29);
        field_camera::cameras[0].camera.sample++;
        set32(direct.r[29],direct_frame);set32(direct.r[flow.data_reg],flow.fixed ? strip_record : record);
        set32(direct.r[flow.display_reg],0xade9c0);
        at1_scene_lists::render_field_direct(direct,flow.flush,0,flow);
        const auto &next=field_draws.back();
        assert(next.image_source==first.image_source && next.palette_source==first.palette_source &&
               next.geometry==first.geometry && next.frame!=first.frame);
    }
    assert(field_draws.size()==10 && field_tails==4);
    field_camera::cameras[0].camera.sample=camera_sample;
    at1_geometry::world_submit.store(nullptr);at1_geometry::world_material.store(nullptr);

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
