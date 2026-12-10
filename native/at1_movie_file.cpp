#include "at1_movie_file.hpp"
#include "at1_movie_read_source.hpp"
#include "at1_archive_io.hpp"
#include "iop/read_deadline.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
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
using iop::kernel::DiscReadDeadline;

enum class Status : std::uint8_t { idle, ready, pending, error };

struct Range {
    std::uint32_t offset{}, size{}, destination{}, requested{};
};

struct Pending {
    Range range;
    DiscReadDeadline deadline;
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

    Pending submit(disc::NativeFile file, Range range, DiscReadDeadline deadline) {
        Job job{std::move(file), range, {}, std::make_shared<std::atomic_bool>(false)};
        Pending pending{range, deadline, job.canceled, job.completion.get_future()};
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
        for (;;) {
            std::optional<Job> job;
            {
                std::unique_lock lock(mutex_);
                available_.wait(lock, [&] { return stopping_ || !waiting_.empty(); });
                if (stopping_) return;
                job.emplace(std::move(waiting_.front()));
                waiting_.pop_front();
            }
            if (job->canceled->load()) continue;
            try {
                Bytes bytes(job->range.size);
                job->file.read(job->range.offset, bytes.data(), bytes.size());
                job->completion.set_value(std::move(bytes));
            } catch (...) {
                job->completion.set_exception(std::current_exception());
            }
            // The completed source can be the last owner of a whole mount.
            // Release it before reacquiring the lock used by new admissions.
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
    bool source_transport{};
    std::uint32_t first_sector{};
};

Reader reader;
std::array<std::optional<File>, slot_count> opened;
std::uint64_t pending_slots{};
std::uint64_t source_slots{};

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
    return at ? ram_c_string(ram_address::offset(at),path_limit) : std::string_view{};
}

void finish(Cpu &cpu, std::uint32_t result = 0) {
    cpu.r[2].sd[0] = static_cast<std::int32_t>(result);
    cpu.pc = cpu.r[31].w[0];
}

bool aligned_file(const disc::NativeFile &source) {
    return source.read && source.size != 0 && source.size <= UINT32_MAX && source.size % disc::kSector == 0;
}

constexpr std::uint64_t slot_bit(unsigned index) { return std::uint64_t{1} << index; }

void begin_read(unsigned index, Range range, DiscReadDeadline deadline) {
    auto &file = *opened[index];
    file.pending.emplace(reader.submit(file.source, range, deadline));
    file.status = Status::pending;
    pending_slots |= slot_bit(index);
}

void discard(unsigned index) {
    auto &file = *opened[index];
    if (file.pending) file.pending->canceled->store(true);
    file.pending.reset();
    pending_slots &= ~slot_bit(index);
}

bool valid(const File &file, Range range) {
    return range.requested && range.requested <= INT32_MAX && range.offset <= file.source.size &&
           range.offset % disc::kSector == 0 &&
           range.size == std::min(file.source.size - range.offset, std::uint64_t{range.requested} * disc::kSector) &&
           range.destination < kRamSize && range.size <= kRamSize - range.destination;
}

void complete(unsigned index, bool synchronous) {
    auto &file = *opened[index];
    if (!disc::native_read_current(file.source.mount)) {
        discard(index);
        file.status = Status::error;
        return;
    }
    if (!synchronous && !file.pending->deadline.due()) return;
    auto pending = std::move(*file.pending);
    file.pending.reset();
    pending_slots &= ~slot_bit(index);
    try {
        const auto bytes = pending.result.get();
        if (bytes.size() != pending.range.size || !valid(file, pending.range))
            throw std::runtime_error("invalid movie read result");
        if (!bytes.empty()) copy_to_ram(pending.range.destination, bytes.data(), bytes.size());
        file.cursor += pending.range.size;
        file.completed = synchronous ? std::uint64_t{pending.range.requested} * disc::kSector : pending.range.size;
        file.status = Status::ready;
    } catch (const std::exception &) {
        file.status = Status::error;
    }
}

}

void exists(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    return finish(cpu, aligned_file(disc::open_native_movie(std::string(name))));
}

void require_game(Cpu &cpu) {
    disc::require_installed_game();
    finish(cpu);
}

void no_catalog(Cpu &cpu) { finish(cpu); }

