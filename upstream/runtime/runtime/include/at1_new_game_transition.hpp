#pragma once

#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <vector>

namespace ps2::gs::at1_new_game_transition {
inline constexpr unsigned width = 640, height = 448, tile = 16;
inline constexpr unsigned columns = width / tile, tiles = columns * (height / tile);
inline constexpr unsigned row_bytes = tile * 3, tile_bytes = tile * row_bytes, rgb_bytes = tiles * tile_bytes;
inline constexpr unsigned image_qwc = tile_bytes / 16, stream_qwc = 3 + tiles * (4 + image_qwc);
inline constexpr std::uint32_t packet_owner = 0xade9c0, backdrop = 0xc3ee20;
inline constexpr unsigned chain_stride = 0x1a500, current_offset = 0x6b640, old_offset = 0x183640;
inline constexpr unsigned second_source_block = 140 * 32; // FRAME page -> BITBLTBUF block
inline constexpr std::uint64_t ct24 = (1ull << 56) | (10ull << 48);
inline constexpr std::uint64_t pack2 = 0x1000000000000002ull;
inline constexpr unsigned band_height = 32, bands = height / band_height;
inline constexpr unsigned band_tiles = columns * (band_height / tile), pair_kicks = 2 * bands;
inline constexpr unsigned band_bytes = band_tiles * tile_bytes;
inline constexpr unsigned pair_upload_qwc = 3 + band_tiles * (4 + image_qwc);
inline constexpr unsigned pair_first_setup_qwc = 7;
inline constexpr unsigned pair_stream_qwc = pair_kicks * (pair_upload_qwc + 9) + pair_first_setup_qwc;
// A CNT(3), 80 CNT(4)/REF(48) pairs, and one scratch send per kick.
// The render ring must retain that many original message boundaries.
inline constexpr unsigned pair_messages = pair_kicks * (2 + 2 * band_tiles);
inline constexpr unsigned pair_x = 1728 * 16, pair_y = 1824 * 16;
inline constexpr std::uint64_t pair_tex0 = 0x2000000568128000ull;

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

// Copy by value to the ordered render owner. A bounded native snapshot may
// serve this read only while the exact bank and VRAM generation still match.
struct ReadbackSlice {
    unsigned source_block{}, x{}, y{};

    static constexpr std::uint64_t color_format = (1ull << 24) | (10ull << 16);
    static constexpr std::uint64_t extent = tile | (std::uint64_t(tile) << 32);

