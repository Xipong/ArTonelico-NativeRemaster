#include "at1_primitive_source.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "../../fixtures/ram_probe.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include <array>
#include <iostream>

namespace ps2 {
bool preempt(Cpu &) {return true;}
}

namespace {
using namespace ps2;
using ee_fixture::check;
#include "order_table.inc"

constexpr unsigned base=0x1700000, table=0x9858c0;
void compare(const Cpu &a,const Cpu &b) {
    check(a.pc==b.pc && a.budget==b.budget,"order table changed continuation or event time");
    check(!std::memcmp(a.r,b.r,sizeof a.r),"order table changed registers");
}
void build(int budget,unsigned count) {
    Cpu a{};
    a.r[4].w[0]=base;a.r[5].w[0]=count;a.r[31].w[0]=0x1234;a.budget=budget;
    Cpu b=a;
    std::array<std::uint8_t,520> expected;
    fill_ram(base,0x55,expected.size());oracle_build(a);
    std::memcpy(expected.data(),ram_access_range(base,expected.size()),expected.size());
    fill_ram(base,0x55,expected.size());native_build(b);
    compare(a,b);
    check(!std::memcmp(expected.data(),ram_access_range(base,expected.size()),expected.size()),"wrong link prefix");
}
void walk(int budget) {
    Cpu a{};
    a.r[16].w[0]=base;a.r[29].w[0]=base+1024;a.budget=budget;
    Cpu b=a;
    oracle_walk(a);native_walk(b);compare(a,b);
}
}

int main(int argc,char **argv) {
    check(argc==2,"retail ELF required");
    ee_fixture::load_retail_payload(argv[1],g_ram);
    for(auto count:{1u,2u,9u,64u}) {
        for(int budget:{0,5,12,13,28,29,30,125,512,1024})build(budget,count);
        for(int budget:{0,14,15,16,29,30,31,479,960,1024})walk(budget);
    }
    st32(base+8*7+4,1);walk(1024); // stop at the first drawable
    st32(base+8*2,base+8*7);walk(1024); // an inserted link, not the next slot
    st32(table,0x12eda4);walk(1024);st32(table,0x12f918);

    Cpu link{};
    link.r[4].w[0]=base;link.r[12].w[0]=63;link.budget=64;
    at1_primitive_source::link_empty_buckets(link);
    check(link.r[13].w[0]==8 && link.budget==0 && ld64(base+56)==base+64,"link prefix at event");
    build(1024,64);
    unsigned reads=0;
    publish_ram_probe(base+8*8,1,[&](auto *out){++reads;*out=0;});
    Cpu c{};c.budget=1024;c.r[16].w[0]=base;
    at1_primitive_source::visit_empty_buckets(c);
    check(!reads && c.r[16].w[0]==base+8*8 && c.budget==1024-15*8,"scan crossed a device value");
    c.r[4].w[0]=base;c.r[12].w[0]=63;
    at1_primitive_source::link_empty_buckets(c);
    check(!reads && !c.r[13].w[0],"grouped a pending write");
    fill_ram(base,0,512);
    const auto revision=ram_revision::stamp(base,512,true);
    at1_primitive_source::link_empty_buckets(c);
    check(!c.r[13].w[0],"grouped a tracked write");
    build(1024,64);
    check(ram_revision::stamp(base,512,false)>revision,"lost tracked write");
    std::cout<<"PASS primitive order table\n";
}
