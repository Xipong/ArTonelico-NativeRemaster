#pragma once
#include "ps2/audio_codec.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace ps2::iop::native_adx {
// Decode an exact finite mono voice/effect member from its bounded file bytes.
// Validation precedes publication of any PCM to the caller.
std::uint32_t decode_mono(std::span<const std::uint8_t>, std::vector<std::int16_t> &);
// A bounded ADX member. The source lends a contiguous window starting at offset,
// valid until the next request. A window shorter than minimum is a read failure.
struct Source {
    std::uint64_t bytes{};
    using Window = std::span<const std::uint8_t>;
    std::function<Window(std::uint64_t offset, std::size_t minimum)> window;
    Window at(std::uint64_t offset, std::size_t minimum) const {
        if (!window || offset > bytes || minimum > bytes - offset) return {};
        auto result = window(offset, minimum);
        return result.size() >= minimum && result.size() <= bytes - offset ? result : Window{};
    }
};
struct Header {
    std::uint32_t samples{}, data_offset{}, loop_start{}, loop_end{};
    std::uint32_t loop_start_byte{}, loop_end_byte{};
    std::uint16_t cutoff{}, encoder_padding{};
    std::array<std::array<std::int32_t, 2>, 2> history{};
    bool has_loop{};
};
enum class Status { empty, playing, paused, stopped, completed, error };
// Narrow first slice: unencrypted encoding 3 / v4 / 18-byte / 4-bit /
// 48kHz stereo. No resampling, gain, host/device, guest status or DMA ownership.
class Decoder {
public:
    bool open(Source source);
    void reset();
    bool seek_playback(std::uint64_t rendered_frames);
    void pause(bool value);
    void stop();
    void set_looping(bool value) { looping_ = value; }
    std::size_t render(std::span<std::int16_t> interleaved);
    const Header &header() const { return header_; }
    Status status() const { return status_; }
    const char *error() const { return error_; }
    std::uint32_t position() const { return state_.position; }
    std::uint64_t rendered_frames() const { return rendered_; }
    std::uint64_t loop_count() const { return loops_; }
    std::array<std::int32_t, 2> coefficients() const { return {coef_.newest, coef_.older}; }
private:
    struct State {
        std::array<audio::adx::History, 2> history{};
        std::array<std::int16_t, 64> pcm{};
        std::uint32_t position{}, next_block{};
        unsigned cursor{32};
    };
    struct EncodedWindow {
        Source::Window bytes;
        std::uint64_t offset{};
    };
    bool fail(const char *message);
    template<bool publish> bool decode_block(std::span<std::int16_t, 64> pcm, EncodedWindow &input);
    bool advance_to(std::uint32_t frame, EncodedWindow &input);
    Source source_;
    Header header_{};
    State state_{}, loop_state_{};
    audio::adx::Coefficients coef_{};
    std::uint64_t rendered_{}, loops_{};
    Status status_{Status::empty};
    const char *error_{"not opened"};
    bool looping_{}, loop_saved_{};
};
}
