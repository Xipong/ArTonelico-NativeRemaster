#include "payload_spool.hpp"

#include <cassert>
#include <cstdio>
#include <thread>

using Spool=ps2::PayloadSpool;

int main() {
    Spool spool(128,96);
    std::size_t stored=0;
    const auto trace=[&](std::size_t bytes,auto write){write();stored+=bytes;};
    std::vector<std::uint32_t> reserved(1,78);
    reserved.reserve(32);
    auto resident=spool.capture(reserved,trace);
    assert(!resident.spilled() && spool.resident_bytes()==128 && reserved.front()==78);
    std::vector<Spool::Snapshot> edits;
    for(unsigned revision=1;revision<=512;++revision) {
        std::vector<std::uint32_t> pixels(8,revision);
        pixels.back()=revision+1;
        edits.push_back(spool.capture(pixels,trace));
        assert(edits.back().spilled() && !pixels.capacity());
    }
    assert(stored==512*32 && spool.resident_bytes()==128);
    std::thread consumer([&] {
        // Check partial segments and reverse order with independently owned ranges.
        for(unsigned revision=512;revision;--revision) {
            std::vector<std::uint32_t> restored;
            edits.back().restore(restored);
            assert(restored.size()==8 && restored.front()==revision && restored.back()==revision+1);
            edits.pop_back();
        }
        resident={};
    });
    consumer.join();
    assert(spool.resident_bytes()==0);
    std::vector<std::uint32_t> fresh(32,3);
    auto new_resident=spool.capture(fresh,trace);
    assert(!new_resident.spilled() && fresh.size()==32 && spool.resident_bytes()==128);
    std::puts("UI raster spool PASS");
}
