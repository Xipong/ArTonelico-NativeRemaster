#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace ps2 {

// Metadata from the admitted installed catalogue. Layout owns the names and
// geometry; the publishing owner adds its mount revision. A component ordinal
// selects the retained file and is never part of a save-state representation.
struct NativeFileInfo {
    std::uint32_t sector;
    std::uint32_t size;
    bool directory;
    std::size_t component = 0; // Retained component ordinal + 1.
    std::uint64_t mount = 0;
    bool movie = false;
};

// One positioned reader owns the exact admitted file generation. The callback
// retains its storage independently of the Layout that opened it. A publishing
// owner stamps mount before queueing work; zero denotes an unmounted source.
struct NativeFile {
    std::uint64_t mount{};
    std::uint64_t size{};
    std::function<void(std::uint64_t, void *, std::size_t)> read;
};

}
