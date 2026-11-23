#include "hse_pose_shadow.hpp"
#ifdef AT1_HSE_SHADOW
namespace ps2::at1_hse_shadow {
void interrupt() noexcept {
    if (author) author->feed.cancel();
}
void bank_written(std::uint32_t address,std::uint32_t bytes) noexcept {
    // The normal EE/DMAC/native bulk writers all notify the RAM observer;
    // cached and uncached aliases refer to the same physical RAM range.
    if (author) author->feed.wrote(address&0x1fffffffu,bytes);
}
} // namespace ps2::at1_hse_shadow
#endif
