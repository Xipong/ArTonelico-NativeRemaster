#pragma once

#include "ps2/cpu.hpp"
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <vector>

namespace ps2::gs::at1_new_game_transition {
inline constexpr unsigned width = 640, height = 448, tile = 16;
inline constexpr unsigned columns = width / tile, tiles = columns * (height / tile);
inline constexpr unsigned row_bytes = tile * 3, tile_bytes = tile * row_bytes, rgb_bytes = tiles * tile_bytes;
inline constexpr unsigned image_qwc = tile_bytes / 16, stream_qwc = 3 + tiles * (4 + image_qwc);
inline constexpr std::uint32_t packet_owner = 0xade9c0, backdrop = 0xc3ee20;
inline constexpr unsigned chain_stride = 0x1a500, current_offset = 0x6b640;
inline constexpr std::uint64_t ct24 = (1ull << 56) | (10ull << 48);
inline constexpr std::uint64_t pack2 = 0x1000000000000002ull;

class Source {
    std::span<const std::uint8_t> ram_;
public:
    explicit Source(std::span<const std::uint8_t> ram) : ram_(ram) {}
    auto bytes(std::uint32_t addr, unsigned n) const -> std::span<const std::uint8_t> {
        return addr <= ram_.size() && n <= ram_.size() - addr ? ram_.subspan(addr, n) : std::span<const std::uint8_t>{};
    }
    template<class T> T read(std::uint32_t addr) const {
        T v{};
        const auto b = bytes(addr, sizeof v);
        if (!b.empty()) std::memcpy(&v, b.data(), sizeof v);
        return v;
    }
    auto word(std::uint32_t addr) const { return read<std::uint32_t>(addr); }
    auto qword_half(std::uint32_t addr) const { return read<std::uint64_t>(addr); }
};

inline unsigned linear_offset(unsigned i, unsigned row) {
    return ((i / columns * tile + row) * width + i % columns * tile) * 3;
}

struct Frame {
    std::span<const std::uint8_t> rgb; // owned by Snapshot; only lent to a synchronous render request
    unsigned page{};                  // FRAME page, not a BITBLT block address
};
inline std::uint64_t tile_position(unsigned i, unsigned page) {
    return (std::uint64_t(i / columns * tile + (page ? height : 0)) << 48) |
           (std::uint64_t(i % columns * tile) << 32);
}
inline std::uint64_t image_tag(unsigned i) {
    return 0x0800000000000000ull | image_qwc | (i + 1 == tiles ? 0x8000u : 0);
}
inline bool tile_matches(std::span<const std::uint8_t> rgb, unsigned i, const std::uint8_t *bytes) {
    for (unsigned y = 0; y < tile; ++y)
        if (std::memcmp(rgb.data() + linear_offset(i, y), bytes + y * row_bytes, row_bytes)) return false;
    return true;
}

class Snapshot {
    const Cpu *cpu_{};
    std::uint32_t sp_{}, base_{};
    std::vector<std::uint8_t> rgb_;
public:
    void clear() { cpu_ = nullptr; rgb_.clear(); }

    // Called at 2CDCF8, *after* the original 134420 returns. It assembles
    // current one tile at a time and may select a different display page for
    // each read. Copy the resulting bytes, not an earlier page designation.
    bool freeze(const Cpu &cpu, const Source &ram) try {
        clear();
        const auto sp = cpu.r[29].w[0];
        if (cpu.r[17].w[0] != packet_owner || ram.bytes(sp, 80).empty() ||
            ram.word(sp + 64) != 0x2d3c7c || ram.word(backdrop) != 4096 || ram.word(backdrop + 4) != 4096) return false;
        auto base = ram.word(0x58e058);
        if ((base >> 28) == 2) base &= 0x0fffffffu;
        if (!base || (base & 15) || ram.bytes(base, current_offset + rgb_bytes).empty()) return false;
        const auto current = ram.bytes(base + current_offset, rgb_bytes);
        rgb_.resize(rgb_bytes);
        for (unsigned i = 0; i < tiles; ++i) for (unsigned y = 0; y < tile; ++y)
            std::memcpy(rgb_.data() + linear_offset(i, y), current.data() + i * tile_bytes + y * row_bytes, row_bytes);
        cpu_ = &cpu;
        sp_ = sp;
        base_ = base;
        return true;
    } catch (const std::bad_alloc &) { return false; }

