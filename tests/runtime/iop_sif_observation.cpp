#include "../fixtures/ram_probe.hpp"
#include "iop/sif.cpp"

#include <cassert>
#include <cstdlib>

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"

namespace ps2::iop {
std::vector<kernel::Job> kernel::scheduled_cdvd_calls() { return {}; }
std::uint8_t g_ram[kRamSize]{};
std::uint32_t read32(std::uint32_t p) { return ram32(p); }
void write32(std::uint32_t p, std::uint32_t v) { set_ram32(p,v); }
}

int main() {
    using namespace ps2;
    constexpr auto capture=0x1000000u,descriptor=0x2000u;
    store_ram<std::uint32_t>(descriptor,0x87654321u);
    g_spr[5]=0xa9;
    store_ram<std::uint8_t>(kRamSize-1,0x41);
    store_ram<std::uint8_t>(0,0x42);
    unsigned joins=0;
    publish_ram_probe(capture,1,[&](std::uint8_t *out) {++joins;*out=0x6a;});
    assert(sif::ee_read<std::uint32_t>(0xa0000000u|descriptor)==0x87654321u);
    assert(*sif::ee_ptr(kScratchpadBase+5,1)==0xa9);
    assert(sif::ee_bytes(kRamSize-1,2)=="AB");
    assert(joins==0 && deferred_ram::pending.load());
    assert(sif::ee_read<std::uint8_t>(capture)==0x6a);
    assert(joins==1 && !deferred_ram::pending.load());

    // Restore both kinds of endpoint and the original pending bind deadline and transfer IDs.
    using namespace ps2::sif;
    g_hle_servers[17]={[](auto...){return true;}};
    register_endpoint({123,19,0,66});
    register_endpoint({321,19,0,88});
    register_endpoint({123,19,0,77}); // retain priority on an in-place update
    g_iop_binds[42]={19,567,true};
    g_iop_dma_id=80;g_ee_dma_id=90;
    constexpr auto client=0x100u, result=0x800u, pool=0x1000u;
    g_packets.base=pool;
    std::uint32_t record{};
    for (unsigned i=0; i<kIopRpcPacketCount; ++i) {
        const auto packet=g_packets.begin(client+i*8, i==2 ? result : 0, record);
        assert(packet==pool+i*kIopRpcPacketSize && record==((i<<16)|5u));
        assert(iop::read32(client+i*8)==packet && iop::read32(packet+24)==i+1);
    }
    state::Writer saved;
    sif::state(saved);
    active_host(17)->active=false;
    assert(!active_host(17));
    g_guest_servers.clear();g_iop_binds.clear();
    g_iop_dma_id=g_ee_dma_id=0;
    g_packets={};
    state::Reader restored(saved.out.data(),saved.out.size());
    sif::state(restored);
    restored.require_end();
    assert(active_host(17) && active_host(17)->invoke(0,0,0,0,0,1));
    const auto *endpoint=first_guest_server(19);
    assert(endpoint && endpoint->sd==123 && endpoint->buf==77);
    register_endpoint({123,20,0,99});
    assert(first_guest_server(19)->sd==321 && first_guest_server(20)->buf==99);
    register_endpoint({123,19,0,77});
    assert(!first_guest_server(20) && first_guest_server(19)->sd==321);
    assert(g_iop_binds.at(42).deadline==567 && g_iop_binds.at(42).reported);
    assert(g_iop_dma_id==80 && g_ee_dma_id==90);

    // A stale client and an unaligned address must leave the ring full.
    iop::write32(client+4,0);
    g_packets.complete_client(client);
    g_packets.complete(pool+4);
    assert(!g_packets.begin(0x600,0,record));
    g_packets.complete(result);
    constexpr auto packet=pool+2*kIopRpcPacketSize;
    assert(iop::read32(packet+16)==0 && iop::read32(packet+24)==0);
    assert(g_packets.begin(0x600,0,record)==packet);
    g_packets.complete_client(client+8);
    g_packets.complete(pool);
    assert(g_packets.begin(0x608,0,record)==pool);
    assert(g_packets.begin(0x610,0,record)==pool+kIopRpcPacketSize);
}
