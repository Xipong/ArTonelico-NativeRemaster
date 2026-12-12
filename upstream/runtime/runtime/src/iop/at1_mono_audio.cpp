#include "at1_mono_audio.hpp"
#include "at1_audio_contract.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/state.hpp"
#include "native_adx.hpp"
#include "native_lossless_music.hpp"
#include "spu2.hpp"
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
#include <utility>
#include <vector>

namespace ps2 {
namespace {
constexpr std::uint32_t music_member_count = 121;
}
}

namespace ps2::at1_native_music {
bool configure_original_cue_witness(std::string_view sha, std::uint32_t member, bool strict) {
    if (archive_replacement.enabled || original_cue_witness.enabled ||
        sha != retail_sha256 || member >= music_member_count)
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

// Prefix publication and voice replacement can each make a request runnable.
// Only the readiness and the two selected requests are protected here.
std::mutex voice_mutex;
std::condition_variable voice_changed;

struct WarmMember {
    std::uint32_t bank{}, member{};
    disc::NativeFile source;
    bool primed{};
    enum class Prefix { cold, reading, ready };
    Prefix prefix_state{Prefix::cold}; // voice_mutex
    std::vector<std::uint8_t> prefix;
    // A completed prefix can own a decode only when it covers the entire
    // member. Cache residency and each playback retain their own PCM leases.
    bool decoding{}; // voice_mutex
    std::weak_ptr<const Clip> prefetched_clip; // voice_mutex

    // Called under voice_mutex. Only the caller that observes cold performs
    // I/O. A voice seeing reading leaves its request replaceable in its slot.
    Prefix claim_prefix() {
        if (prefix_state != Prefix::cold) return prefix_state;
        prefix_state = Prefix::reading;
        return Prefix::cold;
    }

    void read_claimed_prefix() {
        try {
            prefix.resize(std::min<std::uint64_t>(stream_window, source.size));
            source.read(0, prefix.data(), prefix.size());
        } catch (const std::exception &) {
            prefix.clear();
        }
        {
            std::lock_guard lock(voice_mutex);
            prefix_state = Prefix::ready;
        }
        voice_changed.notify_all();
    }

    void read() {
        {
            std::lock_guard lock(voice_mutex);
            if (claim_prefix() != Prefix::cold) return; // another reader owns it
        }
        read_claimed_prefix();
    }

    bool wait_for_prefix(const std::atomic<bool> *canceled = nullptr) {
        if (canceled && canceled->load(std::memory_order_acquire)) return false;
        read();
        std::unique_lock lock(voice_mutex);
        voice_changed.wait(lock, [&] {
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

    void read() noexcept {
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
            } else {
                auto result = std::make_shared<Clip>();
                result->sample_rate = iop::native_adx::decode_mono(encoded, result->pcm);
                if (result->sample_rate) {
                    result->bank = member->bank;
                    result->ordinal = member->member;
                    if (encoded.size() + result->pcm.capacity() * sizeof(std::int16_t) <= replay_budget) {
                        if (storage.empty()) result->encoded = member->prefix;
                        else result->encoded = std::move(storage);
                    }
                    clip = std::move(result);
                }
            }
        } catch (const std::exception &) {
            clip.reset();
        }
    }
};

template<class Work, std::size_t Slots>
class Loader {
public:
    Loader() : thread_([this] { run(); }) {}
    ~Loader() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }

    void set(unsigned slot, std::shared_ptr<Work> request) {
        {
            std::lock_guard lock(mutex_);
            if (queue_[slot].work == request) return; // already pending at its original priority
            queue_[slot].work.swap(request);
            queue_[slot].order = order_++;
        }
        wake_.notify_one();
    }

private:
    struct Request {
        std::shared_ptr<Work> work;
        std::uint64_t order{};
    };

    void run() {
        for (;;) {
            std::shared_ptr<Work> work;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] {
                    return stop_ || std::any_of(queue_.begin(), queue_.end(), [](const auto &entry) { return bool(entry.work); });
                });
                if (stop_) return;
                auto next = queue_.end();
                for (auto entry = queue_.begin(); entry != queue_.end(); ++entry)
                    if (entry->work && (next == queue_.end() || entry->order < next->order)) next = entry;
                work.swap(next->work);
            }
            work->read();
        }
    }

    std::array<Request, Slots> queue_{};
    std::uint64_t order_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{};
    std::thread thread_;
};

using iop::native_adx::Decoder;
using iop::native_music::LosslessMusicCatalog;
enum class MusicSource : std::uint8_t { selecting, original, lossless };

// Published lossless catalogs have mutable file cursors and an LRU of open
// readers. Only worker-side catalog operations need serialization; original
// ADX I/O and decoding must not own that lock.
std::mutex music_catalog_mutex;

