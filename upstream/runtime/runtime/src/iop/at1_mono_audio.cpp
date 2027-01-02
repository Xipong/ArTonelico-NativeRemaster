#include "at1_mono_audio.hpp"
#include "at1_audio_contract.hpp"
#include "at1_installed_stream.hpp"
#include "ps2/audio_mix.hpp"
#include "ps2/audio_source_work.hpp"
#include "ps2/native_stereo_stream.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/replay_cache.hpp"
#include "ps2/state.hpp"
#include "ps2/native_adx.hpp"
#include "ps2/native_lossless_music.hpp"
#include "iop/spu2.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2::at1_native_music {
bool configure_original_cue_witness(std::string_view sha, std::uint32_t member, bool strict) {
    if (archive_replacement.enabled || original_cue_witness.enabled ||
        sha != retail_sha256 || member >= at1::installed_stream::member_count)
        return false;
    original_cue_witness = {.member = member, .enabled = true, .require_native_adx = strict};
    return true;
}

OriginalCueWitnessStats original_cue_witness_stats() { return original_cue_witness; }

void disable_original_cue_witness() {
    original_cue_witness.enabled = false;
    original_cue_witness.require_native_adx = false;
}
}

namespace ps2::at1_mono_audio {
namespace {
constexpr std::array archives{
    "SOUND/SSE/SSE.AFS", "VPACK/V0000.AFS", "VPACK/V1000.AFS", "VPACK/V2000.AFS",
    "VPACK/V3000.AFS", "VPACK/V4000.AFS", "VPACK/V5000.AFS", "VPACK/V6000.AFS",
    "VPACK/V7000.AFS", "VPACK/V8000.AFS", "VPACK/V9000.AFS",
};
constexpr std::array member_counts{190u, 1000u, 1000u, 1000u, 1000u, 1000u, 1000u, 2000u, 1000u, 1000u, 1000u};
constexpr std::uint32_t member_limit = 1u << 20;
constexpr std::uint32_t slot_count = 2;
constexpr std::uint32_t mixer_rate = 48000;
constexpr std::size_t stream_window = 64 * 1024;
constexpr std::size_t stream_frames = 4096;
constexpr std::array event_music_members{0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u,
                                         13u, 15u, 45u, 78u, 111u, 113u, 114u, 116u, 117u, 118u, 119u};

struct Clip {
    std::uint32_t sample_rate{};
    std::vector<std::uint8_t> encoded;
    std::vector<std::int16_t> pcm;
    std::size_t footprint() const { return encoded.capacity() + pcm.capacity() * sizeof(std::int16_t); }
};
using ClipCache = audio::ReplayCache<Clip, 256>;
constexpr std::size_t replay_budget = 8u << 20;

struct Member {
    std::uint32_t offset{}, bytes{};
};
struct Bank {
    disc::NativeFile file;
    std::vector<Member> members;
    std::size_t replay_base{};
};

// Each lane owns its worker(s) and a replaceable request per guest slot.
// Prefix I/O, mono readers and each stereo slot have independent workers.
struct Load;
using audio::source_work::ReplaceableLoader;
ReplaceableLoader<Load, slot_count, slot_count, true> voice_loader;

struct WarmMember : audio::source_work::WarmPrefix<disc::NativeFile, stream_window> {
    WarmMember() : WarmPrefix(voice_loader.mutex, voice_loader.changed) {}
    std::uint32_t bank{}, member{};
    bool decoding{}; // voice_loader.mutex
    std::weak_ptr<const Clip> prefetched_clip; // voice_loader.mutex
};

std::uint32_t le32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
           std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

Bank open_bank(unsigned bank) {
    auto file = disc::open_native_file(archives[bank]);
    const auto count = member_counts[bank];
    if (!file.read || file.size < 8 + count * 8) return {};
    std::vector<std::uint8_t> header(8 + count * 8);
    file.read(0, header.data(), header.size());
    if (header[0] != 'A' || header[1] != 'F' || header[2] != 'S' ||
        header[3] || le32(header.data() + 4) != count)
        return {};

    Bank result{std::move(file), {}};
    result.members.reserve(count);
    std::uint64_t end = header.size();
    for (unsigned index = 0; index < count; ++index) {
        const auto *p = header.data() + 8 + index * 8;
        const Member member{le32(p), le32(p + 4)};
        if (member.offset < end || (member.offset & 2047u) ||
            member.offset > result.file.size || member.bytes > result.file.size - member.offset ||
            member.bytes < 40 || member.bytes > member_limit)
            return {};
        end = std::uint64_t(member.offset) + member.bytes;
        result.members.push_back(member);
    }
    return result;
}

struct Load {
    std::shared_ptr<WarmMember> member;
    ClipCache::Candidate previous;
    std::shared_ptr<const Clip> clip;
    std::atomic<bool> ready{false};

