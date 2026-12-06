#include "native_adx.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>

static void seek_preroll() {
    using namespace ps2::iop::native_adx;
    constexpr unsigned offset = 96, samples = 204;
    std::array<std::uint8_t, offset + 7 * 36> bytes{0x80, 0, 0, offset - 4,
        3, 18, 4, 2, 0, 0, 0xbb, 0x80, 0, 0, 0, samples, 1, 0xf4, 4};
    const auto put = [&](unsigned at, std::uint32_t n) {
        for (unsigned i = 0; i < 4; ++i) bytes[at+i] = static_cast<std::uint8_t>(n >> (24-8*i));
    };
    put(36, 1); put(40, 47); put(44, offset + 36);
    put(48, 182); put(52, offset + 6*36);
    std::memcpy(bytes.data()+offset-6, "(c)CRI", 6);
    for (unsigned i = offset; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(i * 113 + 17);
    for (unsigned i = offset; i < bytes.size(); i += 18) bytes[i] &= 0x7f;
    std::size_t unreadable = bytes.size();
    const Source source{bytes.size(), [&](std::uint64_t at, std::size_t) -> Source::Window {
        if (at >= unreadable) return {};
        return std::span(bytes).first(unreadable).subspan(at);
    }};
    for (bool loop : {false, true}) {
        Decoder sequential, restored;
        assert(sequential.open(source) && restored.open(source));
        sequential.set_looping(loop);
        restored.set_looping(loop);
        const unsigned count = loop ? 3*samples : samples;
        std::array<std::int16_t, 2*3*samples> pcm{};
        assert(sequential.render(std::span(pcm).first(2*count)) == count);
        for (unsigned target = 0; target <= count-1; ++target) {
            std::array<std::int16_t, 2> pair{};
            assert(restored.seek_playback(target));
            assert(restored.render(pair) == 1);
            assert(pair[0] == pcm[2*target] && pair[1] == pcm[2*target+1]);
        }
    }
    // Restores must still perform every required read even after a successful
    // seek on the same object. A short read or a changed end marker is fatal.
    put(36, 0); // An ordinary contiguous render request spans the failed block.
    for (bool bad_marker : {false, true}) {
        Decoder decoder, playback;
        assert(playback.open(source));
        assert(decoder.open(source) && decoder.seek_playback(100));
        const auto bad = offset + 2*36;
        if (bad_marker) bytes[bad] |= 0x80;
        else unreadable = bad;
        assert(!decoder.seek_playback(100));
        assert(decoder.status() == Status::error && decoder.rendered_frames() == 64);
        std::array<std::int16_t, 2*samples> partial;
        partial.fill(3210);
        assert(playback.render(partial) == 64 && playback.rendered_frames() == 64 && playback.position() == 64);
        assert(playback.status() == Status::error);
        assert(std::all_of(partial.begin()+128, partial.end(), [](auto sample) { return sample == 3210; }));
        unreadable = bytes.size();
    }
}

int main() {
    seek_preroll();
}