    bool matches(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, unsigned direction,
                 std::uint64_t offset) const {
        return (source_block == 0 || source_block == second_source_block) &&
            x < width && y < height && !(x % tile) && !(y % tile) &&
            buf == (color_format | source_block) && pos == (x | (std::uint64_t(y) << 16)) &&
            reg == extent && direction == 1 && offset == 0;
    }
};

namespace detail {
struct StoreImage {
    ReadbackSlice slice{};
    const std::uint8_t *setup{};
};

inline StoreImage capture_owner(const Cpu &c, std::span<const std::uint8_t> memory) {
    const Source ram(memory);
    const auto sp = c.r[29].w[0];
    if (c.r[2].w[0] != 0x10009000 || c.r[4].w[0] != 0x101 || c.r[18].w[0] != image_qwc ||
        (sp & 15) || ram.bytes(sp, 144 + 176).empty()) return {};
    // The source owner is the common 0x134420 tiled capture, reached through
    // its exact SDK StoreImage return. Event and menu/scene transitions call
    // the same capture as New Game. Requiring New Game's outer stack here
    // left those callers doing hundreds of physical page readbacks.
    // SDK frame (144 bytes) -> capture frame (176); no outer caller state is
    // consumed. The New Game snapshot/fade owners below remain independently
    // bound to their own call chains.
    const auto packet = sp + 144;
    if (c.r[20].w[0] != packet || ram.word(sp + 128) != 0x134538) return {};

    const auto src = ram.qword_half(packet + 32);
    const auto pos = ram.qword_half(packet + 48);
    const ReadbackSlice slice{unsigned(src & 0x3fff), unsigned(pos & 0xffff), unsigned((pos >> 16) & 0xffff)};
    if (!slice.matches(src, pos, ram.qword_half(packet + 64), ram.word(packet + 96), 0)) return {};

    const auto physical = [](std::uint32_t a) { return (a >> 28) == 2 ? a & 0x0fffffffu : a; };
    const auto base = physical(ram.word(0x58e058));
    if (!base || (base & 15) || ram.bytes(base, old_offset + rgb_bytes).empty()) return {};
    const auto dest = base + current_offset + ((slice.y / tile) * columns + (slice.x / tile)) * tile_bytes;
    if (physical(c.r[21].w[0]) != dest) return {};
    return {slice, ram.bytes(packet, 7 * 16).data()};
}
} // namespace detail

// From the authored 33E200 packet through normal forward VIF1 STR at
// 33E784. Validate the actual DMA delivery, not just the producer's stack.
inline bool qualify_capture_setup(ReadbackSlice s, std::span<const std::uint8_t> payload) {
    const auto buf = ReadbackSlice::color_format | s.source_block;
    const auto pos = s.x | (std::uint64_t(s.y) << 16);
    if (payload.size() != 7 * 16 || !s.matches(buf, pos, ReadbackSlice::extent, 1, 0)) return false;
    const Source bytes(payload);
    const auto pair = [&](unsigned i, std::uint64_t lo, std::uint64_t hi) {
        return bytes.qword_half(i * 16) == lo && bytes.qword_half(i * 16 + 8) == hi;
    };
    return pair(0, 0x0600800000000000ull, 0x5000000613000000ull) && pair(1, 0x1000000000008005ull, 0xe) &&
        pair(2, buf, 0x50) && pair(3, pos, 0x51) && pair(4, ReadbackSlice::extent, 0x52) &&
        pair(5, 0, 0x61) && pair(6, 1, 0x53);
}

class SetupDma {
    inline static thread_local const SetupDma *active_{};
    const SetupDma *previous_ = active_;
    detail::StoreImage owner_;

public:
    SetupDma(const Cpu &c, std::span<const std::uint8_t> memory) : owner_(detail::capture_owner(c, memory)) {
        active_ = this;
    }
    SetupDma(const SetupDma &) = delete;
    SetupDma &operator=(const SetupDma &) = delete;
    ~SetupDma() { active_ = previous_; }

    static std::optional<ReadbackSlice> current() {
        return active_ && active_->owner_.setup ? std::optional{active_->owner_.slice} : std::nullopt;
    }
    static std::optional<ReadbackSlice> current(std::span<const std::uint8_t> payload) {
        auto source = current();
        if (!source || payload.data() != active_->owner_.setup || !qualify_capture_setup(*source, payload)) return {};
        return source;
    }
};

inline SetupDma capture_setup(const Cpu &cpu, std::span<const std::uint8_t> memory) { return SetupDma(cpu, memory); }

inline unsigned linear_offset(unsigned i, unsigned row) {
    return ((i / columns * tile + row) * width + i % columns * tile) * 3;
}

struct Frame {
    std::span<const std::uint8_t> rgb; // owned by Snapshot; only lent to a synchronous render request
    unsigned page{};                  // FRAME page, not a BITBLT block address
};

struct BackdropPair {
    std::array<std::vector<std::uint8_t>, 2> rgb; // old, current; independent of writable guest RAM
    std::array<std::uint32_t, 2> rgba;
    std::uint32_t scratch_block{};
    std::array<std::span<const std::uint8_t>, 2> images() const { return {rgb[0], rgb[1]}; }
};
struct OldBand {
    std::vector<std::uint8_t> rgb; // first band only, linear and value-owned
    std::uint32_t scratch_block{};
};
enum class PairLayer : unsigned { old, current };
// One complete scratch write. Its retirement does not authorize a draw or
// any other layer, including a later write to the same scratch address.
struct ScratchImage {
    std::vector<std::uint8_t> rgb;
    std::uint32_t block{};
};
struct PairPacket {
    unsigned kick{}, qwc{}, source{};
    std::array<Reg128, pair_first_setup_qwc + 9> words{};
    unsigned dma_source() const { return 0x80000000u | (source - 0x70000000u); }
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

