#include "at1_qmap_atlas.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_ld128(std::uint32_t,Reg128&){std::abort();}
void slow_st128(std::uint32_t,const Reg128&){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned room=0x1830000,object=0x1860000,stack=0x1f00000;
unsigned projections{};
std::vector<std::pair<unsigned,unsigned>> writes;
void check(bool value,const char *reason) {
    if(!value)throw std::runtime_error(reason);
}

#include "retail_field_registry_projection.inc"

void compare(const Cpu &start,bool cached,unsigned depth=0) {
    std::array<std::uint8_t,48> expected{};
    std::fill_n(PS2_RAM+stack-16,expected.size(),0xf3);
    auto retail=start;
    writes.clear();
    retail_call(retail,depth);
    std::memcpy(expected.data(),PS2_RAM+stack-16,expected.size());
    const auto expected_writes=writes;
    const auto before=projections;

    std::fill_n(PS2_RAM+stack-16,expected.size(),0xf3);
    auto owned=start;
    writes.clear();
    native_call(owned,depth);
    check(std::memcmp(&retail,&owned,sizeof owned)==0,"anchor projection CPU/VU, PC or budget differs");
    check(std::memcmp(expected.data(),PS2_RAM+stack-16,expected.size())==0,"anchor projection stack differs");
    check(writes==expected_writes,"anchor projection stack writes or order differ");
    check(projections-before==unsigned(!cached && depth<kMaxDepth),"incorrect source projection reuse");
}

void run() {
    using projection=at1_qmap_atlas::FieldRegistryProjection;
    copy_to_ram(projection::call_pc,caller_code.data(),caller_code.size());
    copy_to_ram(projection::target_pc,projector_code.data(),projector_code.size());
    st32(room+20,object);
    scene_registry_revision::watch_world_page(stack>>ram_write_pages::shift,true);
    scene_source::world_write_observer.store([](unsigned at,unsigned size){writes.emplace_back(at,size);});

    Cpu root{};
    root.vu0.vf[0].f[3]=1.f;
    for(unsigned i=0;i<4;++i)root.vu0.vf[16+i].f[i]=1.f;
    native_begin(root); // Start without a preceding camera sample.
    native_begin(root); // A stationary pass may learn and reuse room values.

    std::mt19937 random(0xf8a1);
    Cpu input=root;
    set32(input.r[16],room);
    set32(input.r[29],stack);
    for(unsigned i=0;i<512;++i) {
        Reg128 anchor;
        for(auto &value:anchor.w)value=random();
        st128(object+16,anchor);
        set32(input.r[17],(i*67u)&2047u);
        input.budget=static_cast<int>(i)-256;
        input.r[15].d[1]=0x1234567887654321ull;
        for(unsigned j=16;j<20;++j)for(auto &value:input.vu0.vf[j].w)value=random();
        if(i%3==0)input.vu0.vf[0].w[3]=random();
        input.vu0.status=random();
        input.vu0.mac=random();
        compare(input,false);
        input.vu0.status=random();
        input.vu0.mac=random();
        compare(input,true);
        input.vu0.status=random();
        compare(input,true);
    }

    // Same root camera, but a layer controller updated the actual matrix.
    input.vu0.vf[18].w[1]^=1;
    compare(input,false);
    compare(input,true);
    input.vu0.vf[0].w[3]^=1;
    compare(input,false);
    compare(input,true);
    st32(object+20,ld32(object+20)^1);
    compare(input,false);
    compare(input,true);
    set32(input.r[29],stack+4);
    compare(input,false);
    set32(input.r[29],stack);

    // Direct retail path for a moving camera. The call-depth unwind retains
    // the original PC/delay slot and discards this pass's reuse admission.
    root.vu0.vf[16].w[1]^=1;
    native_begin(root);
    compare(input,false);
    native_begin(root);
    compare(input,true);
    compare(input,false,kMaxDepth);
    compare(input,false);
    native_begin(root);
    compare(input,true);

    for(const auto pc:{projection::call_pc,projection::target_pc}) {
        const auto opcode=ld32(pc);
        st32(pc,opcode^1);
        native_begin(root);
        compare(input,false);
        st32(pc,opcode);
        native_begin(root);
        compare(input,true);
    }
    scene_source::world_epoch.fetch_add(1,std::memory_order_release);
    native_begin(root);
    compare(input,false);
    native_begin(root);
    compare(input,false);
    compare(input,true);
}

void check_room_membership() {
    using namespace at1_qmap_atlas;
    constexpr auto table=FieldRoomMembership::table;
    constexpr unsigned count=36, stride=64;
    for(unsigned index=0;index<count;++index) {
        const auto address=room+stride*index;
        st32(table+4*index,address);
        st32(address+40,index%2 ? 0x300u : 0x200u);
    }
    st32(table+4*count,0);
    st32(room+stride*25+40,0x100u);

    const auto compare=[&]<bool Begin>(unsigned index,int budget) {
        Cpu input{};
        input.budget=budget;
        set32(input.r[14],0xd10000u);
        set32(input.r[15],4*index);
        set32(input.r[17],index);
        set32(input.r[22],0x1234u);
        input.r[14].d[1]=0x1234567887654321ull;
        input.r[15].d[1]=0xaabbccddu;
        const auto walk=[&](Cpu &cpu,bool indexed) {
            auto &r=cpu.r;
            bool begin=Begin;
            for(;;begin=true) {
                RegistryMember selection;
                if(indexed)selection=begin ? select_field_registry_member<true>(cpu) :
                    select_field_registry_member<false>(cpu);
                else {
                    if(begin){set32(r[14],0xD10000u);--cpu.budget;}
                    set32(r[14],r[14].w[0]+7712u);
                    set32(r[15],r[15].w[0]+r[14].w[0]);
                    set32(r[16],ld32(r[15].w[0]+120));cpu.budget-=5;
                    if(!r[16].d[0]){r[16].d[0]=r[22].d[0];return RegistryMember::end;}
                    set32(r[14],ld32(r[16].w[0]+40));
                    r[15].d[0]=r[14].d[0]&256u;cpu.budget-=4;
                    if(r[15].d[0]) {
                        r[15].d[0]=r[14].d[0]&512u;cpu.budget-=3;
                        if(!r[15].d[0])return RegistryMember::candidate;
                    }
                    set32(r[17],r[17].w[0]+1u);selection=RegistryMember::skip;
                }
                if(selection!=RegistryMember::skip)return selection;
                r[15].d[0]=r[17].sd[0]<FieldRoomMembership::max_rooms;
                cpu.budget-=3;
                const bool more=r[15].d[0]!=0;
                set32(r[15],r[17].w[0]<<2);
                if(!more){r[16].d[0]=r[22].d[0];--cpu.budget;return RegistryMember::end;}
                if(cpu.budget<0)return RegistryMember::skip;
            }
        };
        auto expected=input,actual=input;
        const auto expected_member=walk(expected,false);
        const auto actual_member=walk(actual,true);
        check(expected_member==actual_member && std::memcmp(&actual,&expected,sizeof actual)==0,
              "indexed room selection retains source ordering, mutations and suspension boundary");
        return actual.r[16].w[0];
    };
    for(int budget:{0,13,16,24,107,500,5000}) {
        compare.template operator()<true>(0,budget);
        compare.template operator()<false>(1,budget);
    }
    check(compare.template operator()<true>(0,5000)==room+stride*25,"first active room");
    st32(room+stride*4+40,0x100u);
    check(compare.template operator()<true>(0,5000)==room+stride*4,"script activation changes membership");
    st32(table+4*4,room+stride*25);
    check(compare.template operator()<true>(0,5000)==room+stride*25,"registry entry replacement");
    st32(table+4*2,0);
    check(compare.template operator()<true>(0,5000)==0x1234u,"registry sentinel ends traversal");
    store(PS2_RAM+table+4*2,room+stride*4);
    scene_source::world_epoch.fetch_add(1,std::memory_order_release);
    check(compare.template operator()<true>(0,5000)==room+stride*4,"new RAM timeline rebuilds membership");
}
}

int main() {
    run();
    check_room_membership();
    std::puts("retail Qmap field anchor projection: 512 rooms, changing layer/camera, unwind and RAM proof PASS");
}
