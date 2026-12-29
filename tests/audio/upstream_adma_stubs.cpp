// Only unrelated peripherals/HLE installers are stubbed. DMA registers,
// SPU2 mixer, IOP event clock and interpreter are the production sources.
#include "iop/iop.hpp"
#include "ee/kernel.hpp"
#include <cstdlib>
namespace ps2::iop {
void bad_span(const char*, std::uint32_t, std::uint64_t, const char*) {}
// COFF links peripheral state references even when this test never serializes.
namespace io {
void state(ps2::state::Stream &) { std::abort(); }
}
namespace sio2 {
void state(ps2::state::Stream &) { std::abort(); }
void reset() {}
void soft_reset() {}
std::uint32_t read(std::uint32_t) { std::abort(); }
void write(std::uint32_t, std::uint32_t) { std::abort(); }
void arm_dma(int, std::uint32_t, std::uint32_t, std::uint32_t) { std::abort(); }
}
namespace kernel {
void libs_state(ps2::state::Stream &) { std::abort(); }
void cdvd_state(ps2::state::Stream &) { std::abort(); }
void cdvdfsv_state(ps2::state::Stream &) { std::abort(); }
void install_libraries() {}
void install_io() {}
void install_cdvd() {}
void install_sif() {}
void install_io_stubs() {}
}
}

// This fixture has no EE scheduler; IOP DMA completion may still notify it.
namespace ps2::kernel {
void wake_voice_transfer() {}
}