    bool runnable() const {
        return member->prefix_state != WarmMember::Prefix::reading && !member->decoding;
    }

    std::shared_ptr<WarmMember> claim_prefix() {
        if (!member->primed) return {};
        if (member->claim_prefix()) return member;
        if (member->prefix.size() == member->source.size) {
            clip = member->prefetched_clip.lock();
            member->decoding = !clip;
        }
        return {};
    }

    void read() noexcept {
        if (!clip) {
            decode();
            if (member->primed && member->prefix.size() == member->source.size) {
                {
                    std::lock_guard lock(voice_loader.mutex);
                    member->decoding = false;
                    member->prefetched_clip = clip;
                }
                voice_loader.changed.notify_all();
            }
        }
        ready.store(true, std::memory_order_release);
        ready.notify_all();
    }

private:
    void decode() noexcept {
        try {
            std::vector<std::uint8_t> storage;
            std::span<const std::uint8_t> encoded = member->prefix;
            if (encoded.size() != member->source.size) {
                storage.resize(member->source.size);
                std::copy(encoded.begin(), encoded.end(), storage.begin());
                member->source.read(encoded.size(), storage.data() + encoded.size(),
                                    storage.size() - encoded.size());
                encoded = storage;
            }
            clip = previous.match(encoded);
            if (clip) return;
            auto result = std::make_shared<Clip>();
            result->sample_rate = iop::native_adx::decode_mono(encoded, result->pcm);
            if (!result->sample_rate) return;
            if (encoded.size() + result->footprint() <= replay_budget)
                result->encoded = storage.empty() ? member->prefix : std::move(storage);
            clip = std::move(result);
        } catch (const std::exception &) {
            clip.reset();
        }
    }
};

using iop::native_music::LosslessMusicCatalog;
using audio::stream::MusicSource;

// Published lossless catalogs have mutable file cursors and an LRU of open
// readers. Only worker-side PCM reads need serialization; the published
// track index and descriptions are immutable and need no I/O or reader lock.
std::mutex music_catalog_mutex;

// Archive 0 can issue play without any earlier cue-specific command. Keep
// compressed starts, not a second PCM queue: three 4 KiB pages cover the
// largest retail header (2096) and both normal chunks (256 × 36 bytes).
// Never let this speculative scan occupy a demand lane or wait for it.
struct MusicStarts {
    static constexpr std::size_t extent = 6 * disc::kSector;
    static_assert(extent <= stream_window);
    struct Entry {
        std::atomic<bool> ready{};
        std::uint64_t size{};
        std::vector<std::uint8_t> bytes;
    };
    std::array<Entry, at1::installed_stream::member_count> entries;
    std::uint64_t mount{};
    disc::StreamBank bank;
    std::shared_ptr<const LosslessMusicCatalog> replacements;
    std::atomic<bool> canceled{};

    void read() noexcept {
        auto open = std::exchange(bank, {}); // release the installation after the scan
        const auto pack = std::move(replacements);
        for (unsigned index = 0; index < entries.size() && !canceled.load(); ++index) {
            try {
                if (pack && pack->describe({0, index})) continue;
                auto source = open(index);
                if (!source.read || source.mount != mount || !source.size) continue;
                auto &entry = entries[index];
                entry.size = source.size;
                entry.bytes.resize(std::min<std::uint64_t>(source.size, extent));
                source.read(0, entry.bytes.data(), entry.bytes.size());
                entry.ready.store(true, std::memory_order_release);
            } catch (const std::exception &) {
                // Optional miss. A real request still owns its full read.
            }
        }
    }

