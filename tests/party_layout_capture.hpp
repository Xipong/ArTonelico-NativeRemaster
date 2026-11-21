// Test-only view of the production party layout observations. Never write the
// projected endpoints to EE RAM. Compare the whole guest packet to the first
// (unbound) draw of this descriptor/value, then expose the projected copy to
// the original exact geometry and caller-refusal assertions.
#include <map>
namespace party_layout {
struct Endpoint { unsigned address; std::uint64_t original, projected; };
std::vector<Endpoint> seen;

void observe(unsigned address, std::uint64_t original, std::uint64_t projected) {
    check(ps2::ld64(address) == original, "party observer replaced source XYZ");
    seen.push_back({address, original, projected});
}

void read(std::vector<std::uint64_t>& packet, unsigned buffer, unsigned bytes,
          unsigned record, unsigned value) {
    check(bytes == packet.size()*8, "partial party packet");
    std::memcpy(packet.data(), ps2::g_ram + buffer, bytes);
    static std::map<std::pair<unsigned,unsigned>, std::vector<std::uint64_t>> originals;
    const auto [it, inserted] = originals.try_emplace({record, value}, packet);
    check(it->second == packet, "wide or refused draw changed guest packet bytes");
    for (const auto& endpoint : seen) {
        const unsigned offset = endpoint.address - buffer;
        check(offset < bytes && !(offset % 8), "observation outside completed party packet");
        check(packet[offset/8] == endpoint.original, "party endpoint no longer matches store");
        packet[offset/8] = endpoint.projected;
    }
    seen.clear();
}
} // namespace party_layout