struct MusicStream {
    struct Chunk {
        std::atomic<bool> ready{false};
        std::array<std::int16_t, stream_frames * 2> pcm;
        std::size_t frames{};
        MusicSource source{MusicSource::selecting};
        bool last{}, replacement_rejected{};
    };

    std::shared_ptr<WarmMember> member;
    std::shared_ptr<const LosslessMusicCatalog> replacement;
    std::array<Chunk, 2> chunks;
    std::atomic<bool> restoring{false};
    std::uint64_t produced{};

    void cancel() {
        {
            // Share the prefix waiter's mutex so retirement cannot arrive
            // between its predicate check and going to sleep.
            std::lock_guard lock(voice_mutex);
            canceled_.store(true, std::memory_order_release);
        }
        voice_changed.notify_all();
    }

    void read() noexcept {
        for (auto count = 0u; count < chunks.size() && !terminal_ &&
             !canceled_.load(std::memory_order_acquire); ++count) {
            auto &chunk = chunks[write_chunk_];
            if (chunk.ready.load(std::memory_order_acquire)) break;
            try {
                if (!opened_) open();
                if (canceled_.load(std::memory_order_acquire)) break;
                chunk.frames = render(chunk.pcm);
                terminal_ = chunk.frames < stream_frames ||
                            (!decoder_.header().has_loop && produced + chunk.frames == decoder_.header().samples);
                produced += chunk.frames;
            } catch (const std::exception &) {
                chunk.frames = 0;
                terminal_ = true;
            }
            if (canceled_.load(std::memory_order_acquire)) break;
            chunk.last = terminal_;
            chunk.source = replacement ? MusicSource::lossless : MusicSource::original;
            chunk.replacement_rejected = std::exchange(replacement_rejected_, false);
            chunk.ready.store(true, std::memory_order_release);
            write_chunk_ = (write_chunk_ + 1) % chunks.size();
        }
        if (restoring.load(std::memory_order_relaxed)) {
            restoring.store(false, std::memory_order_release);
            restoring.notify_one();
        }
    }

private:
    void open() {
        if (member->primed && !member->wait_for_prefix(&canceled_)) return;
        if (!decoder_.open({member->source.size, [this](std::uint64_t offset, std::size_t minimum) {
                return window(offset, minimum);
            }})) throw std::runtime_error("invalid music cue header");
        const auto &h = decoder_.header();
        if (!h.has_loop && produced > h.samples) throw std::runtime_error("invalid music cue position");
        decoder_.set_looping(h.has_loop);
        if (replacement) {
            std::optional<iop::native_music::TrackDescription> description;
            {
                std::lock_guard lock(music_catalog_mutex);
                if (canceled_.load(std::memory_order_acquire)) return;
                description = replacement->describe({0, member->member});
            }
            const bool compatible = description && description->frame_count == h.samples &&
                ((!h.has_loop && !description->loop) ||
                 (h.has_loop && description->loop && description->loop->begin == h.loop_start &&
                  description->loop->end == h.loop_end));
            if (!compatible) {
                replacement_rejected_ = description.has_value();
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
            if (minimum > page_.size()) return {};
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
            const auto count = h.has_loop ? stream_frames : std::min<std::uint64_t>(stream_frames, h.samples - produced);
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

    Decoder decoder_;
    std::array<std::uint8_t, stream_window> page_;
    std::uint64_t page_offset_{};
    std::size_t page_size_{};
    unsigned write_chunk_{};
    bool opened_{}, terminal_{}, replacement_rejected_{};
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
    std::size_t chunk_pos{};
    unsigned read_chunk{};
    MusicSource source{MusicSource::selecting};
    std::int16_t attenuation{};
    std::int32_t gain{255};
    bool paused{};
    bool witnessed{};
};

class VoiceReaders {
public:
    VoiceReaders() {
        try {
            for (auto &thread : threads_)
                thread = std::jthread([this] { run(); });
        } catch (...) {
            stop();
            throw;
        }
    }
    ~VoiceReaders() { stop(); }

    void set(unsigned index, std::shared_ptr<Load> request) {
        {
            std::lock_guard lock(voice_mutex);
            queued_[index].work.swap(request);
            queued_[index].order = order_++;
        }
        voice_changed.notify_all();
    }

private:
    struct Request {
        std::shared_ptr<Load> work;
        std::uint64_t order{};
    };

    void stop() {
        {
            std::lock_guard lock(voice_mutex);
            stopped_ = true;
        }
        voice_changed.notify_all();
    }

    // Taking a prefix leaves every dependent voice in its guest slot, where
    // it can be replaced. Once the bytes arrive only live suffix reads/decode
    // are dispatched. An idle reader can serve either slot.
    void run() {
        for (;;) {
            std::shared_ptr<Load> work;
            std::shared_ptr<WarmMember> prefix;
            bool publish_decode = false;
            {
                std::unique_lock lock(voice_mutex);
                Request *next = nullptr;
                voice_changed.wait(lock, [&] {
                    if (stopped_) return true;
                    for (auto &entry : queued_) {
                        if (!entry.work) continue;
                        const auto &member = *entry.work->member;
                        if (member.primed && (member.prefix_state == WarmMember::Prefix::reading || member.decoding)) continue;
                        if (!next || entry.order < next->order) next = &entry;
                    }
                    return next != nullptr;
                });
                if (stopped_) return;
                auto &member = next->work->member;
                if (member->primed && member->claim_prefix() == WarmMember::Prefix::cold) {
                    prefix = member;
                } else {
                    work.swap(next->work);
                    auto &source = *work->member;
                    if (source.primed && source.prefix.size() == source.source.size) {
                        work->clip = source.prefetched_clip.lock();
                        if (!work->clip) {
                            source.decoding = true;
                            publish_decode = true;
                        }
                    }
                }
            }
            if (prefix) {
                prefix->read_claimed_prefix();
                continue;
            }
            if (!work->clip) work->read();
            if (publish_decode) {
                {
                    std::lock_guard lock(voice_mutex);
                    work->member->decoding = false;
                    work->member->prefetched_clip = work->clip;
                }
                voice_changed.notify_all();
            }
            work->ready.store(true, std::memory_order_release);
        }
    }

    std::array<Request, slot_count> queued_{};
    std::uint64_t order_{};
    bool stopped_{};
    std::array<std::jthread, slot_count> threads_;
};

// Each stereo slot owns its serial worker. A live or canceled stream may
// finish admitted I/O without holding the other slot's startup/refill lane.
// Lossless catalog access remains serialized inside MusicStream.
using PrefixLoader = Loader<WarmMember, 1>;
class MusicLoader {
public:
    void set(unsigned slot, std::shared_ptr<MusicStream> request) {
        lanes_[slot].set(0, std::move(request));
    }
private:
    std::array<Loader<MusicStream, 1>, slot_count> lanes_;
};
std::unique_ptr<VoiceReaders> voice_loader;
std::unique_ptr<PrefixLoader> prefix_loader;
std::unique_ptr<MusicLoader> music_loader;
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
    if (slot.request) voice_loader->set(index, {});
    slot.request.reset();
    slot.clip.reset();
    slot.phase = Phase::ended;
}

void fetch(unsigned index, bool immediate = false) {
    auto &slot = slots[index];
    auto member = open_member(slot.bank, slot.member);
    if (!member) {
        silence(slot);
        return;
    }
    // A fully prefetched cue already has an immutable decoded lease. Keep
    // the original mixer admission tick without building an empty read job.
    if (member->primed && member->source.size <= stream_window) {
        std::lock_guard lock(voice_mutex);
        slot.clip = member->prefetched_clip.lock();
        if (slot.clip) return;
    }
    slot.request = std::make_shared<Load>();
    slot.request->member = std::move(member);
    const auto &range = banks[slot.bank - 1].members[slot.member];
    if (range.resident) slot.request->previous = *range.cached;
    if (immediate) {
        if (slot.request->member->primed) slot.request->member->wait_for_prefix();
        slot.request->read();
        slot.request->ready.store(true, std::memory_order_release);
    } else voice_loader->set(index, slot.request);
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
        if (music_loader) music_loader->set(index, {});
    }
    music[index].stream.reset();
}

void fetch_music(unsigned index, bool immediate = false) {
    auto &slot = music[index];
    auto member = open_member(0, slot.member);
    if (!member) return;
    slot.stream = std::make_shared<MusicStream>();
    slot.stream->member = std::move(member);
    if (slot.source != MusicSource::original)
        slot.stream->replacement = iop::native_music::game_lossless_source();
    slot.stream->produced = slot.played;
    slot.read_chunk = 0;
    slot.chunk_pos = 0;
    slot.stream->restoring.store(immediate, std::memory_order_relaxed);
    music_loader->set(index, slot.stream);
    if (immediate) slot.stream->restoring.wait(true, std::memory_order_acquire);
}

bool mix_music(std::int32_t (*bus)[2], std::size_t frames) {
    bool produced = false;
    for (unsigned index = 0; index < music.size(); ++index) {
        auto &slot = music[index];
        if (!slot.stream || slot.paused) continue;
        std::size_t pos = 0;
        while (pos < frames) {
            auto &chunk = slot.stream->chunks[slot.read_chunk];
            if (!chunk.ready.load(std::memory_order_acquire)) break;
            const auto count = std::min(frames - pos, chunk.frames - slot.chunk_pos);
            for (std::size_t i = 0; i < count; ++i) {
                const auto at = (slot.chunk_pos + i) * 2;
                // A hard-panned CRI lane at gain 255 bypasses multiplication.
                bus[pos + i][0] += slot.gain == 255 ? chunk.pcm[at] : (chunk.pcm[at] * slot.gain) >> 8;
                bus[pos + i][1] += slot.gain == 255 ? chunk.pcm[at + 1] : (chunk.pcm[at + 1] * slot.gain) >> 8;
            }
            if (slot.witnessed) {
                auto &witness = at1_native_music::original_cue_witness;
                if (!count) ++witness.rejected;
                if (count && chunk.source == MusicSource::original) {
                    witness.headers += slot.played == 0;
                    witness.blocks += slot.chunk_pos == 0;
                    witness.frames += count;
                    witness.native_adx_blocks += (slot.chunk_pos + count + 31) / 32 - (slot.chunk_pos + 31) / 32;
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto at = (slot.chunk_pos + i) * 2;
                        witness.nonzero_frames += chunk.pcm[at] != 0 || chunk.pcm[at + 1] != 0;
                    }
                }
            }
            auto &replacement = at1_native_music::archive_replacement;
            if (replacement.enabled) {
                replacement.rejected += chunk.replacement_rejected && slot.chunk_pos == 0;
                if (count && chunk.source == MusicSource::lossless) {
                    replacement.headers += slot.played == 0;
                    replacement.blocks += slot.chunk_pos == 0;
                    replacement.frames += count;
                }
            }
            slot.played += count;
            if (count) slot.source = chunk.source;
            slot.chunk_pos += count;
            pos += count;
            if (slot.chunk_pos != chunk.frames) continue;
            if (chunk.last) {
                stop_music(index);
                break;
            }
            chunk.ready.store(false, std::memory_order_release);
            slot.read_chunk = (slot.read_chunk + 1) % slot.stream->chunks.size();
            slot.chunk_pos = 0;
            // Returning an empty chunk grants another fill, even if the decoder
            // is still writing its sibling. Loader coalesces pending requests
            // per slot; a missed mixer poll never owns a refill or a retry.
            music_loader->set(index, slot.stream);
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
        // Both retail paths start with a carried zero. The fractional-rate
        // path (+0xaca8) advances the source only when the phase crosses 1.
        const auto count = std::min(frames, slot.output_limit - slot.output_frame);
        const auto &pcm = slot.clip->pcm;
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
    if (prefix_loader) prefix_loader->set(0, {});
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
    if (!voice_loader) voice_loader = std::make_unique<VoiceReaders>();
    if (!prefix_loader) prefix_loader = std::make_unique<PrefixLoader>();
    if (!music_loader) music_loader = std::make_unique<MusicLoader>();
    initialized = true;
    iop::spu2::set_native_stream_input(mix);
}

bool start(Cpu &cpu) {
    const auto bank = cpu.r[4].w[0];
    const auto member = cpu.r[5].w[0];
    if (!initialized || !disc::native_read_current(mount)) return returned(cpu);
    if (!bank) {
        if (member >= music_member_count) return returned(cpu);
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

bool prefetch(Cpu &cpu) {
    if (initialized && disc::native_read_current(mount)) {
        const auto bank = cpu.r[4].w[0];
        const auto member = cpu.r[5].w[0];
        auto request = open_member(bank, member);
        const bool changed = request != warm;
        if (changed) {
            warm = std::move(request);
            if (warm) warm->primed = true;
            // A synchronous request runs on its caller. Retire an older
            // queued prefix even when this request does not enter the loader.
            prefix_loader->set(0, cpu.r[6].w[0] ? nullptr : warm);
        }
        if (warm && cpu.r[6].w[0]) warm->wait_for_prefix();
    }
    return returned(cpu);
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
        if (slot.phase == Phase::queued) fetch(index);
        if (slot.phase == Phase::playing) {
            fetch(index, true);
            if (!ready(slot)) throw std::runtime_error("unable to restore active ADX member");
        }
    }
    for (unsigned index = 0; index < music.size(); ++index) {
        auto &slot = music[index];
        bool live = bool(slot.stream);
        s.fields(live, slot.member, slot.played, slot.source, slot.attenuation, slot.paused);
        if (s.saving()) continue;
        slot.gain = stream_gain(slot.attenuation);
        if (!live) continue;
        if (!active || slot.member >= music_member_count || slot.source > MusicSource::lossless)
            throw std::runtime_error("invalid music cue state");
        const auto &witness = at1_native_music::original_cue_witness;
        slot.witnessed = witness.enabled && witness.member == slot.member;
        fetch_music(index, true);
        if (!slot.stream || !slot.stream->chunks[0].frames)
            throw std::runtime_error("unable to restore active music cue");
    }
}
}
