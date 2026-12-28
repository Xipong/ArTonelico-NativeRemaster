// Issue CSC through guest memory and supply the macroblock through the IPU FIFO.
#include "dmac.hpp"
#include "ee/hw.hpp"
#include "ipu/ipu.hpp"
#include "ipu/idct.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "vu_micro.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <cassert>
#include <cstdlib>
#include <random>

namespace ps2 {
Cpu g_cpu{};
std::uint64_t frames_run() { return 0; }
std::uint64_t frame_count() { return 0; }
std::uint64_t now() { return 0; }
std::uint64_t scheduled_at(int) { return UINT64_MAX; }
void schedule(int, std::uint64_t, std::function<void()>) { std::abort(); }
namespace vu { void code_changed() { std::abort(); } }
namespace dmac {
// Programmed I/O only. The guest reads every result from the output FIFO.
std::span<const std::uint8_t> ipu_pull(std::size_t) { return {}; }
std::size_t ipu_push_many(const std::uint8_t*, std::size_t) { return 0; }
}
namespace hw {
std::uint64_t g_slow_seq{};
unsigned interrupts{};
void intc_raise(unsigned cause) { assert(cause == 8); ++interrupts; }
std::uint32_t read_intc_stat() { return interrupts ? 1u << 8 : 0; }
// The slow MMIO route and its register shortcuts must see the same IPU.
std::uint32_t read32(std::uint32_t address) { return ipu::read32(address); }
std::uint64_t read64(std::uint32_t address) { return ipu::read64(address); }
void write32(std::uint32_t address, std::uint32_t value) { ipu::write32(address, value); }
void write64(std::uint32_t address, std::uint64_t value) {
    ipu::write32(address, static_cast<std::uint32_t>(value));
    ipu::write32(address + 4, static_cast<std::uint32_t>(value >> 32));
}
}
}

void check_pixels(unsigned offset, bool rgb16) {
    using namespace ps2;
    constexpr unsigned command = 0x10002000, alias = 0xb0002000;
    ipu::reset();
    st32(alias, offset); // BCLR sets the first input bit.
    hw::interrupts = 0;
    std::array<std::uint8_t, 784> encoded{};
    // Studio-range black and white luma, neutral chroma. Shift the entire
    // bitstream to cover byte-aligned and unaligned guest reads.
    for (unsigned i = 0; i < 768; ++i) {
        const bool white = (i % 2) != (i / 384);
        const unsigned value = i % 384 >= 256 ? 128 : (white ? 235 : 16);
        for (unsigned bit = 0; bit < 8; ++bit) {
            unsigned pos = offset + 8 * i + bit;
            encoded[pos / 8] |= ((value >> (7 - bit)) & 1u) << (7 - pos % 8);
        }
    }
    const auto busy = [&] { return (ld64(command) >> 63) != 0; };
    st64(alias, 0x70000002u | (unsigned(rgb16) << 27));
    std::size_t sent = 0;
    for (unsigned block = 0; block < 2; ++block) {
        // The first complete block is readable while the command is waiting for
        // the second. Its last qword can already contain bits from the next one.
        const std::size_t end = (block + 1) * 384 + (offset ? 16 : 0);
        for (; sent < end; sent += 16) {
            assert(busy() && (ld32(alias + 0x10) & 0x80000000u));
            assert((ld32(alias + 0x10) & 0xf0u) == 0 && hw::interrupts == 0);
            ipu::write_fifo(encoded.data() + sent);
        }
        for (unsigned pixel = 0; pixel < 256;) {
            std::array<std::uint8_t, 16> output{};
            ipu::read_fifo(output.data());
            for (unsigned i = 0; i < output.size(); ++pixel) {
                const bool white = (pixel % 2) != block;
                if (rgb16) {
                    const auto packed = output[i] | (output[i + 1] << 8);
                    assert(packed == (white ? 0xffff : 0x8000));
                    i += 2;
                } else {
                    for (unsigned channel = 0; channel < 3; ++channel)
                        assert(output[i++] == (white ? 255 : 0));
                    assert(output[i++] == 0x80);
                }
            }
        }
    }
    assert(!busy() && (ld32(alias + 0x10) & 0xf0u) == 0);
    assert(hw::interrupts == 1);
}