    bool pair_stack(const Cpu &cpu, const Source &ram, std::uint32_t sp) const {
        return cpu_ == &cpu && rgb_.size() == rgb_bytes && cpu.r[18].w[0] == packet_owner &&
            (sp & 15u) == 0 && !ram.bytes(sp, 192).empty() && sp + 112 == sp_ &&
            ram.word(sp + 72) == 0x134ca0 && ram.word(sp + 96) == 0x2cdd34 && ram.word(sp + 176) == 0x2d3c7c;
    }
    bool pair_stack(const Cpu &cpu, const Source &ram) const { return pair_stack(cpu, ram, cpu.r[29].w[0]); }
    unsigned pair_scratch(const Source &ram) const {
        const auto base = ram.word(0x58e058), scratch = ram.word(0x58e05c);
        if (((base >> 28) == 2 ? base & 0x0fffffffu : base) != base_ ||
            ram.word(backdrop) != 4096 || ram.word(backdrop+4) != 4096 || ram.word(backdrop+8) >= 128 ||
            ram.word(backdrop+20) || ram.word(backdrop+24) || !scratch || (scratch & 31u) ||
            scratch > (512u-10u)*32u || ram.qword_half(0xadec40) != (pair_tex0 | scratch)) return 0;
        return scratch;
    }
    static bool band_chain(const Source &ram, unsigned addr, unsigned start, unsigned scratch) {
        const auto eq = [&](unsigned a, std::uint64_t low, std::uint64_t high) {
            return ram.qword_half(a) == low && ram.qword_half(a+8) == high;
        };
        if (ram.qword_half(addr) != 0x10000003 || !eq(addr+16,pack2,0xe) ||
            !eq(addr+32,ct24 | (std::uint64_t(scratch)<<32),0x50) ||
            !eq(addr+48,tile | std::uint64_t(tile)<<32,0x52)) return false;
        addr += 64;
        for (unsigned i=0; i<band_tiles; ++i, addr+=96) {
            const auto ref=ram.qword_half(addr+80);
            if (ram.qword_half(addr) != 0x10000004 || !eq(addr+16,pack2,0xe) ||
                !eq(addr+32,tile_position(i,0),0x51) || !eq(addr+48,0,0x53) ||
                !eq(addr+64,0x0800000000000030ull | (i+1==band_tiles ? 0x8000u : 0),0) ||
                std::uint32_t(ref) != 0x30000030 || (ref >> 60) || std::uint32_t(ref>>32) != start+i*tile_bytes) return false;
        }
        return ram.qword_half(addr) == 0x70000000;
    }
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

    std::optional<ScratchImage> scratch_image(const Cpu &cpu, const Source &ram, PairLayer layer) const try {
        const unsigned band = cpu.r[19].w[0];
        if (band >= bands || !pair_stack(cpu, ram)) return {};
        const auto scratch = pair_scratch(ram);
        const bool current = layer == PairLayer::current;
        const auto chain = base_ + (current ? 0x4fc00u : 0x34a00u) + 7936u * band;
        const auto start = base_ + (current ? current_offset : old_offset) + band * band_bytes;
        const auto src = ram.bytes(start, band_bytes);
        if (!scratch || src.empty() || (cpu.r[4].w[0] & ~0x20000000u) != chain ||
            !band_chain(ram, chain, start, scratch)) return {};
        ScratchImage image{{}, scratch};
        if (current) {
            const auto captured = std::span(rgb_).subspan(band * band_bytes, band_bytes);
            for (unsigned i = 0; i < band_tiles; ++i)
                if (!tile_matches(captured, i, src.data() + i * tile_bytes)) return {};
            image.rgb.assign(captured.begin(), captured.end());
        } else {
            image.rgb.resize(band_bytes);
            for (unsigned i = 0; i < band_tiles; ++i) for (unsigned y = 0; y < tile; ++y)
                std::memcpy(image.rgb.data() + linear_offset(i, y), src.data() + i * tile_bytes + y * row_bytes, row_bytes);
        }
        return image;
    } catch (const std::bad_alloc &) { return {}; }

