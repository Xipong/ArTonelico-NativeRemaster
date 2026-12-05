#include "dmac.hpp"
#include "ipu/ipu.hpp"
#include "ps2/disc.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <functional>
#include <string_view>
#include <thread>

namespace {
std::uint64_t ee = 172;
}
namespace ps2 {
std::uint64_t frames_run() { return ee; }
std::uint64_t scheduled_at(int) { return UINT64_MAX; }
std::uint64_t now() { return 0; }
void schedule(int, std::uint64_t, std::function<void()>) { assert(false); }
namespace hw { void intc_raise(unsigned) {} }
namespace dmac {
std::span<const std::uint8_t> ipu_pull(std::size_t) { return {}; }
std::size_t ipu_push_many(const std::uint8_t *, std::size_t) { return 0; }
}
}

int main(int argc, char **argv) {
    assert(argc >= 3);
    assert(ps2::disc::open(argv[1]));
    ps2::ipu::reset(); // Actual EE owner attaches tracing here.
    const auto read = [] {
        bool published = false;
        ps2::disc::read_sectors(31, 1,
            [&](std::size_t at, const std::uint8_t *bytes, std::size_t size) {
                assert(at == 0 && size == ps2::disc::kSector && !published);
                for (std::size_t i = 0; i < size; ++i) assert(bytes[i] == ((i * 13 + i / 257) & 255));
                published = true;
            });
        assert(published);
    };
    read(); // Before the first selected frame.
    ee = 179;
    std::thread other(read); // Same data, not the attached EE owner.
    other.join();
    read();

    constexpr std::uint32_t ipu_cmd = 0x10002000u, ipu_busy = 0x10002004u;
    ps2::ipu::write32(ipu_cmd, 0x40000000); // FDEC waits for input and retries.
    assert(ps2::ipu::read32(ipu_busy) == 0x80000000);
    const std::array<std::uint8_t, 16> data{0x23, 0x61, 0x72, 0x19};
    ps2::ipu::write_fifo(data.data());
    assert(ps2::ipu::read32(ipu_busy) == 0 && ps2::ipu::read32(ipu_cmd) == 0x23617219);

    ee = 180;
    read(); // Between ranges, never emitted.
    ee = 5476;
    read();
    if (!std::strcmp(argv[2], "overflow")) for (unsigned i = 0; i < 270; ++i) read();
    ee = 5484;
    ps2::ipu::stats();
    ps2::ipu::stats(); // Journal was finished exactly once.
    ps2::disc::close();
}