    std::span<const std::uint8_t> find(const WarmMember &member) const {
        const auto &entry = entries[member.member];
        if (mount != member.source.mount || !entry.ready.load(std::memory_order_acquire) ||
            entry.size != member.source.size) return {};
        return entry.bytes;
    }
};

ReplaceableLoader<MusicStarts, 1> starts_loader;
std::shared_ptr<MusicStarts> music_starts;

void prepare_music_starts(std::uint64_t mount) {
    if (music_starts) {
        if (music_starts->mount == mount) return; // same installation after a checkpoint
        music_starts->canceled.store(true);
        music_starts.reset();
    }
    auto bank = disc::prepare_stream_bank();
    if (!bank) return;
    starts_loader.start();
    music_starts = std::make_shared<MusicStarts>();
    music_starts->mount = mount;
    music_starts->bank = std::move(bank);
    music_starts->replacements = iop::native_music::game_lossless_source();
    starts_loader.set(0, music_starts);
}

// AT supplies only its bound member lease and existing speculative prefix
// admission. The shared producer owns decoding, credit publication and restore.
struct MusicInput {
    std::shared_ptr<WarmMember> member;

    std::uint64_t size() const { return member->source.size; }
    std::span<const std::uint8_t> prefix() const { return member->prefix; }

    bool prime(std::span<std::uint8_t> page, std::size_t &size) const {
        if (member->primed) {
            return member->prefix_state.load(std::memory_order_acquire) == WarmMember::Prefix::ready &&
                   !member->prefix.empty();
        }
        if (!music_starts) return false;
        const auto bytes = music_starts->find(*member);
        if (bytes.empty()) return false;
        std::copy(bytes.begin(), bytes.end(), page.begin());
        size = bytes.size();
        return true;
    }

    bool await_prefix(const std::atomic<bool> &canceled) const {
        return !member->primed || member->wait_for_prefix(&canceled);
    }

    void read(std::uint64_t offset, std::uint8_t *out, std::size_t bytes) const {
        member->source.read(offset, out, bytes);
    }

    void cancel(std::atomic<bool> &canceled) const { member->cancel(canceled); }
};

using MusicStream = audio::stream::StereoStream<MusicInput, stream_frames, stream_window>;


enum class Phase : std::uint8_t { inactive, queued, playing, ended };
struct Slot {
    std::uint32_t bank{}, member{};
    audio::MonoCursor cursor;
    std::uint64_t start_tick{};
    Phase phase{};
    std::int16_t attenuation{};
    std::int32_t gain{180};
    bool paused{};
    std::shared_ptr<Load> request;
    std::shared_ptr<const Clip> clip;
};

struct MusicSlot {
    std::shared_ptr<MusicStream> stream;
    std::uint64_t played{};
    std::uint32_t member{UINT32_MAX};
    MusicSource source{MusicSource::selecting};
    std::int16_t attenuation{};
    std::int32_t gain{255};
    bool paused{};
    bool witnessed{};

