#include "at1_mono_audio.hpp"
#include "at1_audio_contract.hpp"
#include "at1_installed_stream.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/state.hpp"
#include "native_adx.hpp"
#include "native_lossless_music.hpp"
#include "iop/spu2.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>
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
constexpr std::uint32_t phase_one = 1u << 15;
constexpr std::size_t stream_window = 64 * 1024;
constexpr std::size_t stream_frames = 4096;
constexpr std::array event_music_members{0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u,
                                         13u, 15u, 45u, 78u, 111u, 113u, 114u, 116u, 117u, 118u, 119u};

struct Clip {
    std::uint32_t bank{}, ordinal{}, sample_rate{};
    std::vector<std::uint8_t> encoded;
    std::vector<std::int16_t> pcm;
    std::size_t footprint() const { return encoded.capacity() + pcm.capacity() * sizeof(std::int16_t); }
};
using ClipList = std::list<std::shared_ptr<const Clip>>;
constexpr std::size_t replay_budget = 8u << 20;

struct Member {
    std::uint32_t offset{}, bytes{};
    ClipList::iterator cached{};
    std::uint32_t epoch{};
    std::uint8_t uses{};
    bool resident{};

    unsigned recent_uses(std::uint32_t now) const {
        return unsigned(uses) >> std::min(8u, now - epoch);
    }
};
struct Bank {
    disc::NativeFile file;
    std::vector<Member> members;
};

// Each lane owns its worker(s) and a replaceable request per guest slot.
// Prefix I/O, mono readers and each stereo slot have independent workers.
struct Load;
template<class Work, std::size_t Slots, std::size_t Readers = 1>
class Loader {
public:
    void start() {
        for (auto &reader : readers_)
            if (!reader.joinable()) reader = std::jthread([this] { run(); });
    }

    ~Loader() {
        {
            std::lock_guard lock(mutex);
            stopped_ = true;
        }
        changed.notify_all();
    }

    void set(unsigned index, std::shared_ptr<Work> request) {
        {
            std::lock_guard lock(mutex);
            if (queue_[index].work == request) return;
            queue_[index].work.swap(request);
            queue_[index].order = order_++;
        }
        changed.notify_all();
    }

    // Prefix completion and voice replacement can both unblock a reader.
    std::mutex mutex;
    std::condition_variable changed;

private:
    struct Request {
        std::shared_ptr<Work> work;
        std::uint64_t order{};
    };

    void run() {
        for (;;) {
            std::unique_lock lock(mutex);
            Request *next = nullptr;
            changed.wait(lock, [&] {
                if (stopped_) return true;
                for (auto &entry : queue_) {
                    if (!entry.work) continue;
                    if constexpr (std::is_same_v<Work, Load>) {
                        if (!entry.work->runnable()) continue;
                    }
                    if (!next || entry.order < next->order) next = &entry;
                }
                return next != nullptr;
            });
            if (stopped_) return;
            if constexpr (std::is_same_v<Work, Load>) {
                // A prefix may serve both voices. Leave their requests
                // replaceable until the prefix has actually arrived.
                if (auto prefix = next->work->claim_prefix()) {
                    lock.unlock();
                    prefix->read_claimed_prefix();
                    continue;
                }
            }
            auto work = std::move(next->work);
            lock.unlock();
            work->read();
        }
    }

    std::array<Request, Slots> queue_{};
    std::uint64_t order_{};
    bool stopped_{};
    std::array<std::jthread, Readers> readers_; // join before releasing queue or locks
};

Loader<Load, slot_count, slot_count> voice_loader;

struct WarmMember {
    std::uint32_t bank{}, member{};
    disc::NativeFile source;
    bool primed{};
    enum class Prefix { cold, reading, ready };
    // Writers still own voice_loader.mutex. The play command can acquire
    // immutable ready bytes without contending for an unrelated voice.
    std::atomic<Prefix> prefix_state{Prefix::cold};
    std::vector<std::uint8_t> prefix;
    // A completed prefix can own a decode only when it covers the entire
    // member. Cache residency and each playback retain their own PCM leases.
    bool decoding{}; // voice_loader.mutex
    std::weak_ptr<const Clip> prefetched_clip; // voice_loader.mutex

    // Called under voice_loader.mutex. Only the caller that observes cold performs
    // I/O. A voice seeing reading leaves its request replaceable in its slot.
    bool claim_prefix() {
        if (prefix_state != Prefix::cold) return false;
        prefix_state = Prefix::reading;
        return true;
    }

