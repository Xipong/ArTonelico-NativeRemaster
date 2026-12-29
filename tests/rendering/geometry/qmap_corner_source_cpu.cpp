// Exact retail local writers are the oracle for source vertices, fog and
// material calls. The production owner publishes an immutable mesh reference
// and pose; the old packet path exists only in the generated test oracle.
#include "../../fixtures/ram_probe.hpp"
#include "at1_qmap_atlas.hpp"
#include "units.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <stdexcept>
#include <vector>

#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
// These source calls share one EE instant; camera publication must use the
// game's clock without advancing time while the native and retail paths run.
std::uint64_t now() {return kEeClock;}

bool pause_roster{};
unsigned roster_preemptions{};
bool preempt(Cpu &) {
    ++roster_preemptions;
    return pause_roster;
}

void bad_entry(Cpu&,unsigned pc){throw std::runtime_error("unexpected native continuation "+std::to_string(pc));}
}
using namespace ps2;
namespace {
constexpr unsigned display=0x1800000,bank=0x1810000,context=0x1820000;
constexpr unsigned slot=0x1830000,descriptor=0x1840000,row=0x1850000,data=0x1860000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,callback=0x1230000;
std::vector<std::array<unsigned,4>> calls;
std::vector<scene_source::WorldDraw> draws;
unsigned callback_count{},yield_at{},active_kind{};
bool oracle{},capture_mode{};
void check(bool value,const char *what) {if(!value)throw std::runtime_error(what);}
void publish(unsigned texture,bool palette,unsigned selected=0) {
    static constexpr std::array<std::uint8_t,16> pixels{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    Cpu cpu{};
    const at1_tim2_transfer::Upload value{{texture,unsigned(palette),palette?selected:0},
        4,palette?1u:4u,palette?0u:0x13u,pixels};
    check(at1_tim2_transfer::publish(cpu,display,value),"source image publication");
}
void material(Cpu &c,unsigned target) {
    if(capture_mode && (target==0x10e194 || target==0x10d954 || target==0x10cbd4 || target==0x10cd80))
        throw std::runtime_error("captured Qmap invoked image descriptor callbacks");
    std::array<unsigned,4> observed{target};
    switch(target) {
    case 0x19de6c: case 0x19df70:
        observed[1]=c.r[5].w[0];
        // Controlled real source mutation: both owners invoke this original
        // game callback before selecting the same fog/material state.
        st16(data+(active_kind==0 ? 36 : 68),1);
        st8(data+(active_kind==0 ? 44 : 76),173);
        break;
    case callback:
        observed[1]=c.r[5].w[0];
        st8(c.r[4].w[0]+3,197);break;
    case 0x10e02c:
        observed[1]=c.r[5].w[0];observed[2]=c.r[6].w[0];observed[3]=c.r[7].w[0];break;
    case 0x10e194:
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];
        st32(0xc26534,c.r[5].w[0]);break;
    case 0x10cd80: {
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];
        const auto texture=0xadeae0+320*c.r[5].w[0];
        if(!oracle)publish(texture,true,ld16(texture+304));
        st16(texture+306,ld16(texture+304));break;
    }
    case 0x10d954:
        check(oracle,"native Qmap retained VRAM LRU bookkeeping");c.pc=c.r[31].w[0];return;
    case 0x10cbd4:
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];
        if(!oracle)publish(0xadeae0+320*c.r[5].w[0],false);break;
    case 0x10694c:
        check(oracle,"native QMAP retained a retired graphics drain");
        check(c.r[4].w[0]==display,"flush display");
        st32(display,bank);st32(display+48,0);c.pc=c.r[31].w[0];return;
    default:throw std::runtime_error("unexpected material target "+std::to_string(target));
    }
    calls.push_back(observed);++callback_count;
    // Both callbacks are allowed to clobber a1. In particular the CLUT
    // routine leaves its selector there, not the next texture-table index.
    if(target==0x10e02c || target==0x10e194) set32(c.r[5],0x00c265d0);
    c.pc=(!oracle && callback_count==yield_at) ? 0xfeed0000u : c.r[31].w[0];
}
bool submitted(Cpu&,unsigned owner,const scene_source::WorldDraw &draw) {
    check(owner==display,"submission display");check(scene_source::valid(draw),"valid native source");
    check(ld32(display)==bank+16 && ld32(display+48)==1,"native QMAP changed a retired graphics cursor");
    draws.push_back(draw);return true;
}

}
namespace ps2 {
void dispatch(Cpu &c,unsigned,unsigned){material(c,c.pc);}
void call(Cpu &c,unsigned target,unsigned){material(c,target);}
}
static void test_callee(Cpu &c,unsigned unit,unsigned entry) {
    unsigned target=0;
    if(unit==0x27)target=entry==155 ? 0x19de6c : entry==157 ? 0x19df70 : 0;
    if(unit==3) {
        switch(entry) {
        case 205:target=0x10e02c;break;case 209:target=0x10e194;break;
        case 175:target=0x10d954;break;case 92:target=0x10cbd4;break;case 108:target=0x10cd80;break;
        }
    }
    if(unit==1 && entry==259)target=0x10694c;
    material(c,target);
}
static std::vector<unsigned> roster_items;
struct RosterMutation { unsigned trigger{},bound{},value{}; };
static RosterMutation roster_mutation;
static void admitted_local_item(Cpu &c) {
    roster_items.push_back(c.r[5].w[0]);
    if(roster_mutation.trigger==c.r[5].w[0])st32(roster_mutation.bound,roster_mutation.value);
    c.pc=c.r[31].w[0];
}
#include "retail_qmap_world_oracle.inc"

template<unsigned Kind>
static void exercise_active_light() {
    namespace light=at1_qmap_atlas::field_light;
    constexpr unsigned camera=0x1900000,flags=data+(Kind==0 ? 36 : 68);
    constexpr unsigned fog=flags+4,alpha=fog+4;
    st32(light::anchor_slot,camera);
    std::mt19937 rng(37+Kind);
    unsigned selected_first=0,selected_second=0,misses=0;
    for(unsigned iteration=0;iteration<384;++iteration) {
        const auto group=iteration/4;
        const auto position=[&](unsigned address,unsigned light_index) {
            for(unsigned axis=0;axis<3;++axis) {
                unsigned value=0;
                if(axis==0) {
                    const bool outside=group%4==0 || (group%4==1 && light_index==0);
                    value=std::bit_cast<unsigned>(outside ? 2048.f : 0.f);
                }
                if(group%7==5)value=(axis==0 ? 0x7fffffffu : 0x80000005u);
                st32(address+4*axis,value);
            }
            st32(address+12,0x3f800000u|(light_index<<20)|group);
        };
        position(camera+64,2);st32(camera+64,0);
        for(unsigned index=0;index<2;++index) {
            const auto source=light::slots+32*index;
            position(source,index);
            st8(source+16,std::uint8_t((index ? 204 : 64)+iteration%11));
            st8(source+18,group%4==3 ? 0 : 1);
            st8(source+19,std::uint8_t((group%5==4) ? index : 1));
        }
        Cpu input{};
        for(auto &reg:input.r)for(auto &word:reg.w)word=rng();
        for(auto &word:input.f)word=rng();
        input.fcr31=rng();input.vu0.status=rng();input.vu0.mac=rng();
        set32(input.r[29],stack);set32(input.r[5],data);set32(input.r[31],returned);
        input.budget=1000;
        auto expected=input,actual=input;
        const auto prepare=[&] {
            st32(flags,0x24680101u);
            st8(fog,std::uint8_t(100+iteration%150));st8(alpha,128);
        };
        prepare();
        if constexpr(Kind==0)retail_rectangle_light(expected);
        else retail_quad_light(expected);
        std::array<std::uint8_t,96> expected_record;
        std::array<std::uint8_t,64> expected_stack;
        std::memcpy(expected_record.data(),PS2_RAM+data,expected_record.size());
        std::memcpy(expected_stack.data(),PS2_RAM+stack-64,expected_stack.size());
        if(ld32(flags)&1) {
            if(expected.vu0.vf[4].w[3]==ld32(light::slots+12))++selected_first;
            else ++selected_second;
        } else ++misses;
        prepare();
        check(light::finish_active<Kind>(actual,data,returned,0),"active Qmap light uses its native author");
        if(std::memcmp(&actual,&expected,sizeof actual)!=0)
            throw std::runtime_error("active Qmap light CPU state differs for kind "+
                std::to_string(Kind)+" at case "+std::to_string(iteration));
        check(!std::memcmp(expected_record.data(),PS2_RAM+data,expected_record.size()) &&
              !std::memcmp(expected_stack.data(),PS2_RAM+stack-64,expected_stack.size()),
              "active Qmap light preserves source writes and the guest frame");
        auto limited=input;
        limited.budget=0;
        const auto initial=limited;
        check(!light::finish_active<Kind>(limited,data,returned,0) &&
              !std::memcmp(&limited,&initial,sizeof limited),
              "the original active light owns guest preemption");
    }
    check(selected_first && selected_second && misses,"sample both Qmap lights and an out-of-range record");
    const auto witness=Kind==0 ? 0x19de6cu : light::quad_probe;
    const auto word=ld32(witness);
    st32(witness,word^1u);
    Cpu revised{};
    revised.budget=1000;
    set32(revised.r[5],data);set32(revised.r[29],stack);
    const auto before=revised;
    check(!light::finish_active<Kind>(revised,data,returned,0) &&
          !std::memcmp(&before,&revised,sizeof before),
          "a changed retail light source retains the original dispatch");
    st32(witness,word);
    st32(light::anchor_slot,0);
    st8(light::slots+19,0);st8(light::slots+51,0);
}