    std::size_t mix(MusicStream::Chunk &chunk, std::int32_t (*bus)[2], std::size_t capacity) {
        const auto count = std::min(capacity, chunk.frames - chunk.offset);
        audio::mix_stereo_cri({bus, count}, std::span(chunk.pcm).subspan(chunk.offset * 2, count * 2), gain);
        observe(chunk, count);
        played += count;
        if (count) source = chunk.source;
        chunk.offset += count;
        return count;
    }

private:
    // Count only mixed frames, using the pre-consumption cue and chunk offsets.
    void observe(const MusicStream::Chunk &chunk, std::size_t count) const {
        if (witnessed) {
            auto &witness = at1_native_music::original_cue_witness;
            if (!count) ++witness.rejected;
            if (count && chunk.source == MusicSource::original) {
                witness.headers += played == 0;
                witness.blocks += chunk.offset == 0;
                witness.frames += count;
                witness.native_adx_blocks += (chunk.offset + count + 31) / 32 - (chunk.offset + 31) / 32;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto at = (chunk.offset + i) * 2;
                    witness.nonzero_frames += chunk.pcm[at] != 0 || chunk.pcm[at + 1] != 0;
                }
            }
        }
        auto &replacement = at1_native_music::archive_replacement;
        if (replacement.enabled) {
            replacement.rejected += chunk.replacement_rejected && chunk.offset == 0;
            if (count && chunk.source == MusicSource::lossless) {
                replacement.headers += played == 0;
                replacement.blocks += chunk.offset == 0;
                replacement.frames += count;
            }
        }
    }
};

// A cold synchronous request must not wait behind an unrelated in-flight
// speculative read. Both workers still share the same replaceable source slot.
ReplaceableLoader<WarmMember, 1, 2> prefix_loader;
// Each stereo slot owns its serial worker. Lossless catalog access is
// serialized inside MusicStream, not across original ADX decoding.
class MusicLoader {
public:
    void start() {
        for (auto &lane : lanes_) lane.start();
    }
    void set(unsigned slot, std::shared_ptr<MusicStream> request) {
        lanes_[slot].set(0, std::move(request));
    }
private:
    std::array<ReplaceableLoader<MusicStream, 1>, slot_count> lanes_;
};
MusicLoader music_loader;
std::array<Bank, archives.size()> banks;
ClipCache replay_cache(replay_budget);

std::size_t replay_key(const Slot &slot) {
    return banks[slot.bank - 1].replay_base + slot.member;
}

std::array<Slot, slot_count> slots;
std::array<MusicSlot, slot_count> music;
std::shared_ptr<WarmMember> warm;
std::uint64_t game_tick{};
std::uint64_t mount{};
bool initialized{};

std::shared_ptr<WarmMember> open_member(unsigned bank, unsigned member) {
    if (warm && warm->bank == bank && warm->member == member) return warm;
    disc::NativeFile source;
    if (!bank) {
        source = disc::open_native_stream_member(member);
    } else if (bank <= banks.size()) {
        const auto &archive = banks[bank - 1];
        if (member >= archive.members.size()) return {};
        const auto &range = archive.members[member];
        source = {archive.file.mount, range.bytes, [file = archive.file, start = range.offset, bytes = range.bytes]
                 (std::uint64_t offset, void *out, std::size_t count) {
            if (offset > bytes || count > bytes - offset)
                throw std::runtime_error("AFS member read outside its extent");
            file.read(start + offset, out, count);
        }};
    }
    if (!source.read || source.mount != mount) return {};
    auto result = std::make_shared<WarmMember>();
    result->bank = bank;
    result->member = member;
    result->source = std::move(source);
    return result;
}

void silence(Slot &slot) {
    const unsigned index = static_cast<unsigned>(&slot - slots.data());
    if (slot.request) voice_loader.set(index, {});
    slot.request.reset();
    slot.clip.reset();
    slot.phase = Phase::ended;
}

void fetch(unsigned index) {
    auto &slot = slots[index];
    auto member = open_member(slot.bank, slot.member);
    if (!member) {
        silence(slot);
        return;
    }
    // A fully prefetched cue already has an immutable decoded lease. Keep
    // the original mixer admission tick without building an empty read job.
    if (member->primed && member->source.size <= stream_window) {
        std::lock_guard lock(voice_loader.mutex);
        slot.clip = member->prefetched_clip.lock();
        if (slot.clip) return;
    }
    slot.request = std::make_shared<Load>();
    slot.request->member = std::move(member);
    slot.request->previous = replay_cache.candidate(replay_key(slot));
    voice_loader.set(index, slot.request);
}

bool ready(Slot &slot) {
    if (!slot.clip) {
        if (!slot.request || !slot.request->ready.load(std::memory_order_acquire)) return false;
        if (slot.request->member->source.mount != mount || !slot.request->clip) {
            silence(slot);
            return false;
        }
        slot.clip = std::move(slot.request->clip);
    }
    if (!slot.cursor.configure(slot.clip->pcm.size(), slot.clip->sample_rate, mixer_rate)) {
        silence(slot);
        return false;
    }
    replay_cache.remember(replay_key(slot), slot.clip);
    slot.request.reset();
    slot.phase = Phase::playing;
    return true;
}

void stop_music(unsigned index) {
    if (music[index].stream) {
        music[index].stream->cancel();
        music_loader.set(index, {});
    }
    music[index].stream.reset();
}

void fetch_music(unsigned index, bool immediate = false) {
    auto &slot = music[index];
    auto member = open_member(0, slot.member);
    if (!member) return;
    slot.stream = std::make_shared<MusicStream>(MusicInput{std::move(member)}, slot.source,
        slot.played, immediate, slot.source != MusicSource::original ? iop::native_music::game_lossless_source() : nullptr,
        iop::native_music::TrackKey{0, slot.member}, music_catalog_mutex);
    music_loader.set(index, slot.stream);
}

bool mix_music(std::int32_t (*bus)[2], std::size_t frames) {
    bool produced = false;
    for (unsigned index = 0; index < music.size(); ++index) {
        auto &slot = music[index];
        if (!slot.stream || slot.paused) continue;
        std::size_t pos = 0;
        while (pos < frames) {
            auto &chunk = slot.stream->front();
            if (!chunk.ready.load(std::memory_order_acquire)) break;
            pos += slot.mix(chunk, bus + pos, frames - pos);
            if (chunk.offset != chunk.frames) continue;
            if (chunk.last) {
                stop_music(index);
                break;
            }
            chunk.ready.store(false, std::memory_order_release);
            slot.stream->advance();
            // Returning an empty chunk grants another fill, even if the decoder
            // is still writing its sibling. Loader coalesces pending requests
            // per slot; a missed mixer poll never owns a refill or a retry.
            music_loader.set(index, slot.stream);
        }
        produced |= pos != 0;
    }
    return produced;
}

bool mix(std::int32_t (*bus)[2], std::size_t frames) {
    if (!initialized || !disc::native_read_current(mount)) return false;
    bool produced = mix_music(bus, frames);
    for (auto &slot : slots) {
        if (slot.phase == Phase::queued) ready(slot);
        if (slot.phase != Phase::playing || slot.paused) continue;
        const auto count = slot.cursor.mix({bus, frames}, slot.clip->pcm, static_cast<std::int16_t>(slot.gain));
        produced |= count != 0;
        if (slot.cursor.finished()) silence(slot);
    }
    return produced;
}

void set_gain(Slot &slot, std::int16_t attenuation) {
    slot.attenuation = attenuation;
    slot.gain = audio::cri_center_gain(attenuation);
}

bool returned(Cpu &cpu) {
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}
}