    void read_claimed_prefix() {
        try {
            prefix.resize(std::min<std::uint64_t>(stream_window, source.size));
            source.read(0, prefix.data(), prefix.size());
        } catch (const std::exception &) {
            prefix.clear();
        }
        {
            std::lock_guard lock(voice_loader.mutex);
            prefix_state.store(Prefix::ready, std::memory_order_release);
        }
        voice_loader.changed.notify_all();
    }

    void read() {
        {
            std::lock_guard lock(voice_loader.mutex);
            if (!claim_prefix()) return; // another reader owns it
        }
        read_claimed_prefix();
    }

    bool wait_for_prefix(const std::atomic<bool> *canceled = nullptr) {
        if (canceled && canceled->load(std::memory_order_acquire)) return false;
        read();
        std::unique_lock lock(voice_loader.mutex);
        voice_loader.changed.wait(lock, [&] {
            return prefix_state == Prefix::ready ||
                (canceled && canceled->load(std::memory_order_acquire));
        });
        return !canceled || !canceled->load(std::memory_order_acquire);
    }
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
    std::shared_ptr<const Clip> previous, clip;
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
            if (previous && std::ranges::equal(encoded, previous->encoded)) {
                clip = std::move(previous);
                return;
            }
            auto result = std::make_shared<Clip>();
            result->sample_rate = iop::native_adx::decode_mono(encoded, result->pcm);
            if (!result->sample_rate) return;
            result->bank = member->bank;
            result->ordinal = member->member;
            if (encoded.size() + result->footprint() <= replay_budget)
                result->encoded = storage.empty() ? member->prefix : std::move(storage);
            clip = std::move(result);
        } catch (const std::exception &) {
            clip.reset();
        }
    }
};

using iop::native_adx::Decoder;
using iop::native_music::LosslessMusicCatalog;
enum class MusicSource : std::uint8_t { selecting, original, lossless };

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

Loader<MusicStarts, 1> starts_loader;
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

struct MusicStream {
    struct Chunk {
        std::atomic<bool> ready{false};
        std::array<std::int16_t, stream_frames * 2> pcm;
        std::size_t frames{}, offset{};
        MusicSource source{MusicSource::selecting};
        bool last{}, replacement_rejected{};
    };

    MusicStream(std::shared_ptr<WarmMember> cue, MusicSource source, std::uint64_t frame, bool restore)
        : member(std::move(cue)), restoring(restore), produced(frame) {
        if (source != MusicSource::original) {
            // An unrelated HD entry must not defer an already resident ADX.
            auto pack = iop::native_music::game_lossless_source();
            if (pack) {
                if (const auto track = pack->describe({0, member->member})) {
                    description = *track;
                    replacement = std::move(pack);
                }
            }
        }
        if (!restore) prime();
    }

    bool await_restore() {
        restoring.wait(true, std::memory_order_acquire);
        return chunks[0].frames != 0;
    }

    // Only the mixer advances the read side. A new stream (including F8)
    // always starts at its first chunk, regardless of the saved cue position.
    Chunk &front() { return chunks[read_chunk_]; }
    void advance() { read_chunk_ = (read_chunk_ + 1) % chunks.size(); }

    void cancel() {
        {
            // Share the prefix waiter's mutex so retirement cannot arrive
            // between its predicate check and going to sleep.
            std::lock_guard lock(voice_loader.mutex);
            canceled_.store(true, std::memory_order_release);
        }
        voice_loader.changed.notify_all();
    }

