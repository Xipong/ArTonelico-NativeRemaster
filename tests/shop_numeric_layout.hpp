// Included by the numeric source fixture after the isolated PS2 memory helpers.
#include <map>
namespace shop_layout {
struct Endpoint { unsigned address; std::uint64_t original, layout; };
static std::vector<Endpoint> endpoints;
static std::map<std::pair<unsigned, unsigned>, std::vector<std::uint64_t>> original_packets;

void observe(unsigned address, std::uint64_t original, std::uint64_t layout) {
    check(ps2::ld64(address) == original, "numeric producer must store original XYZ");
    endpoints.push_back({address, original, layout});
}

std::vector<std::uint64_t> finish(unsigned record, unsigned value, unsigned buffer,
                                  const std::vector<std::uint64_t>& source) {
    // The existing scenario matrix renders every record/value before binding
    // widescreen. Keep that complete original packet as an independent oracle.
    auto [it, inserted] = original_packets.try_emplace({record, value}, source);
    check(source == it->second, "numeric source packet bytes changed");
    auto layout = source;
    for (const auto& e : endpoints) {
        const unsigned offset = e.address - buffer;
        check(offset % 8 == 0 && offset / 8 < source.size(), "numeric observation outside packet");
        check(source[offset / 8] == e.original, "observed numeric endpoint overwritten");
        layout[offset / 8] = e.layout;
    }
    endpoints.clear();
    return layout;
}
} // namespace shop_layout