void reset() {
    for (auto &slot : slots) silence(slot);
    for (unsigned index = 0; index < music.size(); ++index) {
        if (music[index].stream && music[index].witnessed) ++at1_native_music::original_cue_witness.invalidated;
        stop_music(index);
    }
    prefix_loader.set(0, {});
    slots = {};
    music = {};
    banks = {};
    warm.reset();
    replay_cache.reset();
    game_tick = mount = 0;
    initialized = false;
    iop::spu2::set_native_stream_input(nullptr);
}

void initialize() {
    reset();
    mount = disc::mount_revision();
    std::size_t keys = 0;
    for (unsigned bank = 0; bank < banks.size(); ++bank) {
        try {
            banks[bank] = open_bank(bank);
            banks[bank].replay_base = keys;
            keys += banks[bank].members.size();
        } catch (const std::exception &) {
            // A missing archive leaves its cues unavailable. No guest reads
            // or duplicate playback are admitted after taking this route.
        }
    }
    replay_cache.reset(keys);
    voice_loader.start();
    prefix_loader.start();
    music_loader.start();
    prepare_music_starts(mount);
    initialized = true;
    iop::spu2::set_native_stream_input(mix);
}

bool start(Cpu &cpu) {
    const auto bank = cpu.r[4].w[0];
    const auto member = cpu.r[5].w[0];
    if (!initialized || !disc::native_read_current(mount)) return returned(cpu);
    if (!bank) {
        if (member >= at1::installed_stream::member_count) return returned(cpu);
        const unsigned index = std::binary_search(event_music_members.begin(), event_music_members.end(), member);
        auto &slot = music[index];
        auto &witness = at1_native_music::original_cue_witness;
        if (slot.stream && slot.witnessed) ++witness.stops;
        stop_music(index);
        slot.member = member;
        slot.played = 0;
        slot.source = MusicSource::selecting;
        slot.paused = false;
        slot.witnessed = witness.enabled && witness.member == member;
        fetch_music(index);
        if (slot.witnessed) {
            ++witness.starts;
            if (!slot.stream) ++witness.rejected;
        }
        return returned(cpu);
    }
    if (bank > banks.size() || member >= banks[bank - 1].members.size())
        return returned(cpu);

    // The title hard-wires two archive-0 handles and two mono handles. The
    // latter choose the first free row or the oldest live row, ties to slot 2.
    unsigned index = 0;
    if (slots[0].phase != Phase::inactive &&
        (slots[1].phase == Phase::inactive || slots[1].start_tick < slots[0].start_tick))
        index = 1;
    auto &slot = slots[index];
    silence(slot);
    slot.bank = bank;
    slot.member = member;
    slot.start_tick = game_tick;
    slot.cursor = {};
    slot.paused = false;
    slot.phase = Phase::queued;
    fetch(index);
    return returned(cpu);
}

