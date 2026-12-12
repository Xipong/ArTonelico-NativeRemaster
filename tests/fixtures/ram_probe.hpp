#pragma once
#include "ps2/memory.hpp"
#include <mutex>

namespace ps2 {
// Publish through the same address ownership and snapshot path as a GPU
// readback. A split or copied slice observes the original value only once.
template<class Read>
void publish_ram_probe(std::uint32_t at,std::size_t bytes,Read read) {
    struct Probe final : DeviceRamBytes {
        explicit Probe(Read read):produce(std::move(read)) {}
        bool readable() const override { return true; }
        void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
            std::call_once(once,[&] { value.resize(extent); produce(value.data()); });
            std::memcpy(out.data(),value.data()+offset,out.size());
        }
        Read produce;
        mutable std::once_flag once;
        mutable std::vector<std::uint8_t> value;
    };
    publish_device_ram(at,bytes,std::make_shared<Probe>(std::move(read)));
}
} // namespace ps2
