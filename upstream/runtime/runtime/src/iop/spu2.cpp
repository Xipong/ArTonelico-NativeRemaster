#include "spu2.hpp"

#include "hw.hpp"
#include "iop.hpp"
#include "kernel.hpp"
#include "native_adpcm.hpp"
#include "native_pcm.hpp"
#include "voice_dsp.hpp"
#include "../load_stats.hpp"
#include "ps2/os.hpp"

#include "ps2/state.hpp"
#include "ps2/audio_clock.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define AT1_SPU2_INPUT_SSE2 1
#endif

namespace ps2::iop {
// libs.cpp: a guest address that reaches past the end of memory is said there (rate-limited).
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome);
}

namespace ps2::iop::spu2 {

namespace {

constexpr std::uint32_t kRamWords = 1u << 20;
constexpr std::uint32_t kRamMask = kRamWords - 1;
constexpr std::uint64_t kCyclesPerSample = 768;
constexpr unsigned kBatch = 32;
constexpr unsigned kInputFrames = 512;
constexpr std::uint32_t kInputBase[2] = {0x2000u, 0x2400u};
constexpr unsigned kSpuLine = 9;
constexpr std::uint32_t kRingWords = 0x200;
static_assert(kRingWords % kBatch == 0, "a batch must not straddle the ring end");

using audio::voice_dsp::Envelope;
using audio::voice_dsp::Phase;
using enum audio::voice_dsp::Phase;

struct Voice {
    std::uint16_t voll = 0, volr = 0, pitch = 0, adsr1 = 0, adsr2 = 0;
    Envelope vol[2];
    std::uint32_t ssa = 0, lsax = 0, next = 0, block[2] = {};
    bool lsax_written = false, key_on = false, end = false;
    Phase phase = kOff;
    Envelope env;
    std::int16_t buffer[56] = {};
    std::int32_t s1 = 0, s2 = 0;
    std::uint32_t position = 0;
};

// Existing QA/save states serialize this POD verbatim. Interpolation history
// lives outside it; do not grow/repack it or repurpose its decoded lookahead.
static_assert(sizeof(Voice) == 188 && offsetof(Voice, position) == 184);

struct Transfer {
    std::uint32_t madr = 0, bytes = 0;
    int channel = -1;
};

struct ReverbAddressing {
    std::uint32_t start{}, size{};
    std::array<std::uint32_t, 22> address{};
    std::array<std::uint32_t, 4> delayed{};
};

struct Core {
    Voice voices[24];
    std::uint32_t active_voices = 0;  // derived from KON and envelope state
    std::uint16_t attr = 0, admas = 0;
    std::uint32_t irqa = 0x800u, tsa = 0;
    std::uint16_t mvol[2] = {0x3FFF, 0x3FFF}, bvol[2] = {0x7FFF, 0x7FFF}, avol[2] = {0x7FFF, 0x7FFF}, evol[2] = {};
    bool irq = false;
    std::int16_t input[kInputFrames][2] = {};
    unsigned input_read = 0, input_count = 0;
    std::deque<Transfer> transfers;
    std::uint16_t regs[0x200] = {};
    std::optional<ReverbAddressing> reverb_addressing;
    // reads of STATX that still say "not ready" after the core was just enabled (not part of a save state: it ends within moments)
    std::uint32_t statx_settling = 0;
};

std::vector<std::uint16_t> g_ram(kRamWords);
Core g_cores[2];
bool g_block_end[2][24][2];
std::int16_t g_history[2][24][3] = {}; // last three samples of the preceding decoded block
std::int32_t g_reverb_history[2][2] = {}; // previous 24 kHz wet output, interpolated at 48 kHz
struct CinematicReverb {
    bool saved{}, studio_large{};
    std::array<std::uint16_t, 2> depth{};
};
CinematicReverb g_cinematic_reverb;

std::int16_t *history(const Voice &v) {
    const int c = &v >= g_cores[1].voices ? 1 : 0;
    return g_history[c][&v - g_cores[c].voices];
}

bool *block_end(const Voice &v) {
    const int c = &v >= g_cores[1].voices ? 1 : 0;
    return g_block_end[c][&v - g_cores[c].voices];
}
std::uint16_t g_spdif_out = 0, g_spdif_mode = 0, g_spdif_media = 0;
std::function<void(const std::int16_t *, std::size_t)> g_sink;
NativeStreamInput g_native_stream_input;
NativeSequenceInput g_native_sequence_input;
std::function<void()> g_output_discontinuity_sink;
std::uint64_t g_next_tick = 0;
bool g_tick_pending = false;
std::uint64_t g_first_tick = 0, g_last_tick = 0;

// A 48000 Hz 16-bit stereo WAV file written while the sound is made, so a long run needs no memory for it. The header is
// brought up to date about once a second, so a run that is killed still leaves a file that plays up to that point.
class WavFile {
public:
    ~WavFile() { close(); }
    bool open(const std::string &path) {
        if (file_) return false;
        file_ = os::open(path, "wb");
        if (!file_) {
            std::fprintf(stderr, "[spu2] cannot write %s\n", path.c_str());
            return false;
        }
        path_ = path;
        frames_ = synced_ = 0;
        header();
        return true;
    }
    explicit operator bool() const { return file_ != nullptr; }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > kMaxFrames) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    // closes the file and says how much went in: the chip makes 48000 samples per second of emulated IOP time from its first
    // sample on, which the second figure checks
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        const double emulated = g_first_tick ? static_cast<double>(g_last_tick - g_first_tick) / 36864000.0 + kBatch / 48000.0 : 0.0;
        std::fprintf(stderr, "[spu2] wrote %llu samples (%.2f s) to %s; the chip ran %.2f s of emulated time\n",
                     static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str(), emulated);
    }

private:
    static constexpr std::uint64_t kMaxFrames = (0xFFFFFFFFull - 36) / 4;
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16,         0x00020001u,
                                       48000,       48000 * 4,  0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

// PS2_DUMP_AUDIO: everything the sound chip puts out, before the host's sound queue. PS2_AUDIO_DUMP is the sound that goes to
// the sound device: with a device (a window run) the host writes that file itself (host/window.cpp), without one there is no
// queue in between and it is the same chip output, written here.
WavFile g_chip_wav, g_out_wav;

void check_irq(std::uint32_t address, std::uint32_t words) {
    for (Core &k : g_cores) {
        if (!(k.attr & 0x40u) || k.irq) continue;
        if (((k.irqa - address) & kRamMask) >= words) continue;
        k.irq = true;
        static const bool trace = std::getenv("PS2_TRACE_SPU2") != nullptr;
        if (trace) std::fprintf(stderr, "[spu2] core %d irq at 0x%05X (access 0x%05X+%u) time %llu\n", static_cast<int>(&k - g_cores), k.irqa, address, words,
                                static_cast<unsigned long long>(kernel::now()));
        hw::raise_interrupt(kSpuLine);
    }
}

void decode_block(Voice &v, std::int16_t *out) {
    const std::uint32_t at = v.next & kRamMask;
    // Publish one complete compressed block to the native codec. The codec
    // sees PCM/predictors only; all guest loop, address and interrupt ownership
    // stays here. Snapshotting also makes a wrapped block a bounded host span.
    audio::native_adpcm::Block block;
    for (unsigned i = 0; i < block.size(); ++i) block[i] = g_ram[(at + i) & kRamMask];
    audio::native_adpcm::History predictor{v.s1, v.s2};
    audio::native_adpcm::decode(block, predictor, std::span<std::int16_t, audio::native_adpcm::block_samples>(out, 28));
    v.s1 = predictor.recent; v.s2 = predictor.older;
    const unsigned flags = block[0] >> 8;
    v.block[out == v.buffer ? 0 : 1] = at;
    block_end(v)[out == v.buffer ? 0 : 1] = (flags & 1u) != 0;
    if ((flags & 4u) && !v.lsax_written) v.lsax = at;
    v.next = (flags & 1u) ? v.lsax : ((at + 8) & kRamMask);
}

void key_on(Voice &v) {
    v.key_on = false;
    v.lsax_written = false;
    v.end = false;
    v.next = v.ssa;
    v.s1 = v.s2 = 0;
    std::fill_n(history(v), 3, 0);
    v.position = 0;
    v.phase = kAttack;
    v.env = Envelope{};
    decode_block(v, v.buffer);
    decode_block(v, v.buffer + 28);
    check_irq(v.block[0], 8);
}

std::int32_t volume(std::uint16_t reg, Envelope &e) {
    if (!(reg & 0x8000u)) return static_cast<std::int16_t>(reg << 1);
    e.step(reg & 0x7F, reg & 0x2000u, reg & 0x4000u);
    return e.level;
}

std::int16_t clamp16(std::int32_t v) { return static_cast<std::int16_t>(std::clamp(v, -32768, 32767)); }

// A mix bus can contain 24 voices plus input/reverb, not just one s16
// sample. Keep its headroom through the gain multiply: s32 multiplication
// wrapped at only three loud voices, reversing the final PCM's polarity.
// Narrow after the fixed-point shift, preserving the existing rounding and
// saturation points (including the reverb's signed gains).
std::int32_t scale15(std::int32_t sample, std::int32_t gain) {
    return static_cast<std::int32_t>((static_cast<std::int64_t>(sample) * gain) >> 15);
}

// Where one core sends what it makes (registers VMIXL/VMIXR = dry left/right, VMIXEL/VMIXER = into the reverb, one bit per voice, and
// MMIX for the mixer as a whole: bits 9 and 8 let the voices into the reverb left and right, bits 5 and 4 do the same for the sound
// that comes in by DMA (ADMA)). The reverb is only on while bit 7 of the core's attribute register is set.
struct Routing {
    std::uint32_t dry[2] = {}, wet[2] = {};
    bool input_wet[2] = {};
    bool reverb = false;
};

Routing routing(const Core &k) {
    const auto pair = [&k](std::uint32_t off) { return static_cast<std::uint32_t>(k.regs[off >> 1]) | static_cast<std::uint32_t>(k.regs[(off + 2) >> 1] & 0xFFu) << 16; };
    const std::uint16_t mmix = k.regs[0x198 >> 1];
    Routing r;
    r.reverb = (k.attr & 0x80u) != 0;
    r.dry[0] = pair(0x188);
    r.dry[1] = pair(0x190);
    if (r.reverb) {
        r.wet[0] = (mmix & 0x200u) ? pair(0x18C) : 0;
        r.wet[1] = (mmix & 0x100u) ? pair(0x194) : 0;
        r.input_wet[0] = (mmix & 0x20u) != 0;
        r.input_wet[1] = (mmix & 0x10u) != 0;
    }
    return r;
}

// Adapted from exoteric33/ps2-native-recomp 82b8f2f8 (MIT; see upstream/runtime/LICENSE).
// The noise generator, one per core, as the public PlayStation hardware documentation (nocash's psx-spx, "SPU Noise Generator")
// describes the first PlayStation's: a 16-bit shift register that takes in one new bit (the inverted parity of bits 15, 12, 11 and 10)
// each time a timer runs out; the timer counts down by 4..7 each sample and is reloaded with 0x20000 >> shift. The rate comes from the
// core's attribute register, bits 8-9 (the step) and 10-13 (the shift). A voice whose bit is set in NON (0x184/0x186) plays the
// register's value instead of its sound data (the data still runs on, for its loop and end flags), through its envelope and volumes.
// GTA Vice City's sound driver times the chip at start-up by watching a quiet noise voice change the core's output ring (issue 100).
// Its state lives in two unused words of the core's register array (0x3D0, 0x3D2/0x3D4), so a saved state needs nothing new.
constexpr std::uint32_t kNoiseLevel = 0x3D0, kNoiseTimer = 0x3D2;
void run_noise(Core &k, std::int16_t *out) {
    const unsigned clock = (k.attr >> 8) & 0x3Fu, step = 4 + (clock & 3u), reload = 0x20000u >> (clock >> 2);
    std::uint16_t level = k.regs[kNoiseLevel >> 1];
    std::int32_t timer = static_cast<std::int32_t>(static_cast<std::uint32_t>(k.regs[kNoiseTimer >> 1]) | static_cast<std::uint32_t>(k.regs[(kNoiseTimer + 2) >> 1]) << 16);
    if (timer > static_cast<std::int32_t>(reload)) timer = static_cast<std::int32_t>(reload);  // the rate was just made faster
    const auto shift = [&level] {
        const unsigned parity = ((level >> 15) ^ (level >> 12) ^ (level >> 11) ^ (level >> 10) ^ 1u) & 1u;
        level = static_cast<std::uint16_t>(level << 1 | parity);
    };
    // Without a voice reading the waveform only the final register state is
    // observable. With at most one reload per sample its deadline can advance
    // a whole batch at once. Keep the hardware's double-reload rule for a
    // fast clock or an explicitly negative timer.
    if (!out && timer >= 0 && step <= reload) {
        timer -= static_cast<std::int32_t>(kBatch * step);
        while (timer < 0) {
            shift();
            timer += static_cast<std::int32_t>(reload);
        }
    } else {
        for (unsigned n = 0; n < kBatch; ++n) {
            timer -= static_cast<std::int32_t>(step);
            if (timer < 0) {
                shift();
                timer += static_cast<std::int32_t>(reload);
                if (timer < 0) timer += static_cast<std::int32_t>(reload);
            }
            if (out) out[n] = static_cast<std::int16_t>(level);
        }
    }
    k.regs[kNoiseLevel >> 1] = level;
    k.regs[kNoiseTimer >> 1] = static_cast<std::uint16_t>(timer);
    k.regs[(kNoiseTimer + 2) >> 1] = static_cast<std::uint16_t>(static_cast<std::uint32_t>(timer) >> 16);
}

void render_voice(Voice &v, unsigned voice, const Routing &route, std::int32_t (*dry)[2], std::int32_t (*wet)[2], std::int16_t *raw, const std::int16_t *noise) {
    if (v.key_on) key_on(v);
    std::int16_t *const previous = history(v);
    const std::uint32_t bit = 1u << voice;
    const std::uint32_t step = std::min<std::uint32_t>(v.pitch, 0x3FFFu);
    const bool sweep_l = v.voll & 0x8000u, sweep_r = v.volr & 0x8000u;
    const std::int32_t fixed_l = static_cast<std::int16_t>(v.voll << 1), fixed_r = static_cast<std::int16_t>(v.volr << 1);
    std::uint32_t position = v.position;
    for (unsigned n = 0; n < kBatch; ++n) {
        if (v.phase == kOff) break;
        const std::int32_t sample = noise ? noise[n] : audio::voice_dsp::gaussian_sample(v.buffer, previous, position);
        position += step;
        while ((position >> 12) >= 28) {
            position -= 28u << 12;
            std::copy_n(v.buffer + 25, 3, previous);
            std::memmove(v.buffer, v.buffer + 28, 28 * sizeof(std::int16_t));
            if (block_end(v)[0]) {
                v.end = true;
                if (!((g_ram[v.block[0] & kRamMask] >> 8) & 2u)) {
                    v.phase = kRelease;
                    v.env.level = 0;
                }
            }
            v.block[0] = v.block[1];
            block_end(v)[0] = block_end(v)[1];
            v.position = position;
            check_irq(v.block[0], 8);
            decode_block(v, v.buffer + 28);
        }
        audio::voice_dsp::update_envelope(v.env, v.phase, v.adsr1, v.adsr2);
        const std::int32_t out = sample * v.env.level >> 15;
        if (raw) raw[n] = clamp16(out);
        // the volume sweeps step once per sample whatever the voice is sent to
        const std::int32_t l = out * (sweep_l ? volume(v.voll, v.vol[0]) : fixed_l) >> 15;
        const std::int32_t r = out * (sweep_r ? volume(v.volr, v.vol[1]) : fixed_r) >> 15;
        if (route.dry[0] & bit) dry[n][0] += l;
        if (route.dry[1] & bit) dry[n][1] += r;
        if (route.wet[0] & bit) wet[n][0] += l;
        if (route.wet[1] & bit) wet[n][1] += r;
    }
    v.position = position;
}

void feed_input(int core) {
    Core &k = g_cores[core];
    while (!k.transfers.empty() && k.input_count + 256 <= kInputFrames) {
        Transfer &t = k.transfers.front();
        if (!t.bytes) {
            // Empty DMA is still a FIFO completion, not a fabricated frame
            // loaded from the first two bytes of an unowned source buffer.
            const int channel = t.channel;
            k.transfers.pop_front();
            if (channel >= 0) kernel::schedule(kernel::now() + 32, kernel::Job{kernel::kJobDmaDone, static_cast<std::uint32_t>(channel)});
            continue;
        }
        const std::uint32_t chunk = std::min<std::uint32_t>(t.bytes, 1024);
        const std::uint32_t frames = chunk / 4;
        const std::uint8_t *src = ram_ptr(t.madr);
        // A block that runs over the end of the IOP's memory (only a bad address does that): read round to the start, as the
        // mirrored memory would, instead of up to 1 KiB past the array (its padding is 16 bytes).
        std::uint8_t wrapped[1024];
        if ((phys(t.madr) & (iop::kRamSize - 1)) + chunk > iop::kRamSize) {
            bad_span("ADMA sound input", t.madr, chunk, "read round to the start");
            const auto first = iop::kRamSize - (phys(t.madr) & (iop::kRamSize - 1));
            std::memcpy(wrapped, src, first);
            std::memcpy(wrapped + first, ram_ptr(0), chunk - first);
            src = wrapped;
        }
        static const char *const trace_pieces = std::getenv("PS2_TRACE_ADMA");  // "2": every piece the chip takes in, with the time (see dma())
        if (trace_pieces && trace_pieces[0] == '2')
            std::fprintf(stderr, "[adma-piece] %.5f s core %d reads 0x%06X (%u bytes), %u bytes of the block left, %u frames waiting\n",
                         static_cast<double>(kernel::now()) / 36864000.0, core, t.madr, chunk, t.bytes, k.input_count);
        // PS2_DUMP_ADMA=file (porting work): the sound exactly as the chip takes it in, piece by piece, at the moment it takes it
        static const char *const dump_adma = std::getenv("PS2_DUMP_ADMA");
        if (dump_adma) {
            if (std::FILE *f = std::fopen(dump_adma, "ab")) {
                std::fwrite(src, 1, chunk, f);
                std::fclose(f);
            }
        }
        for (unsigned copied = 0; copied < frames;) {
            const unsigned slot = (k.input_read + k.input_count + copied) % kInputFrames;
            const unsigned count = std::min<unsigned>(frames - copied, kInputFrames - slot);
            const auto *left = src + copied * 2;
            const auto *right = src + chunk / 2 + copied * 2;
            audio::native_pcm::interleave(left, right, count, k.input + slot);
            // Compatibility-visible planar rings receive the same owned span,
            // before input_count or DMA completion makes it available to use.
            std::memcpy(g_ram.data() + kInputBase[core] + slot, left, count * 2);
            std::memcpy(g_ram.data() + kInputBase[core] + 0x200 + slot, right, count * 2);
            copied += count;
        }
        k.input_count += frames;
        audio_clock::accepted(core,frames,k.input_count,kernel::now());
        t.madr += chunk;
        t.bytes -= chunk;
        // The channel's address register moves on with each piece the chip takes in, as on the console, where the chip asks for the
        // next piece each time 256 samples of its input buffer have played. Drivers read it to see how far a looping stream has got
        // (libsd's BlockTransStatus); GTA Vice City's sound driver times the chip with it at start-up (issue 100). Only the
        // newest transfer shows there: an older one still queued ahead of it is not what the register holds.
        if (t.channel >= 0 && k.transfers.size() == 1) hw::dma_progress(static_cast<unsigned>(t.channel), t.madr);
        if (!t.bytes) {
            const int channel = t.channel;
            k.transfers.pop_front();
            if (channel >= 0) kernel::schedule(kernel::now() + 32, kernel::Job{kernel::kJobDmaDone, static_cast<std::uint32_t>(channel)});
        }
    }
}

void render_input(int core, const Routing &route, std::int32_t *dry, std::int32_t *wet,
                  std::int16_t &raw_l, std::int16_t &raw_r, const std::int32_t *stream = nullptr) {
    Core &k = g_cores[core];
    if (!k.input_count && !stream) return;
    std::int32_t left = stream ? stream[0] : 0, right = stream ? stream[1] : 0;
    if (k.input_count) {
        const unsigned slot = k.input_read;
        check_irq(kInputBase[core] + slot, 1);
        left += k.input[slot][0];
        right += k.input[slot][1];
        k.input_read = (k.input_read + 1) % kInputFrames;
        --k.input_count;
    }
    // The retail CRI bus saturates its 32-bit stream sum symmetrically before
    // it sends PCM16 to BVol. Apply the same bounds when adding native cues.
    raw_l = static_cast<std::int16_t>(stream ? std::clamp(left, -32767, 32767) : left);
    raw_r = static_cast<std::int16_t>(stream ? std::clamp(right, -32767, 32767) : right);
    const std::int32_t l = raw_l * static_cast<std::int16_t>(k.bvol[0]) >> 15;
    const std::int32_t r = raw_r * static_cast<std::int16_t>(k.bvol[1]) >> 15;
    dry[0] += l;
    dry[1] += r;
    if (route.input_wet[0]) wet[0] += l;
    if (route.input_wet[1]) wet[1] += r;
}

// The PCM produced by the guest driver already arrives in the ADMA ring.
// Execute its input gain and dry/wet accumulation four stereo frames at once,
// not a second decoder/sink. SSE2 is baseline on the x64 production target;
// other targets, short tails and interrupt-bearing spans keep render_input.
void render_inputs(int core, const Routing &route, std::int32_t (*dry)[2], std::int32_t (*wet)[2],
                   std::int16_t *raw_l, std::int16_t *raw_r, const std::int32_t (*stream)[2] = nullptr) {
    std::int16_t unused[2];
    if (stream) {
        for (unsigned n = 0; n < kBatch; ++n)
            render_input(core, route, dry[n], wet[n], unused[0], unused[1], stream[n]);
        return;
    }
    Core &k = g_cores[core];
    const unsigned frames = std::min(kBatch, k.input_count);
    if (!frames) return;
    unsigned n = 0;
#if defined(AT1_SPU2_INPUT_SSE2)
    const auto left = static_cast<std::int16_t>(k.bvol[0]), right = static_cast<std::int16_t>(k.bvol[1]);
    const __m128i gains = _mm_setr_epi16(left, right, left, right, left, right, left, right);
    while (n + 4 <= frames && k.input_read + 4 <= kInputFrames) {
        const unsigned slot = k.input_read;
        // check_irq observes BOTH cores. Never move an interrupt ahead of its
        // original per-sample boundary (or read later frames before it): leave
        // the whole remaining span to the original scalar consumer instead.
        bool can_irq = false;
        for (const Core &irq_core : g_cores)
            if ((irq_core.attr & 0x40u) && !irq_core.irq &&
                ((irq_core.irqa - (kInputBase[core] + slot)) & kRamMask) < 4)
                can_irq = true;
        if (can_irq) break;
        const __m128i pcm = _mm_loadu_si128(reinterpret_cast<const __m128i *>(k.input[slot]));
        const __m128i low = _mm_mullo_epi16(pcm, gains), high = _mm_mulhi_epi16(pcm, gains);
        // Reconstruct SIGNED s32 products before the arithmetic shift. Do not
        // use mulhi alone, round, or pack/saturate: -32768 * -32768 >> 15 is
        // +32768 and must retain that headroom until the existing mix clamps.
        const __m128i scaled[2] = {_mm_srai_epi32(_mm_unpacklo_epi16(low, high), 15),
                                   _mm_srai_epi32(_mm_unpackhi_epi16(low, high), 15)};
        for (unsigned pair = 0; pair < 2; ++pair) {
            auto *dst = reinterpret_cast<__m128i *>(dry[n + pair * 2]);
            _mm_storeu_si128(dst, _mm_add_epi32(_mm_loadu_si128(dst), scaled[pair]));
            if (route.input_wet[0] || route.input_wet[1]) {
                const __m128i mask = _mm_setr_epi32(route.input_wet[0] ? -1 : 0, route.input_wet[1] ? -1 : 0,
                                                   route.input_wet[0] ? -1 : 0, route.input_wet[1] ? -1 : 0);
                auto *echo = reinterpret_cast<__m128i *>(wet[n + pair * 2]);
                _mm_storeu_si128(echo, _mm_add_epi32(_mm_loadu_si128(echo), _mm_and_si128(scaled[pair], mask)));
            }
        }
        for (unsigned i = 0; i < 4; ++i) {
            if (raw_l) raw_l[n + i] = k.input[slot + i][0];
            if (raw_r) raw_r[n + i] = k.input[slot + i][1];
        }
        k.input_read = (slot + 4) % kInputFrames;
        k.input_count -= 4;
        n += 4;
    }
#endif
    for (; n < frames; ++n)
        render_input(core, route, dry[n], wet[n], raw_l ? raw_l[n] : unused[0], raw_r ? raw_r[n] : unused[1]);
}

std::int32_t master(std::uint16_t reg) { return reg & 0x8000u ? 0x7FFF : static_cast<std::int16_t>(reg << 1); }

// The reverb. The chip's reverb is the one of the first PlayStation's sound chip, written about in the public PlayStation hardware
// documentation (nocash's psx-spx, "SPU Reverb"): a short ring of memory (from ESA to the end given by EEA), two same-side and two
// cross-side reflections with a damping filter, four early echoes (combs) and two all-pass filters, once for the left and once for the
// right side. This version runs one step for every two output samples (24000 steps a second; the register values of the game are
// those of the first chip, counted in 16-bit words) and reads the sum of everything sent to it (the wet side of the mixer). Where
// each register sits (the 22 addresses from 0x2E4, the 10 volumes in the master block from 0x10) is read from what libsd writes:
// the values of its "Studio Large" preset (dAPF1 0x38C = 0xE3 * 4, volumes 6F60 4FA8 BCE0 4510 BEF0 A680 5680 52C0 8000 8000, which sit
// in the master block at 0x14 to 0x26 of each core; 0x10 and 0x12 are two more words nobody here uses).
// The master block from 0x10 on is kept in the unused end of the core's register array (0x3E0 on), so a saved state needs nothing new
// (a state saved before this existed has no volumes in it: its reverb stays silent until the game sets the reverb again).
enum { kRevAddress = 0x2E4, kRevVolume = 0x3E4 };
constexpr std::array<std::uint16_t, 22> studio_taps{
    0xe3, 0xa9, 0xdfb, 0xb58, 0xd09, 0xa3c, 0xbd9, 0x973, 0xb59, 0x8da, 0x8d9,
    0x5e9, 0x7ec, 0x4b0, 0x6ef, 0x3d2, 0x5ea, 0x31d, 0x31c, 0x238, 0x154, 0xaa};
constexpr std::array<std::uint16_t, 10> studio_coefficients{
    0x6f60, 0x4fa8, 0xbce0, 0x4510, 0xbef0, 0xa680, 0x5680, 0x52c0, 0x8000, 0x8000};
enum { kApf1Size, kApf2Size, kSameLDst, kSameRDst, kComb1L, kComb1R, kComb2L, kComb2R, kSameLSrc, kSameRSrc, kDiffLDst, kDiffRDst, kComb3L, kComb3R,
       kComb4L, kComb4R, kDiffLSrc, kDiffRSrc, kApf1LDst, kApf1RDst, kApf2LDst, kApf2RDst };
enum { kVolIir, kVolComb1, kVolComb2, kVolComb3, kVolComb4, kVolWall, kVolApf1, kVolApf2, kVolInL, kVolInR };

constexpr unsigned studio_words = 0x37f0;
constexpr std::array<std::uint16_t, 22> off_taps{
    0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
constexpr std::array<std::uint16_t, 10> off_coefficients{};

std::uint32_t effect_end(const Core &core) {
    return ((std::uint32_t(core.regs[0x33c >> 1]) << 16) | 0xffffu) & kRamMask;
}

void set_effect_address(Core &core, unsigned reg, std::uint32_t value) {
    core.regs[reg >> 1] = static_cast<std::uint16_t>(value >> 16);
    core.regs[(reg + 2) >> 1] = static_cast<std::uint16_t>(value);
}

void set_reverb_preset(Core &core, bool studio_large) {
    core.reverb_addressing.reset();
    const auto &taps = studio_large ? studio_taps : off_taps;
    const auto &coefficients = studio_large ? studio_coefficients : off_coefficients;
    for (unsigned tap = 0; tap < taps.size(); ++tap)
        set_effect_address(core, kRevAddress + tap * 4, taps[tap] * 4u);
    std::ranges::copy(coefficients, core.regs + (kRevVolume >> 1));
    const auto size = studio_large ? studio_words : 8u;
    set_effect_address(core, 0x2e0, effect_end(core) + 1 - size);
}

void clear_studio_work(const Core &core) {
    std::fill_n(g_ram.begin() + effect_end(core) + 1 - studio_words, studio_words, 0);
}

std::int32_t mul15(std::int32_t sample, std::uint16_t volume) { return scale15(sample, static_cast<std::int16_t>(volume)); }

// Only ESA, EEA and the tap address registers define this mapping. Neither
// input samples, the 24 kHz clock nor a coefficient write changes it.
const ReverbAddressing &reverb_addressing(Core &k) {
    if (k.reverb_addressing) return *k.reverb_addressing;
    auto &room = k.reverb_addressing.emplace();
    const auto reg32 = [&k](std::uint32_t off) { return static_cast<std::uint32_t>(k.regs[off >> 1]) << 16 | k.regs[(off + 2) >> 1]; };
    room.start = reg32(0x2E0) & kRamMask;
    const auto end = effect_end(k);
    room.size = end >= room.start ? end - room.start + 1u : 0u;
    if (room.size < 64) return room;
    const auto relative = [size = room.size](std::uint32_t offset) { return offset < size ? offset : offset % size; };
    for (unsigned i = 0; i < room.address.size(); ++i) {
        const auto raw = reg32(kRevAddress + i * 4);
        room.address[i] = relative(raw);
        if (i >= kApf1LDst) {
            // Preserve 32-bit authored address wrap before projection into the ring.
            const auto back = room.address[i < kApf2LDst ? kApf1Size : kApf2Size];
            room.delayed[i - kApf1LDst] = relative(raw + (room.size - back));
        }
    }
    return room;
}

// The 'out' of 32 samples for the 32 samples of the wet side 'in'. step_base counts the reverb steps from the start of the run.
void run_reverb(Core &k, std::uint64_t step_base, const std::int32_t (*in)[2], std::int32_t (*out)[2], std::int32_t (&last)[2]) {
    const auto &[start, size, address, delayed] = reverb_addressing(k);
    if (size < 64) {
        for (unsigned n = 0; n < kBatch; ++n) out[n][0] = out[n][1] = 0;
        return;
    }
    const std::uint16_t *vol = &k.regs[kRevVolume >> 1];
    auto at = static_cast<std::uint32_t>(step_base % size);
    for (unsigned t = 0; t < kBatch / 2; ++t) {
        const auto cell = [&](std::uint32_t offset) -> std::uint16_t & {
            const auto pos = at + offset;
            return g_ram[start + (pos < size ? pos : pos - size)];
        };
        const std::int32_t in_l = mul15((in[t * 2][0] + in[t * 2 + 1][0]) / 2, vol[kVolInL]), in_r = mul15((in[t * 2][1] + in[t * 2 + 1][1]) / 2, vol[kVolInR]);
        const auto reflect = [&](std::int32_t input, std::uint32_t source, std::uint32_t target) {
            const std::int32_t before = static_cast<std::int16_t>(cell(target ? target - 1 : size - 1));
            const std::int32_t sum = input + mul15(static_cast<std::int16_t>(cell(source)), vol[kVolWall]) - before;
            cell(target) = static_cast<std::uint16_t>(clamp16(mul15(sum, vol[kVolIir]) + before));
        };
        reflect(in_l, address[kSameLSrc], address[kSameLDst]);
        reflect(in_r, address[kSameRSrc], address[kSameRDst]);
        reflect(in_l, address[kDiffRSrc], address[kDiffLDst]);
        reflect(in_r, address[kDiffLSrc], address[kDiffRDst]);
        const auto side = [&](unsigned c1, unsigned c2, unsigned c3, unsigned c4, unsigned apf1, unsigned apf2) {
            std::int32_t o = mul15(static_cast<std::int16_t>(cell(address[c1])), vol[kVolComb1]) + mul15(static_cast<std::int16_t>(cell(address[c2])), vol[kVolComb2]) +
                             mul15(static_cast<std::int16_t>(cell(address[c3])), vol[kVolComb3]) + mul15(static_cast<std::int16_t>(cell(address[c4])), vol[kVolComb4]);
            o = clamp16(o);
            const std::int32_t d1 = static_cast<std::int16_t>(cell(delayed[apf1 - kApf1LDst]));
            o = clamp16(o - mul15(d1, vol[kVolApf1]));
            cell(address[apf1]) = static_cast<std::uint16_t>(o);
            o = clamp16(mul15(o, vol[kVolApf1]) + d1);
            const std::int32_t d2 = static_cast<std::int16_t>(cell(delayed[apf2 - kApf1LDst]));
            o = clamp16(o - mul15(d2, vol[kVolApf2]));
            cell(address[apf2]) = static_cast<std::uint16_t>(o);
            return clamp16(mul15(o, vol[kVolApf2]) + d2);
        };
        const std::int32_t left = side(kComb1L, kComb2L, kComb3L, kComb4L, kApf1LDst, kApf2LDst);
        const std::int32_t right = side(kComb1R, kComb2R, kComb3R, kComb4R, kApf1RDst, kApf2RDst);
        // two output samples for one step: halfway from the last step's result, then the new one
        out[t * 2][0] = (last[0] + left) / 2;
        out[t * 2][1] = (last[1] + right) / 2;
        out[t * 2 + 1][0] = left;
        out[t * 2 + 1][1] = right;
        last[0] = left;
        last[1] = right;
        if (++at == size) at = 0;
    }
}

// Each core streams every sample into fixed rings in SPU RAM, per core c at c*0x800: input L/R (core 1's input is core 0's
// output), voice 1, voice 3; at 0x1000+c*0x800: dry L/R, wet L/R. Those writes trip IRQA, and some games (Burnout 3:
// IRQA 0x400) use that as their audio clock. One range check per ring per batch keeps it cheap.
void write_rings(int core, const std::int16_t (*rings)[kBatch]) {
    const auto pos = static_cast<std::uint32_t>(g_next_tick / (kBatch * kCyclesPerSample) % (kRingWords / kBatch) * kBatch);
    for (std::uint32_t r = 0; r < 8; ++r) {
        const std::uint32_t at = (r < 4 ? 0u : 0x1000u) + core * 0x800u + (r & 3u) * kRingWords + pos;
        for (unsigned n = 0; n < kBatch; ++n) g_ram[at + n] = static_cast<std::uint16_t>(rings[r][n]);
        check_irq(at, kBatch);
    }
}

void tick() {
    const cost::Timer time_it(cost::kSpuTick);
    const bool capture_audio=audio_clock::enabled();
    const auto input_before=capture_audio?std::array<std::uint64_t,2>{g_cores[0].input_count,g_cores[1].input_count}:std::array<std::uint64_t,2>{};
    std::int16_t out[kBatch * 2];
    std::int32_t sum[2][kBatch][2] = {}, wet[2][kBatch][2] = {}, echo[2][kBatch][2] = {};
    std::int16_t rings[2][8][kBatch] = {};
    std::int32_t stream[kBatch][2]{};
    const bool stream_present = g_native_stream_input && g_native_stream_input(stream, kBatch);
    if (g_native_sequence_input)
        g_native_sequence_input(g_next_tick, {{sum[0], sum[1]}, {wet[0], wet[1]}}, kBatch);
    static const bool count = std::getenv("PS2_SPU2_COUNT") != nullptr;
    static std::uint64_t ticks = 0, active = 0, phases[5] = {};
    for (int c = 0; c < 2; ++c) {
        Core &core = g_cores[c];
        const Routing route = routing(core);
        std::int16_t noise[kBatch];
        const std::uint32_t non = core.regs[0x184 >> 1] | static_cast<std::uint32_t>(core.regs[0x186 >> 1] & 0xFFu) << 16;
        run_noise(core, (non & core.active_voices) ? noise : nullptr);
        for (auto voices = core.active_voices; voices; voices &= voices - 1) {
            const auto i = std::countr_zero(voices);
            Voice &v = core.voices[i];
            if (count) {
                ++active;
                ++phases[v.phase];
            }
            render_voice(v, static_cast<unsigned>(i), route, sum[c], wet[c], i == 1 ? rings[c][2] : i == 3 ? rings[c][3] : nullptr,
                         (non >> i) & 1u ? noise : nullptr);
            if (v.phase == kOff) core.active_voices &= ~(1u << i);
        }
        for (unsigned n = 0; n < kBatch; ++n) {
            rings[c][4][n] = clamp16(sum[c][n][0]);
            rings[c][5][n] = clamp16(sum[c][n][1]);
        }
        render_inputs(c, route, sum[c], wet[c], c ? nullptr : rings[0][0], c ? nullptr : rings[0][1],
                      c && stream_present ? stream : nullptr);
        if (route.reverb) {
            run_reverb(g_cores[c], g_next_tick / (2 * kCyclesPerSample), wet[c], echo[c], g_reverb_history[c]);
            for (unsigned n = 0; n < kBatch; ++n) {
                rings[c][6][n] = clamp16(wet[c][n][0]);
                rings[c][7][n] = clamp16(wet[c][n][1]);
                sum[c][n][0] += scale15(echo[c][n][0], master(g_cores[c].evol[0]));
                sum[c][n][1] += scale15(echo[c][n][1], master(g_cores[c].evol[1]));
            }
        }
    }
    for (unsigned n = 0; n < kBatch; ++n) {
        audio::native_pcm::StereoMixer mix;
        for (int c = 0; c < 2; ++c) {
            const auto source = mix.add(sum[c][n][0], sum[c][n][1],
                                        master(g_cores[c].mvol[0]), master(g_cores[c].mvol[1]));
            if (!c) {
                const auto ring = source.pcm16();
                rings[1][0][n] = ring[0];
                rings[1][1][n] = ring[1];
            }
        }
        const auto pcm = mix.pcm16();
        out[n * 2] = pcm[0];
        out[n * 2 + 1] = pcm[1];
    }
    write_rings(0, rings[0]);
    write_rings(1, rings[1]);
    if (count && ++ticks % 15000 == 0)
        std::fprintf(stderr, "[spu2] %.1f voices per batch (attack %.1f decay %.1f sustain %.1f release %.1f)\n", static_cast<double>(active) / ticks,
                     static_cast<double>(phases[1]) / ticks, static_cast<double>(phases[2]) / ticks, static_cast<double>(phases[3]) / ticks, static_cast<double>(phases[4]) / ticks);
    if (!g_first_tick) g_first_tick = kernel::now();
    g_last_tick = kernel::now();
    g_chip_wav.write(out, kBatch);
    g_out_wav.write(out, kBatch);
    if (g_sink) g_sink(out, kBatch);
    if(capture_audio)audio_clock::output(g_next_tick,kBatch,
        {input_before[0]-g_cores[0].input_count,input_before[1]-g_cores[1].input_count},
        {g_cores[0].input_count,g_cores[1].input_count},bool(g_sink));
    feed_input(0);
    feed_input(1);
    g_next_tick += kBatch * kCyclesPerSample;
    kernel::schedule(g_next_tick, kernel::Job{kernel::kJobSpuTick});
}

void keep_ticking() {
    if (g_tick_pending) return;
    g_tick_pending = true;
    g_next_tick = kernel::now() + kBatch * kCyclesPerSample;
    kernel::schedule(g_next_tick, kernel::Job{kernel::kJobSpuTick});
}

std::uint32_t set_hi(std::uint32_t address, std::uint32_t v) { return ((v & 0xFu) << 16) | (address & 0xFFFFu); }
std::uint32_t set_lo(std::uint32_t address, std::uint32_t v) { return (address & 0xF0000u) | (v & 0xFFFFu); }

std::uint32_t read_voice(Core &k, std::uint32_t off) {
    if (off < 0x180u) {
        const Voice &v = k.voices[off >> 4];
        switch (off & 0xFu) {
        case 0x0: return v.voll;
        case 0x2: return v.volr;
        case 0x4: return v.pitch;
        case 0x6: return v.adsr1;
        case 0x8: return v.adsr2;
        case 0xA: return static_cast<std::uint32_t>(v.env.level);
        case 0xC: return static_cast<std::uint32_t>(v.vol[0].level);
        default: return static_cast<std::uint32_t>(v.vol[1].level);
        }
    }
    const Voice &v = k.voices[(off - 0x1C0u) / 12];
    const std::uint32_t nax = (v.block[0] + 1 + (v.position >> 14)) & kRamMask;
    switch ((off - 0x1C0u) % 12) {
    case 0: return v.ssa >> 16;
    case 2: return v.ssa & 0xFFFFu;
    case 4: return v.lsax >> 16;
    case 6: return v.lsax & 0xFFFFu;
    case 8: return nax >> 16;
    default: return nax & 0xFFFFu;
    }
}

// PS2_TRACE_SPU2 also reports the first few voice volumes written in sweep mode (bit 15), which fades a voice instead of setting it
bool trace_sweep(std::uint32_t value) {
    static const bool trace = std::getenv("PS2_TRACE_SPU2") != nullptr;
    static int reported = 0;
    return trace && (value & 0x8000u) && reported++ < 40;
}

void write_voice(Core &k, std::uint32_t off, std::uint32_t value) {
    if (off < 0x180u) {
        Voice &v = k.voices[off >> 4];
        switch (off & 0xFu) {
        case 0x0:
            if (trace_sweep(value)) std::fprintf(stderr, "[spu2] voice volume sweep L 0x%04X (voice %u)\n", value, off >> 4);
            v.voll = static_cast<std::uint16_t>(value);
            if (!(value & 0x8000u)) v.vol[0].level = static_cast<std::int16_t>(value << 1);
            break;
        case 0x2:
            if (trace_sweep(value)) std::fprintf(stderr, "[spu2] voice volume sweep R 0x%04X (voice %u)\n", value, off >> 4);
            v.volr = static_cast<std::uint16_t>(value);
            if (!(value & 0x8000u)) v.vol[1].level = static_cast<std::int16_t>(value << 1);
            break;
        case 0x4: v.pitch = static_cast<std::uint16_t>(value); break;
        case 0x6: v.adsr1 = static_cast<std::uint16_t>(value); break;
        case 0x8: v.adsr2 = static_cast<std::uint16_t>(value); break;
        case 0xA: v.env.level = static_cast<std::int16_t>(value); break;
        default: break;
        }
        return;
    }
    Voice &v = k.voices[(off - 0x1C0u) / 12];
    switch ((off - 0x1C0u) % 12) {
    case 0: v.ssa = set_hi(v.ssa, value); break;
    case 2: v.ssa = set_lo(v.ssa, value); break;
    case 4: v.lsax = set_hi(v.lsax, value); v.lsax_written = true; break;
    case 6: v.lsax = set_lo(v.lsax, value); v.lsax_written = true; break;
    case 8: v.next = set_hi(v.next, value); break;
    default: v.next = set_lo(v.next, value); break;
    }
}

// PS2_TRACE_KON: key on/off events and the reads that see a voice's state before its key on took effect
bool trace_kon() {
    static const bool on = std::getenv("PS2_TRACE_KON") != nullptr;
    return on;
}
double trace_time() { return g_first_tick ? static_cast<double>(kernel::now() - g_first_tick) / 36864000.0 : 0.0; }

// Key-on publishes fresh ENDX, ENVX and NAX immediately, before a driver can
// inspect or reuse the voice. The old batch-delayed path is no longer supported.
void key(Core &k, std::uint32_t mask, bool on) {
    for (int i = 0; i < 24; ++i) {
        if (!(mask & (1u << i))) continue;
        Voice &v = k.voices[i];
        if (trace_kon())
            std::fprintf(stderr, "[kon] %.4f s core %d voice %d %s (pending %d phase %d env %d end %d ssa 0x%05X)\n", trace_time(), static_cast<int>(&k - g_cores), i,
                         on ? "on" : "off", v.key_on ? 1 : 0, static_cast<int>(v.phase), v.env.level, v.end ? 1 : 0, v.ssa);
        if (on) {
            v.key_on = true;
            key_on(v);
        } else if (v.key_on) v.key_on = false;
        else if (v.phase != kOff) v.phase = kRelease;
        if (v.phase != kOff) k.active_voices |= 1u << i;
        else k.active_voices &= ~(1u << i);
    }
}

std::uint32_t read_core(int core, std::uint32_t off) {
    Core &k = g_cores[core];
    if (trace_kon() && off < 0x180u && (off & 0xFu) == 0xA && k.voices[off >> 4].key_on)
        std::fprintf(stderr, "[kon] %.4f s core %d voice %u: ENVX read (%d) while its key on waits\n", trace_time(), core, off >> 4, k.voices[off >> 4].env.level);
    if (off < 0x180u || (off >= 0x1C0u && off < 0x2E0u)) return read_voice(k, off);
    switch (off) {
    case 0x19A: return k.attr;
    case 0x19C: return k.irqa >> 16;
    case 0x19E: return k.irqa & 0xFFFFu;
    case 0x1A8: return k.tsa >> 16;
    case 0x1AA: return k.tsa & 0xFFFFu;
    case 0x1B0: return k.admas;
    case 0x340:
    case 0x342: {
        std::uint32_t endx = 0;
        for (int i = 0; i < 24; ++i)
            if (k.voices[i].end) endx |= 1u << i;
        if (trace_kon())
            for (int i = 0; i < 24; ++i)
                if (k.voices[i].key_on && k.voices[i].end)
                    std::fprintf(stderr, "[kon] %.4f s core %d voice %d: ENDX read says ended while its key on waits\n", trace_time(), core, i);
        return off == 0x340 ? endx & 0xFFFFu : endx >> 16;
    }
    case 0x344:
        // right after the core is enabled the ready bit stays clear for a few reads; the sound driver waits for it (follows upstream fe2a4ef)
        if (k.statx_settling) {
            --k.statx_settling;
            return 0;
        }
        return 0x80u;
    default: return k.regs[off >> 1];
    }
}

void write_core(int core, std::uint32_t off, std::uint32_t value) {
    Core &k = g_cores[core];
    static const bool trace = std::getenv("PS2_TRACE_SPU2") != nullptr;
    if (trace && off >= 0x180u && !(off >= 0x1C0u && off < 0x2E0u) && off != 0x1AC)
        std::fprintf(stderr, "[spu2] %.3f s core %d reg 0x%03X = 0x%04X\n", g_first_tick ? static_cast<double>(kernel::now() - g_first_tick) / 36864000.0 : 0.0, core, off,
                     value);
    if (off < 0x180u || (off >= 0x1C0u && off < 0x2E0u)) {
        write_voice(k, off, value);
        return;
    }
    if (off >= 0x2e0 && off <= 0x33c && k.regs[off >> 1] != value)
        k.reverb_addressing.reset();
    k.regs[off >> 1] = static_cast<std::uint16_t>(value);
    switch (off) {
    case 0x19A:
        if ((value & 0x8000u) && !(k.attr & 0x8000u)) k.statx_settling = 16;
        k.attr = static_cast<std::uint16_t>(value);
        if (!(value & 0x40u)) k.irq = false;
        break;
    case 0x19C: k.irqa = set_hi(k.irqa, value); break;
    case 0x19E: k.irqa = set_lo(k.irqa, value); break;
    case 0x1A0: key(k, value, true); break;
    case 0x1A2: key(k, value << 16, true); break;
    case 0x1A4: key(k, value, false); break;
    case 0x1A6: key(k, value << 16, false); break;
    case 0x1A8: k.tsa = set_hi(k.tsa, value); break;
    case 0x1AA: k.tsa = set_lo(k.tsa, value); break;
    case 0x1AC:
        check_irq(k.tsa, 1);
        g_ram[k.tsa] = static_cast<std::uint16_t>(value);
        k.tsa = (k.tsa + 1) & kRamMask;
        break;
    case 0x1B0:
        k.admas = static_cast<std::uint16_t>(value);
        if (!value) {k.input_count = k.input_read = 0;audio_clock::rebase(core,0,kernel::now());}
        break;
    case 0x340:
        for (int i = 0; i < 16; ++i) k.voices[i].end = false;
        break;
    case 0x342:
        for (int i = 16; i < 24; ++i) k.voices[i].end = false;
        break;
    default: break;
    }
}

std::uint16_t *master_reg(int core, std::uint32_t off) {
    Core &k = g_cores[core];
    switch (off) {
    case 0x0: return &k.mvol[0];
    case 0x2: return &k.mvol[1];
    case 0x4: return &k.evol[0];
    case 0x6: return &k.evol[1];
    case 0x8: return &k.avol[0];
    case 0xA: return &k.avol[1];
    case 0xC: return &k.bvol[0];
    case 0xE: return &k.bvol[1];
    case 0x10: case 0x12: case 0x14: case 0x16: case 0x18: case 0x1A: case 0x1C: case 0x1E: case 0x20: case 0x22: case 0x24: case 0x26:
        return &k.regs[(0x3E0 >> 1) + (off - 0x10) / 2];
    default: return nullptr;
    }
}

std::uint32_t read_global(std::uint32_t off) {
    switch (off) {
    case 0x7C0: return g_spdif_out;
    case 0x7C2: return (g_cores[0].irq ? 4u : 0u) | (g_cores[1].irq ? 8u : 0u);
    case 0x7C6: return g_spdif_mode;
    case 0x7C8: return g_spdif_media;
    default: return 0;
    }
}

void write_global(std::uint32_t off, std::uint32_t value) {
    switch (off) {
    case 0x7C0: g_spdif_out = static_cast<std::uint16_t>(value); break;
    case 0x7C6: g_spdif_mode = static_cast<std::uint16_t>(value); break;
    case 0x7C8: g_spdif_media = static_cast<std::uint16_t>(value); break;
    default: break;
    }
}

}

void reset() {
    output_discontinuity();
    audio_clock::discontinuity();
    kernel::register_job(kernel::kJobSpuTick, [](const kernel::Job &) { tick(); });
    std::fill(g_ram.begin(), g_ram.end(), 0);
    for (Core &k : g_cores) k = Core{};
    std::memset(g_block_end, 0, sizeof g_block_end);
    std::memset(g_history, 0, sizeof g_history);
    std::memset(g_reverb_history, 0, sizeof g_reverb_history);
    g_cinematic_reverb = {};
    g_spdif_out = g_spdif_mode = g_spdif_media = 0;
    g_next_tick = 0;
    g_tick_pending = false;
    g_first_tick = g_last_tick = 0;
    const std::string chip = os::env("PS2_DUMP_AUDIO"), out = os::env("PS2_AUDIO_DUMP");
    if (!chip.empty() && g_chip_wav.open(chip)) std::fprintf(stderr, "[spu2] writing the sound chip's output to %s\n", chip.c_str());
    // the sink is set before the machine resets (host/window.cpp opens the sound device first)
    if (!out.empty() && out != chip && !g_sink && g_out_wav.open(out)) std::fprintf(stderr, "[spu2] writing the sound to %s (no sound device)\n", out.c_str());
}

void restart_ticks() { g_tick_pending = false; }

std::uint16_t *ram() { return g_ram.data(); }

std::uint32_t read(std::uint32_t a, unsigned size) {
    keep_ticking();
    const std::uint32_t off = a & 0x7FEu;
    std::uint32_t value = 0;
    if (off < 0x760u) value = read_core((off & 0x400u) ? 1 : 0, off & 0x3FEu);
    else if (off < 0x7B0u) {
        if (const std::uint16_t *reg = master_reg((off - 0x760u) / 0x28, (off - 0x760u) % 0x28)) value = *reg;
    } else value = read_global(off);
    if (size == 4) value |= read(a + 2, 2) << 16;
    return value;
}

void write(std::uint32_t a, std::uint32_t v, unsigned size) {
    keep_ticking();
    if (size == 4) {
        write(a, v & 0xFFFFu, 2);
        write(a + 2, v >> 16, 2);
        return;
    }
    const std::uint32_t off = a & 0x7FEu;
    v &= 0xFFFFu;
    if (off < 0x760u) write_core((off & 0x400u) ? 1 : 0, off & 0x3FEu, v);
    else if (off < 0x7B0u) {
        if (std::uint16_t *reg = master_reg((off - 0x760u) / 0x28, (off - 0x760u) % 0x28)) *reg = static_cast<std::uint16_t>(v);
        static const bool trace = std::getenv("PS2_TRACE_SPU2") != nullptr;
        if (trace)
            std::fprintf(stderr, "[spu2] %.3f s core %u master reg 0x%02X = 0x%04X\n", g_first_tick ? static_cast<double>(kernel::now() - g_first_tick) / 36864000.0 : 0.0,
                         (off - 0x760u) / 0x28, (off - 0x760u) % 0x28, v);
    } else write_global(off, v);
}

namespace {

// A stream starts into an empty input buffer (the first block, or the first after the game turned ADMA off, which empties it). On the
// console the input buffer is a ring of 512 samples that the chip reads at the same position as it writes its output rings, and it asks
// for the next piece each time it has played half of it, so a piece only ever goes into the half that is not playing. The first piece
// therefore plays from the next half boundary on, and every later one comes in exactly as a half ends, in step with the output rings.
// Here the buffer is a queue: start it at the ring position the next batch plays, with silence up to that boundary. A driver that times
// the chip with the stream (GTA Vice City's sound driver at start-up, issue 100) sees the pieces come at the moments it expects.
static_assert(kInputFrames == kRingWords, "the input buffer runs in step with the output rings");
void align_input(Core &k) {
    const auto pos = static_cast<unsigned>(g_next_tick / (kBatch * kCyclesPerSample) % (kRingWords / kBatch) * kBatch);
    const unsigned silence = kInputFrames / 2 - pos % (kInputFrames / 2);
    k.input_read = pos;
    for (unsigned i = 0; i < silence; ++i) k.input[(pos + i) % kInputFrames][0] = k.input[(pos + i) % kInputFrames][1] = 0;
    k.input_count = silence;
}

}

void dma(int core, std::uint32_t madr, std::uint32_t words, bool to_spu, int channel) {
    keep_ticking();
    Core &k = g_cores[core];
    if (to_spu && (k.admas & (1u << core))) {
        static const bool trace_adma = std::getenv("PS2_TRACE_ADMA") != nullptr;  // porting work: when each ADMA block starts, and the blocks
        if (trace_adma) std::fprintf(stderr, "[adma] core %d dma of %u bytes from 0x%06X at %.4f s, %u frames already waiting, %zu transfers queued\n", core, words * 4, madr,
                                                        g_first_tick ? static_cast<double>(kernel::now() - g_first_tick) / 36864000.0 : 0.0, k.input_count, k.transfers.size());
        if (words && !k.input_count && k.transfers.empty()) {align_input(k);audio_clock::rebase(core,k.input_count,kernel::now());}
        k.transfers.push_back(Transfer{madr, words * 4, channel});
        feed_input(core);
        return;
    }
    const std::uint64_t halfwords = std::uint64_t(words) * 2;
    if (to_spu) check_irq(k.tsa, static_cast<std::uint32_t>(std::min<std::uint64_t>(halfwords, kRamWords)));
    // Sample-bank DMA is a transfer between two owned RAM spans. Publish whole
    // contiguous pieces natively, splitting at BOTH mirror boundaries instead
    // of resolving a hardware address for each halfword. Byte-granular splits
    // also handle an odd IOP address at the final byte without reading padding.
    std::uint64_t remaining = halfwords * 2;
    std::uint32_t spu_offset = (k.tsa & kRamMask) * 2;
    std::uint32_t iop_offset = phys(madr) & (iop::kRamSize - 1);
    auto *const bank = reinterpret_cast<std::uint8_t *>(g_ram.data());
    while (remaining) {
        const auto count = static_cast<std::uint32_t>(std::min({remaining,
            std::uint64_t(kRamWords * 2 - spu_offset), std::uint64_t(iop::kRamSize - iop_offset)}));
        auto *const iop = ram_ptr(iop_offset);
        if (to_spu) std::memcpy(bank + spu_offset, iop, count);
        else std::memcpy(iop, bank + spu_offset, count);
        remaining -= count;
        spu_offset = (spu_offset + count) & (kRamWords * 2 - 1);
        iop_offset = (iop_offset + count) & (iop::kRamSize - 1);
    }
    k.tsa = static_cast<std::uint32_t>(k.tsa + halfwords) & kRamMask;
    if (channel >= 0) kernel::schedule(kernel::now() + 64 + words / 4, kernel::Job{kernel::kJobDmaDone, static_cast<std::uint32_t>(channel)});
}

// The game stopped the DMA channel of the core (the start bit written as 0): the auto-DMA blocks that were still waiting to go into the
// input buffer are dropped, as the stopped channel would not have sent them. Without this the old blocks stay in the queue, play ahead of
// the blocks of the next transfer and keep the stream one block off for as long as the game streams.
void dma_stop(int core) {
    Core &k = g_cores[core];
    static const bool trace_adma = std::getenv("PS2_TRACE_ADMA") != nullptr;
    if (trace_adma && !k.transfers.empty())
        std::fprintf(stderr, "[adma] core %d dma stopped at %.4f s, %zu transfers dropped, %u frames waiting\n", core,
                     g_first_tick ? static_cast<double>(kernel::now() - g_first_tick) / 36864000.0 : 0.0, k.transfers.size(), k.input_count);
    k.transfers.clear();
}

void set_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { g_sink = std::move(sink); }
void set_native_stream_input(NativeStreamInput input) { g_native_stream_input = input; }
void set_native_sequence_input(NativeSequenceInput input) {
    g_native_sequence_input = input;
    if (input) keep_ticking();
}
bool sequence_studio_reverb(unsigned core) {
    const auto &source = g_cores[core];
    for (unsigned tap = 0; tap < studio_taps.size(); ++tap) {
        const auto reg = (kRevAddress + tap * 4) >> 1;
        if (source.regs[reg] || source.regs[reg + 1] != studio_taps[tap] * 4u) return false;
    }
    return std::equal(studio_coefficients.begin(), studio_coefficients.end(), source.regs + (kRevVolume >> 1));
}

void set_sequence_studio_reverb(unsigned core) {
    // Re-selecting the active preset leaves its delay line and wet levels intact.
    if (sequence_studio_reverb(core)) return;
    auto &source = g_cores[core];
    set_reverb_preset(source, true);
    clear_studio_work(source);
    std::ranges::fill(g_reverb_history[core], 0);
    set_sequence_reverb_depth(core, 0);
}

void set_sequence_reverb_depth(unsigned core, std::uint16_t amount) {
    g_cores[core].evol[0] = g_cores[core].evol[1] = amount;
}

bool voice_transfer_active(unsigned core) {
    return (g_cores[core].attr & 0x30u) || g_cores[core].admas;
}

void configure_game_mixer(bool clear_work) {
    for (unsigned index = 0; index < 2; ++index) {
        auto &core = g_cores[index];
        core.regs[0x33c >> 1] = index == 0 ? 8 : 0;
        set_reverb_preset(core, false);
        // The preset is replaced even if DMA prevents clearing its RAM now.
        std::ranges::fill(g_reverb_history[index], 0);
        // The game explicitly clears the Studio Large work area even though
        // the selected preset is now Off.
        if (clear_work) {
            check_irq(effect_end(core) + 1 - studio_words, studio_words);
            clear_studio_work(core);
        }
        write_core(index, 0x19a, core.attr | 0x80u);
        core.mvol[0] = core.mvol[1] = 0x3fff;
        set_sequence_reverb_depth(index, 0x3fff);
    }
    // The game selects analog output after setting both cores.
    g_spdif_out = (g_spdif_out & 0xfe57u) | 0x20u;
    g_spdif_mode = (g_spdif_mode & 0x67fdu) | 0x800u;
    g_spdif_media = 0x200;
}

void clear_game_reverb_work() {
    for (unsigned index = 0; index < 2; ++index) {
        const auto &core = g_cores[index];
        check_irq(effect_end(core) + 1 - studio_words, studio_words);
        clear_studio_work(core);
        std::ranges::fill(g_reverb_history[index], 0);
    }
}

void begin_cinematic_audio() {
    const auto &core = g_cores[0];
    g_cinematic_reverb = {true, sequence_studio_reverb(0), {core.evol[0], core.evol[1]}};
    for (unsigned index = 0; index < 2; ++index) {
        write_core(index, 0x19a, g_cores[index].attr & ~0x80u);
        set_sequence_reverb_depth(index, 0);
    }
}

void end_cinematic_audio(bool clear_work) {
    if (!g_cinematic_reverb.saved) throw std::runtime_error("Missing movie reverb settings");
    configure_game_mixer(clear_work);
    auto &core = g_cores[0];
    set_reverb_preset(core, g_cinematic_reverb.studio_large);
    core.evol[0] = g_cinematic_reverb.depth[0];
    core.evol[1] = g_cinematic_reverb.depth[1];
    g_cinematic_reverb = {};
}

void set_output_discontinuity_sink(std::function<void()> sink) { g_output_discontinuity_sink = std::move(sink); }
void output_discontinuity() { if (g_output_discontinuity_sink) g_output_discontinuity_sink(); }

void dump_voices() {
    for (int c = 0; c < 2; ++c) {
        const Core &k = g_cores[c];
        std::fprintf(stderr, "[spu2] core %d master volume %04X %04X dry %04X %04X wet %04X %04X input %04X %04X attr %04X admas %04X\n", c, k.mvol[0], k.mvol[1], k.avol[0], k.avol[1],
                     k.evol[0], k.evol[1], k.bvol[0], k.bvol[1], k.attr, k.admas);
        std::fprintf(stderr, "[spu2] core %d registers from 0x180:", c);
        for (std::uint32_t off = 0x180; off < 0x400; off += 2)
            if (!(off >= 0x1C0 && off < 0x2E0) && k.regs[off >> 1]) std::fprintf(stderr, " %03X=%04X", off, k.regs[off >> 1]);
        std::fprintf(stderr, "\n");
    }
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 24; ++i) {
            const Voice &v = g_cores[c].voices[i];
            if (v.phase == kOff && !v.end) continue;
            const std::uint16_t header = g_ram[v.block[0] & kRamMask];
            std::fprintf(stderr, "[spu2] core %d voice %d phase %d ssa 0x%05X lsax 0x%05X block 0x%05X flags %X next 0x%05X pitch 0x%04X env %d end %d\n", c, i,
                         static_cast<int>(v.phase), v.ssa, v.lsax, v.block[0], header >> 8, v.next, v.pitch, v.env.level, v.end ? 1 : 0);
        }
}