    std::optional<OldBand> old_band(const Cpu &cpu, const Source &ram) const try {
        if (!pair_stack(cpu, ram) || cpu.r[19].w[0]) return {};
        const auto scratch = pair_scratch(ram), start = base_ + old_offset;
        const auto src = ram.bytes(start, band_bytes);
        if (!scratch || src.empty() || !band_chain(ram, base_+0x34a00, start, scratch)) return {};
        OldBand result{std::vector<std::uint8_t>(band_bytes), scratch};
        for (unsigned i=0; i<band_tiles; ++i) for (unsigned y=0; y<tile; ++y)
            std::memcpy(result.rgb.data()+linear_offset(i,y), src.data()+i*tile_bytes+y*row_bytes, row_bytes);
        return result;
    } catch (const std::bad_alloc &) { return {}; }

    bool old_band_unwind(const Cpu &cpu, const Source &ram) const {
        // 10D928 -> 10D974 (16 bytes) -> 1118A0 (48) -> 134724.
        const auto sp = cpu.r[29].w[0];
        return cpu.pc == (0x10d928u | kUnwind) && cpu.r[31].w[0] == 0x10d974u && !cpu.r[19].w[0] &&
            ram.word(sp) == 0x1118a0 && ram.word(sp+16+32) == 0x134724 && pair_stack(cpu, ram, sp+64);
    }

    bool old_band_return(const Cpu &cpu, const Source &ram, unsigned scratch) const {
        return !cpu.r[19].w[0] && pair_stack(cpu, ram) && scratch && scratch == pair_scratch(ram);
    }

    // 1346DC, first iteration, before either layer has entered DMA. The
    // renderer must still verify packet order/content and effective state.
    std::optional<BackdropPair> pair(const Cpu &cpu, const Source &ram) const try {
        if (!pair_stack(cpu, ram) || cpu.r[19].w[0]) return {};
        const auto alpha = ram.word(backdrop+8), scratch = pair_scratch(ram), base = base_;
        if (!scratch) return {};
        BackdropPair result{{}, {0x80808080u, (ram.word(backdrop+16) & 0xffffffu) | alpha << 24}, scratch};
        constexpr unsigned stride=7936;
        for (unsigned layer=0; layer<2; ++layer) {
            const auto start=base+(layer ? current_offset : old_offset);
            const auto image=ram.bytes(start,rgb_bytes);
            if (image.empty()) return {};
            for (unsigned band=0; band<bands; ++band)
                if (!band_chain(ram,base+(layer ? 0x4fc00 : 0x34a00)+band*stride,start+band*band_bytes,scratch)) return {};
            if (layer) for (unsigned i=0; i<tiles; ++i)
                if (!tile_matches(rgb_,i,image.data()+i*tile_bytes)) return {};
            if (layer) { result.rgb[layer]=rgb_; continue; }
            result.rgb[layer].resize(rgb_bytes);
            for (unsigned i=0; i<tiles; ++i) for (unsigned y=0; y<tile; ++y)
                std::memcpy(result.rgb[layer].data()+linear_offset(i,y),image.data()+i*tile_bytes+y*row_bytes,row_bytes);
        }
        return result;
    } catch (const std::bad_alloc &) { return {}; }

    // 1347B4: the 28th scratch send returned and the original TEXA restore
    // was authored for later delivery. A resumed or canceled arm must not
    // use this stack check as a fresh grant: its ordered ticket is terminal.
    bool pair_return(const Cpu &cpu, const Source &ram) const {
        return cpu.r[19].w[0] == bands && pair_stack(cpu, ram);
    }

