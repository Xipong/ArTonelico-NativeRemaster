#include "native_model_direct_fixture.hpp"
#include "at1_native_model_ingress.hpp"
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
using namespace direct_fixture;

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) { throw std::runtime_error("unexpected watch"); }
#define REFUSE(OP,TYPE) TYPE OP(unsigned) { throw std::runtime_error(#OP); }
REFUSE(slow_ld8,std::uint8_t) REFUSE(slow_ld16,std::uint16_t)
REFUSE(slow_ld32,std::uint32_t) REFUSE(slow_ld64,std::uint64_t)
#undef REFUSE
void slow_ld128(unsigned,Reg128&) { throw std::runtime_error("unexpected slow read"); }
void slow_st8(unsigned,std::uint8_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st16(unsigned,std::uint16_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st32(unsigned,std::uint32_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st64(unsigned,std::uint64_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st128(unsigned,const Reg128&) { throw std::runtime_error("unexpected slow write"); }
void breakpoint(Cpu&,unsigned) { throw std::runtime_error("unexpected source break"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected source preemption"); }
std::uint64_t frame_count() { return 4; }
namespace at1_native_model_ingress { std::uint64_t lifetime() noexcept { return 9; } }
void shape_call(Cpu&,unsigned);
}
#include "direct_shape_aot.inc"

namespace {
constexpr unsigned object=0x100000,base=0x110000,shape_node=base+0x100,micro_node=base+0x200,
    source_mesh=base+0x300,state=0x120000,common=0x121000,micro_state=0x122000,bank_table=0x123000,
    records=0x124000,selectors=0x125000,mesh_ids=0x126000,
    packet_context=0x130000,packet_header=0x131000,packet_buffer=0x132000,
    outer_context=0x133000,outer_buffer=0x134000,programs=0x135000,mesh_header=0x136000,
    mesh_payload=0x137000,stack=0x1e00000;
bool native_hooks;
unsigned matrix_calls{},mesh_calls{},finish_calls{};
using ps2::g_ram;
void put(unsigned at,unsigned value) { std::memcpy(g_ram+at,&value,4); }
unsigned get(unsigned at) { unsigned v; std::memcpy(&v,g_ram+at,4); return v; }
ps2::Cpu cpu() {
    ps2::Cpu c{}; c.budget=1000000; c.r[29].w[0]=stack; c.r[31].w[0]=0x14f410; return c;
}
void setup(bool native,unsigned negative=0) {
    using namespace ps2::at1_native_model_ingress;
    reset(); (void)ordered::sender.reset();
    std::memset(g_ram,0,ps2::kRamSize);
    auto bytes=direct_fixture::chunk(shape());
    std::memcpy(g_ram+source_mesh,bytes.data(),bytes.size());
    const unsigned extent=0x300+unsigned(bytes.size());
    put(base,1); put(base+12,3);
    std::memcpy(g_ram+base+16,"Shape",6); put(base+28,0x100);
    std::memcpy(g_ram+base+32,"Micro",6); put(base+44,0x200);
    put(shape_node,0x30101); put(shape_node+12,3);
    put(shape_node+32,0x30101); put(shape_node+36,0x1000001); put(shape_node+40,0x300);
    put(stack,extent);
    auto c=cpu(); c.r[17].w[0]=object; c.r[2].w[0]=base; c.r[31].w[0]=0x14f0d4;
    if (native) loaded(c);
    // The existing relocated owner fields are inputs to this source Shape
    // witness. Loader/relocator equivalence has its independent source test.
    put(base,0x02000001); put(base+28,shape_node); put(base+44,micro_node);
    put(shape_node+8,0x338378); put(shape_node+24,state);
    put(micro_node+8,0x3360d0); put(micro_node+24,micro_state);
    put(object,shape_node); put(object+20,common); put(object+76,base);
    c.r[2].w[0]=0; c.r[31].w[0]=0x14f0e0;
    if (native) relocated(c);
    put(state,source_mesh); put(state+12,records); put(state+52,selectors); put(state+56,mesh_ids);
    put(micro_state+20,0x30000000); put(micro_state+24,0x412); put(micro_state+48,bank_table); put(micro_state+52,1);
    put(bank_table,negative==1?0x3e0ff0:direct::bank_upload);
    auto cam=camera(); auto bounds=guard();
    std::memcpy(g_ram+common,cam.data(),64); std::memcpy(g_ram+common+224,bounds.data(),16); put(common+216,0x40);
    put(records+12,2); put(selectors,UINT32_MAX); put(selectors+4,UINT32_MAX); put(mesh_ids,0x1234);
    for (unsigned i=0;i<2;++i) {
        auto w=identity(); w[3]=words(25.f*i,0,0,1);
        std::memcpy(g_ram+records+32+144*i,w.data(),64);
    }
    if (negative==2) put(records+16+144+8,1); // one source-clipped bone is absent from both owners
    put(0xa83708,programs); put(0xa8370c,1);
    put(programs+28,mesh_header); put(programs+32,0x1234);
    put(mesh_header,mesh_payload); put(mesh_payload,0x60000000);
    put(0xa83740,outer_context); put(outer_context+8,outer_buffer); put(outer_context+12,128);
    put(packet_context+28,packet_header); put(packet_header,packet_buffer);
    put(0x8be348,12); put(0x8be350,UINT32_MAX);
    c.r[19].w[0]=object; c.r[31].w[0]=0x14f4a0;
    if (native) ready(c);
    c.r[17].w[0]=object;
    if (native) begin(c);
    matrix_calls=mesh_calls=finish_calls=0; native_hooks=native;
}
}

namespace ps2 {
void shape_call(Cpu &c,unsigned pc) {
    switch (pc) {
    case 0x337da0: return native_hooks?shape_packets_native::run(c):shape_packets::run(c);
    case 0x33b998: return micro_record::run(c);
    case 0x32edb8: ++matrix_calls; return upload::run(c);
    case 0x32ef80: ++mesh_calls; return call_packet::run(c);
    case 0x32f710: return gif_packet::run(c);
    case 0x32fb18: return upload_count::run(c);
    case 0x32eb28: return source_flush::run(c);
    case 0x32e298: return end_tag::run(c);
    case 0x32e538: ++finish_calls; return finish_chain::run(c);
    case 0x32e4c0:
        // Bounded allocation seam only; all subsequent SDK tag/capacity and
        // queue writes, including the complete outer CALL, remain original.
        put(0xa83710,packet_context); put(packet_context+8,packet_buffer); put(packet_context+12,128);
        c.r[2].w[0]=0; c.pc=c.r[31].w[0]; return;
    default: throw std::runtime_error("unexpected Shape SDK source call");
    }
}
}

int main() {
    try {
        for (unsigned negative=0;negative<5;++negative) {
            setup(false,negative);
            auto original=cpu(); original.r[4].w[0]=state;
            ps2::shape_call(original,0x337da0);
            const std::vector<std::uint8_t> memory(g_ram,g_ram+ps2::kRamSize);
            check(original.r[2].w[0]==0 && finish_calls==1,"original source Shape failed");
            setup(true,negative);
            auto observed=cpu(); observed.r[4].w[0]=state;
            ps2::shape_call(observed,0x337da0);
            check(!std::memcmp(memory.data(),g_ram,memory.size()),"native author changed SDK/matrix/game state");
            check(!std::memcmp(original.r,observed.r,sizeof original.r) && original.pc==observed.pc && original.budget==observed.budget,
                  "native author changed original source return/registers");
            check(matrix_calls==(negative==2?1u:2u) && mesh_calls==matrix_calls && finish_calls==1,
                  "native author suppressed original matrix/CALL writers");
            check(get(outer_buffer)==0x50000000 && get(outer_buffer+4)==packet_buffer &&
                  !get(0xa83710),"original outer CALL/active owner");
            check(get(packet_buffer+16)==0x30000008 && get(packet_buffer+32)==0x50000000,
                  "32EDB8 or 337EBC side effect changed");
            if (negative==3 || negative==4) {
                auto c=cpu(); c.r[4].w[0]=negative==3 ? object : micro_state;
                if (negative==3) ps2::at1_native_model_ingress::retire(c);
                else ps2::at1_native_model_ingress::freed(c);
            }
            ordered::Tag outer{outer_buffer,{}}; std::memcpy(outer.words.data(),g_ram+outer_buffer,16);
            std::vector<ordered::Marker> events;
            const auto post=[&](auto m) noexcept { events.push_back(m); return true; };
            check(!ordered::sender.tag(outer,0x145,false,{4,9},post),"unexpected outer cancellation");
            if (negative==1 || negative==3 || negative==4) { check(events.empty(),"wrong Micro or retired owner bound work"); continue; }
            check(events.size()==1 && events[0].kind==ordered::Kind::begin,"completed Shape did not bind native work");
            bool visited=false;
            (void)ordered::pending.consume(events[0].ticket,{4,9},[&](const auto &work) {
                visited=true;
                check(work.group.vertices.size()==matrix_calls*6 && work.group.group.passes.size()==matrix_calls,
                      "source bones/material order omitted");
            });
            check(visited,"native work unavailable");
            (void)ordered::sender.reset();
        }
        std::cout<<"retail Shape + 32EDB8/32EF80/FLUSH/32E538: identical RAM/register/SDK effects, source-owned completed CALL and lifetime negatives OK\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