// SETIQ and SETVQ resume at the original bit position after a short FIFO.
// FDEC skips the last bit of the prefix and exposes the next four bytes.
void check_table_cursor(std::uint32_t load, unsigned bytes) {
    using namespace ps2;
    constexpr unsigned command = 0x10002000;
    ipu::reset();
    st32(command, 10);
    hw::interrupts = 0;
    st32(command, load | 53u);
    std::array<std::uint8_t, 80> stream;
    for (unsigned i = 0; i < stream.size(); ++i) stream[i] = static_cast<std::uint8_t>(i);
    for (unsigned i = 0; i <= bytes; i += 16) {
        assert(ld64(command) >> 63);
        assert(hw::interrupts == 0);
        ipu::write_fifo(stream.data() + i);
    }
    assert((ld64(command) >> 63) == 0 && hw::interrupts == 1);
    st32(command, 0x40000001);
    const unsigned first = bytes + 8;
    const std::uint32_t expected = (first << 24) | ((first + 1) << 16)
                                 | ((first + 2) << 8) | (first + 3);
    assert(ld64(command) == expected && hw::interrupts == 2);
    assert(ld32(command + 0x30) == expected);
}

void check_csc_block(const std::array<std::uint8_t,384> &raw, bool rgb16, int th0, int th1) {
    using namespace ps2;
    constexpr unsigned command = 0x10002000;
    ipu::reset();
    st32(command,0x90000000u | (unsigned(th1)<<16) | unsigned(th0));
    st32(command,0x70000001u | (unsigned(rgb16)<<27));
    for (unsigned i=0;i<raw.size();i+=16) ipu::write_fifo(raw.data()+i);
    std::array<std::uint8_t,1024> bytes{};
    const unsigned stride=rgb16 ? 2 : 4;
    for (unsigned i=0;i<256*stride;i+=16) ipu::read_fifo(bytes.data()+i);
    for (unsigned i=0;i<256;++i) {
        const unsigned chroma=(i/32)*8+(i%16)/2;
        const int y=149*std::max(0,int(raw[i])-16);
        const int cb=int(raw[256+chroma])-128, cr=int(raw[320+chroma])-128;
        const auto channel=[](int value){return std::clamp((value+64)>>7,0,255);};
        const int r=channel(y+204*cr), g=channel(y-50*cb-104*cr), b=channel(y+258*cb);
        const int maximum=std::max({r,g,b}), a=maximum<th0 ? 0 : maximum<th1 ? 64 : 128;
        const auto *pixel=bytes.data()+i*stride;
        if (rgb16) {
            std::uint16_t packed;
            std::memcpy(&packed,pixel,sizeof packed);
            assert(packed==((r>>3)|((g>>3)<<5)|((b>>3)<<10)|(a==128 ? 0x8000 : 0)));
        } else {
            assert(pixel[0]==r && pixel[1]==g && pixel[2]==b && pixel[3]==a);
        }
    }
}

void check_studio_black() {
    for (auto [th0, th1] : {std::pair{0,0}, {0,1}, {1,0}, {10,20}}) {
        for (unsigned changed : {384u,255u,319u,383u}) {
            std::array<std::uint8_t,384> raw;
            std::fill_n(raw.begin(),256,16);
            std::fill(raw.begin()+256,raw.end(),128);
            if (changed < raw.size()) raw[changed] += 16;
            for (bool rgb16 : {false,true}) check_csc_block(raw,rgb16,th0,th1);
        }
    }
}

void check_nonuniform_csc() {
    std::mt19937 bits(0xac31);
    for (unsigned block=0;block<256;++block) {
        std::array<std::uint8_t,384> raw;
        for (auto &sample : raw) sample=static_cast<std::uint8_t>(bits());
        const int th0=bits()&511u, th1=bits()&511u;
        for (bool rgb16 : {false,true}) check_csc_block(raw,rgb16,th0,th1);
    }
}

void check_black_appends_to_unread_csc_fifo() {
    using namespace ps2;
    constexpr unsigned command = 0x10002000;
    std::array<std::uint8_t,384> white{}, black{};
    std::fill_n(white.begin(),256,235);
    std::fill_n(black.begin(),256,16);
    std::fill(white.begin()+256,white.end(),128);
    std::fill(black.begin()+256,black.end(),128);
    for (bool rgb16 : {false,true}) {
        ipu::reset();
        st32(command,0x70000002u | (unsigned(rgb16)<<27));
        for (unsigned i=0;i<white.size();i+=16) ipu::write_fifo(white.data()+i);
        const unsigned block_size = rgb16 ? 512 : 1024;
        const auto read = [&](bool white_block) {
            std::array<std::uint8_t,16> output;
            ipu::read_fifo(output.data());
            for (unsigned i=0;i<output.size();++i) {
                if (rgb16)
                    assert(output[i] == (white_block ? 255 : (i%2 ? 128 : 0)));
                else
                    assert(output[i] == (i%4==3 ? 128 : white_block ? 255 : 0));
            }
        };
        read(true);
        assert(ld64(command)>>63); // Keep the remaining white qwords unread.
        for (unsigned i=0;i<black.size();i+=16) ipu::write_fifo(black.data()+i);
        for (unsigned i=16;i<block_size;i+=16) read(true);
        assert(ld64(command)>>63);
        for (unsigned i=0;i<block_size;i+=16) read(false);
        assert(!(ld64(command)>>63));
    }
}