bool before_source(Cpu &cpu, SourceAction action) {
    const auto handle = cpu.r[4].w[0];
    const bool current = action == SourceAction::status || action == SourceAction::completed_bytes;
    if (current ? source_current(handle) : source_slot(handle)) {
        if (action == SourceAction::close || action == SourceAction::stop) cancel_source(handle);
        return false;
    }
    // A checkpoint can retain an accepted native read without a guest request.
    // Its host file owns the callbacks until close; authored CRI slots proceed.
    switch (action) {
    case SourceAction::close: close(cpu); break;
    case SourceAction::seek: seek(cpu); break;
    case SourceAction::tell: tell(cpu); break;
    case SourceAction::stop: stop(cpu); break;
    case SourceAction::status: status(cpu); break;
    case SourceAction::completed_bytes: completed_bytes(cpu); break;
    }
    return true;
}

void read_source_slot(Cpu &cpu) {
    const auto handle = cpu.r[16].w[0];
    cpu.r[2].sd[0] = source_slot(handle) ? static_cast<std::int8_t>(ld8(handle)) : 0;
}

void bind_source_request(Cpu &cpu) {
    bind_source_request(ld32(cpu.r[29].w[0]), cpu.r[17].w[0]);
}

void select_source_request(Cpu &cpu) {
    const auto frame = cpu.r[29].w[0];
    select_source_request(ld32(frame + 112) == 0x3b1ee8u ? ld32(frame + 32) : 0u);
}

void size(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    const auto file = disc::open_native_movie(std::string(name));
    return finish(cpu, aligned_file(file) ? static_cast<std::uint32_t>(file.size) : 0u);
}

void open(Cpu &cpu) {
    const auto name = guest_name(cpu.r[4].w[0]);
    if (cpu.r[6].w[0] != 0) return finish(cpu);
    auto source = disc::open_native_movie(std::string(name));
    if (!aligned_file(source)) return finish(cpu);
    for (unsigned index = slot_count; index-- > 0;) {
        if (opened[index]) continue;
        opened[index].emplace(File{std::string(name), std::move(source), Status::idle, 0, 0, {}});
        return finish(cpu, address(index));
    }
    return finish(cpu);
}

void open_source(Cpu &cpu) {
    open(cpu);
    const auto handle = cpu.r[2].w[0];
    if (!handle) return;
    const auto index = *slot_index(handle);
    auto &file = *opened[index];
    const auto sector = disc::native_movie_sector(file.name);
    if (!sector || !disc::native_read_current(file.source.mount)) {
        opened[index].reset();
        return finish(cpu);
    }
    // The original DVCI record is also the ABI of the CRI request worker.
    const std::array<std::uint8_t, slot_size> empty{};
    copy_to_ram(handle, empty.data(), empty.size());
    st32(handle + 4, static_cast<std::uint32_t>(file.source.size));
    st32(handle + 8, static_cast<std::uint32_t>(file.source.size / disc::kSector));
    st32(handle + 32, *sector);
    st32(handle + 36, static_cast<std::uint32_t>(file.source.size));
    st8(handle, 1);
    file.first_sector = *sector;
    file.source_transport = true;
    source_slots |= slot_bit(index);
}

bool source_slot(std::uint32_t handle) {
    const auto *file = owned(handle);
    return file && file->source_transport;
}

bool has_source_files() { return source_slots != 0; }

bool source_current(std::uint32_t handle) {
    const auto *file = owned(handle);
    return file && file->source_transport && disc::native_read_current(file->source.mount);
}

disc::NativeFile source_file(std::uint32_t handle, const std::string &name, std::uint32_t first_sector) {
    const auto *file = owned(handle);
    return source_current(handle) && file->name == name && file->first_sector == first_sector
        ? file->source : disc::NativeFile{};
}

bool source_read(Cpu &cpu) {
    const auto handle = cpu.r[4].w[0];
    const auto *file = owned(handle);
    if (!file || !file->source_transport) {
        read(cpu);
        return false;
    }
    const auto count = cpu.r[5].sd[0];
    // The original 0x3B3A98 exits before acquiring a CRI descriptor for these
    // calls. In particular a second call cannot invalidate the pending DMA.
    if (count <= 0 || !cpu.r[6].d[0] || ld8(handle + 2) == static_cast<std::uint8_t>(Status::pending))
        return true;
    const auto cursor = ld32(handle + 12);
    const auto capacity = file->source.size / disc::kSector;
    const auto offset = ram_address::offset(cpu.r[6].w[0]);
    const auto admitted = cursor < capacity
        ? std::min<std::uint64_t>(count, capacity - cursor) : 0;
    if (!disc::native_read_current(file->source.mount) || cursor > capacity ||
        offset >= kRamSize || admitted * disc::kSector > kRamSize - offset) {
        st8(handle + 2, static_cast<std::uint8_t>(Status::error));
        finish(cpu);
        return false;
    }
    return true;
}