    // The real return from 111844, not a return from the chain send or from
    // a suspended callee. The scratch bytes exist; 10694C has not sent them.
    std::optional<PairPacket> pair_packet(const Cpu &cpu, const Source &ram,
                                         const Source &spr, PairLayer layer) const {
        if (!pair_stack(cpu, ram) || cpu.r[19].w[0] >= bands ||
            cpu.r[31].w[0] != (layer == PairLayer::old ? 0x134724u : 0x134788u)) return {};
        const auto kick = 2 * cpu.r[19].w[0] + unsigned(layer);
        const auto qwc = 9 + (!kick ? pair_first_setup_qwc : 0);
        const auto bank = ram.word(packet_owner + 64);
        const auto begin = ram.word(packet_owner + 4), end = ram.word(packet_owner);
        const auto cursors = cpu.r[28].w[0] - 32408u;
        if (bank > 1 || begin != 0x70000000u + bank * 0x2000u ||
            end != begin + qwc * 16 || ram.word(packet_owner + 48) != qwc ||
            ram.read<std::int32_t>(packet_owner + 100) < 0) return {};
        // 10694C uses separate CPU cursor and DMA MADR tables. The 0x8000xxxx
        // MADR selects SPR, not EE RAM: it must name the same scratch bank.
        PairPacket packet{kick, qwc, begin};
        if (ram.word(cursors + 4 * bank) != begin ||
            ram.word(cursors + 8 + 4 * bank) != packet.dma_source()) return {};
        const auto bytes = spr.bytes(begin - 0x70000000u, qwc * 16);
        if (bytes.empty()) return {};
        std::memcpy(packet.words.data(), bytes.data(), bytes.size());
        return packet;
    }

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

// The whole-stream diagnostic still treats the first-author unwind as cancel.
enum class PairSeam { begin, cancel, returned, first_author_unwind };
inline thread_local void (*pair_image_observer)(const Cpu &, PairLayer) noexcept = nullptr;
inline void observe_pair_image(const Cpu &cpu, PairLayer layer) noexcept {
    if (pair_image_observer) pair_image_observer(cpu, layer);
}
inline thread_local void (*old_band_dma_observer)(const Cpu &) noexcept = nullptr;
inline void old_band_dma_start(const Cpu &cpu) noexcept {
    if (old_band_dma_observer) old_band_dma_observer(cpu);
}
inline thread_local void (*pair_source_observer)(const Cpu &, PairSeam) noexcept = nullptr;
inline void observe_pair(const Cpu &cpu, PairSeam seam) noexcept {
    if (pair_source_observer) pair_source_observer(cpu, seam);
}
inline thread_local void (*pair_packet_observer)(const Cpu &, PairLayer) noexcept = nullptr;
inline void observe_pair_packet(const Cpu &cpu, PairLayer layer) noexcept {
    if (pair_packet_observer) pair_packet_observer(cpu, layer);
}

struct PairRegisters {
    unsigned page{};
    std::uint32_t alpha{}, test{}, mask{};
    bool color_clamp{}, per_pixel_blend{};
};

namespace detail {
inline bool take(std::span<const Reg128> &gif, std::uint64_t lo, std::uint64_t hi) {
    if (gif.empty() || gif.front().d[0] != lo || gif.front().d[1] != hi) return false;
    gif = gif.subspan(1);
    return true;
}

template<class State>
std::optional<PairRegisters> pair_frontier(unsigned scratch_block, const State &gs) {
    const auto &ctx = gs.ctx[0];
    const unsigned page = ctx.frame & 511u, scratch = scratch_block / 32;
    const auto frame = (10ull << 16) | (1ull << 24) | page;
    // Every admitted kick checks the exact TEX0 below (CSM1). TEXCLUT
    // addresses only CSM2, so its inherited value is unrelated to this draw.
    static_assert(!(pair_tex0 & (1ull << 55)));
    if ((page != 0 && page != 140) || std::uint32_t(ctx.frame) != frame ||
        ctx.xyoffset != (pair_x | (std::uint64_t(pair_y) << 32)) ||
        ctx.scissor != ((width - 1ull) << 16 | (height - 1ull) << 48) ||
        ctx.clamp || ctx.tex1 || ctx.fba || gs.prmodecont != 1 || gs.scanmsk || gs.dthe ||
        gs.colclamp > 1 || gs.pabe > 1 || gs.count ||
        !scratch || (scratch_block & 31u) || scratch + 10 > 512 || (page < scratch + 10 && scratch < page + 140)) return {};

    return PairRegisters{page, 0, 0, std::uint32_t(ctx.frame >> 32), bool(gs.colclamp), bool(gs.pabe)};
}

inline bool pair_draw(std::span<const Reg128> &gif, unsigned scratch_block, unsigned rgba, unsigned k, PairRegisters &out) {
    const auto match = [&](auto lo, auto hi) { return take(gif, lo, hi); };
    if (!k) {
        // Queued by 134684..1346A4, transmitted by the first 10694C
        // *after* the first IMAGE chain. ALPHA_1, TEXA, TEST_1, ZBUF_1.
        constexpr auto one_ad = 0x1000000000008001ull;
        constexpr auto alpha = 0x8000000044ull; // FIX=128, (Cs-Cd)*As+Cd
        if (!match(one_ad, 0xe) || !match(alpha, 0x42) ||
            !match(one_ad, 0xe) || !match(0x8000000080ull, 0x3b) ||
            !match(0x2000000000008001ull, 0xee) || gif.size() < 2) return false;
        const auto test = gif[0].d[0], zbuf = gif[1].d[0];
        if ((test & ~0xc000ull) != 0x30000ull || !(zbuf & (1ull << 32)) ||
            !match(test, 0x47) || !match(zbuf, 0x4e)) return false;
        out.alpha = 0x80000044u;
        out.test = std::uint32_t(test);
    }
    const auto y = pair_y + (k / 2) * band_height * 16;
    if (!match(0x1000000000008001ull, 0xe) || !match(0, 0x3f) || // TEXFLUSH
        !match(0x60ab400000008001ull, 0xffffffffff535361ull) ||
        !match((rgba & 255u) | (std::uint64_t(rgba >> 8 & 255u) << 32),
               (rgba >> 16 & 255u) | (std::uint64_t(rgba >> 24) << 32)) ||
        !match(pair_tex0 | scratch_block, 0) || // includes CLD=1, CBP=0
        !match(8ull | (8ull << 32), 0) || !match(pair_x | (std::uint64_t(y) << 32), 0) ||
        !match((width * 16 + 8ull) | (520ull << 32), 0) ||
        !match((pair_x + width * 16ull) | (std::uint64_t(y + band_height * 16) << 32), 0)) return false;
    return true;
}
} // namespace detail

// Check each IMAGE message without delaying its application to GS while the
// EE finishes authoring a later sprite. The caller owns ordered continuity.
inline constexpr unsigned pair_image_messages = 1 + 2 * band_tiles;
inline bool match_band_image(unsigned message, std::span<const Reg128> gif,
                             std::span<const std::uint8_t> rgb, unsigned scratch) {
    if (message >= pair_image_messages || rgb.size() != band_bytes) return false;
    const auto match = [&](auto lo, auto hi) { return detail::take(gif, lo, hi); };
    if (!message)
        return gif.size() == 3 && match(pack2, 0xe) &&
            match(ct24 | (std::uint64_t(scratch) << 32), 0x50) &&
            match(tile | (std::uint64_t(tile) << 32), 0x52);
    const auto i = (message - 1) / 2;
    if (message % 2)
        return gif.size() == 4 && match(pack2, 0xe) && match(tile_position(i, 0), 0x51) && match(0, 0x53) &&
            match(0x0800000000000030ull | (i + 1 == band_tiles ? 0x8000u : 0), 0);
    return gif.size() == image_qwc &&
        tile_matches(rgb, i, reinterpret_cast<const std::uint8_t *>(gif.data()));
}

inline bool match_pair_image(unsigned message, std::span<const Reg128> gif,
                             const BackdropPair &pair, unsigned kick) {
    if (kick >= pair_kicks || pair.rgb[kick % 2].size() != rgb_bytes) return false;
    return match_band_image(message, gif, std::span(pair.rgb[kick % 2]).subspan(kick / 2 * band_bytes, band_bytes),
                            pair.scratch_block);
}

template<class State>
bool qualify_old_band_packet(std::span<const Reg128> gif, const PairPacket &packet, const OldBand &band, const State &gs) {
    if (band.rgb.size() != band_bytes || packet.kick || packet.qwc != pair_first_setup_qwc + 9 ||
        gif.size() != packet.qwc || std::memcmp(gif.data(), packet.words.data(), gif.size_bytes())) return false;
    auto out = detail::pair_frontier(band.scratch_block, gs);
    return out && detail::pair_draw(gif, band.scratch_block, 0x80808080u, 0, *out) && gif.empty();
}

// Call at the delivered PATH3 packet after establishing idle GIF and verified,
// uninterrupted IMAGE ownership. This validates a contribution, not permission
// to retire it: TEXFLUSH, CLD/CBP0 and publication at its kick are still required.
template<class State>
std::optional<PairRegisters> qualify_pair_packet(std::span<const Reg128> gif, const PairPacket &packet,
                                                 const BackdropPair &pair, const State &gs) {
    if (pair.rgb[0].size() != rgb_bytes || pair.rgb[1].size() != rgb_bytes ||
        packet.kick >= pair_kicks || packet.qwc != 9 + (!packet.kick ? pair_first_setup_qwc : 0) ||
        gif.size() != packet.qwc || std::memcmp(gif.data(), packet.words.data(), gif.size_bytes())) return {};
    auto out = detail::pair_frontier(pair.scratch_block, gs);
    if (!out) return {};
    if (packet.kick) {
        const auto &ctx = gs.ctx[0];
        if (ctx.alpha != 0x8000000044ull || (ctx.test & ~0xc000ull) != 0x30000ull ||
            !(ctx.zbuf & (1ull << 32)) || gs.texa != 0x8000000080ull) return {};
        out->alpha = 0x80000044u;
        out->test = std::uint32_t(ctx.test);
    }
    return detail::pair_draw(gif, pair.scratch_block, pair.rgba[packet.kick % 2], packet.kick, *out) && gif.empty() ? out : std::nullopt;
}

// Whole-stream diagnostic; every original CNT, REF and send is a separate
// item. Refusal needs replay at the original boundaries, not a merged GIF.
template<class State>
std::optional<PairRegisters> qualify_pair(std::span<const Reg128> gif, std::span<const unsigned> lengths,
                                          const BackdropPair &pair, const State &gs) {
    if (gif.size() != pair_stream_qwc || lengths.size() != pair_messages) return {};
    auto out = detail::pair_frontier(pair.scratch_block, gs);
    if (!out) return {};
    for (unsigned k = 0; k < pair_kicks; ++k) {
        for (unsigned m = 0; m < pair_image_messages; ++m) {
            const auto size = lengths.front();
            lengths = lengths.subspan(1);
            if (gif.size() < size || !match_pair_image(m, gif.first(size), pair, k)) return {};
            gif = gif.subspan(size);
        }
        const unsigned size = 9 + (!k ? pair_first_setup_qwc : 0);
        if (lengths.front() != size || gif.size() < size) return {};
        auto packet = gif.first(size);
        if (!detail::pair_draw(packet, pair.scratch_block, pair.rgba[k % 2], k, *out) || !packet.empty()) return {};
        lengths = lengths.subspan(1);
        gif = gif.subspan(size);
    }
    return gif.empty() ? out : std::nullopt;
}

// On page 0 the second TEX0/CLD reads CBP=0 after kick 0; later loads see
// both first-band coats. The remaining rows are outside that palette's
// CT32 footprint (words x=0..7, y=0..1), or the target is page 140.
// Keep all IMAGE/GS operations and publish each edit at its original kick.
struct PairEdit { unsigned kick, first, rows, layers; };
inline constexpr std::array pair_edits{
    PairEdit{0, 0, band_height, 1}, PairEdit{1, 0, band_height, 2},
    PairEdit{pair_kicks - 1, band_height, height - band_height, 3},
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
