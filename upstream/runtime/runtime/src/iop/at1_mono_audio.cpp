#include "at1_mono_audio.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include "native_adx.hpp"
#include "spu2.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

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

struct Member {
    std::uint32_t offset{}, bytes{};
};
struct Bank {
    disc::NativeFile file;
    std::vector<Member> members;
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
    disc::NativeFile file;
    Member range;
    std::vector<std::int16_t> pcm;
    std::uint32_t sample_rate{};
    std::atomic<bool> ready{false};

    void read() noexcept {
        try {
            std::vector<std::uint8_t> encoded(range.bytes);
            file.read(range.offset, encoded.data(), encoded.size());
            sample_rate = iop::native_adx::decode_mono(encoded, pcm);
        } catch (const std::exception &) {
            pcm.clear();
        }
        ready.store(true, std::memory_order_release);
    }
};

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

    void set(unsigned slot, std::shared_ptr<Load> request) {
        {
            std::lock_guard lock(mutex_);
            queue_[slot] = {std::move(request), order_++};
        }
        wake_.notify_one();
    }

private:
    struct Request {
        std::shared_ptr<Load> load;
        std::uint64_t order{};
    };

    void run() {
        for (;;) {
            std::shared_ptr<Load> load;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || queue_[0].load || queue_[1].load; });
                if (stop_) return;
                const unsigned slot = !queue_[0].load || (queue_[1].load && queue_[1].order < queue_[0].order);
                load = std::move(queue_[slot].load);
            }
            load->read();
        }
    }

    std::array<Request, slot_count> queue_{};
    std::uint64_t order_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{};
    std::thread thread_;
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
    std::vector<std::int16_t> pcm;
};

std::unique_ptr<Loader> loader;
std::array<Bank, archives.size()> banks;
std::array<Slot, slot_count> slots;
std::uint64_t game_tick{};
std::uint64_t mount{};
bool initialized{};

void silence(Slot &slot) {
    const unsigned index = static_cast<unsigned>(&slot - slots.data());
    if (slot.request && loader) loader->set(index, {});
    slot.request.reset();
    slot.pcm = std::vector<std::int16_t>{};
    slot.phase = Phase::ended;
}

void fetch(unsigned index, bool immediate = false) {
    auto &slot = slots[index];
    const auto &bank = banks[slot.bank - 1];
    if (slot.member >= bank.members.size()) {
        silence(slot);
        return;
    }
    slot.request = std::make_shared<Load>();
    slot.request->file = bank.file;
    slot.request->range = bank.members[slot.member];
    if (immediate) slot.request->read();
    else loader->set(index, slot.request);
}

bool ready(Slot &slot) {
    if (!slot.request || !slot.request->ready.load(std::memory_order_acquire)) return false;
    if (slot.request->file.mount != mount || !slot.request->sample_rate) {
        silence(slot);
        return false;
    }
    // CRI_ADXI +0x98a8 computes a Q15 source step. The 2x path
    // (+0xa3bc) emits its last carried sample after the last midpoint.
    const auto rate = slot.request->sample_rate;
    slot.sample_step = rate * phase_one / mixer_rate;
    const auto source_extent = std::uint64_t(slot.request->pcm.size()) * phase_one;
    slot.output_limit = (source_extent + slot.sample_step - 1) / slot.sample_step + (rate == mixer_rate / 2);
    if (slot.output_frame >= slot.output_limit) {
        silence(slot);
        return false;
    }
    slot.pcm = std::move(slot.request->pcm);
    slot.request.reset();
    slot.phase = Phase::playing;
    return true;
}

bool mix(std::int32_t *mono, std::size_t frames) {
    if (!initialized || !disc::native_read_current(mount)) return false;
    bool produced = false;
    for (auto &slot : slots) {
        if (slot.phase == Phase::queued) ready(slot);
        if (slot.phase != Phase::playing || slot.paused) continue;
        // Both retail paths start with a carried zero. The fractional-rate
        // path (+0xaca8) advances the source only when the phase crosses 1.
        const auto count = std::min(frames, slot.output_limit - slot.output_frame);
        auto phase = std::uint64_t(slot.output_frame) * slot.sample_step;
        for (std::size_t i = 0; i < count; ++i, phase += slot.sample_step) {
            const auto index = phase >> 15;
            const auto fraction = static_cast<std::int32_t>(phase & (phase_one - 1));
            const std::int32_t previous = index ? slot.pcm[index - 1] : 0;
            auto sample = previous;
            if (fraction) sample += ((slot.pcm[index] - previous) * fraction) >> 15;
            mono[i] += (sample * slot.gain) >> 8;
        }
        slot.output_frame += count;
        produced |= count != 0;
        if (slot.output_frame == slot.output_limit) silence(slot);
    }
    return produced;
}

void set_gain(Slot &slot, std::int16_t attenuation) {
    slot.attenuation = attenuation;
    const auto db = std::clamp<std::int32_t>(attenuation, -999, 0);
    // The retail EE lookup at 0x8EF350 truncates its 256-scaled amplitude.
    // CRI_ADXI clamps that value to 255 before rounding the center pan gain.
    const auto volume = static_cast<std::int32_t>(256.0 * std::pow(10.0, db / 200.0));
    const auto cri_volume = std::min(volume, 255);
    slot.gain = (cri_volume * 180 + 127) / 255;
}

bool returned(Cpu &cpu) {
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}
}

void reset() {
    for (auto &slot : slots) silence(slot);
    slots = {};
    banks = {};
    game_tick = mount = 0;
    initialized = false;
    iop::spu2::set_native_mono_input(nullptr);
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
    if (!loader) loader = std::make_unique<Loader>();
    initialized = true;
    iop::spu2::set_native_mono_input(mix);
}

bool start(Cpu &cpu) {
    const auto bank = cpu.r[4].w[0];
    if (!bank) return false;
    const auto member = cpu.r[5].w[0];
    if (!initialized || !disc::native_read_current(mount) ||
        bank > banks.size() || member >= banks[bank - 1].members.size())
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
    if (!bank) return false;
    const auto option = cpu.r[4].w[0];
    const auto member = cpu.r[6].w[0];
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
    if (!cpu.r[4].w[0]) return false;
    const auto filter = cpu.r[5].w[0];
    for (auto &slot : slots)
        if (filter == UINT32_MAX || (slot.phase != Phase::inactive && slot.member == filter))
            set_gain(slot, static_cast<std::int16_t>(cpu.r[6].w[0]));
    return returned(cpu);
}

void heartbeat() {
    ++game_tick;
    for (auto &slot : slots)
        if (slot.phase == Phase::ended) slot.phase = Phase::inactive;
}

void source_state(state::Stream &s) {
    s.tag("mono-adx");
    bool active = initialized;
    s.pod(active);
    if (s.loading()) {
        if (active) initialize();
        else reset();
    }
    s.pod(game_tick);
    for (unsigned index = 0; index < slots.size(); ++index) {
        auto &slot = slots[index];
        s.pod(slot.phase);
        s.pod(slot.bank);
        s.pod(slot.member);
        s.pod(slot.output_frame);
        s.pod(slot.start_tick);
        s.pod(slot.attenuation);
        s.pod(slot.paused);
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
}
}