void bind_source_request(std::uint32_t handle, std::uint32_t request) {
    const auto *file = owned(handle);
    if (!file || !file->source_transport) return;
    if (ld32(handle + 28) != request)
        throw std::runtime_error("DVCI request owner changed at activation");
    const auto lsn = ld32(request + 8);
    const auto count = ld32(request + 12);
    const auto destination = ram_address::offset(ld32(request + 16));
    const auto cursor = ld32(handle + 12);
    if (std::uint64_t{file->first_sector} + cursor != lsn ||
        (std::uint64_t{cursor} + count) * disc::kSector > file->source.size ||
        count != ld32(handle + 16) || destination != ram_address::offset(ld32(handle + 24)) ||
        destination >= kRamSize || std::uint64_t{count} * disc::kSector > kRamSize - destination)
        throw std::runtime_error("invalid DVCI source request");
    at1_movie_read_source::bind(handle, request, file->name, file->source, file->first_sector,
                                lsn, count, destination);
}

void select_source_request(std::uint32_t request) {
    at1_movie_read_source::select_request(request);
}

void cancel_source(std::uint32_t handle) {
    if (source_slot(handle)) at1_movie_read_source::cancel(handle);
}

void retire_source(std::uint32_t handle) {
    if (source_slot(handle)) at1_movie_read_source::discard(handle);
}

void release_source(std::uint32_t handle) {
    if (!source_slot(handle)) return;
    retire_source(handle);
    const auto index = *slot_index(handle);
    source_slots &= ~slot_bit(index);
    opened[index].reset();
}

void close(Cpu &cpu) {
    const auto index = slot_index(cpu.r[4].w[0]);
    if (index && opened[*index]) {
        discard(*index);
        opened[*index].reset();
    }
    return finish(cpu);
}

