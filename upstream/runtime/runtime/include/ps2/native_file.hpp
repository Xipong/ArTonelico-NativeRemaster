#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace ps2 {

// One positioned reader owns the exact admitted file generation. The callback
// retains its storage independently of the Layout that opened it. A publishing
// owner stamps mount before queueing work; zero denotes an unmounted source.
struct NativeFile {
    std::uint64_t mount{};
    std::uint64_t size{};
    std::function<void(std::uint64_t, void *, std::size_t)> read;
};

}
