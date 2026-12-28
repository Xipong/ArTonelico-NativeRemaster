// Only unrelated peripherals/HLE installers are stubbed. DMA registers,
// SPU2 mixer, IOP event clock and interpreter are the production sources.
#include "iop/iop.hpp"
#include "ee/kernel.hpp"
#include <cstdlib>
namespace ps2::iop {
void bad_span(const char*, std::uint32_t, std::uint64_t, const char*) {}
namespace sio2 {
void reset() {}
std::uint32_t read(std::uint32_t) { std::abort(); }
void write(std::uint32_t, std::uint32_t) { std::abort(); }
void arm_dma(int, std::uint32_t, std::uint32_t, std::uint32_t) { std::abort(); }
}
namespace kernel {
void install_libraries() {}
void install_io() {}
void install_cdvd() {}
void install_sif() {}
void install_io_stubs() {}
}
}

// This fixture has no EE scheduler; IOP DMA completion may still notify it.
namespace ps2::kernel {
void wake_game_audio(GameAudioEvent event) {
    if (event != GameAudioEvent::voice_transfer_complete) std::abort();
}
}
