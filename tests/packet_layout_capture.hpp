#pragma once
// Capture projections independently of the unmodified guest packet.
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
namespace packet_layout {
struct Endpoint { unsigned address; std::uint64_t original, layout; };
static std::vector<Endpoint> endpoints;
static std::map<std::pair<unsigned, unsigned>, std::vector<std::uint64_t>> original_packets;

void observe(unsigned address, std::uint64_t original, std::uint64_t layout) {
    check(ps2::ld64(address) == original, "source producer must store original XYZ");
    endpoints.push_back({address, original, layout});
}

std::vector<std::uint64_t> read(unsigned buffer, unsigned bytes, unsigned record, unsigned value) {
    check(bytes % 8 == 0, "source packet has a partial word");
    std::vector<std::uint64_t> packet(bytes / 8);
    std::memcpy(packet.data(), ps2::g_ram + buffer, bytes);
    // The existing scenario matrix renders every record/value before binding
    // widescreen. Keep that complete original packet as an independent oracle.
    auto [it, inserted] = original_packets.try_emplace({record, value}, packet);
    check(packet == it->second, "source packet bytes changed");
    for (const auto& e : endpoints) {
        const unsigned offset = e.address - buffer;
        check(offset % 8 == 0 && offset / 8 < packet.size(), "layout observation outside packet");
        check(packet[offset / 8] == e.original, "observed layout endpoint overwritten");
        packet[offset / 8] = e.layout;
    }
    endpoints.clear();
    return packet;
}
} // namespace packet_layout