bool control(Cpu &cpu) {
    const auto bank = cpu.r[5].w[0];
    const auto option = cpu.r[4].w[0];
    const auto member = cpu.r[6].w[0];
    if (!bank) {
        for (unsigned index = 0; index < music.size(); ++index) {
            auto &slot = music[index];
            if (!slot.stream || (member != UINT32_MAX && member != slot.member)) continue;
            if (option == 0) {
                if (slot.witnessed) ++at1_native_music::original_cue_witness.stops;
                stop_music(index);
            }
            if (option == 1 || option == 2) slot.paused = option == 1;
        }
        return returned(cpu);
    }
    for (auto &slot : slots) {
        if (slot.phase == Phase::inactive || slot.bank != bank ||
            (member != UINT32_MAX && member != slot.member))
            continue;
        if (option == 0) silence(slot);
        if (option == 1 || option == 2) slot.paused = option == 1;
    }
    return returned(cpu);
}

bool volume(Cpu &cpu) {
    const auto filter = cpu.r[5].w[0];
    const auto attenuation = static_cast<std::int16_t>(cpu.r[6].w[0]);
    if (!cpu.r[4].w[0]) {
        const auto gain = audio::cri_gain(attenuation);
        for (auto &slot : music)
            if (filter == UINT32_MAX || slot.member == filter) {
                slot.attenuation = attenuation;
                slot.gain = gain;
            }
        return returned(cpu);
    }
    for (auto &slot : slots)
        if (filter == UINT32_MAX || (slot.phase != Phase::inactive && slot.member == filter))
            set_gain(slot, attenuation);
    return returned(cpu);
}

