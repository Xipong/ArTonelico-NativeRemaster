#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace ps2::renderer::gpu::native_storage {

struct Words {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    void append(const std::uint32_t *from, std::size_t count) {
        if (used + count > capacity) grow(used + count);
        std::memcpy(words.get() + used, from, count * 4);
        used += count;
    }
    void grow(std::size_t need) {
        std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 16);
        while (next < need) next *= 2;
        auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
        if (used) std::memcpy(bigger.get(), words.get(), used * 4);
        words = std::move(bigger);
        capacity = next;
    }
    // Room for `count` words, content not kept (the lists of a batch are written from the start).
    std::uint32_t *discard_and_reserve(std::size_t count) {
        if (count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 14);
            while (next < count) next *= 2;
            words = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            capacity = next;
        }
        used = count;
        return words.get();
    }
    void swap(Words &other) {
        words.swap(other.words);
        std::swap(used, other.used);
        std::swap(capacity, other.capacity);
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    void free_memory() {
        words.reset();
        used = capacity = 0;
    }
    std::uint32_t *data() { return words.get(); }
    const std::uint32_t *data() const { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
    const std::uint32_t &operator[](std::size_t i) const { return words[i]; }
};

} // namespace ps2::renderer::gpu::native_storage