static void native_roster_callee(Cpu &c,unsigned entry,unsigned) {
    if(entry==126) {
        at1_qmap_atlas::test_local_list_bounds(c);
    } else {
        check(entry==132,"unexpected Qmap roster callback");
        admitted_local_item(c);
    }
}

static void exercise_local_roster() {
    constexpr unsigned roster=0x1870000, bounds=0x1880000, setup=0x1890000;
    constexpr unsigned count=12, row_bytes=48, bound_bytes=32;
    const auto bits=[](float v){return std::bit_cast<unsigned>(v);};
    for(unsigned i=0;i<count;++i) {
        const auto row=roster+row_bytes*i, limit=bounds+bound_bytes*i;
        st32(row,1);st32(row+36,limit);
        st32(limit,bits(-2048.f));st32(limit+4,bits(-2048.f));
        st32(limit+12,bits(-1024.f));st32(limit+16,bits(2048.f));
    }
    // A mix of left and right misses exercises different original branch costs.
    for(unsigned i:{2u,7u,11u}) {
        st32(bounds+bound_bytes*i,bits(1024.f));
        st32(bounds+bound_bytes*i+12,bits(2048.f));
    }
    st32(roster+row_bytes*count,0);
    st32(setup+22944,bits(1.f));
    Cpu seed{};
    set32(seed.r[29],stack);set32(seed.r[31],returned);
    set32(seed.r[4],context);set32(seed.r[5],roster);set32(seed.r[6],setup);

    const auto compare=[&](int budget,unsigned depth=0) {
        auto expected=seed,actual=seed;expected.budget=actual.budget=budget;
        const auto previous_bound=roster_mutation.bound ? ld32(roster_mutation.bound) : 0u;
        roster_items.clear();roster_preemptions=0;
        retail_local_roster(expected,depth);
        const auto expected_items=roster_items;
        const auto expected_pauses=roster_preemptions;
        std::array<std::uint8_t,48> expected_frame;
        std::memcpy(expected_frame.data(),PS2_RAM+stack-48,48);
        if(roster_mutation.bound)st32(roster_mutation.bound,previous_bound);
        roster_items.clear();roster_preemptions=0;
        decoded_list<native_roster_callee>(actual,depth);
        check(!std::memcmp(&actual,&expected,sizeof actual) && roster_items==expected_items &&
              roster_preemptions==expected_pauses &&
              !std::memcmp(expected_frame.data(),PS2_RAM+stack-48,48),
              "Qmap roster must preserve the retail state, items and scheduler boundary");
    };
    compare(10000);check(roster_items.empty(),"cold roster has no admitted items");
    pause_roster=true;
    compare(143);check(roster_preemptions==1,"warm roster must respect the first budget yield");
    pause_roster=false;
    compare(10000,kMaxDepth);
    st32(roster+row_bytes*4,0);
    compare(10000);check(roster_items.empty(),"live sentinel shortens a warm roster");
    st32(roster+row_bytes*4,1);
    compare(10000);
    st32(bounds+bound_bytes*5+12,bits(1024.f));
    compare(10000);check(roster_items==std::vector{roster+row_bytes*5},
        "a bounds write must expose a newly admitted slot in a warm roster");
    st32(bounds+bound_bytes*5+12,bits(-1024.f));
    compare(10000);
    st32(setup+22784,bits(1024.f));
    compare(10000);check(roster_items.size()==count-3,"camera movement makes the other slots visible");
    st32(setup+22784,0);
    compare(10000);check(roster_items.empty(),"moving back restores the original admission");
    compare(10000);
    // A replacement installs bytes independently of ordinary store watches.
    store(PS2_RAM+bounds+bound_bytes*5+12,bits(1024.f));
    scene_source::world_epoch.fetch_add(1);
    compare(10000);check(roster_items==std::vector{roster+row_bytes*5},
        "replacement RAM exposes newly admitted records at the same address");
    roster_mutation={roster+row_bytes*5,bounds+bound_bytes*9+12,bits(1024.f)};
    compare(10000);check(roster_items==std::vector{roster+row_bytes*5,roster+row_bytes*9},
        "an admitted callback can make a later room entry visible during the current update");
    roster_mutation={};
}

static Cpu seed(unsigned kind,bool fog_callback=true) {
    active_kind=kind;
    st8(0xd10de0+19,1);
    st8(0xd10de0+51,1);
    capture_mode=false;
    constexpr std::array<unsigned,5> handle{32,64,20,40,20},flags{36,68,30,50,24},fog{37,69,31,51,44};
    constexpr unsigned texture=0xadeae0+320*7;
    std::fill(PS2_RAM+data,PS2_RAM+data+128,0);
    st32(display,bank+16);st32(display+4,bank);st32(display+48,1);
    st32(context,display);st32(slot,descriptor);st8(slot+32,std::uint8_t(kind));st32(slot+36,data);
    st32(descriptor,row);st16(descriptor+8,0);st32(descriptor+12,50);
    st16(row,7);st16(row+2,8);st16(row+4,12);st16(row+6,40);st16(row+8,44);
    st16(row+10,33);st16(row+12,33);
    const scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const scene_source::Matrix projection{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{1728,1824,100,1}}};
    std::memcpy(PS2_RAM+context+80,identity.data(),64);
    std::memcpy(PS2_RAM+context+144,projection.data(),64);
    std::memcpy(PS2_RAM+context+336,identity.data(),48);
    const scene_source::Vector anchor{0,0,0,1};
    std::memcpy(PS2_RAM+slot+16,anchor.data(),16);std::memcpy(PS2_RAM+context+64,anchor.data(),16);
    for(unsigned i=0;i<4;++i)st32(0xc265d0+4*i,128+i*7);
    if(kind==4)st32(0xc265dc,128);
    const bool rectangle=kind==0 || kind==2 || kind==4;
    const unsigned count=rectangle ? 2 : 4;
    for(unsigned i=0;i<count;++i) {
        const float x=(rectangle ? i : i&1) ? 96.f : 12.f;
        const float y=(rectangle ? i : i>>1) ? 80.f : 16.f;
        const unsigned u=(rectangle ? i : i&1) ? 41 : 8,v=(rectangle ? i : i>>1) ? 45 : 12;
        if(kind<2) {
            st32(data+12*i,std::bit_cast<unsigned>(x));st32(data+12*i+4,std::bit_cast<unsigned>(y));
            st32(data+12*i+8,std::bit_cast<unsigned>(2.f));
            st16(data+12*count+4*i,std::uint16_t(u*16));st16(data+12*count+4*i+2,std::uint16_t(v*16));
        } else {
            st16(data+10*i,std::uint16_t(u*16));st16(data+10*i+2,std::uint16_t(v*16));
            st16(data+10*i+4,std::uint16_t(x));st16(data+10*i+6,std::uint16_t(y));st16(data+10*i+8,2);
        }
    }
    st16(data+handle[kind],7);st8(data+handle[kind]+2,3);st8(data+handle[kind]+3,1);
    st16(data+flags[kind],1);
    for(unsigned i=0;i<8;++i)st8(data+fog[kind]+i,std::uint8_t(30+i));
    if(kind==4)st8(data+25,91);
    st32(texture,5);st32(texture+4,0x80000000u);st16(texture+16,2);st16(texture+26,9);
    st16(texture+304,1);st16(texture+306,2);st64(texture+32,0x2005800621312fc0ull);
    at1_tim2_transfer::submit.store(+[](Cpu&,unsigned,const at1_tim2_transfer::Upload &value){return value.valid();});
    at1_tim2_transfer::invalidate(texture);publish(texture,false);
    st32(0x58eba8,fog_callback ? callback : 0);
    Cpu c{};set32(c.r[29],stack);set32(c.r[31],returned);set32(c.r[4],context);set32(c.r[5],data);set32(c.r[16],slot);
    c.vu0.vf[0].w[3]=std::bit_cast<unsigned>(1.f);
    std::memcpy(c.vu0.vf+20,projection.data(),64);c.budget=1000000;
    calls.clear();draws.clear();callback_count=0;return c;
}
static std::shared_ptr<const scene_source::WorldDraw> last_placement;
static bool static_roster_test;
static unsigned static_batches;
static std::shared_ptr<const at1_geometry::WorldPlacementRoster> static_roster;
static bool placed(Cpu &cpu,unsigned display_id,
                   const std::shared_ptr<const scene_source::WorldDraw> &placement,
                   const std::shared_ptr<const scene_source::Camera> &camera,bool grouped) {
    check(grouped==static_roster_test,"Qmap ordered publication scope");
    check(placement && camera && !placement->source.camera.sample && !placement->frame,
          "Qmap placement must not embed the camera sample");
    last_placement=placement;
    auto sampled=*placement;
    sampled.source.camera=*camera;sampled.frame=camera->sample;
    return submitted(cpu,display_id,sampled);
}