// Called when the run ends (with PS2_DUMP_AUDIO set): closes the files the sound went into while it ran, the one path names
// included. A file left open is closed when the program exits normally, or keeps its last header update.
void dump_audio(const char *) {
    g_chip_wav.close();
    g_out_wav.close();
}

}

namespace ps2::iop::spu2 {

void state(ps2::state::Stream &s) {
    if(s.loading()) {
        output_discontinuity();
        audio_clock::discontinuity(true);
    }
    s.tag("spu2");
    // Current checkpoints include both voice interpolation and wet-mixer history.
    // Keep their counted framing stable; system.cpp admits only this player's
    // checkpoint version, so absent/older DSP trailers are corrupt input.
    constexpr std::uint32_t mixer_words = 4 +
        (sizeof g_history + sizeof g_reverb_history) / sizeof(std::uint16_t);
    const std::uint32_t words = s.count(kRamWords + mixer_words);
    if (words != kRamWords + mixer_words)
        throw std::runtime_error("unsupported SPU2 RAM/history state size");
    s.bytes(g_ram.data(), kRamWords * sizeof(std::uint16_t));
    s.tag("spu2g02");
    s.pod(g_history);
    s.pod(g_reverb_history);
    for (Core &k : g_cores) {
        s.pod(k.voices);
        if (s.loading()) {
            k.active_voices = 0;
            for (unsigned index = 0; index < std::size(k.voices); ++index) {
                const Voice &v = k.voices[index];
                if (v.key_on || v.phase != kOff) k.active_voices |= 1u << index;
                for (int i = 0; i < 2; ++i) block_end(v)[i] = (g_ram[v.block[i] & kRamMask] >> 8) & 1u;
            }
        }
        s.pod(k.attr);
        s.pod(k.admas);
        s.pod(k.irqa);
        s.pod(k.tsa);
        s.pod(k.mvol);
        s.pod(k.bvol);
        s.pod(k.avol);
        s.pod(k.evol);
        s.pod(k.irq);
        s.pod(k.input);
        s.pod(k.input_read);
        s.pod(k.input_count);
        s.deque(k.transfers, [&s](Transfer &t) {
            s.pod(t.madr);
            s.pod(t.bytes);
            s.pod(t.channel);
        });
        if (s.loading()) k.reverb_addressing.reset();
        s.pod(k.regs);
    }
    s.pod(g_spdif_out);
    s.pod(g_spdif_mode);
    s.pod(g_spdif_media);
    s.pod(g_next_tick);
    s.pod(g_tick_pending);
    s.pod(g_cinematic_reverb.saved);
    s.pod(g_cinematic_reverb.studio_large);
    s.pod(g_cinematic_reverb.depth);
}

}