bool poll_prefix(Cpu &cpu, std::uint32_t pc) {
    const bool resumed = pc == prefetch_resume;
    const auto bank = cpu.r[resumed ? 16 : 4].w[0];
    const auto member = cpu.r[resumed ? 17 : 5].w[0];
    const bool synchronous = resumed || cpu.r[6].w[0];
    if (initialized && disc::native_read_current(mount)) {
        // A different request can retire the single retail prefetch slot.
        // On checkpoint restore warm is empty: resubmit the same cue from the
        // saved EE stack instead of saving transient I/O jobs in the snapshot.
        const bool current = !resumed || !warm || (warm->bank == bank && warm->member == member);
        if (current) {
            auto request = open_member(bank, member);
            if (request != warm) {
                warm = std::move(request);
                if (warm) warm->primed = true;
                prefix_loader.set(0, warm);
            }
            if (synchronous && warm && warm->prefix_state.load(std::memory_order_acquire) != WarmMember::Prefix::ready) {
                if (!resumed) {
                    const auto stack = cpu.r[29].w[0] - 32;
                    // Match the source frame, including the saved return PC;
                    // the scheduler and checkpoints already own guest RAM.
                    st64(stack, cpu.r[16].d[0]);
                    st64(stack + 8, cpu.r[17].d[0]);
                    st64(stack + 16, cpu.r[18].d[0]);
                    st64(stack + 24, cpu.r[31].d[0]);
                    set32(cpu.r[29], stack);
                    set32(cpu.r[16], bank);
                    set32(cpu.r[17], member);
                    set32(cpu.r[18], 1);
                }
                return true;
            }
        }
    }
    if (resumed) {
        const auto stack = cpu.r[29].w[0];
        cpu.r[16].d[0] = ld64(stack);
        cpu.r[17].d[0] = ld64(stack + 8);
        cpu.r[18].d[0] = ld64(stack + 16);
        cpu.r[31].d[0] = ld64(stack + 24);
        set32(cpu.r[29], stack + 32);
    }
    returned(cpu);
    return false;
}

void heartbeat() {
    ++game_tick;
    for (auto &slot : slots)
        if (slot.phase == Phase::ended) slot.phase = Phase::inactive;
}

void source_state(state::Stream &s) {
    s.tag("afs-audio");
    bool active = initialized;
    s.pod(active);
    if (s.loading()) {
        if (active) initialize();
        else reset();
    }
    s.pod(game_tick);
    for (unsigned index = 0; index < slots.size(); ++index) {
        auto &slot = slots[index];
        s.fields(slot.phase, slot.bank, slot.member, slot.cursor.frame, slot.start_tick);
        s.fields(slot.attenuation, slot.paused);
        if (s.saving()) continue;
        set_gain(slot, slot.attenuation);
        if (slot.phase > Phase::ended || slot.start_tick > game_tick ||
            (slot.phase != Phase::inactive && (!active || slot.bank < 1 || slot.bank > banks.size())))
            throw std::runtime_error("invalid native ADX state");
    }
    std::array<bool, slot_count> music_live{};
    for (unsigned index = 0; index < music.size(); ++index) {
        auto &slot = music[index];
        bool &live = music_live[index];
        live = bool(slot.stream);
        s.fields(live, slot.member, slot.played, slot.source, slot.attenuation, slot.paused);
        if (s.saving()) continue;
        slot.gain = audio::cri_gain(slot.attenuation);
        if (!live) continue;
        if (!active || slot.member >= at1::installed_stream::member_count || slot.source > MusicSource::lossless)
            throw std::runtime_error("invalid music cue state");
        const auto &witness = at1_native_music::original_cue_witness;
        slot.witnessed = witness.enabled && witness.member == slot.member;
    }
    if (s.loading()) {
        // Validate every serialized lane before scheduling I/O. Run the
        // active source jobs together; queued voices aren't admission fences.
        for (const auto &slot : slots)
            if (slot.phase == Phase::playing && slot.member >= banks[slot.bank - 1].members.size())
                throw std::runtime_error("invalid active ADX member");
        for (unsigned index = 0; index < slots.size(); ++index) {
            if (slots[index].phase != Phase::playing) continue;
            fetch(index);
            if (slots[index].phase != Phase::playing)
                throw std::runtime_error("unable to restore active ADX member");
        }
        for (unsigned index = 0; index < music.size(); ++index) {
            if (!music_live[index]) continue;
            fetch_music(index, true);
            if (!music[index].stream) throw std::runtime_error("unable to restore active music cue");
        }
        for (auto &slot : slots) {
            if (slot.phase != Phase::playing) continue;
            if (slot.request) slot.request->ready.wait(false, std::memory_order_acquire);
            if (!ready(slot)) throw std::runtime_error("unable to restore active ADX member");
        }
        for (auto &slot : music) {
            if (!slot.stream) continue;
            if (!slot.stream->await_restore())
                throw std::runtime_error("unable to restore active music cue");
        }
        for (unsigned index = 0; index < slots.size(); ++index)
            if (slots[index].phase == Phase::queued) fetch(index);
    }
}
}
