#include "native_adx.hpp"
#include "at1_audio_codec.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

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
    std::vector<std::int16_t> decoded(blocks * samples_per_block);
    for (std::uint64_t block = 0; block < blocks; ++block) {
        const auto *p = h + offset + block * block_bytes;
        const auto header = ::at1::audio::adx::Header::read(std::span<const std::uint8_t, 2>{p, 2}, 0, 0, 0);
        if (header.end) return 0;
        history = decode_block_into(std::span<const std::uint8_t, 16>{p + 2, 16},
                                    header.scale, coefficients, history,
                                    std::span<std::int16_t, 32>{decoded.data() + block * samples_per_block, 32});
    }
    decoded.resize(samples);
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
    const auto p = source_.at(0,40);
    if (p.empty()) return fail("short header");
    if (be16(p.data()) != 0x8000 || p[4] != 3 || p[5] != 18 || p[6] != 4 ||
        p[7] != 2 || be32(p.data()+8) != 48000 || p[18] != 4 || p[19] != 0)
        return fail("unsupported ADX format");
    const auto offset = std::uint32_t(be16(p.data()+2)) + 4;
    if (offset < 40 || offset > source_.bytes) return fail("header extent");
    // Only the marker and the fixed fields are interpreted. An authored header
    // can have up to 64 KiB of padding before the first encoded block.
    const unsigned fields = offset >= 62 ? 56 : 40;
    const auto h = p.size() >= fields ? p : source_.at(0,fields);
    if (h.empty()) return fail("short ADX fields");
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
    const auto marker = offset <= h.size() ? h.subspan(offset - 6,6) : source_.at(offset - 6,6);
    if (marker.empty() || std::memcmp(marker.data(), "(c)CRI", 6)) return fail("CRI marker");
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
bool Decoder::advance_to(std::uint32_t frame, EncodedWindow &input) {
    while (state_.position < frame) {
        const auto remaining = frame - state_.position;
        if (state_.cursor == 32 && remaining >= 32) {
            if (!decode_block<false>(state_.pcm,input)) return false;
            state_.position += 32;
            rendered_ += 32;
            continue;
        }
        if (state_.cursor == 32) {
            if (!decode_block<true>(state_.pcm,input)) return false;
            state_.cursor = 0;
        }
        const auto count = std::min(32 - state_.cursor, remaining);
        state_.cursor += count;
        state_.position += count;
        rendered_ += count;
    }
    return true;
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
    EncodedWindow input;
    looping_ = false;
    if (header_.has_loop && source_frame > header_.loop_start) {
        if (!advance_to(header_.loop_start,input)) return false;
        loop_state_ = state_;
        loop_saved_ = true;
    }
    if (!advance_to(static_cast<std::uint32_t>(source_frame),input)) return false;
    if (source_frame == header_.samples) status_ = Status::completed;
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
template<bool publish>
bool Decoder::decode_block(std::span<std::int16_t, 64> pcm, EncodedWindow &input) {
    constexpr unsigned block_size = 36;
    const auto offset = header_.data_offset + std::uint64_t(state_.next_block) * block_size;
    if (offset < input.offset || offset - input.offset > input.bytes.size() ||
        block_size > input.bytes.size() - (offset - input.offset)) {
        input.bytes = source_.at(offset,block_size);
        if (input.bytes.empty()) return fail("audio block read");
        input.offset = offset;
    }
    const auto block = input.bytes.subspan(offset - input.offset,block_size);
    const auto left_header = be16(block.data()), right_header = be16(block.data()+18);
    if ((left_header | right_header) & 0x8000) return fail("premature end marker");
    const std::int32_t left_scale = left_header + 1, right_scale = right_header + 1;
    auto [left, previous_left] = state_.history[0];
    auto [right, previous_right] = state_.history[1];
    const auto sample = [&](int nibble, std::int32_t scale, std::int32_t recent, std::int32_t older) {
        // Signed 16-bit histories and Q12 coefficients bounded by 8192 and
        // 4096 keep both products, their sum and the final sample in int32_t.
        const auto predictor = (coef_[0] * recent + coef_[1] * older) >> 12;
        return std::clamp(((nibble ^ 8) - 8) * scale + predictor, -32768, 32767);
    };
#if defined(__SSE2__) || defined(_M_X64)
    // Preroll needs only the two histories. Keep both decorrelated channels
    // in the same integer lanes and use the exact signed 16-bit saturate.
    if constexpr (!publish) {
        const auto coefficients = _mm_setr_epi16(coef_[0], coef_[1], coef_[0], coef_[1], 0, 0, 0, 0);
        auto history = _mm_setr_epi16(left, previous_left, right, previous_right, 0, 0, 0, 0);
        const auto step = [&](int nl, int nr) {
            const auto predict = _mm_srai_epi32(_mm_madd_epi16(history, coefficients), 12);
            const auto input = _mm_setr_epi32(((nl ^ 8) - 8) * left_scale,
                                             ((nr ^ 8) - 8) * right_scale, 0, 0);
            const auto result = _mm_packs_epi32(_mm_add_epi32(predict, input), _mm_setzero_si128());
            history = _mm_unpacklo_epi16(result, _mm_shufflelo_epi16(history, _MM_SHUFFLE(0, 0, 2, 0)));
        };
        for (unsigned i = 0; i < 16; ++i) {
            const auto l = block[i+2], r = block[i+20];
            step(l >> 4, r >> 4);
            step(l & 15, r & 15);
        }
        left = static_cast<std::int16_t>(_mm_extract_epi16(history, 0));
        previous_left = static_cast<std::int16_t>(_mm_extract_epi16(history, 1));
        right = static_cast<std::int16_t>(_mm_extract_epi16(history, 2));
        previous_right = static_cast<std::int16_t>(_mm_extract_epi16(history, 3));
    } else
#endif
    for (unsigned i = 0; i < 16; ++i) {
        const auto l = block[i+2], r = block[i+20];
        previous_left = sample(l >> 4, left_scale, left, previous_left);
        previous_right = sample(r >> 4, right_scale, right, previous_right);
        if constexpr (publish) {
            pcm[4*i] = static_cast<std::int16_t>(previous_left);
            pcm[4*i+1] = static_cast<std::int16_t>(previous_right);
        }
        left = sample(l & 15, left_scale, previous_left, left);
        right = sample(r & 15, right_scale, previous_right, right);
        if constexpr (publish) {
            pcm[4*i+2] = static_cast<std::int16_t>(left);
            pcm[4*i+3] = static_cast<std::int16_t>(right);
        }
    }
    state_.history[0] = {left,previous_left};
    state_.history[1] = {right,previous_right};
    ++state_.next_block;
    return true;
}
std::size_t Decoder::render(std::span<std::int16_t> out) {
    if (status_ != Status::playing || out.size()%2) return 0;
    EncodedWindow input;
    std::size_t frames = 0;
    while (frames < out.size()/2 && status_ == Status::playing) {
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
        auto stop = header_.samples;
        if (header_.has_loop && !loop_saved_ && state_.position < header_.loop_start)
            stop = header_.loop_start;
        else if (looping_ && header_.has_loop && state_.position < header_.loop_end)
            stop = header_.loop_end;
        auto count = std::min(out.size() / 2 - frames, std::size_t(stop - state_.position));
        auto destination = out.subspan(frames * 2);
        if (state_.cursor == 32 && count >= 32) {
            // The device request and the next authored loop/sample boundary
            // determine the complete blocks we can publish without a cursor copy.
            const auto whole_frames = count - count % 32;
            count = 0;
            while (count < whole_frames) {
                if (!decode_block<true>(destination.subspan(count * 2).first<64>(),input)) break;
                count += 32;
            }
        } else {
            if (state_.cursor == 32) {
                if (!decode_block<true>(state_.pcm,input)) break;
                state_.cursor = 0;
            }
            count = std::min(count, std::size_t(32 - state_.cursor));
            std::copy_n(state_.pcm.data() + state_.cursor * 2, count * 2, destination.data());
            state_.cursor += count;
        }
        frames += count;
        state_.position += count;
        rendered_ += count;
    }
    if (state_.position == header_.samples && !(looping_ && header_.has_loop && header_.loop_end == header_.samples))
        status_ = Status::completed;
    return frames;
}
}
