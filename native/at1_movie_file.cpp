#include "at1_movie_file.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ps2::at1_movie_file {
namespace {

constexpr std::uint32_t slot_base = 0x8e9150;
constexpr std::uint32_t slot_size = 72;
constexpr std::uint32_t slot_count = 40;
constexpr std::uint32_t synchronous_reads = 0x8e9dd4;
constexpr std::size_t path_limit = 512;
using Bytes = std::vector<std::uint8_t>;

enum class Status : std::uint8_t { idle, ready, pending, error };

struct Range {
    std::uint32_t offset{}, size{}, destination{}, requested{};
};

struct Pending {
    Range range;
    std::shared_ptr<std::atomic_bool> canceled;
    std::future<Bytes> result;
};

// DVCI calls remain on the EE owner. The worker only reads file bytes from
// a retained mount. It never writes to the decoder's buffer.
class Reader {
    struct Job {
        disc::NativeFile file;
        Range range;
        std::promise<Bytes> completion;
        std::shared_ptr<std::atomic_bool> canceled;
    };

public:
    ~Reader() {
        if (!thread_.joinable()) return;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        available_.notify_one();
        thread_.join();
    }

    Pending submit(disc::NativeFile file, Range range) {
        Job job{std::move(file), range, {}, std::make_shared<std::atomic_bool>(false)};
        Pending pending{range, job.canceled, job.completion.get_future()};
        if (!range.size) {
            job.completion.set_value(Bytes{});
            return pending;
        }
        {
            std::lock_guard lock(mutex_);
            std::erase_if(waiting_, [](const Job &item) { return item.canceled->load(); });
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
            waiting_.push_back(std::move(job));
        }
        available_.notify_one();
        return pending;
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            available_.wait(lock, [&] { return stopping_ || !waiting_.empty(); });
            if (stopping_) return;
            auto job = std::move(waiting_.front());
            waiting_.pop_front();
            if (job.canceled->load()) continue;
            lock.unlock();
            try {
                Bytes bytes(job.range.size);
                job.file.read(job.range.offset, bytes.data(), bytes.size());
                job.completion.set_value(std::move(bytes));
            } catch (...) {
                job.completion.set_exception(std::current_exception());
            }
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable available_;
    std::deque<Job> waiting_;
    std::thread thread_;
    bool stopping_{};
};

struct File {
    std::string name;
    disc::NativeFile source;
    Status status{};
    std::uint64_t cursor{}, completed{};
    std::optional<Pending> pending;
};

Reader reader;
std::array<std::optional<File>, slot_count> opened;

std::uint32_t address(unsigned index) { return slot_base + index * slot_size; }

std::optional<unsigned> slot_index(std::uint32_t at) {
    if (at < slot_base || at >= address(slot_count) || (at - slot_base) % slot_size) return {};
    return (at - slot_base) / slot_size;
}

File *owned(std::uint32_t at) {
    const auto index = slot_index(at);
    return index && opened[*index] ? &*opened[*index] : nullptr;
}

std::string_view guest_name(std::uint32_t at) {
    const auto offset = ram_address::offset(at);
    if (!at || offset >= kRamSize) return {};
    const auto *start = reinterpret_cast<const char *>(PS2_RAM + offset);
    const auto limit = std::min<std::size_t>(path_limit, kRamSize - offset);
    const auto *end = static_cast<const char *>(std::memchr(start, 0, limit));
    return end ? std::string_view(start, end) : std::string_view{};
}

bool movie_name(std::string_view name) {
    const auto stem = name.substr(0, name.find(';'));
    if (stem.size() < 4) return false;
    const auto suffix = stem.substr(stem.size() - 4);
    return suffix[0] == '.' && (suffix[1] == 's' || suffix[1] == 'S') &&
           (suffix[2] == 'f' || suffix[2] == 'F') && (suffix[3] == 'd' || suffix[3] == 'D');
}

bool finish(Cpu &cpu, std::uint32_t result = 0) {
    cpu.r[2].sd[0] = static_cast<std::int32_t>(result);
    cpu.pc = cpu.r[31].w[0];
    return true;
}

bool aligned_file(const disc::NativeFile &source) {
    return source.read && source.size != 0 && source.size <= UINT32_MAX && source.size % disc::kSector == 0;
}

void discard(File &file) {
    if (file.pending) file.pending->canceled->store(true);
    file.pending.reset();
}

bool valid(const File &file, Range range) {
    return range.offset <= file.source.size && range.size <= file.source.size - range.offset &&
           (range.offset % disc::kSector) == 0 && (range.size % disc::kSector) == 0 &&
           range.destination < kRamSize && range.size <= kRamSize - range.destination &&
           range.requested >= range.size / disc::kSector && range.requested <= INT32_MAX;
}

void complete(File &file, bool block) {
    if (!file.pending) return;
    if (!disc::native_read_current(file.source.mount)) {
        discard(file);
        file.status = Status::error;
        return;
    }
    if (!block && file.pending->result.wait_for(std::chrono::seconds::zero()) != std::future_status::ready) return;
    auto pending = std::move(*file.pending);
    file.pending.reset();
    try {
        const auto bytes = pending.result.get();
        if (bytes.size() != pending.range.size || !valid(file, pending.range))
            throw std::runtime_error("invalid movie read result");
        if (!bytes.empty()) copy_to_ram(pending.range.destination, bytes.data(), bytes.size());
        file.cursor += pending.range.size;
        file.completed = block ? std::uint64_t{pending.range.requested} * disc::kSector : pending.range.size;
        file.status = Status::ready;
    } catch (const std::exception &) {
        file.status = Status::error;
    }
}

}

bool exists(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    if (!movie_name(name)) return false;
    return finish(cpu, aligned_file(disc::open_native_movie(std::string(name))));
}

bool size(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    if (!movie_name(name)) return false;
    const auto file = disc::open_native_movie(std::string(name));
    return finish(cpu, aligned_file(file) ? static_cast<std::uint32_t>(file.size) : 0u);
}

bool open(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    if (!movie_name(name)) return false;
    if (cpu.r[6].w[0] != 0) return finish(cpu);
    auto source = disc::open_native_movie(std::string(name));
    if (!aligned_file(source)) return finish(cpu);
    for (unsigned index = slot_count; index-- > 0;) {
        const auto at = address(index);
        if (ld8(at) != 0) continue;
        if (opened[index]) discard(*opened[index]);
        opened[index].emplace(File{std::string(name), std::move(source), Status::idle, 0, 0, {}});
        fill_ram(at, 0, slot_size);
        st8(at, 1);
        return finish(cpu, at);
    }
    return finish(cpu);
}

bool close(Cpu &cpu) {
    const auto at = cpu.r[4].w[0];
    auto *file = owned(at);
    if (!file) return false;
    discard(*file);
    opened[*slot_index(at)].reset();
    fill_ram(at, 0, slot_size);
    return finish(cpu);
}

bool seek(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return false;
    const auto amount = static_cast<std::int32_t>(cpu.r[5].w[0]);
    std::int64_t sectors = file->cursor / disc::kSector;
    switch (cpu.r[6].w[0]) {
    case 0: sectors = amount; break;
    case 1: sectors += amount; break;
    case 2: sectors = static_cast<std::int64_t>(file->source.size / disc::kSector) + amount; break;
    default: break;
    }
    sectors = std::clamp<std::int64_t>(sectors, 0, file->source.size / disc::kSector);
    file->cursor = static_cast<std::uint64_t>(sectors) * disc::kSector;
    file->completed = 0;
    return finish(cpu, static_cast<std::uint32_t>(sectors));
}

bool tell(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    return file && finish(cpu, static_cast<std::uint32_t>(file->cursor / disc::kSector));
}

bool read(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return false;
    const auto sectors = static_cast<std::int32_t>(cpu.r[5].w[0]);
    const auto buffer = cpu.r[6].w[0];
    if (!buffer || sectors < 0 || file->status == Status::pending) return finish(cpu);
    if (!sectors) {
        file->status = Status::ready;
        return finish(cpu);
    }
    if (!disc::native_read_current(file->source.mount)) {
        file->status = Status::error;
        return finish(cpu);
    }
    const auto position = std::min(file->cursor, file->source.size);
    const auto remaining = (file->source.size - position) / disc::kSector;
    const auto admitted = static_cast<std::uint32_t>(std::min<std::uint64_t>(sectors, remaining));
    const Range range{static_cast<std::uint32_t>(position), admitted * disc::kSector, ram_address::offset(buffer),
                      static_cast<std::uint32_t>(sectors)};
    if (!valid(*file, range)) {
        file->status = Status::error;
        return finish(cpu);
    }
    try {
        file->pending.emplace(reader.submit(file->source, range));
    } catch (const std::exception &) {
        file->status = Status::error;
        return finish(cpu);
    }
    file->status = Status::pending;
    if (ld32(synchronous_reads) != 1) return finish(cpu, admitted);
    complete(*file, true);
    return finish(cpu, file->status == Status::ready ? static_cast<std::uint32_t>(sectors) : 0u);
}

bool pump(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return false;
    complete(*file, false);
    cpu.pc = cpu.r[31].w[0];
    return true;
}

bool stop(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return false;
    if (file->status >= Status::pending) {
        discard(*file);
        file->status = Status::idle;
        file->completed = 0;
    }
    return finish(cpu);
}

bool status(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    return file && finish(cpu, static_cast<std::uint32_t>(file->status));
}

bool completed_bytes(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    return file && finish(cpu, file->status == Status::ready ? static_cast<std::uint32_t>(file->completed) : 0);
}

bool control(Cpu &cpu) {
    const auto command = cpu.r[5].w[0];
    if (command == 203 || command == 205) {
        const auto name = guest_name(cpu.r[4].w[0]);
        if (!movie_name(name)) return false;
        return finish(cpu, disc::native_movie_sector(std::string(name)).value_or(0));
    }
    const auto *file = owned(cpu.r[4].w[0]);
    if (!file) return false;
    if (command == 200) return finish(cpu, static_cast<std::uint32_t>(file->completed >> 32));
    if (command == 201) return finish(cpu, static_cast<std::uint32_t>(file->completed));
    return finish(cpu, command == 299);
}

void reset() {
    for (auto &file : opened) {
        if (file) discard(*file);
        file.reset();
    }
}

void source_state(ps2::state::Stream &stream) {
    stream.tag("movie-io");
    if (stream.loading()) reset();
    for (unsigned index = 0; index != slot_count; ++index) {
        auto &slot = opened[index];
        bool active = slot.has_value();
        stream.pod(active);
        if (!active) continue;
        auto &file = stream.saving() ? *slot : slot.emplace();
        const auto length = stream.count(file.name.size());
        if (!length || length >= path_limit) throw std::runtime_error("invalid movie path in checkpoint");
        if (stream.loading()) file.name.resize(length);
        stream.bytes(file.name.data(), length);
        std::uint64_t size = file.source.size;
        stream.pod(size);
        stream.pod(file.status);
        stream.pod(file.cursor);
        stream.pod(file.completed);
        if (stream.loading()) {
            file.source = disc::open_native_movie(file.name);
            if (!movie_name(file.name) || !aligned_file(file.source) || size != file.source.size ||
                file.status > Status::error || file.cursor > size * 2 || file.cursor % disc::kSector ||
                file.completed % disc::kSector || ld8(address(index)) != 1)
                throw std::runtime_error("invalid movie file checkpoint");
        }
        if (file.status != Status::pending) continue;
        Range range = stream.saving() ? file.pending->range : Range{};
        stream.pod(range.offset);
        stream.pod(range.size);
        stream.pod(range.destination);
        stream.pod(range.requested);
        if (stream.loading()) {
            if (!valid(file, range))
                throw std::runtime_error("invalid movie read checkpoint");
            file.pending.emplace(reader.submit(file.source, range));
        }
    }
}

}
