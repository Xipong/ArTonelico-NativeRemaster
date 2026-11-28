// Included after the existing Clip fixture helpers; generated source stays private.
namespace ps2 {
void shape_call(Cpu&, unsigned);
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("unexpected source break"); }
}
#include "shape_packet_aot.inc"

namespace {
constexpr unsigned packet_context=0x1c00000, packet_buffer=0x1c01000;
constexpr unsigned shape_node=0x1c02000, shape_state=0x1c02100;
constexpr unsigned shape_indices=0x1c02200, shape_packet_ids=0x1c02300;
constexpr unsigned sdk_programs=0x1c02400, sdk_packet_header=0x1c02500, mesh_payload=0x1c02600;
unsigned begins{}, ends{}, flushes{};
}

namespace ps2 {
void shape_call(Cpu &c, unsigned address) {
    switch(address) {
    case 0x337da0: return shape_packets::run(c);
    case 0x33b998: return micro_record::run(c);
    case 0x32edb8: return upload::run(c);
    case 0x32ef80: return call_packet::run(c);
    case 0x32f710: return gif_packet::run(c);
    case 0x32fb18: return upload_count::run(c);
    case 0x32e4c0:
        ++begins; store(g_ram+0xa83710,packet_context);
        store(g_ram+packet_context+8,packet_buffer);
        store(g_ram+packet_context+12,128u); break;
    case 0x32e538: ++ends; break;
    case 0x32eb28: ++flushes; break;
    default: throw std::runtime_error("unexpected Shape or SDK boundary: "+std::to_string(address));
    }
    c.r[2].d[0]=0; c.pc=c.r[31].w[0];
}
}

namespace {
void clip_to_packets(float x, bool rejected) {
    // Reuse the source camera/common/Clip chain and its independently checked result.
    clip_guardband(x,1,rejected);
    constexpr unsigned micro=0x1b10000;
    // The same record which Clip wrote is exposed by the exact chunk accessor.
    const unsigned chunk=micro-16;
    store(g_ram+chunk+12,1u);store(g_ram+micro+12,0u);
    std::memset(g_ram+shape_node,0,0x800);
    std::memset(g_ram+packet_buffer,0x6d,0x400);
    store(g_ram+shape_node+24,shape_state);store(g_ram+shape_state+12,chunk);
    store(g_ram+shape_state+48,0u);store(g_ram+shape_state+52,shape_indices);
    store(g_ram+shape_state+56,shape_packet_ids);store(g_ram+shape_indices,~0u);
    store(g_ram+shape_packet_ids,0x1234u);
    store(g_ram+0xa83708,sdk_programs);store(g_ram+0xa8370c,1u);
    store(g_ram+sdk_programs+28,sdk_packet_header);store(g_ram+sdk_programs+32,0x1234u);
    store(g_ram+sdk_packet_header,mesh_payload);
    store(g_ram+0xa83758,0u);
    // Exact default V4_32, no fixed NUM override, interrupts off.
    store(g_ram+0x8be348,12u);store(g_ram+0x8be34c,0u);
    store(g_ram+0x8be350,~0u);store(g_ram+0x8be354,0u);
    const std::vector<std::uint8_t> matrix_data(g_ram+micro+16,g_ram+micro+144);
    const std::vector<std::uint8_t> state_data(g_ram+shape_state,g_ram+shape_state+64);
    begins=ends=flushes=0;
    Cpu c{};c.budget=10000000;c.r[4].w[0]=shape_node;c.r[5].w[0]=3;
    c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    shape_callback::run(c);
    check(c.pc==0x14f410&&c.r[2].w[0]==0,"Shape callback return");
    check(begins==1&&ends==1&&flushes==1,"controlled sink ownership");
    const unsigned bytes=ld32(packet_context+8)-packet_buffer;
    check(bytes==(rejected?32u:64u),"original Shape packet extent");
    check(ld32(packet_buffer)==0x30000002u,"opening GIF DMA REF");
    check(ld32(packet_buffer+4)==0xa837b0u,"opening GIF template reference");
    check(ld32(packet_buffer+8)==0u&&ld32(packet_buffer+12)==0x50000002u,"opening DIRECT command");
    const unsigned closing=packet_buffer+(rejected?16u:48u);
    check(ld32(closing)==0x30000002u&&ld32(closing+4)==0xa837d0u,"closing GIF DMA REF");
    check(ld32(closing+8)==0u&&ld32(closing+12)==0x50000002u,"closing DIRECT command");
    if(!rejected) {
        check(ld32(packet_buffer+16)==0x30000008u,"visible mesh uploads eight qwords");
        check(ld32(packet_buffer+20)==micro+16,"upload references Clip record matrix");
        check(ld32(packet_buffer+24)==0x01000101u,"original VIF STCYCL");
        check(ld32(packet_buffer+28)==0x6c080000u,"original V4_32 UNPACK");
        check(ld32(packet_buffer+32)==0x50000000u&&ld32(packet_buffer+36)==mesh_payload,"actual mesh DMA CALL");
        check(ld32(packet_buffer+40)==0u&&ld32(packet_buffer+44)==0u,"mesh CALL padding");
    }
    check(ld32(micro+8)==unsigned(rejected),"Shape changed Clip visibility result");
    check(!std::memcmp(matrix_data.data(),g_ram+micro+16,128),"Shape changed matrix payload");
    check(!std::memcmp(state_data.data(),g_ram+shape_state,64),"Shape changed own metadata");
    check(ld32(packet_context+12)==128-bytes/16,"actual packet capacity accounting");
    check(ld32(packet_buffer+bytes)==0x6d6d6d6du,"writer exceeded packet extent");
}
}