    void read() noexcept {
        for (auto count = 0u; count < chunks.size() && !terminal_ &&
             !canceled_.load(std::memory_order_acquire); ++count) {
            auto &chunk = chunks[write_chunk_];
            if (chunk.ready.load(std::memory_order_acquire)) break;
            try {
                if (!opened_) open();
                if (canceled_.load(std::memory_order_acquire)) break;
                // A failed HD read rejects its entire block. After a mid-block
                // restore, finish the original block before probing the next
                // one, or a later fault would advance the handoff to ADX.
                const auto requested = replacement ? stream_frames - produced % stream_frames : stream_frames;
                chunk.frames = render(std::span(chunk.pcm).first(requested * 2));
                terminal_ = chunk.frames < requested ||
                            (!decoder_.header().has_loop && produced + chunk.frames == decoder_.header().samples);
                produced += chunk.frames;
            } catch (const std::exception &) {
                chunk.frames = 0;
                terminal_ = true;
            }
            if (canceled_.load(std::memory_order_acquire)) break;
            if (resident_only_ && (!chunk.frames || decoder_.status() == iop::native_adx::Status::error)) {
                // A padded header or short prefix can exhaust the resident
                // window mid-block. Retry from frame zero on the real worker.
                opened_ = terminal_ = false;
                page_size_ = 0;
                produced = 0;
                break;
            }
            // The producer resets the cursor before publishing recycled PCM.
            chunk.offset = 0;
            chunk.last = terminal_;
            chunk.source = replacement ? MusicSource::lossless : MusicSource::original;
            chunk.replacement_rejected = std::exchange(replacement_rejected_, false);
            chunk.ready.store(true, std::memory_order_release);
            // Restore needs a playable first chunk, not a fully refilled
            // queue. The original source slot keeps its second credit.
            finish_restore_wait();
            write_chunk_ = (write_chunk_ + 1) % chunks.size();
            if (resident_only_) break;
        }
        finish_restore_wait();
    }

private:
    // The play command may fill the existing first chunk from resident ADX
    // only. No file read, reader lock or prefix wait is allowed here.
    void prime() {
        if (replacement) return;
        if (member->primed) {
            if (member->prefix_state.load(std::memory_order_acquire) != WarmMember::Prefix::ready) return;
            if (member->prefix.empty()) return;
        } else {
            if (!music_starts) return;
            const auto bytes = music_starts->find(*member);
            if (bytes.empty()) return;
            // Reuse the normal file window. The worker can fill chunk two
            // before a slow page read; playback does not pin the start bank.
            std::copy(bytes.begin(), bytes.end(), page_.begin());
            page_size_ = bytes.size();
        }
        resident_only_ = true;
        read();
        resident_only_ = false;
    }

    void finish_restore_wait() {
        if (restoring.load(std::memory_order_relaxed)) {
            restoring.store(false, std::memory_order_release);
            restoring.notify_one();
        }
    }

    void open() {
        if (!resident_only_ && member->primed && !member->wait_for_prefix(&canceled_)) return;
        if (!decoder_.open({member->source.size, [this](std::uint64_t offset, std::size_t minimum) {
                return window(offset, minimum);
            }})) throw std::runtime_error("invalid music cue header");
        const auto &h = decoder_.header();
        if (!h.has_loop && produced > h.samples) throw std::runtime_error("invalid music cue position");
        decoder_.set_looping(h.has_loop);
        if (replacement) {
            const bool compatible = description.frame_count == h.samples &&
                ((!h.has_loop && !description.loop) ||
                 (h.has_loop && description.loop && description.loop->begin == h.loop_start &&
                  description.loop->end == h.loop_end));
            if (!compatible) {
                replacement_rejected_ = true;
                replacement.reset();
            }
        }
        if (canceled_.load(std::memory_order_acquire)) return;
        if (!replacement && produced && !decoder_.seek_playback(produced))
            throw std::runtime_error("invalid music cue position");
        opened_ = true;
    }

    iop::native_adx::Source::Window window(std::uint64_t offset, std::size_t minimum) {
        if (canceled_.load(std::memory_order_acquire)) return {};
        if (offset > member->source.size || minimum > member->source.size - offset) return {};
        if (offset <= member->prefix.size() && minimum <= member->prefix.size() - offset)
            return std::span(member->prefix).subspan(offset);
        if (offset < page_offset_ || offset - page_offset_ > page_size_ ||
            minimum > page_size_ - (offset - page_offset_)) {
            if (resident_only_ || minimum > page_.size()) return {};
            const auto length = std::min<std::uint64_t>(page_.size(), member->source.size - offset);
            member->source.read(offset, page_.data(), length);
            if (canceled_.load(std::memory_order_acquire)) return {};
            page_offset_ = offset;
            page_size_ = length;
        }
        return std::span(page_).first(page_size_).subspan(offset - page_offset_);
    }

    std::size_t render(std::span<std::int16_t> out) {
        if (replacement) {
            const auto &h = decoder_.header();
            const auto capacity = out.size() / 2;
            const auto count = h.has_loop ? capacity : std::min<std::uint64_t>(capacity, h.samples - produced);
            if (!count) return 0;
            bool read = false;
            try {
                std::lock_guard lock(music_catalog_mutex);
                if (canceled_.load(std::memory_order_acquire)) return 0;
                read = replacement->read_interleaved({0, member->member}, produced, out.first(count * 2));
            } catch (const std::exception &) {
                // The selected file can disappear or become unreadable.
            }
            if (canceled_.load(std::memory_order_acquire)) return 0;
            if (read) return count;
            // The installed original remains the content source if the
            // configured replacement can no longer publish a stereo block.
            replacement_rejected_ = true;
            replacement.reset();
            if (!decoder_.seek_playback(produced)) return 0;
        }
        return decoder_.render(out);
    }

