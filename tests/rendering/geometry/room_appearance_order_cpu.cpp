#include "at1_field_rooms.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include <cstdio>

namespace ps2 {
bool preempt(Cpu &) {std::abort();}
}

using namespace ps2;
#include "../../fixtures/ee_cop2.hpp"
#include "room_appearance_retail.inc"

namespace {
constexpr unsigned room0=0x1830000,room1=room0+64;
constexpr unsigned placement0=0x1840000,placement1=placement0+0x200;
constexpr unsigned descriptor=0x1850000,material=descriptor+0x100;
constexpr unsigned mesh=0x1860000,untouched=mesh+0x100,origin=mesh+0x200;
constexpr unsigned room_list=0xd10000+7712+120;
constexpr unsigned return_pc=0x1234;
using ee_fixture::check;

void room(unsigned address,unsigned base,unsigned rows,unsigned published) {
    st32(address+4,29);
    st16(address+16,rows);
    st32(address+20,base);
    st32(address+40,published);
    st32(base+48*rows,0);
}

void row(unsigned base,int x,unsigned data) {
    st32(base,descriptor);
    st32(base+16,fp::cvt_s_w(x));
    st32(base+36,data);
}

Cpu input() {
    Cpu c{};
    c.r[4].w[0]=origin;
    c.r[5].w[0]=100;
    c.r[31].w[0]=return_pc;
    c.f[12]=fp::cvt_s_w(16);
    c.budget=4096;
    return c;
}

void run(bool across_rooms,bool inverted) {
    at1_field_rooms::Rooms native;
    st32(descriptor,material);
    st16(descriptor+12,1);
    const auto second=across_rooms ? placement1 : placement0+48;
    room(room0,placement0,across_rooms ? 1 : 3,0);
    row(placement0,inverted ? 3 : 11,mesh);
    if(across_rooms)room(room1,placement1,2,0x100);
    row(second,inverted ? 11 : 3,mesh);
    row(second+48,24,untouched); // spatial rejection still has no write
    st32(room_list,room0);
    st32(room_list+4,across_rooms ? room1 : 0);
    st32(room_list+8,0);
    native.publish(room0);
    if(across_rooms)native.publish(room1);

    st8(untouched+40,28);
    st8(mesh+40,40);
    auto old=input();
    retail_approach(old);
    const auto opacity=ld8(mesh+40);
    check(opacity==(inverted ? 91 : 92),"retail ordered blending oracle only");
    st8(mesh+40,40);
    auto current=input();
    native.approach(current);
    check(old.pc==current.pc && current.pc==return_pc,"native retail return");
    check(ld8(untouched+40)==28,"outside the effect leaves its mesh unchanged");
    check(ld8(mesh+40)==opacity,"spatial order changed the shared authored opacity");
}

void qmap_consumers() {
    at1_field_rooms::Rooms native;
    st32(descriptor,material);
    st16(descriptor+12,51);
    st16(mesh+32,5);
    st8(mesh+35,0);
    st32(mesh+12,fp::cvt_s_w(2));
    st32(mesh+16,fp::cvt_s_w(2));
    st16(mesh+28,32);
    st16(mesh+30,32);
    const auto texture=at1_texture_manager::indexed_descriptor(5);
    st16(texture+82,1);
    st8(mesh+40,40);
    room(room0,placement0,1,0x100);
    row(placement0,11,mesh);
    room(room1,placement1,2,0);
    row(placement1,3,mesh);
    row(placement1+48,24,mesh);
    native.publish(room0);
    native.publish(room1);
    const auto check_consumers=[&](unsigned index,unsigned count) {
        const auto *r=native.at(index);
        check(r && r->qmap.segments.size()==1,"ordinary QMap plan admission");
        const auto &tiles=r->qmap.segments.front().tiles;
        check(tiles.size()==count,"ordinary QMap aliases retained as separate draws");
        for(const auto &tile:tiles)
            check(tile.base_fog>>24==ld8(mesh+40),"every cached draw reads the same final opacity");
    };

    auto c=input();
    native.approach(c);
    check(ld8(mesh+40)==92,"shared source byte after ordered updates");
    check_consumers(0,1);
    check_consumers(1,2); // including the alias outside the radius

    state::Writer checkpoint;
    native.state(checkpoint);
    native.clear();
    state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
    native.state(restored);
    c=input();
    native.approach(c);
    check_consumers(0,1);
    check_consumers(1,2);
    const auto restored_opacity=ld8(mesh+40);

    native.retire(1);
    c=input();
    c.r[5].w[0]=24;
    native.approach(c);
    check(ld8(mesh+40)<restored_opacity && !native.at(1),"retired room no longer controls the effect");
    check_consumers(0,1);
}
}

int main() {
    for(bool across:{false,true})for(bool invert:{false,true})run(across,invert);
    qmap_consumers();
    std::puts("PASS authored room opacity order");
}
