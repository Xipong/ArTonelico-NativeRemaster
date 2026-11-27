#include "gs/gpu/native_memory_bridge.hpp"
// Use the runtime's real swizzle tables and CPU address32 oracle. Section GC
// discards the unrelated GS scheduler and game code; neither is initialized.
#include "gs/gs.cpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

struct WGPUBufferImpl {
    std::vector<std::uint32_t> words;
};

extern "C" WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *d) {
    assert(d->size % sizeof(std::uint32_t) == 0);
    return new WGPUBufferImpl{std::vector<std::uint32_t>(d->size / sizeof(std::uint32_t))};
}

extern "C" void wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer buffer, std::uint64_t offset,
                                    const void *data, std::size_t size) {
    assert(offset == 0 && size == buffer->words.size() * sizeof(std::uint32_t));
    std::memcpy(buffer->words.data(), data, size);
}

extern "C" void wgpuBufferRelease(WGPUBuffer buffer) { delete buffer; }

namespace {
namespace gs = ps2::gs;
using gs::gpu::hw::native_memory::Coverage;
constexpr unsigned kPitch = 10, kWidth = 640, kHeight = 448, kSecondBank = 0x1180;
constexpr unsigned kPages = 512, kWordsPerPage = 2048;
constexpr std::uint32_t kRgb = 0x00ffffffu, kAlpha = 0xff000000u;

void upload(Coverage &coverage, std::span<const std::uint32_t> tables,
            unsigned bp, unsigned x, unsigned y, unsigned width, unsigned start, unsigned count,
            std::uint32_t psm = gs::PSMCT24) {
    // Same operand record passed by gpu.cpp to scene_writer after an upload.
    const std::uint32_t record[] = {bp, kPitch, psm, x, y, width, start, count, 0, 0,
                                  psm == gs::PSMCT24 ? 24u : 8u, 0};
    coverage.upload(record, tables);
}

void expect_rect(std::span<std::uint32_t> expected, unsigned bp, unsigned x, unsigned y,
                 unsigned width, unsigned height, std::uint32_t bits = kRgb) {
    for (unsigned row = y; row < y + height; ++row)
        for (unsigned col = x; col < x + width; ++col)
            expected[gs::address32(bp, kPitch, col, row) / 4] |= bits;
}

void verify(const Coverage &coverage, std::span<const std::uint32_t> expected) {
    assert(!coverage.empty());
    const auto &words = coverage.buffer(nullptr, nullptr)->words;
    assert(words.size() >= kPages);
    // Decode the actual buffer ABI used by the shader without requiring any
    // particular order of page payloads. Check every word, including gaps and
    // unrelated banks, not just the touched page directory entries.
    for (unsigned page = 0; page < kPages; ++page) {
        const auto want = expected.subspan(page * kWordsPerPage, kWordsPerPage);
        const bool present = std::any_of(want.begin(), want.end(), [](auto bits) { return bits != 0; });
        const auto offset = words[page];
        assert(coverage.page(page) == present);
        assert((offset != 0xffffffffu) == present);
        if (!present) continue;
        assert(offset >= kPages && std::size_t(offset) + kWordsPerPage <= words.size());
        for (unsigned word = 0; word < kWordsPerPage; ++word) {
            if (words[offset + word] == want[word]) continue;
            std::fprintf(stderr, "coverage page %u word %u: got %08x, expected %08x\n",
                         page, word, words[offset + word], want[word]);
            std::abort();
        }
    }
}

void tiled_banks(Coverage &coverage, std::span<const std::uint32_t> tables,
                 std::span<std::uint32_t> expected) {
    // 1120 tiles per framebuffer; record both through base 0, with the second
    // bank at Y=448. The oracle addresses that bank via its actual base.
    for (unsigned y = 0; y < kHeight; y += 16)
        for (unsigned x = 0; x < kWidth; x += 16)
            upload(coverage, tables, 0, x, y, 16, 0, 256);
    for (unsigned x = 0; x < kWidth; x += 16)
        for (unsigned y = kHeight; y < 2 * kHeight; y += 16)
            upload(coverage, tables, 0, x, y, 16, 0, 256);
    expect_rect(expected, 0, 0, 0, kWidth, kHeight);
    expect_rect(expected, kSecondBank, 0, 0, kWidth, kHeight);
}

void sparse_partial(Coverage &coverage, std::span<const std::uint32_t> tables,
                    std::span<std::uint32_t> expected) {
    // An L crossing both swizzle page axes, with an unmodified hole inside its
    // bounding box. A packet for the second bank covers only part of its tile.
    upload(coverage, tables, 0, 60, 29, 12, 0, 60);
    upload(coverage, tables, 0, 60, 34, 4, 0, 16);
    upload(coverage, tables, kSecondBank, 62, 31, 4, 3, 7);
    expect_rect(expected, 0, 60, 29, 12, 5);
    expect_rect(expected, 0, 60, 34, 4, 4);
    expect_rect(expected, kSecondBank, 65, 31, 1, 1);
    expect_rect(expected, kSecondBank, 62, 32, 4, 1);
    expect_rect(expected, kSecondBank, 62, 33, 2, 1);

    // The high-byte alias covers both RGB-written and untouched words. CT24
    // alone must leave alpha unclaimed.
    upload(coverage, tables, kSecondBank, 63, 31, 3, 0, 3, gs::PSMT8H);
    expect_rect(expected, kSecondBank, 63, 31, 3, 1, kAlpha);
}
void complete_pages(std::span<const std::uint32_t> tables) {
    constexpr unsigned bp=16373; // unaligned, near the 4 MiB wrap
    for(unsigned psm:{0u,1u,2u,10u,19u,20u,27u,36u,44u,48u,49u,50u,58u}) {
        const unsigned pw=(psm==19 || psm==20) ? 128 : 64;
        const unsigned ph=psm==20 ? 128 : (psm==19 || (psm&15u)==2 || (psm&15u)==10) ? 64 : 32;
        const unsigned bits=(psm==1 || psm==49) ? kRgb : psm==27 ? kAlpha :
            psm==36 ? 0x0f000000u : psm==44 ? 0xf0000000u : ~0u;
        std::vector<std::uint32_t> expected(gs::kMemorySize/4);
        for(unsigned word=0;word<2*kWordsPerPage;++word)
            expected[(bp*64+word)%expected.size()]=bits;
        Coverage contiguous,fragmented;
        upload(contiguous,tables,bp,0,0,2*pw,0,2*pw*ph,psm);
        for(unsigned row=0;row<ph;++row)
            upload(fragmented,tables,bp,0,0,2*pw,row*2*pw,2*pw,psm);
        assert(contiguous.partial_words()==(bits!=~0u));
        if(!fragmented.partial_words()) assert(bits==~0u);
        verify(contiguous,expected);
        verify(fragmented,expected);
    }
}
}  // namespace

int main(int argc, char **argv) {
    assert(argc == 2);
    gs::build_tables();
    std::vector<std::uint32_t> tables;
    gs::swizzle_tables(tables);
    std::vector<std::uint32_t> expected(gs::kMemorySize / 4);
    Coverage coverage;
    const std::string_view scenario = argv[1];
    if (scenario == "tiled-banks") tiled_banks(coverage, tables, expected);
    else if (scenario == "sparse-partial") sparse_partial(coverage, tables, expected);
    else if (scenario == "complete-pages") { complete_pages(tables);return 0; }
    else return 2;
    verify(coverage, expected);
}