static bool static_section_submitted(Cpu &cpu,unsigned display_id,
    const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
    const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    check(static_roster_test && roster && camera && camera->sample==frame,"static section camera lease");
    ++static_batches;
    static_roster=roster;
    for(const auto &member:*roster)placed(cpu,display_id,member,camera,true);
    return true;
}
static void static_units16(Cpu &c,unsigned entry,unsigned depth) {
    if(entry==183) {
        gen::unit_0016(c,entry,depth);
        return;
    }
    check(entry==67,"static Qmap context mode");
    retail_static_mode(c,depth);
}
void gen::unit_0005(Cpu &,unsigned,unsigned) {
    throw std::runtime_error("static Qmap invoked a resource owner");
}
static unsigned static_callbacks;
static void static_units17(Cpu &c,unsigned entry,unsigned depth) {
    switch(entry) {
    case 126: at1_qmap_atlas::test_local_list_bounds(c);return;
    case 132: {
        ++static_callbacks;
        constexpr auto route=decoded_item<static_units16,static_units17,gen::unit_0005>;
        if(route(c,0x15f730,depth)) {
            constexpr std::array targets{0x15f790u,0x15f7a4u,0x15f7b8u,0x15f7ccu,0x15f7e0u};
            check(std::ranges::find(targets,c.pc)!=targets.end(),"static Qmap kind dispatch");
            route(c,c.pc,depth);
        }
        return;
    }
    case 146: retail_static_descriptor(c,depth);return;
    case 15: case 29: case 56: case 42:
        gen::unit_0017(c,entry,depth);return;
    default: throw std::runtime_error("unexpected static Qmap entry");
    }
}

