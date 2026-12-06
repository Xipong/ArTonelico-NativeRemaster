#include "at1_audio_codec.hpp"
#include "native_adx.hpp"

#include <cassert>
#include <cstring>

// Widen before multiplying and perform an explicit mathematical floor. The EE
// block ABI wraps its predictor sum to signed 32 bits before the Q12 shift.
static std::int16_t reference(int first, int second, int newest, int older,
                              int nibble, unsigned scale) {
    auto sum = std::int64_t(first) * newest + std::int64_t(second) * older;
    if (sum > INT32_MAX) sum -= std::int64_t{1} << 32;
    const auto prediction = sum >= 0 ? sum / 4096 : -((-sum + 4095) / 4096);
    const auto delta = nibble < 8 ? nibble : nibble - 16;
    return static_cast<std::int16_t>(std::clamp<std::int64_t>(
        prediction + std::int64_t(delta) * scale, -32768, 32767));
}

static void predictor_extremes() {
    using namespace at1::audio::adx;
    constexpr std::array<std::int16_t, 5> edge{-32768, -1, 0, 1, 32767};
    std::array<std::uint8_t, 16> bytes{};
    for (unsigned i = 0; i < bytes.size(); ++i) bytes[i] = (i << 4) | (15 - i);
    for (auto a : edge) for (auto b : edge) for (auto h : edge) for (auto j : edge) {
        for (std::uint16_t scale : {0u, 1u, 8192u, 32768u, 65535u}) {
            auto result = decode_block(bytes, scale, {a, b}, {h, j});
            int newest = h, older = j;
            for (unsigned i = 0; i < result.pcm.size(); ++i) {
                const auto nibble = i % 2 ? bytes[i / 2] & 15 : bytes[i / 2] >> 4;
                const auto sample = reference(a, b, newest, older, nibble, scale);
                assert(result.pcm[i] == sample);
                older = newest;
                newest = sample;
            }
            assert(result.history.newest == newest && result.history.older == older);
        }
    }
}

static void stereo_cutoffs() {
    using namespace ps2::iop::native_adx;
    std::array<std::uint8_t, 76> file{0x80, 0, 0, 36, 3, 18, 4, 2, 0, 0, 0xbb, 0x80, 0, 0, 0, 32};
    file[18] = 4;
    std::memcpy(file.data() + 34, "(c)CRI", 6);
    for (unsigned i = 0; i < 16; ++i) file[42+i] = file[60+i] = (i << 4) | (15 - i);
    const auto be16 = [&](unsigned at, std::uint16_t value) {
        file[at] = value >> 8;
        file[at+1] = static_cast<std::uint8_t>(value);
    };
    const Source source{file.size(), [&](std::uint64_t offset, std::size_t) -> Source::Window {
        return std::span(file).subspan(offset);
    }};
    for (unsigned cutoff = 1; cutoff < 24000; ++cutoff) {
        be16(16, cutoff);
        for (const auto scale : {1u, 32768u}) {
            be16(40, scale-1);
            be16(58, scale-1);
            be16(24, 32767); be16(26, 32768);
            be16(28, 32768); be16(30, 32767);
            Decoder decoder;
            assert(decoder.open(source));
            const auto [a,b] = decoder.coefficients();
            assert(0 <= a && a <= 8192 && -4096 <= b && b <= 0);
            std::array<std::int16_t, 64> pcm;
            assert(decoder.render(pcm) == 32);
            for (unsigned ch = 0; ch < 2; ++ch) {
                int newest = ch ? -32768 : 32767, older = ch ? 32767 : -32768;
                for (unsigned i = 0; i < 32; ++i) {
                    const auto byte = file[42 + ch * 18 + i / 2];
                    const auto sample = reference(a, b, newest, older, i % 2 ? byte & 15 : byte >> 4, scale);
                    assert(pcm[i*2+ch] == sample);
                    older = newest;
                    newest = sample;
                }
            }
        }
    }
}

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
    predictor_extremes();
    stereo_cutoffs();
    using namespace at1::audio::adx;
    std::array<std::uint8_t, 16> payload{};
    for (unsigned i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::uint8_t>((i << 4) | (15 - i));
    const auto ramp = decode_block(payload, 100, {}, {});
    for (unsigned i = 0; i < ramp.pcm.size(); ++i) {
        const unsigned nibble = i % 2 ? 15 - i / 2 : i / 2;
        assert(ramp.pcm[i] == (int(nibble) - 16 * int(nibble >= 8)) * 100);
    }
    assert(ramp.history.newest == 0 && ramp.history.older == -100);

    // Unity predictor carries the first block's clipped history across a boundary.
    payload.fill(0x77);
    const auto rising = decode_block(payload, 8192, {4096, 0}, {});
    for (auto sample : rising.pcm) assert(sample == 32767);
    payload.fill(0x88);
    const auto falling = decode_block(payload, 8192, {4096, 0}, rising.history);
    for (auto sample : falling.pcm) assert(sample == -32768);

    // Both predictor products equal 2^30. Their 32-bit sum wraps before shifting.
    payload.fill(0);
    const auto wrapped = decode_block(payload, 1, {-32768, -32768}, {-32768, -32768});
    for (auto sample : wrapped.pcm) assert(sample == -32768);

    const auto header = Header::read(std::array<std::uint8_t, 2>{0x81, 0x23}, 0x120, -3, 11);
    assert(header.end && header.scale == 4 && header.next_seed == 31915);
}