    void end(const Cpu &cpu) { if (cpu_ == &cpu && cpu.r[29].w[0] == sp_) clear(); }

    // 1345B4 is inside the direct helper, below the shared renderer, wrapper
    // and exit frame. The title, shifted/tinted sprites, and two layers do
    // not own this handoff. The exact chain and the later queued payload must
    // both match the frozen image; a rewrite of current falls through.
    Frame direct(const Cpu &cpu, const Source &ram) const {
        const auto sp = cpu.r[29].w[0];
        if (cpu_ != &cpu || ram.bytes(sp, 200).empty() || sp + 128 != sp_ || cpu.r[16].w[0] != packet_owner ||
            ram.word(sp + 8) != 0x134804 || ram.word(sp + 88) != 0x134ca0 ||
            ram.word(sp + 112) != 0x2cdd34 || ram.word(sp + 192) != 0x2d3c7c) return {};
        if (ram.word(backdrop + 8) != 128 || (ram.word(backdrop + 16) & 0xffffffu) != 0x808080 ||
            ram.word(backdrop + 20) || ram.word(backdrop + 24)) return {};
        auto base = ram.word(0x58e058);
        if ((base >> 28) == 2) base &= 0x0fffffffu;
        if (base != base_) return {};
        const auto bank = ram.word(packet_owner + 32) & 1u, page = bank * 140u;
        auto addr = base + bank * chain_stride;
        const auto eq = [&](std::uint32_t a, std::uint64_t lo, std::uint64_t hi) {
            return ram.qword_half(a) == lo && ram.qword_half(a + 8) == hi;
        };
        if (ram.qword_half(addr) != 0x10000003 || !eq(addr+16, pack2, 0xe) ||
            !eq(addr+32, ct24, 0x50) || !eq(addr+48, tile | (std::uint64_t(tile) << 32), 0x52)) return {};
        addr += 64;
        for (unsigned i = 0; i < tiles; ++i, addr += 96) {
            const auto ref = ram.qword_half(addr + 80);
            const auto src = base + current_offset + i * tile_bytes;
            const auto body = ram.bytes(src, tile_bytes);
            if (ram.qword_half(addr) != 0x10000004 || !eq(addr+16, pack2, 0xe) ||
                !eq(addr+32, tile_position(i, page), 0x51) || !eq(addr+48, 0, 0x53) ||
                !eq(addr+64, image_tag(i), 0) || std::uint32_t(ref) != 0x30000030 || body.empty()) return {};
            auto ref_addr = std::uint32_t(ref >> 32);
            if ((ref_addr >> 28) == 2) ref_addr &= 0x0fffffffu;
            if (ref_addr != src || !tile_matches(rgb_, i, body.data())) return {};
        }
        if (ram.qword_half(addr) != 0x70000000) return {};
        return {rgb_, page};
    }
};

inline bool qualify(std::span<const Reg128> stream, Frame frame) {
    if (frame.rgb.size() != rgb_bytes || (frame.page != 0 && frame.page != 140) || stream.size() != stream_qwc) return false;
    const auto eq = [](const Reg128 &q, std::uint64_t lo, std::uint64_t hi) { return q.d[0] == lo && q.d[1] == hi; };
    if (!eq(stream[0], pack2, 0xe) || !eq(stream[1], ct24, 0x50) ||
        !eq(stream[2], tile | (std::uint64_t(tile) << 32), 0x52)) return false;
    auto *q = stream.data() + 3;
    for (unsigned i = 0; i < tiles; ++i, q += 4 + image_qwc) {
        if (!eq(q[0], pack2, 0xe) || !eq(q[1], tile_position(i, frame.page), 0x51) || !eq(q[2], 0, 0x53) ||
            !eq(q[3], image_tag(i), 0) || !tile_matches(frame.rgb, i, reinterpret_cast<const std::uint8_t *>(q + 4))) return false;
    }
    return true;
}

void freeze(const Cpu &);
void arm(const Cpu &);
void finish(const Cpu &);
void end(const Cpu &);
}