void seek(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return finish(cpu);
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

void tell(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    finish(cpu, file ? static_cast<std::uint32_t>(file->cursor / disc::kSector) : 0u);
}

void read(Cpu &cpu) {
    const auto index = slot_index(cpu.r[4].w[0]);
    if (!index || !opened[*index]) return finish(cpu);
    auto &file = *opened[*index];
    const auto sectors = static_cast<std::int32_t>(cpu.r[5].w[0]);
    const auto buffer = cpu.r[6].w[0];
    if (!buffer || sectors < 0 || file.status == Status::pending) return finish(cpu);
    if (!disc::native_read_current(file.source.mount)) {
        file.status = Status::error;
        return finish(cpu);
    }
    if (!sectors) {
        file.status = Status::ready;
        return finish(cpu);
    }
    const auto position = std::min(file.cursor, file.source.size);
    const auto remaining = (file.source.size - position) / disc::kSector;
    const auto admitted = static_cast<std::uint32_t>(std::min<std::uint64_t>(sectors, remaining));
    const Range range{static_cast<std::uint32_t>(position), admitted * disc::kSector, ram_address::offset(buffer),
                      static_cast<std::uint32_t>(sectors)};
    if (!valid(file, range)) {
        file.status = Status::error;
        return finish(cpu);
    }
    // Retail N command 0x01 first synchronizes the IOP at RPC admission.
    sync_iop();
    try {
        begin_read(*index, range, DiscReadDeadline::after(iop::kernel::cdvdfsv_read_cycles(admitted)));
    } catch (const std::exception &) {
        file.status = Status::error;
        return finish(cpu);
    }
    if (ld32(synchronous_reads) != 1) return finish(cpu, admitted);
    complete(*index, true);
    return finish(cpu, file.status == Status::ready ? admitted : 0u);
}

bool service_source(Cpu &cpu) {
    // This is the original DVCI device service. The archive status poll
    // at 0x1028D0 runs separately and only observes a granted member.
    at1_archive_io::service_device();
    for (auto work = pending_slots; work; work &= work - 1)
        complete(std::countr_zero(work), false);
    if (has_source_files()) return true;
    cpu.pc = cpu.r[31].w[0];
    return false;
}

void pump(Cpu &cpu) {
    service_source(cpu);
    cpu.pc = cpu.r[31].w[0];
}

void stop(Cpu &cpu) {
    const auto index = slot_index(cpu.r[4].w[0]);
    if (index && opened[*index] && opened[*index]->status >= Status::pending) {
        discard(*index);
        opened[*index]->status = Status::idle;
        opened[*index]->completed = 0;
    }
    return finish(cpu);
}

void status(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    if (!file) return finish(cpu);
    const auto value = disc::native_read_current(file->source.mount) ? file->status : Status::error;
    finish(cpu, static_cast<std::uint32_t>(value));
}

void completed_bytes(Cpu &cpu) {
    auto *file = owned(cpu.r[4].w[0]);
    finish(cpu, file && file->status == Status::ready && disc::native_read_current(file->source.mount)
                   ? static_cast<std::uint32_t>(file->completed) : 0u);
}

void control(Cpu &cpu) {
    const auto command = cpu.r[5].w[0];
    if (command == 203 || command == 205) {
        const auto name = guest_name(cpu.r[4].w[0]);
        return finish(cpu, disc::native_movie_sector(std::string(name)).value_or(0));
    }
    const auto *file = owned(cpu.r[4].w[0]);
    if (!file) return finish(cpu);
    if (command == 200 || command == 201) {
        if (!disc::native_read_current(file->source.mount)) return finish(cpu);
        if (file->source_transport) {
            const auto bytes = std::uint64_t{ld32(cpu.r[4].w[0] + 20)} * disc::kSector;
            return finish(cpu, static_cast<std::uint32_t>(command == 200 ? bytes >> 32 : bytes));
        }
        return finish(cpu, command == 200 ? static_cast<std::uint32_t>(file->completed >> 32) :
                      static_cast<std::uint32_t>(file->completed));
    }
    return finish(cpu, command == 299);
}

void reset() {
    source_slots = 0;
    for (unsigned index = 0; index != slot_count; ++index) {
        if (!opened[index]) continue;
        discard(index);
        opened[index].reset();
    }
}

bool has_pending_reads() { return pending_slots != 0; }

void source_state(ps2::state::Stream &stream) {
    stream.tag("movie-io");
    if (stream.loading()) reset();
    for (unsigned index = 0; index != slot_count; ++index) {
        auto &slot = opened[index];
        bool active = slot.has_value();
        stream.pod(active);
        if (!active) continue;
        auto &file = stream.saving() ? *slot : slot.emplace();
        if (stream.saving() && !disc::native_read_current(file.source.mount))
            throw std::runtime_error("movie layout changed during checkpoint");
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
            if (!aligned_file(file.source) || size != file.source.size ||
                file.status > Status::error || file.cursor > size * 2 || file.cursor % disc::kSector ||
                file.completed % disc::kSector || file.completed > std::uint64_t{INT32_MAX} * disc::kSector)
                throw std::runtime_error("invalid movie file checkpoint");
        }
        stream.pod(file.source_transport);
        if (file.source_transport) {
            if (stream.loading()) {
                const auto sector = disc::native_movie_sector(file.name);
                const auto handle = address(index);
                if (!sector || ld8(handle) != 1 || ld32(handle + 32) != *sector ||
                    ld32(handle + 4) != size || ld32(handle + 8) != size / disc::kSector ||
                    file.status != Status::idle)
                    throw std::runtime_error("invalid DVCI source checkpoint");
                file.first_sector = *sector;
                source_slots |= slot_bit(index);
            }
            continue;
        }
        if (file.status != Status::pending) continue;
        Range range = stream.saving() ? file.pending->range : Range{};
        stream.pod(range.offset);
        stream.pod(range.size);
        stream.pod(range.destination);
        stream.pod(range.requested);
        auto deadline = stream.saving() ? file.pending->deadline : DiscReadDeadline{};
        deadline.state(stream, iop::kernel::cdvdfsv_read_cycles(range.size / disc::kSector));
        if (stream.loading()) {
            if (!valid(file, range)) throw std::runtime_error("invalid movie read checkpoint");
            begin_read(index, range, deadline);
        }
    }
}

}
