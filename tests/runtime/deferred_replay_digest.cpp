#include "replay_digest.hpp"

#include <cassert>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
Cpu g_cpu{};
static std::uint64_t clock;
std::uint64_t now() { return clock; }
}

namespace {
using namespace ps2;
struct HeldPixels final : DeviceRamBytes {
    bool available{}, allow_wait{};
    mutable unsigned copies{};
    bool readable() const override { return available; }
    void copy(std::size_t extent, std::size_t offset, std::span<std::uint8_t> out) const override {
        ++copies;
        assert((available || allow_wait) && extent == 4 && offset == 0 && out.size() == 4);
        std::fill(out.begin(), out.end(), 0xab);
    }
};
}

int main() {
    using namespace ps2;
    constexpr unsigned slices = 64, first = 801;
    constexpr unsigned base = (first % slices) * (kRamSize / slices) + 97;
    std::vector<std::uint64_t> reference, recorded;
    auto pixels = std::make_shared<HeldPixels>();
    unsigned materialized = 0;
    for (const bool deferred : {false, true}) {
        quick::DigestSequence sequence;
        fill_ram(base, deferred ? 0 : 0xab, 4);
        if (deferred) defer_ram_write(base, 4, [&](std::uint8_t *out) {
            ++materialized;
            std::fill_n(out, 4, 0xab);
        }, pixels);
        auto &output = deferred ? recorded : reference;
        const auto emit = [&](std::uint64_t frame, std::uint64_t hash) {
            assert(frame == first + output.size());
            output.push_back(hash);
        };
        for (unsigned i = 0; i < 17; ++i) {
            const auto frame = first + i;
            g_cpu.pc = frame * 4;
            g_cpu.r[4].d[0] = frame;
            g_spr[0] = static_cast<std::uint8_t>(i);
            ps2::clock = frame * 17;
            sequence.sample(frame,slices,emit);
            if (deferred && i < 5) assert(output.empty() && materialized == 0);
            if (deferred && i == 5) pixels->available = true;
        }
        sequence.drain(true, emit);
    }
    assert(recorded == reference && recorded.size() == 17 && !materialized);
    assert(ld8(base) == 0xab && materialized == 1);
    auto stalled = std::make_shared<HeldPixels>();
    publish_device_ram(base,4,stalled);
    quick::DigestSequence bounded(128);
    std::vector<std::uint64_t> actual;
    const auto check=[&](std::uint64_t frame,std::uint64_t hash) {
        assert(frame==first+actual.size());actual.push_back(hash);
    };
    // Several complete ready runs and multiple revisions of the same
    // device source lie beyond the resident budget. The producer must never
    // resolve the unavailable receipt to admit another VBlank.
    for(unsigned i=0;i<800;++i) {
        if(i==193)fill_ram(base,0xab,4);
        bounded.sample(first+i,slices,check);
    }
    assert(actual.empty() && !stalled->copies);
    stalled->available=true;
    bounded.drain(false,check);
    assert(actual.size()==800 && stalled->copies==4);
    ram_observe_all();
    quick::DigestSequence eager;
    for(unsigned i=0;i<actual.size();++i)
        eager.sample(first+i,slices,[&](auto frame,auto hash){assert(actual[frame-first]==hash);});
}