static void check_room_visibility(const scene_source::RoomVisibility &bounds,
                                  const at1_geometry::WorldRoomRoster &roster) {
    using namespace scene_source;
    constexpr Basis billboard{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    constexpr Matrix view{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    constexpr Matrix chart{{{1280,0,0,0},{0,1280,0,0},{0,0,-1280,0},{2097152,2097152,0,1024}}};
    constexpr std::array origin{1728u*16u,1824u*16u};
    Camera camera{.identity=1,.generation=1,.sample=1,.view=view,.projection=chart};
    const auto count=unsigned(roster.size());
    unsigned excluded=0;
    for(float scale:{1.f,.75f,.625f,.375f})for(int pan=-1700;pan<=900;pan+=11) {
        camera.view[3][0]=float(pan)+.125f;
        camera.view[3][1]=float(pan%480)-.125f;
        const auto aperture=RoomAperture::make(camera,billboard,{640,448,scale},origin);
        check(bool(aperture),"authored affine billboard admitted");
        const auto sampled=bounds.sample(*aperture);
        const auto &mask=*sampled;
        check(mask.size()==count,"one visibility decision per authored room placement");
        for(unsigned index=0;index<count;++index) {
            const auto &member=roster[index];
            std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
            for(unsigned i=0;i<member.geometry->count;++i) {
                const auto &vertex=member.geometry->vertices[i].local;
                for(unsigned axis=0;axis<2;++axis) {
                    const auto gs=(vertex[axis]+member.anchor[axis]+camera.view[3][axis])*1.25f+2048.f;
                    auto logical=(std::trunc(gs*16.f)-float(origin[axis]))/16.f;
                    if(!axis)logical=std::fma(logical-320.f,scale,320.f);
                    lo[axis]=std::min(lo[axis],logical);
                    hi[axis]=std::max(hi[axis],logical);
                }
            }
            if(hi[0]>=0.f && hi[1]>=0.f && lo[0]<=640.f && lo[1]<=448.f)
                check(mask[index],"room source clips no possibly visible original raster sample");
            // Away from the subpixel boundary a whole invisible placement
            // has no raster membership, even under a partially visible node.
            if(hi[0]<-1.f || hi[1]<-1.f || lo[0]>641.f || lo[1]>449.f)
                check(!mask[index],"off-aperture member unexpectedly retained");
            excluded+=!mask[index];
        }
    }
    check(excluded!=0,"authored world ranges outside the chart are omitted");
    camera.projection[2][3]=1;
    check(!RoomAperture::make(camera,billboard,{640,448,.75f},origin),"perspective path retains the complete room");
}

static void exercise_registered_room_qmap() {
    constexpr unsigned owner=0x1740000,roster=0x1750000,meshes=0x1760000;
    constexpr unsigned descriptors=0x1770000,rows=0x1780000,pixels=0x1790000;
    constexpr unsigned count=15,texture=at1_texture_manager::descriptors+320*7,
        cold=texture+320,multi=texture+640,linear=texture+960;
    auto &rooms=at1_field_rooms::rooms;
    rooms.clear();
    fill_ram(roster,0,48*(count+1));
    fill_ram(owner,0,44);
    st32(owner+4,29);st16(owner+16,count);st32(owner+20,roster);st32(owner+40,256);
    for(unsigned i=0;i<count;++i) {
        const auto kind=i%5,entry=roster+48*i,mesh=meshes+128*i;
        seed(kind,false);
        std::memcpy(PS2_RAM+mesh,PS2_RAM+data,128);
        const auto layout=at1_qmap_atlas::world_records[kind];
        st8(mesh+layout.fog+3,255);st8(mesh+layout.fog+7,255);
        st8(mesh+layout.handle+3,i&1u);
        st32(entry,descriptors+16*i);st8(entry+32,kind);st32(entry+36,mesh);
        st32(entry+16,std::bit_cast<unsigned>(float(100*i)));
        st32(entry+28,std::bit_cast<unsigned>(1.f));
        st32(descriptors+16*i,rows+20*i);
        st32(descriptors+16*i+12,i<5 || i>=10 ? 50 : 51);
        std::memcpy(PS2_RAM+rows+20*i,PS2_RAM+row,20);
        if(i==10)st16(mesh+layout.handle,2);
        if(i==11)st16(mesh+layout.handle,9);
        if(i==12)st16(rows+20*i+14,256);
        if(i==13)st16(mesh+layout.handle,10);
        if(i==5) {
            st16(mesh+layout.handle,8);
            st16(rows+20*i,8);
        }
    }
    st8(0xd10de0+19,0);st8(0xd10de0+51,0);
    st32(context+656,1);st32(context+660,1);
    st16(texture+82,1);st16(texture+16,0);st64(texture+32,0);
    st16(cold+82,1);st16(cold+16,0);st16(cold+8,0x13);
    st16(cold+22,4);st16(cold+24,4);st32(cold+96,pixels);st64(cold+32,0);
    st16(multi+82,1);st16(multi+16,2);
    st16(linear+82,1);st16(linear+16,1);st64(linear+32,1ull<<55);
    at1_tim2_transfer::invalidate(cold);
    publish(texture,false);
    constexpr unsigned unrelated=0x1858000;
    unsigned completed=0;
    const auto queue_capture=[&] {
        publish_ram_probe(unrelated,1,[&](std::uint8_t *out) {
            *out=0x5a;
            ++completed;
        });
    };
    queue_capture();
    // Field registration precedes completion of the texture table. The
    // first draw and a later reconstruction must keep the same geometry.
    st16(cold+82,0);
    rooms.publish(owner);
    check(completed==0,"room registration waited for unrelated deferred pixels");
    check(ld8(unrelated)==0x5a && completed==1,"the pending capture was preserved");

    static std::shared_ptr<const at1_geometry::WorldRoomRoster> held;
    static scene_source::WorldRoomView room_view;
    static unsigned first_seen,count_seen;
    static std::uint64_t sample_seen;
    at1_geometry::world_room_submit.store(+[](Cpu &,
        const std::shared_ptr<const at1_geometry::WorldRoomRoster> &placements,
        const std::shared_ptr<const scene_source::Camera> &camera,unsigned first,unsigned size,
        const scene_source::WorldRoomView &view) {
        check(view.visibility==placements->room,"field room geometry owner");
        held=placements;room_view=view;first_seen=first;count_seen=size;sample_seen=camera->sample;
        for(unsigned i=first;i<first+size;++i) {
            const auto &item=(*placements)[i];
            check(item.image_source && scene_source::valid(item,camera.get()),"bound material receipt");
        }
        return true;
    });
    screen_source::submit_material.store(+[](Cpu &,const scene_source::WorldMaterial &){return true;});
    const auto run=[&](unsigned index,int budget=10000,unsigned room_index=0) {
        Cpu c{};
        c.budget=budget;
        set32(c.r[16],roster+48*index);set32(c.r[17],room_index);set32(c.r[22],context);set32(c.r[29],stack);
        check(at1_qmap_atlas::submit_room_segment(c,0) && c.pc==0x1b02d8 &&
              c.r[16].w[0]==roster+48*(index+count_seen-1),"native room range resumes at its visited endpoint");
        return c;
    };
    const auto expect_special=[&](unsigned i) {
        Cpu c{};
        c.budget=10000;
        set32(c.r[16],roster+48*i);
        check(!at1_qmap_atlas::submit_room_segment(c,0) && c.r[16].w[0]==roster+48*i &&
              c.budget==10000,"the special author still owns its position in the room order");
    };
    expect_special(5);
    const auto flag0=meshes+at1_qmap_atlas::world_records[0].flags;
    const auto flag1=meshes+128+at1_qmap_atlas::world_records[1].flags;
    st8(flag0,0x33);st8(flag1,0x57);
    st16(cold+82,1);
    run(0,0);check(count_seen==1 && first_seen==0 && !at1_texture_manager::image_ready(cold),
          "the source budget permits one member and does not upload a later texture");
    check(ld8(flag0)==0x32 && ld8(flag1)==0x57,"only a visited tile clears its source light flag");
    run(0);check(count_seen==5 && first_seen==0 && !at1_texture_manager::image_ready(cold),
          "the first unbound resource splits its source order");
    check(ld8(flag1)==0x56,"a batched quad clears just the source light bit");
    queue_capture();
    // One slot can own both a fog boundary and a deferred upload. Clearing
    // either reason must not admit that slot past the other.
    const auto fade_cold=[&](unsigned alpha) {
        Cpu change{};
        set32(change.r[4],roster+48*5+16);
        set32(change.r[5],alpha);
        change.f[12]=std::bit_cast<unsigned>(1.f);
        rooms.approach(change);
    };
    fade_cold(174);
    fade_cold(255);
    run(0);check(count_seen==5,"fog reset cannot hide a cold texture");
    fade_cold(174);
    const auto cold_budget=run(5).budget;
    check(count_seen==1 && room_view.fog==174,"admission preserves the cold tile's fog");
    check(run(5).budget-cold_budget==42,"only the first visit pays for the source image upload");
    run(0);check(count_seen==5,"an upload cannot clear an active fog boundary");
    fade_cold(255);
    run(5);check(count_seen==5 && first_seen==5 && at1_texture_manager::image_ready(cold),
          "the resource is prepared when its placement is actually visited");
    check(completed==1,"cold Qmap texture upload waited for unrelated deferred pixels");
    check(ld8(unrelated)==0x5a && completed==2,"cold upload preserved the pending capture");
    // A changed palette can require its own writer even for an already
    // published image. An opacity change must preserve that boundary.
    st16(cold+16,2);
    at1_tim2_transfer::changed_descriptor(cold);
    run(0);check(count_seen==5,"a special palette stops the room batch");
    fade_cold(174);fade_cold(255);
    run(0);check(count_seen==5,"a fog reset preserves the palette boundary");
    expect_special(5);
    st16(cold+16,1);st16(cold+10,0);st32(cold+100,pixels+1024);
    st16(cold+304,0);st16(cold+306,0);
    at1_tim2_transfer::changed_descriptor(cold);
    const auto palette_budget=run(5).budget;
    check(run(5).budget-palette_budget==47,"only the first visit pays for the source palette upload");
    st16(cold+16,0);
    at1_tim2_transfer::changed_descriptor(cold);
    run(5);
    const auto stable=held;
    for(unsigned i=0;i<10;++i) {
        const auto &member=(*stable)[i];
        const auto &mesh=*member.geometry;
        check(mesh.count==(i%5==1 || i%5==3 ? 4u : 2u) &&
              mesh.vertices[0].local==scene_source::Vector{12,16,2,1} &&
              mesh.vertices[0].uv==std::array{8.f,12.f},"all five room formats publish authored XYZ and UV");
        check(bool(member.atlas_cell)==(i<5),"only matching Type 50 charts own an atlas cell");
    }
    check(bool(room_view.visibility),"the room import owns its visibility intervals");
    check_room_visibility(*room_view.visibility,*stable);
    const auto first_pair=sample_seen;
    st32(context+128,std::bit_cast<unsigned>(4.f));st32(0xc265d0,111);
    st32(context+336,std::bit_cast<unsigned>(2.f));
    run(0);
    check(held==stable && first_pair!=sample_seen && count_seen==10 &&
          room_view.billboard[0][0]==2.f && (room_view.rgba&255u)==111 &&
          room_view.authored_alpha && (((*held)[4].tint>>24)==91),
          "camera, tint and billboard use a new view of the same room and preserve compact alpha");
    for(unsigned i=10;i<14;++i)expect_special(i);
    run(14);
    check(count_seen==1 && (*held)[first_seen].instance==(scene_source::field_qmap_resource|(roster+48*14)),
          "the exact placement after the material boundary is native");

    Cpu effect{};
    set32(effect.r[4],roster+48+16);
    set32(effect.r[5],173);
    effect.f[12]=std::bit_cast<unsigned>(1.f);
    rooms.approach(effect);
    run(0);check(count_seen==1,"the spatial effect creates an appearance boundary");
    run(1);check(count_seen==1 && room_view.fog==173 && held==stable,
          "proximity changes only the effected placement's appearance");

    st32(0x58eba8,callback);
    run(0);check(count_seen==1 && room_view.fog==197 && held==stable && calls.back()[0]==callback,
          "the live ambient fog author remains ordered without recreating the placement");
    st32(0x58eba8,0);
    st32(at1_qmap_atlas::field_light::anchor_slot,context);
    fill_ram(at1_qmap_atlas::field_light::slots,0,32);
    st8(at1_qmap_atlas::field_light::slots+16,137);
    st8(at1_qmap_atlas::field_light::slots+18,1);
    st8(at1_qmap_atlas::field_light::slots+19,1);
    run(0);check(count_seen==1 && room_view.fog==137 && held==stable,
          "an active field light preserves the retail shared-anchor attenuation");
    check(ld8(flag0)==0x33 && ld8(flag0+8)==137,"the source observes the selected light and its alpha");
    st8(at1_qmap_atlas::field_light::slots+19,0);
    st32(at1_qmap_atlas::field_light::anchor_slot,0);
    run(0);check(ld8(flag0)==0x32 && ld8(flag0+8)==137,"the next unlit draw deselects the alternate color");

    publish(multi,false);
    at1_tim2_transfer::invalidate(multi);
    run(0);check(held==stable,"an unrelated texture retirement leaves the room lease alone");
    // A texture can be retired and uploaded again before the next Qmap
    // draw. The ordered upload still runs; the draw uses the same operands.
    for(unsigned i=0;i<32;++i) {
        at1_tim2_transfer::invalidate(cold);
        publish(cold,false);
        run(0);
        check(held==stable,"unchanged native room bindings were republished");
    }
    at1_tim2_transfer::invalidate(texture);
    st64(texture+32,1ull<<34);
    publish(texture,false);
    run(0);
    check(held!=stable && (*held)[0].tex0==1ull<<34 && (*stable)[0].tex0==0 &&
          held->room==stable->room && (*held)[5].image_source==(*stable)[5].image_source && (*held)[0].geometry==(*stable)[0].geometry,
          "texture replacement changes only its own material bindings and retains queued versions");

    const auto old_lifetime=(*stable)[0].lifetime;
    rooms.retire(0);
    check(!rooms.at(0) && (*stable)[0].geometry->vertices[0].uv==std::array{8.f,12.f},
          "room release leaves queued immutable leases valid");
    rooms.publish(owner);
    run(0,10000,1);
    check((*held)[0].lifetime!=old_lifetime,
          "reusing the same source address starts a new room lifetime");
    rooms.clear();
    // A cold binding in two different flag words must split the range at its
    // first use. Admitting it once unblocks both placements, not just that word.
    constexpr unsigned long_count=130;
    st16(owner+16,long_count);
    for(unsigned i=1;i<long_count;++i) {
        std::memcpy(PS2_RAM+roster+48*i,PS2_RAM+roster,48);
        if(i==64 || i==128)st32(roster+48*i+36,meshes+128*5);
    }
    at1_tim2_transfer::invalidate(cold);
    rooms.publish(owner);
    run(0,100000);check(count_seen==64 && !at1_texture_manager::image_ready(cold),
          "room stops at the first unpublished material after slot 63");
    run(64,100000);check(count_seen==66 && (*held)[64].image_source==(*held)[128].image_source,
          "one material publication completes both cold runs in order");
    rooms.clear();
    at1_geometry::world_room_submit.store(nullptr);
    screen_source::submit_material.store(nullptr);
    held.reset();
}

template<unsigned Kind>
static void exercise_inactive_light() {
    constexpr unsigned flags=data+(Kind==0 ? 36 : 68);
    st8(0xd10de0+19,0);st8(0xd10de0+51,0);
    Cpu input{};
    for(unsigned i=0;i<32;++i) {
        set32(input.r[i],0x1234+i*0x102u);
        input.r[i].d[1]=0x1234567800000000ull+i;
    }
    set32(input.r[29],stack);set32(input.r[5],data);set32(input.r[31],returned);
    input.budget=1000;
    for(unsigned bits:{2u,3u}) {
        auto expected=input,actual=input;
        st32(flags,bits);
        if constexpr(Kind==0)retail_rectangle_light(expected);
        else retail_quad_light(expected);
        std::array<std::uint8_t,64> saved_frame;
        std::memcpy(saved_frame.data(),PS2_RAM+stack-64,64);
        st32(flags,bits);
        const auto revision=ram_revision::stamp(flags,4,true);
        check(at1_qmap_atlas::field_light::finish_inactive<Kind>(actual,data,returned,0),
              "inactive Qmap light uses its native author");
        check(std::memcmp(&actual,&expected,sizeof actual)==0 && ld32(flags)==2 &&
              !std::memcmp(saved_frame.data(),PS2_RAM+stack-64,64),
              "inactive light retains the retail budget, scratch registers, frame and authored flags");
        check((ram_revision::stamp(flags,4,false)!=revision)==bool(bits&1),
              "inactive light writes only a changed source flag");
    }
    auto low_budget=input;low_budget.budget=0;
    check(!at1_qmap_atlas::field_light::finish_inactive<Kind>(low_budget,data,returned,0),
          "inactive light still honors the original yield boundary");
    st8(0xd10de0+19,1);
    check(!at1_qmap_atlas::field_light::finish_inactive<Kind>(input,data,returned,0),
          "active light still calls its source owner");
}

static void exercise_static_qmap_section(unsigned kind,bool mixed=false) {
    constexpr unsigned roster=0x18b0000, records=0x18c0000, asset=0x18d0000;
    constexpr unsigned rows=0x18e0000, setup=0x18f0000, count=8;
    constexpr unsigned handle=11,texture=0xadeae0+320*handle;
    scene_source::world_epoch.fetch_add(1);
    auto initial=seed(kind,false);
    yield_at=0;static_roster_test=true;
    fill_ram(roster,0,48*(count+1));fill_ram(records,0,96*count);
    st32(setup+22784,0);st32(setup+22784+8,0);
    st8(0xd10de0+19,0);st8(0xd10de0+51,0);
    st32(context+656,1);st32(context+660,1);
    st32(setup+22944,std::bit_cast<unsigned>(1.f));
    st32(setup+22960+8,std::bit_cast<unsigned>(1.f));
    st32(asset,rows);st16(asset+8,0);st32(asset+12,50);
    st32(asset+16,rows);st16(asset+24,0);st32(asset+28,51);
    st16(rows,handle);st16(rows+14,0);
    for(unsigned i=0;i<count;++i) {
        const auto placement=roster+48*i, mesh=records+96*i;
        const auto record_kind=mixed ? (kind+i)%5 : kind;
        st32(placement,asset+16*(i&1));st8(placement+32,std::uint8_t(record_kind));st32(placement+36,mesh);
        st32(placement+16,std::bit_cast<unsigned>(float(i)));
        st32(placement+28,std::bit_cast<unsigned>(1.f));
        constexpr std::array texture_words{32u,64u,20u,40u,20u};
        constexpr std::array fog_words{40u,72u,34u,54u,47u};
        const auto texture_word=texture_words[record_kind],fog_alpha=fog_words[record_kind];
        st16(mesh+texture_word,handle);st8(mesh+texture_word+3,1);st8(mesh+fog_alpha,255);
        if(record_kind==4)st8(mesh+25,std::uint8_t(i+30));
    }
    st32(roster+48*count,0);
    st16(texture+16,0);st64(texture+32,0);
    oracle=false;publish(texture,false);
    set32(initial.r[4],context);set32(initial.r[5],roster);set32(initial.r[6],setup);

    const auto run=[&](Cpu &cpu,bool enabled) {
        draws.clear();calls.clear();static_callbacks=static_batches=0;
        at1_geometry::world_placement_batch_submit.store(enabled ? static_section_submitted : nullptr);
        decoded_list<static_units17>(cpu,0);
        check(cpu.pc==returned,"static Qmap roster returns");
    };
    unsigned step=0;
    const auto compare=[&](bool batch,int budget=10000) {
        ++step;
        auto expected=initial,actual=initial;expected.budget=actual.budget=budget;
        run(expected,false);
        const auto expected_draws=draws;
        const auto expected_callbacks=static_callbacks;
        std::array<std::uint8_t,640> expected_frame;
        std::memcpy(expected_frame.data(),PS2_RAM+stack-expected_frame.size(),expected_frame.size());
        run(actual,true);
        if(static_batches!=unsigned(batch))
            throw std::runtime_error("unexpected Qmap section for kind "+std::to_string(kind)+" at step "+std::to_string(step)+
                " (expected "+std::to_string(batch)+", observed "+std::to_string(static_batches)+")");
        check(static_callbacks==(batch ? 1u : expected_callbacks),"live Qmap callbacks after section submission");
        check(actual.budget==expected.budget && actual.r[29].w[0]==expected.r[29].w[0],
              "static section preserves the time charge and returns control to its caller");
        if(!mixed) {
            check(std::memcmp(&actual,&expected,sizeof actual)==0,"static section preserves EE register state");
            check(!std::memcmp(expected_frame.data(),PS2_RAM+stack-expected_frame.size(),expected_frame.size()),
                  "static section preserves the source call frame");
        }
        check(draws.size()==expected_draws.size(),"static section preserves draw count");
        for(unsigned i=0;i<draws.size();++i) {
            check(draws[i].instance==expected_draws[i].instance &&
                  draws[i].source==expected_draws[i].source &&
                  static_cast<const scene_source::WorldPose &>(draws[i])==
                      static_cast<const scene_source::WorldPose &>(expected_draws[i]) &&
                  draws[i].geometry==expected_draws[i].geometry &&
                  draws[i].tex0==expected_draws[i].tex0 && draws[i].tint==expected_draws[i].tint,
                  "static section preserves order, placement and material");
        }
    };
    compare(false);
    compare(true);
    const auto held=static_roster;
    const auto previous_camera=draws.front().source.camera;
    for(unsigned offset:{0u,8u})for(float sign:{-1.f,1.f}) {
        const auto edge=sign*(offset ? 224.f : 320.f);
        st32(setup+22784+offset,std::bit_cast<unsigned>(edge));
        compare(true);
        check(static_roster==held && draws.size()==count,
              "touching a boundary must preserve the admitted section");
        st32(setup+22784+offset,0);
    }
    st32(setup+22784,std::bit_cast<unsigned>(8.f));
    st32(context+128,std::bit_cast<unsigned>(4.f));
    compare(true);
    check(static_roster==held && draws.front().source.camera!=previous_camera,
          "another camera publication reuses the same native section");
    st32(roster+16,std::bit_cast<unsigned>(4.f));
    compare(false);
    compare(true);
    check(static_roster!=held && held->front()->anchor[0]==0.f &&
          static_roster->front()->anchor[0]==4.f && static_roster->at(1)==held->at(1),
          "static transform mutation updates the affected member and preserves other versions");
    compare(false,950);
    if(kind==4) {
        check(static_roster->front()->tint>>24==30,"compact rectangle owns its source alpha");
        st32(0xc265dc,0x180);
        compare(false);
        compare(true);
        check(static_roster->front()->tint>>24==128,
              "global alpha author includes the full word when selecting per-record alpha");
    }
    const auto indexed=0x13ull<<20;
    st16(texture+16,1);st16(texture+304,2);st16(texture+306,2);st64(texture+32,indexed);
    publish(texture,true,2);
    compare(false);
    compare(true);
    st64(texture+32,indexed|(1ull<<55));
    compare(false);
    compare(false);
    st64(texture+32,indexed);
    compare(false);
    compare(true);
    at1_tim2_transfer::invalidate(texture,0);
    publish(texture,false);
    compare(false);
    compare(true);
    const auto old_room=static_roster;
    store(PS2_RAM+roster-4,((count+1)*48+8)|1u);
    at1_geometry::world_allocation_freed(roster,std::span<const std::uint8_t>(PS2_RAM,kRamSize));
    compare(false);
    compare(true);
    check(static_roster!=old_room && old_room->front()->anchor[0]==4.f,
          "reusing a room address creates a section while recorded draws keep their leases");
    scene_source::world_epoch.fetch_add(1);
    compare(false);
    compare(true);
    st32(setup+22784,std::bit_cast<unsigned>(480.f));
    compare(false);
    check(draws.empty(),"leaving the authored aperture drops the static section");
    if(kind==0 && !mixed) {
        // A middle record can be the sole limit on each axis. A fractional
        // overlap must not round outward and let a cached run submit it.
        for(unsigned offset:{0u,4u,12u,16u}) {
            const auto member=records+96*2+offset;
            const float sign=offset<12 ? 1.f : -1.f;
            st32(member,std::bit_cast<unsigned>(sign*.25f));
            st32(setup+22784,0);st32(setup+22784+8,0);
            compare(false);compare(true);
            const bool vertical=offset==4 || offset==16;
            st32(setup+22784+(vertical ? 8 : 0),std::bit_cast<unsigned>(sign*(vertical ? 224.f : 320.f)));
            compare(false);
            check(draws.size()==count-1,"a single tighter record did not invalidate the section");
            st32(member,0);
        }
    }
    at1_geometry::world_placement_batch_submit.store(nullptr);
    static_roster_test=false;
}

// Call the same guest entry and resume addresses as the retail dispatcher.
static constexpr std::array writer_pc{0x15bcb0u,0x15c33cu,0x15cad0u,0x15d848u,0x15d184u};
static void run_world(Cpu &cpu,unsigned pc) {
    check(pc>=0x158000 && pc<0x160000 && pc%4==0,"Qmap guest PC");
    cpu.pc=pc;
    const auto index=(pc%0x4000)/4;
    if(pc<0x15c000)gen::unit_0016(cpu,gen::entries_0016[index],0);
    else gen::unit_0017(cpu,gen::entries_0017[index],0);
}
template<unsigned Kind> static void native(Cpu &cpu) {
    run_world(cpu,writer_pc[Kind]);
    if(cpu.pc==0xfeed0000u) {
        const auto continuation=cpu.r[31].w[0];yield_at=0;
        run_world(cpu,continuation);
    }
    check(cpu.pc==returned && cpu.r[29].w[0]==stack,"original continuation ABI");
    check(draws.size()==1,"single native publication");
}
template<unsigned Kind> static void exercise_shared_render_light() {
    namespace light=at1_qmap_atlas::field_light;
    constexpr unsigned camera=0x1900000;
    constexpr unsigned source_light=Kind==0 ? 0x19de6c : 0x19df70;
    st32(light::anchor_slot,camera);
    fill_ram(camera+64,0,16);fill_ram(light::slots,0,64);
    st8(light::slots+16,123);st8(light::slots+18,1);st8(light::slots+19,1);
    for(const bool registry:{false,true}) {
        auto cpu=seed(Kind,false);oracle=false;yield_at=0;
        st64(stack+16,registry ? 0x1b02d8 : 0x15f704);
        native<Kind>(cpu);
        const auto via_source=std::ranges::any_of(calls,[](const auto &call){
            return call[0]==source_light;
        });
        check(via_source!=registry && draws.front().fog==(registry ? 123.f : 173.f),
              "the field registry shares light math and local billboard lists retain their source owner");
    }
    st32(light::anchor_slot,0);st8(light::slots+19,0);
}

template<unsigned Kind> static void exercise() {
    constexpr bool rectangle=Kind==0 || Kind==2 || Kind==4;
    constexpr unsigned count=rectangle ? 2 : 4,frame=rectangle ? 192 : 288;
    constexpr unsigned uv=rectangle ? 64 : 96,projected=rectangle ? 96 : 160,tint=rectangle ? 128 : 224;
    at1_geometry::world_epoch.fetch_add(1);
    auto old=seed(Kind);oracle=true;retail_qmap<Kind>(old);
    check(old.pc==returned,"retail writer completion");
    const auto expected_calls=calls;
    std::array<scene_source::Vector,count> local{};
    std::array<std::array<float,2>,count> expected_uv{};
    for(unsigned i=0;i<count;++i) {
        std::memcpy(local[i].data(),PS2_RAM+stack-frame+32+16*i,16);
        for(unsigned axis=0;axis<2;++axis)expected_uv[i][axis]=float(std::int32_t(ld32(stack-frame+uv+16*i+4*axis)))/16.f;
    }
    unsigned expected_tint=0;
    for(unsigned i=0;i<4;++i)expected_tint|=(ld32(stack-frame+tint+4*i)&255)<<(8*i);
    const auto expected_fog=ld32(stack-frame+projected+12)>>4;
    auto cpu=seed(Kind);oracle=false;yield_at=0;
    const auto untouched=cpu.vu0;native<Kind>(cpu);
    check(std::memcmp(&untouched,&cpu.vu0,sizeof untouched)==0,"native geometry does no VU work");
    check(calls==expected_calls,"original ordered material and fog side effects");
    const auto first=draws.front();check(first.geometry->count==count,"source vertex count");
    const auto first_placement=last_placement;
    check(bool(first_placement),"source published its persistent placement");
    cpu=seed(Kind);native<Kind>(cpu);
    check(last_placement==first_placement,"unchanged source keeps the placement version");
    cpu=seed(Kind);st32(context+80+48,std::bit_cast<unsigned>(6.f));native<Kind>(cpu);
    check(last_placement==first_placement && draws.front().source.camera!=first.source.camera,
          "new camera publication reuses the whole persistent placement");
    check(first.image_source==scene_source::ImageSource{0xadeae0+320*7,0,0},"source image owner matches the texture-manager descriptor");
    check(first.palette_source.image==scene_source::ImageSource{0xadeae0+320*7,1,1} &&
          first.palette_source.count==256 && first.palette_source.first==0 &&
          first.palette_source.order==scene_source::PaletteSource::Order::index8,
          "Qmap material owns its completed palette bank and index layout");
    check(first.tint==expected_tint && first.fog==float(expected_fog),"source tint and fog");
    check(first.tex0==ld64(0xadeae0+320*7+32),"draw owns the selected texture policy");
    for(unsigned i=0;i<count;++i) {
        check(first.geometry->vertices[i].local==local[i],"retail local geometry");
        check(first.geometry->vertices[i].uv==expected_uv[i],"retail source UV");
    }
    for(unsigned point=1;point<=expected_calls.size();++point) {
        cpu=seed(Kind);yield_at=point;native<Kind>(cpu);
        check(calls==expected_calls,"yielding callbacks run once in source order");
        check(draws.front().geometry==first.geometry,"unchanged source keeps immutable mesh through callbacks");
    }
    // Fresh texture allocation: the uploader indexes the retail table by
    // a1. Exercise both clobbering predecessors with each writer's ABI.
    for(unsigned clut_count:{0u,2u}) {
        constexpr unsigned texture=0xadeae0+320*7;
        auto setup=[&] {
            auto value=seed(Kind);
            st32(texture,0xffffffffu);st16(texture+16,clut_count);
            at1_tim2_transfer::invalidate(texture,0);
            return value;
        };
        auto retail=setup();oracle=true;retail_qmap<Kind>(retail);
        const auto upload_calls=calls;
        const auto upload=std::ranges::find(upload_calls,std::array{0x10cbd4u,display,7u,0u});
        check(upload!=upload_calls.end(),
              "retail uploader takes the texture-table handle");
        cpu=setup();oracle=false;native<Kind>(cpu);
        check(calls==upload_calls,"nonresident upload gets the source handle after fog or CLUT");
        cpu=setup();yield_at=unsigned(upload-upload_calls.begin()+1);native<Kind>(cpu);
        check(calls==upload_calls,"resuming the uploader does not submit it twice");
    }
    // Publication ownership, not the removed physical placement words, decides
    // whether the source image is ready. A previously published palette bank
    // still requires its owner callback when the requested selector changes.
    for(bool image_ready:{false,true})for(bool palette_ready:{false,true})
    for(bool changed_bank:{false,true})for(unsigned retired_word:{0u,0xffffffffu}) {
        constexpr unsigned texture=0xadeae0+320*7;
        cpu=seed(Kind);oracle=false;yield_at=0;
        st32(texture,retired_word);st32(texture+4,retired_word);
        st16(texture+306,changed_bank?2:1);
        at1_tim2_transfer::invalidate(texture);
        if(image_ready)publish(texture,false);
        if(palette_ready)publish(texture,true,1);
        auto again=cpu;native<Kind>(cpu);
        const auto count=[&](unsigned target){return std::ranges::count_if(calls,[=](const auto &call){return call[0]==target;});};
        check(count(0x10cbd4)==!image_ready && count(0x10cd80)==(!palette_ready || changed_bank),
              "native Qmap source readiness and palette commit order");
        check(at1_texture_manager::image_ready(texture) && at1_texture_manager::palette_ready(texture) &&
              ld16(texture+306)==1 && draws.front().palette_source.image.bank==1,
              "Qmap consumes the completed native image and palette");
        check(ld32(texture)==retired_word && ld32(texture+4)==retired_word,
              "Qmap leaves retired placement words unused");
        calls.clear();draws.clear();callback_count=0;native<Kind>(again);
        check(!count(0x10cbd4) && !count(0x10cd80),"ready Qmap resources are reused without publication");
    }
    // Camera, instance color and lighting changes cannot rebuild geometry.
    cpu=seed(Kind);st32(context+80+48,std::bit_cast<unsigned>(6.f));
    st32(0xc265d0,77);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry,"camera/tint update preserves mesh");
    check(draws.front().image_source==first.image_source,"camera/tint update preserves source image owner");
    check(draws.front().tint!=first.tint,"instance tint dirty update");
    cpu=seed(Kind);st64(0xadeae0+320*7+32,*first.tex0^0x155u);native<Kind>(cpu);
    check(draws.front().image_source==first.image_source && draws.front().tex0!=first.tex0,
          "texture relocation keeps the authored image owner");
    constexpr unsigned texture=0xadeae0+320*7;
    cpu=seed(Kind);
    const auto linear_tex0=(*first.tex0&~((63ull<<20)|(15ull<<51)|(31ull<<56)))|
        (0x14ull<<20)|(2ull<<51)|(1ull<<55)|(3ull<<56);
    st64(texture+32,linear_tex0);st16(texture+16,8);st16(texture+304,4);native<Kind>(cpu);
    const auto selected=draws.front().palette_source;
    check(selected.image==scene_source::ImageSource{texture,1,4} && selected.count==16 && selected.first==48 &&
          selected.row==3 && !selected.column && selected.order==scene_source::PaletteSource::Order::linear,
          "Qmap carries its authored CSM2 row and newly committed bank");
    st16(texture+306,7);st32(0xc26534,6);
    check(selected.image.bank==4 && selected.row==3 && first.palette_source.image.bank==1,
          "retained Qmap palette selection does not consult the next source latch");
    check(first.atlas_cell==std::array{8,12,40,44},"type-50 material owns its atlas cell");
    cpu=seed(Kind);st32(descriptor+12,51);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry && !draws.front().atlas_cell,
          "type-51 material can share the mesh without inheriting the prior cell");
    cpu=seed(Kind);st16(row+2,9);st16(row+10,32);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry && !draws.front().atlas_cell,
          "descriptor-only cell changes cannot clamp mismatched source UVs");
    cpu=seed(Kind);st16(row+2,9);st16(row+10,32);
    for(unsigned i=0;i<count;++i) {
        if(rectangle ? i==0 : (i&1)==0)
            st16(data+(Kind<2 ? 12*count+4*i : 10*i),9*16);
    }
    native<Kind>(cpu);
    check(draws.front().geometry!=first.geometry && draws.front().atlas_cell==std::array{9,12,40,44},
          "matching authored UV revision certifies new cell");
    check(first.atlas_cell==std::array{8,12,40,44},"retained draw keeps its original cell");
    // A real source mutation publishes a new immutable revision while old
    // queued frames retain their original vertex values.
    cpu=seed(Kind);
    if constexpr(Kind<2)st32(data,std::bit_cast<unsigned>(14.f));else st16(data+4,14);
    native<Kind>(cpu);const auto changed=draws.front();
    check(changed.geometry!=first.geometry && changed.geometry->revision!=first.geometry->revision,"real geometry mutation");
    check(first.geometry->vertices[0].local[0]==12.f,"old source lease is immutable");
    const auto life=changed.lifetime;
    st32(data-4,136u|1u);at1_geometry::world_allocation_freed(data,std::span<const std::uint8_t>(PS2_RAM,kRamSize));
    cpu=seed(Kind);native<Kind>(cpu);check(draws.front().lifetime!=life,"allocation reuse owns a new lifetime");
    const auto last_life=draws.front().lifetime;
    at1_geometry::world_epoch.fetch_add(1);
    cpu=seed(Kind);native<Kind>(cpu);
    check(draws.front().lifetime!=last_life && last_placement!=first_placement &&
          first_placement->geometry==first.geometry,
          "timeline replacement retires the owner without rewriting old placements");

    // Slot 4 is an explicitly selected color surface. Poison every old
    // descriptor field and reject its resource callbacks; geometry, game
    // lighting and fog still come from the same five real source owners.
    namespace resources=::at1::surface_resources;
    namespace display_resources=::at1::display_resources;
    constexpr unsigned handle=std::array{32u,64u,20u,40u,20u}[Kind];
    constexpr std::uint64_t object=(std::uint64_t{0x182cb8}<<32)|0x1880000;
    auto capture_seed=[&](unsigned context) {
        auto value=seed(Kind);capture_mode=true;oracle=false;yield_at=0;
        st16(data+handle,4);st8(data+handle+3,context);
        std::memset(PS2_RAM+0xadeae0+320*4,0xff,320);return value;
    };
    scene_source::WorldMaterialLease held;
    for(unsigned width:{256u,512u})for(unsigned context:{0u,1u}) {
        const auto lease=resources::create(object,scene_source::world_epoch.load(),
            {width,256,display_resources::ColorFormat::rgba5551,display_resources::DepthFormat::unsigned32});
        at1_surface_source::select_texture(lease);cpu=capture_seed(context);native<Kind>(cpu);
        const auto draw=draws.front();held=draw.material;
        const auto expected=(10ull<<20)|(std::uint64_t(width==256?8:9)<<26)|(8ull<<30)|(1ull<<34);
        check(held && held->surface_source==lease->color.value && held->surface_lease==lease &&
              !draw.tex0 && !draw.image_source && !draw.palette_source,
              "captured Qmap lost its explicit native surface owner");
        check(held->values.contexts[context].texture_value==expected &&
              held->values.contexts[context].replaces_image &&
              !held->values.contexts[context^1].fields,
              "captured Qmap used stale descriptor policy or wrong context");
        for(unsigned i=0;i<count;++i)
            check(draw.geometry->vertices[i].local==local[i] && draw.geometry->vertices[i].uv==expected_uv[i],
                  "captured Qmap changed authored geometry");
        check(draw.tint==expected_tint && draw.fog==float(expected_fog),"captured Qmap changed lighting or fog");
        const auto ordered=calls;
        cpu=capture_seed(context);yield_at=1;native<Kind>(cpu);
        check(calls==ordered && draws.front().material==held,
              "captured Qmap callback resume changed material ownership or order");
    }
    const auto surface=at1_surface_source::snapshot();const auto owners=resources::snapshot();
    const auto old_lease=held->surface_lease;
    cpu=capture_seed(1);yield_at=1;
    run_world(cpu,writer_pc[Kind]);
    check(cpu.pc==0xfeed0000u && draws.empty(),"capture checkpoint missed the game callback");
    const auto continuation=cpu.r[31].w[0];yield_at=0;
    scene_source::world_epoch.fetch_add(1);
    resources::restore(owners,scene_source::world_epoch.load());at1_surface_source::restore(surface);
    run_world(cpu,continuation);
    check(cpu.pc==returned && cpu.r[29].w[0]==stack && draws.size()==1 &&
          draws.front().material->surface_source==surface.surface &&
          draws.front().material->surface_lease!=old_lease,
          "captured Qmap checkpoint failed to bind the restored native owner");
    check(held->surface_lease==old_lease,"restoring capture rewrote an already submitted material");
    at1_surface_source::clear();cpu=capture_seed(1);bool refused=false;
    try {native<Kind>(cpu);} catch(const std::runtime_error &) {refused=true;}
    check(refused && draws.empty(),"captured Qmap guessed a surface from poisoned descriptor bytes");
    cpu=seed(Kind);cpu.pc=std::array{0x15c1dcu,0x15c920u,0x15d024u,0x15de84u,0x15d6e8u}[Kind];
    const auto before_lru=cpu;bool retired_lru=false;
    try {run_world(cpu,cpu.pc);}
    catch(const std::runtime_error &) {retired_lru=true;}
    check(retired_lru && draws.empty() && !std::memcmp(&before_lru,&cpu,sizeof cpu),
          "retired Qmap residency continuation still executes");
    const auto display_owner=at1_display_source::owner.initialize(display,scene_source::world_epoch.load(),
        {640,448,display_resources::ColorFormat::rgb8,display_resources::DepthFormat::unsigned16},
        {640,448,true,false});
    at1_surface_source::select_texture(resources::owners.at(object));
    const auto offscreen=at1_surface_source::snapshot();
    for(unsigned counter:{0u,1u})for(unsigned index:{2u,3u})for(unsigned context:{0u,1u}) {
        at1_display_source::owner.bind_texture_color(0,counter^1u);
        at1_display_source::owner.bind_texture_color(1,counter);
        cpu=capture_seed(context);st16(data+handle,index);
        std::memset(PS2_RAM+0xadeae0+320*index,0xff,320);native<Kind>(cpu);
        const auto &draw=draws.front();const auto &material=draw.material;
        check(material && material->surface_source==display_owner->colors[counter^(index==2)].value &&
              material->surface_lease==display_owner && !draw.tex0 && !draw.image_source && !draw.palette_source,
              "Qmap display alias did not retain the selected native bank");
        check(material->values.contexts[context].texture_value==((1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34)),
              "Qmap display alias changed the source sampling policy");
        check(at1_surface_source::snapshot().surface==offscreen.surface,
              "display bank sampling replaced the independently selected capture owner");
    }
    capture_mode=false;
}
static void exercise_deferred_mesh_bytes() {
    constexpr unsigned mesh=0x1870000, unrelated=0x1880000;
    for(unsigned i=0;i<64;i+=4)st32(mesh+i,0);
    unsigned completed=0;
    publish_ram_probe(unrelated,4,[&](std::uint8_t *out) {
        ++completed;
        std::memset(out,0xa5,4);
    });
    const auto before=at1_qmap_atlas::world_geometry<1>(mesh);
    check(before && before->count==4 && before->vertices[0].local[0]==0.f,
          "Qmap geometry did not read the authored quad");
    check(completed==0,"Qmap mesh decoding waited for unrelated deferred pixels");
    publish_ram_probe(mesh,4,[&](std::uint8_t *out) {
        ++completed;
        const float x=17.f;
        std::memcpy(out,&x,sizeof x);
    });
    const auto after=at1_qmap_atlas::world_geometry<1>(mesh);
    check(completed==1 && after && after!=before &&
          after->vertices[0].local[0]==17.f && before->vertices[0].local[0]==0.f,
          "Only the mesh write should invalidate Qmap geometry");
    check(ld32(unrelated)==0xa5a5a5a5 && completed==2,"unrelated device bytes were lost");
}
static void exercise_equal_mesh_backing() {
    constexpr unsigned left=0x1871000,right=0x1871100;
    for(unsigned i=0;i<64;i+=4) {st32(left+i,0);st32(right+i,0);}
    st32(left,std::bit_cast<unsigned>(-17.25f));st32(right,std::bit_cast<unsigned>(-17.25f));
    const auto first=at1_qmap_atlas::world_geometry<1>(left);
    const auto second=at1_qmap_atlas::world_geometry<1>(right);
    const auto left_lifetime=at1_geometry::world_resources.lifetime(left);
    const auto right_lifetime=at1_geometry::world_resources.lifetime(right);
    check(first && first==second && left_lifetime && right_lifetime && left_lifetime!=right_lifetime,
          "equal Qmap records did not share immutable mesh backing with distinct lifetimes");
    st32(right,std::bit_cast<unsigned>(22.f));
    const auto edited=at1_qmap_atlas::world_geometry<1>(right);
    check(edited && edited!=first && edited->vertices[0].local[0]==22.f &&
          first->vertices[0].local[0]==-17.25f &&
          at1_qmap_atlas::world_geometry<1>(left)==first &&
          at1_geometry::world_resources.lifetime(right)==right_lifetime,
          "editing one source mutated another source's queued geometry or lifetime");
    st32(right,std::bit_cast<unsigned>(-17.25f));
    check(at1_qmap_atlas::world_geometry<1>(right)==first,
          "returning to exact bytes did not reuse the still-owned mesh");
    at1_geometry::world_resources.release(left,64);
    check(!at1_geometry::world_resources.lifetime(left) &&
          at1_qmap_atlas::world_geometry<1>(right)==first,
          "freeing one source retired another source's mesh");
    check(at1_qmap_atlas::world_geometry<1>(left)==first &&
          at1_geometry::world_resources.lifetime(left)!=left_lifetime,
          "reallocated address inherited its old lifetime instead of only sharing bytes");
}
int main(int argc,char **argv) {try {
    check(argc==2,"retail ELF argument");std::ifstream file(argv[1],std::ios::binary);
    file.seekg(0x1000);file.read(reinterpret_cast<char *>(PS2_RAM+0x100000),9938616);check(bool(file),"retail constants");
    at1_geometry::world_submit.store(submitted);
    at1_geometry::world_placement_submit.store(placed);
    exercise_deferred_mesh_bytes();
    exercise_equal_mesh_backing();
    exercise_active_light<0>();exercise_active_light<1>();
    exercise_shared_render_light<0>();exercise_shared_render_light<1>();
    exercise_local_roster();
    exercise_inactive_light<0>();exercise_inactive_light<1>();
    for(unsigned kind:{0u,1u,2u,3u,4u})exercise_static_qmap_section(kind);
    exercise_static_qmap_section(0,true);
    exercise_registered_room_qmap();
    exercise<0>();exercise<1>();exercise<2>();exercise<3>();exercise<4>();
    std::puts("persistent Qmap: five source formats, callbacks, checkpoints, 20 capture policies, 40 display aliases, camera reuse, dirty geometry and allocation lifetimes passed");
    return 0;
} catch(const std::exception &e) {std::fprintf(stderr,"%s\n",e.what());return 1;}}