// Start the first AC escape on either side of the FIFO boundary and verify
// its decoded pixels against the inverse transform of the known coefficients.
void check_escape(unsigned offset, bool mpeg_one, int level) {
    using namespace ps2;
    constexpr unsigned command = 0x10002000;
    std::array<std::uint8_t, 32> stream{};
    unsigned at = offset;
    auto put = [&](unsigned value, unsigned width) {
        while (width--) {
            stream[at / 8] |= ((value >> width) & 1u) << (7 - at % 8);
            ++at;
        }
    };
    for (unsigned block = 0; block < 6; ++block) {
        put(block < 4 ? 4 : 0, block < 4 ? 3 : 2); // DC difference zero.
        if (block == 0) {
            put(1, 6); // Escape with zero run, the first horizontal AC term.
            put(0, 6);
            if (mpeg_one) {
                put(level > 0 ? 0 : 128, 8);
                put(level, 8);
            } else {
                put(level, 12);
            }
        }
        put(2, 2); // End of block.
    }
    ipu::reset();
    st32(command, offset);
    st32(command + 0x10, unsigned(mpeg_one) << 23);
    st32(command, 0x2c010000u); // Intra BDEC, reset DC, quantizer scale code 1.
    ipu::write_fifo(stream.data());
    assert(ld64(command) >> 63 && !(ld32(command + 0x10) & 0xF0));
    ipu::write_fifo(stream.data() + 16);
    std::array<std::int16_t, 384> raw{};
    for (unsigned i = 0; i < raw.size(); i += 8)
        ipu::read_fifo(reinterpret_cast<std::uint8_t *>(&raw[i]));
    assert(!(ld64(command) >> 63));
    int coefficients[64] = {1024, 2 * level};
    if (mpeg_one) coefficients[1] += level > 0 ? -1 : 1;
    else coefficients[63] = 1; // MPEG-2 mismatch control.
    std::int16_t expected[64];
    ipu::idct_plain(coefficients, expected);
    for (unsigned i = 0; i < 64; ++i) assert(raw[(i / 8) * 16 + i % 8] == expected[i]);
}

void check_reset_after_starvation() {
    using namespace ps2;
    constexpr unsigned command = 0x10002000;
    std::array<std::uint8_t, 16> qword{};
    ipu::reset();
    ipu::write_fifo(qword.data());
    assert((ld32(command + 0x10) & 15u) == 1);
    ipu::reset();
    st32(command, 0x70000001u); // CSC waits for input.
    assert(ld32(command + 0x10) & 0x80000000u);
    ipu::reset();
    ipu::write_fifo(qword.data());
    assert((ld32(command + 0x10) & 15u) == 1);
}

int main() {
    check_reset_after_starvation();
    for (unsigned offset = 100; offset <= 127; ++offset)
        for (int level : {-194, 183})
            for (bool mpeg_one : {false, true}) check_escape(offset, mpeg_one, level);
    check_studio_black();
    check_nonuniform_csc();
    check_black_appends_to_unread_csc_fifo();
    check_table_cursor(0x50000000u, 64);
    check_table_cursor(0x60000000u, 32);
    for (unsigned offset = 0; offset < 8; ++offset) {
        check_pixels(offset, false);
        check_pixels(offset, true);
    }
    // Cached and uncached EE writes must be visible through the other aliases.
    constexpr unsigned addr = 0x12000;
    for (auto mirror : {0u, 0x02000000u, 0x20000000u, 0x30000000u, 0x80000000u, 0xa0000000u}) {
        ps2::st8(mirror + addr, 0x6a);
        assert(ps2::ld8(addr) == 0x6a);
        ps2::st32(addr, 0x12345678);
        assert(ps2::ld32(mirror + addr) == 0x12345678);
    }
}
