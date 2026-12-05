#include "native_adx.hpp"
#include "at1_audio_codec.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace ps2::iop::native_adx {
namespace {
std::uint16_t be16(const std::uint8_t *p) { return (p[0] << 8) | p[1]; }
std::uint32_t be32(const std::uint8_t *p) { return (std::uint32_t(be16(p)) << 16) | be16(p + 2); }
std::int32_t signed16(const std::uint8_t *p) {
    const auto v = be16(p); return v < 32768 ? v : std::int32_t(v) - 65536;
}
}
std::uint32_t decode_mono(std::span<const std::uint8_t> member, std::vector<std::int16_t> &out) {
    using namespace ::at1::audio::adx;
    if (member.size() < 40) return 0;
    const auto *h = member.data();
    const auto offset = std::uint32_t(be16(h + 2)) + 4;
    const auto rate = be32(h + 8);
    const auto samples = be32(h + 12);
    const auto cutoff = be16(h + 16);
    if (be16(h) != 0x8000 || h[4] != 3 || h[5] != 18 || h[6] != 4 ||
        h[7] != 1 || (rate != 24000 && rate != 44100) || h[18] != 4 || h[19] != 0 ||
        offset != 40 || !samples || !cutoff || cutoff >= rate / 2 ||
        std::memcmp(h + offset - 6, "(c)CRI", 6))
        return 0;

    constexpr unsigned samples_per_block = 32, block_bytes = 18;
    const auto blocks = (std::uint64_t(samples) + samples_per_block - 1) / samples_per_block;
    if (blocks > (member.size() - offset) / block_bytes) return 0;
    const double b = std::sqrt(2.0) - 1.0;
    const double a = b + 1.0 - std::cos(2.0 * std::acos(-1.0) * cutoff / rate);
    const double c = (a - std::sqrt((a + b) * (a - b))) / b;
    const Coefficients coefficients{static_cast<std::int16_t>(c * 8192),
                                    static_cast<std::int16_t>(-c * c * 4096)};
    History history{static_cast<std::int16_t>(signed16(h + 24)),
                    static_cast<std::int16_t>(signed16(h + 26))};
    std::vector<std::int16_t> decoded(samples);
    std::size_t position = 0;
    for (std::uint64_t block = 0; block < blocks; ++block) {
        const auto *p = h + offset + block * block_bytes;
        const auto header = ::at1::audio::adx::Header::read(std::span<const std::uint8_t, 2>{p, 2}, 0, 0, 0);
        if (header.end) return 0;
        const auto pcm = decode_block(std::span<const std::uint8_t, 16>{p + 2, 16},
                                      header.scale, coefficients, history);
        const auto count = std::min<std::size_t>(samples_per_block, samples - position);
        std::copy_n(pcm.pcm.begin(), count, decoded.begin() + position);
        history = pcm.history;
        position += count;
    }
    out = std::move(decoded);
    return rate;
}