    std::shared_ptr<WarmMember> member;
    std::shared_ptr<const LosslessMusicCatalog> replacement;
    iop::native_music::TrackDescription description{};
    std::array<Chunk, 2> chunks{};
    std::atomic<bool> restoring;
    std::uint64_t produced;

    Decoder decoder_{};
    std::array<std::uint8_t, stream_window> page_{};
    std::uint64_t page_offset_{};
    std::size_t page_size_{};
    unsigned write_chunk_{}, read_chunk_{};
    bool opened_{}, terminal_{}, replacement_rejected_{}, resident_only_{};
    std::atomic<bool> canceled_{false};
};

enum class Phase : std::uint8_t { inactive, queued, playing, ended };
struct Slot {
    std::uint32_t bank{}, member{}, output_frame{}, sample_step{};
    std::size_t output_limit{};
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
        for (std::size_t i = 0; i < count; ++i) {
            const auto at = (chunk.offset + i) * 2;
            // A hard-panned CRI lane at gain 255 bypasses multiplication.
            bus[i][0] += gain == 255 ? chunk.pcm[at] : (chunk.pcm[at] * gain) >> 8;
            bus[i][1] += gain == 255 ? chunk.pcm[at + 1] : (chunk.pcm[at + 1] * gain) >> 8;
        }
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
Loader<WarmMember, 1, 2> prefix_loader;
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
    std::array<Loader<MusicStream, 1>, slot_count> lanes_;
};
MusicLoader music_loader;
std::array<Bank, archives.size()> banks;
// Only the emulated playback owner changes LRU membership. A worker gets
// an immutable lease and validates the newly read AFS bytes before reuse.
class ReplayCache {
public:
    void reset() {
        for (auto &clip : resident_) clip.reset();
        spare_.splice(spare_.end(), resident_);
        bytes_ = 0;
        publications_ = 0;
    }

    void initialize() {
        // Reserve all list nodes before starting playback. Tiny cues cannot
        // grow metadata without bound, and the mixer never allocates an LRU node.
        constexpr std::size_t max_entries = 256;
        spare_.resize(max_entries);
    }

    void remember(const std::shared_ptr<const Clip> &clip) {
        auto &member = banks[clip->bank - 1].members[clip->ordinal];
        const auto epoch = publications_++ / 512;
        const auto previous_uses = member.recent_uses(epoch);
        member.uses = static_cast<std::uint8_t>(std::min(255u, previous_uses + 1));
        member.epoch = epoch;
        if (member.resident) {
            if (*member.cached == clip) {
                resident_.splice(resident_.begin(), resident_, member.cached);
                return;
            }
            discard(member.cached);
        }
        const auto weight = clip->footprint();
        if (clip->encoded.empty() || weight > replay_budget) return;
        // Sequential scans larger than the cache otherwise evict every clip
        // just before its next playback. Admit on pressure only when previous
        // demand exceeds that of each entry which the new clip would replace.
        auto occupied = bytes_;
        auto oldest = resident_.end();
        while (occupied > replay_budget - weight || (spare_.empty() && oldest == resident_.end())) {
            const auto &victim = *--oldest;
            if (banks[victim->bank - 1].members[victim->ordinal].recent_uses(epoch) >= previous_uses)
                return;
            occupied -= victim->footprint();
        }
        while (bytes_ > occupied) discard(std::prev(resident_.end()));
        const auto node = spare_.begin();
        *node = clip;
        resident_.splice(resident_.begin(), spare_, node);
        member.cached = node;
        member.resident = true;
        bytes_ += weight;
    }

private:
    void discard(ClipList::iterator node) {
        const auto &clip = *node;
        banks[clip->bank - 1].members[clip->ordinal].resident = false;
        bytes_ -= clip->footprint();
        node->reset();
        spare_.splice(spare_.begin(), resident_, node);
    }