bool Decoder::fail(const char *message) {
    status_ = Status::error; error_ = message; return false;
}
bool Decoder::open(Source source) {
    source_ = std::move(source); header_ = {}; state_ = {}; loop_state_ = {};
    rendered_ = loops_ = 0; looping_ = loop_saved_ = false;
    status_ = Status::empty; error_ = "not opened";
    std::array<std::uint8_t, 40> p{};
    if (!source_.read || source_.bytes < p.size() || !source_.read(0, p)) return fail("short header");
    if (be16(p.data()) != 0x8000 || p[4] != 3 || p[5] != 18 || p[6] != 4 ||
        p[7] != 2 || be32(p.data()+8) != 48000 || p[18] != 4 || p[19] != 0)
        return fail("unsupported ADX format");
    const auto offset = std::uint32_t(be16(p.data()+2)) + 4;
    if (offset < 40 || offset > source_.bytes) return fail("header extent");
    std::vector<std::uint8_t> h(offset);
    if (!source_.read(0, h) || std::memcmp(h.data()+offset-6, "(c)CRI", 6)) return fail("CRI marker");
    header_.data_offset = offset;
    header_.samples = be32(h.data()+12);
    header_.cutoff = be16(h.data()+16);
    if (!header_.samples || header_.samples > 0x7fffffff || !header_.cutoff || header_.cutoff >= 24000)
        return fail("sample count/cutoff");
    const std::uint64_t blocks = (std::uint64_t(header_.samples)+31)/32;
    if (blocks*36 > source_.bytes-offset) return fail("truncated audio extent");
    for (unsigned ch = 0; ch < 2; ++ch)
        for (unsigned j = 0; j < 2; ++j) header_.history[ch][j] = signed16(h.data()+24+ch*4+j*2);
    // A short v4 header has histories but no loop structure. Header padding is
    // retained as metadata, NOT subtracted from authored encoded sample points.
    if (offset >= 62) {
        header_.encoder_padding = be16(h.data()+32);
        const auto flag = be32(h.data()+36);
        if (flag > 1) return fail("unsupported loop flag");
        header_.has_loop = flag == 1;
        if (header_.has_loop) {
            header_.loop_start = be32(h.data()+40); header_.loop_start_byte = be32(h.data()+44);
            header_.loop_end = be32(h.data()+48); header_.loop_end_byte = be32(h.data()+52);
            if (header_.encoder_padding > 31 || header_.loop_start >= header_.loop_end ||
                header_.loop_end > header_.samples ||
                header_.loop_start_byte != offset + std::uint64_t(header_.loop_start/32)*36 ||
                header_.loop_end_byte != offset + ((std::uint64_t(header_.loop_end)+31)/32)*36)
                return fail("loop sample/byte contract");
        }
    }
    // CRI v4 coefficient quantization truncates; FFmpeg 6.1.1 instead rounds
    // and uses scale (not scale+1). Tests report that reference delta explicitly.
    const double a = std::sqrt(2.0) - std::cos(2.0*std::acos(-1.0)*header_.cutoff/48000.0);
    const double b = std::sqrt(2.0)-1.0;
    const double c = (a-std::sqrt((a+b)*(a-b)))/b;
    coef_ = {std::int32_t(c*8192), std::int32_t(-c*c*4096)};
    reset(); return true;
}
void Decoder::reset() {
    if (!header_.samples || status_ == Status::error) return;
    state_ = {}; state_.history = header_.history;
    loop_state_ = {}; loop_saved_ = false; rendered_ = loops_ = 0;
    status_ = Status::playing; error_ = "";
}
bool Decoder::seek_playback(std::uint64_t frames) {
    if (!header_.samples || status_ == Status::error) return false;
    const bool looping = looping_ && header_.has_loop;
    std::uint64_t source_frame = frames, wraps = 0;
    if (looping && frames >= header_.loop_end) {
        const auto length = header_.loop_end - header_.loop_start;
        wraps = (frames - header_.loop_start) / length;
        source_frame = header_.loop_start + (frames - header_.loop_start) % length;
    }
    if (source_frame > header_.samples) return false;
    reset();
    looping_ = false;
    std::array<std::int16_t, 512> scratch;
    while (state_.position < source_frame) {
        const auto count = std::min<std::uint64_t>(scratch.size() / 2, source_frame - state_.position);
        if (render(std::span(scratch).first(count * 2)) != count) return false;
    }
    looping_ = looping;
    rendered_ = frames;
    loops_ = wraps;
    return true;
}
void Decoder::pause(bool value) {
    if (value && status_ == Status::playing) status_ = Status::paused;
    else if (!value && status_ == Status::paused) status_ = Status::playing;
}
void Decoder::stop() {
    if (status_ != Status::empty && status_ != Status::error) status_ = Status::stopped;
}
bool Decoder::decode_block() {
    std::array<std::uint8_t, 36> block{};
    const auto offset = header_.data_offset + std::uint64_t(state_.next_block)*36;
    if (offset > source_.bytes || block.size() > source_.bytes-offset || !source_.read(offset, block))
        return fail("audio block read");
    if ((be16(block.data()) | be16(block.data()+18)) & 0x8000) return fail("premature end marker");
    for (unsigned ch = 0; ch < 2; ++ch) {
        const auto *p = block.data()+ch*18;
        const auto scale = std::int32_t(be16(p))+1;
        auto &hist = state_.history[ch];
        for (unsigned i = 0; i < 32; ++i) {
            const unsigned nibble = (p[2+i/2] >> ((i&1) ? 0 : 4)) & 15;
            const auto delta = nibble < 8 ? std::int32_t(nibble) : std::int32_t(nibble)-16;
            // Histories are signed 16-bit, and the two Q12 coefficients
            // have magnitudes <= 8192 and 4096. Their sum fits in int32_t.
            const auto predictor = (coef_[0] * hist[0] + coef_[1] * hist[1]) >> 12;
            const auto sample = std::clamp(delta * scale + predictor, -32768, 32767);
            hist[1] = hist[0]; hist[0] = std::int32_t(sample);
            state_.pcm[i*2+ch] = std::int16_t(sample);
        }
    }
    ++state_.next_block; state_.cursor = 0; return true;
}
std::size_t Decoder::render(std::span<std::int16_t> out) {
    if (status_ != Status::playing || out.size()%2) return 0;
    std::size_t frames = 0;
    while (frames < out.size()/2) {
        if (header_.has_loop && state_.position == header_.loop_start && !loop_saved_) {
            // Save the entire cursor/cache AND predictor state. This also
            // handles sample-unaligned points without resetting or click fades.
            loop_state_ = state_; loop_saved_ = true;
        }
        if (looping_ && header_.has_loop && state_.position == header_.loop_end) {
            if (!loop_saved_) { fail("missing loop preroll"); break; }
            state_ = loop_state_; ++loops_;
        }
        if (state_.position == header_.samples) { status_ = Status::completed; break; }
        if (state_.cursor == 32 && !decode_block()) break;
        auto stop = header_.samples;
        if (header_.has_loop && !loop_saved_ && state_.position < header_.loop_start)
            stop = header_.loop_start;
        else if (looping_ && header_.has_loop && state_.position < header_.loop_end)
            stop = header_.loop_end;
        const auto count = std::min({out.size() / 2 - frames, std::size_t(32 - state_.cursor),
                                     std::size_t(stop - state_.position)});
        std::copy_n(state_.pcm.data() + state_.cursor * 2, count * 2, out.data() + frames * 2);
        frames += count;
        state_.cursor += count;
        state_.position += count;
        rendered_ += count;
    }
    if (state_.position == header_.samples && !(looping_ && header_.has_loop && header_.loop_end == header_.samples))
        status_ = Status::completed;
    return frames;
}
}