    ClipList resident_, spare_;
    std::size_t bytes_{};
    std::uint32_t publications_{};
};
ReplayCache replay_cache;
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
    const auto &range = banks[slot.bank - 1].members[slot.member];
    if (range.resident) slot.request->previous = *range.cached;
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
    // CRI_ADXI +0x98a8 computes a Q15 source step. The 2x path
    // (+0xa3bc) emits its last carried sample after the last midpoint.
    const auto rate = slot.clip->sample_rate;
    slot.sample_step = rate * phase_one / mixer_rate;
    const auto source_extent = std::uint64_t(slot.clip->pcm.size()) * phase_one;
    slot.output_limit = (source_extent + slot.sample_step - 1) / slot.sample_step + (rate == mixer_rate / 2);
    if (slot.output_frame >= slot.output_limit) {
        silence(slot);
        return false;
    }
    replay_cache.remember(slot.clip);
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
    slot.stream = std::make_shared<MusicStream>(std::move(member), slot.source, slot.played, immediate);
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

// The common 24 kHz cues alternate carried samples and midpoints. Run
// whole pairs without re-extracting the Q15 phase and reloading the same
// source samples twice, while preserving the original signed rounding.
void mix_half_rate(std::int32_t (*bus)[2], std::size_t count,
                   std::span<const std::int16_t> pcm, std::uint32_t frame, std::int32_t gain) {
    auto index = frame / 2;
    std::int32_t previous = index ? pcm[index - 1] : 0;
    const auto emit = [gain](std::int32_t (&out)[2], std::int32_t sample) {
        const auto output = (sample * gain) >> 8;
        out[0] += output;
        out[1] += output;
    };
    if ((frame & 1u) && count) {
        const std::int32_t next = pcm[index++];
        emit(*bus++, (previous + next) >> 1);
        previous = next;
        --count;
    }
    while (count >= 2) {
        const std::int32_t next = pcm[index++];
        emit(*bus++, previous);
        emit(*bus++, (previous + next) >> 1);
        previous = next;
        count -= 2;
    }
    if (count) emit(*bus, previous);
}

bool mix(std::int32_t (*bus)[2], std::size_t frames) {
    if (!initialized || !disc::native_read_current(mount)) return false;
    bool produced = mix_music(bus, frames);
    for (auto &slot : slots) {
        if (slot.phase == Phase::queued) ready(slot);
        if (slot.phase != Phase::playing || slot.paused) continue;
        // Both retail paths start with a carried zero. The fractional-rate
        // path (+0xaca8) advances the source only when the phase crosses 1.
        const auto count = std::min(frames, slot.output_limit - slot.output_frame);
        const auto &pcm = slot.clip->pcm;
        if (count >= 3 && slot.sample_step == phase_one / 2) {
            mix_half_rate(bus, count, pcm, slot.output_frame, slot.gain);
        } else {
            auto phase = std::uint64_t(slot.output_frame) * slot.sample_step;
            for (std::size_t i = 0; i < count; ++i, phase += slot.sample_step) {
                const auto index = phase >> 15;
                const auto fraction = static_cast<std::int32_t>(phase & (phase_one - 1));
                const std::int32_t previous = index ? pcm[index - 1] : 0;
                auto sample = previous;
                if (fraction) sample += ((pcm[index] - previous) * fraction) >> 15;
                const auto output = (sample * slot.gain) >> 8;
                bus[i][0] += output;
                bus[i][1] += output;
            }
        }
        slot.output_frame += count;
        produced |= count != 0;
        if (slot.output_frame == slot.output_limit) silence(slot);
    }
    return produced;
}

std::int32_t stream_gain(std::int16_t attenuation) {
    const auto db = std::clamp<std::int32_t>(attenuation, -999, 0);
    // The retail EE lookup at 0x8EF350 truncates its 256-scaled amplitude.
    // CRI_ADXI clamps that value to 255 before rounding the center pan gain.
    const auto volume = static_cast<std::int32_t>(256.0 * std::pow(10.0, db / 200.0));
    return std::min(volume, 255);
}

void set_gain(Slot &slot, std::int16_t attenuation) {
    slot.attenuation = attenuation;
    slot.gain = (stream_gain(attenuation) * 180 + 127) / 255;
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
    for (unsigned bank = 0; bank < banks.size(); ++bank) {
        try {
            banks[bank] = open_bank(bank);
        } catch (const std::exception &) {
            // A missing archive leaves its cues unavailable. No guest reads
            // or duplicate playback are admitted after taking this route.
        }
    }
    replay_cache.initialize();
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
    slot.output_frame = 0;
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
        const auto gain = stream_gain(attenuation);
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
        s.fields(slot.phase, slot.bank, slot.member, slot.output_frame, slot.start_tick);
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
        slot.gain = stream_gain(slot.attenuation);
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
