#include "at1_archive_io.hpp"
#include "at1_archive_lookahead.hpp"
#include "at1_battle_materials.hpp"
#include "iop/read_deadline.hpp"
#include "ps2/system.hpp"
#include "ps2/cpu.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/at1_hitch_history.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <future>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace ps2::at1_archive_io {
namespace {
constexpr std::uint32_t archive_rows = 0x3e6d88, archive_count = 2805;
constexpr std::uint32_t cache_rows = 0xacd688, cache_count = 2900, cache_base = 0xacd664;
constexpr std::uint32_t ready_bit = 0x10000;
using Bytes = std::vector<std::uint8_t>;
using Lease = std::shared_ptr<const Bytes>;

bool guest_span(std::uint32_t address, std::uint32_t bytes) {
    return address >= 0x100000 && address < kRamSize && bytes <= kRamSize - address;
}

constexpr std::uint32_t guest_name_bytes = 64;
std::string_view guest_name(std::uint32_t address) {
    if (!guest_span(address, 1)) return {};
    const auto available = std::min<std::uint32_t>(guest_name_bytes, kRamSize - address);
    return ram_c_string(address,available);
}

struct CacheTarget {
    disc::ArchiveMember member;
    std::uint32_t slot;
};

struct Borrow {
    std::uint32_t row, address;
};

std::optional<Borrow> live_borrow(CacheTarget target) {
    if (target.slot >= cache_count) return {};
    const auto row = cache_rows + 24 * target.slot;
    const auto sector = static_cast<std::int16_t>(ld16(row + 10));
    const auto bytes = ld32(row + 20);
    if (sector < 0 || bytes != target.member.bytes ||
        std::uint32_t(ld16(row + 12)) * 2048 < bytes || (ld32(row + 12) & ready_bit)) return {};
    const auto identity = disc::archive_member(guest_name(ld32(row)));
    if (!identity || identity->ordinal != target.member.ordinal || identity->bytes != bytes) return {};
    const auto base = ld32(cache_base);
    if (!guest_span(base, 1)) return {};
    const auto address = base + std::uint32_t(sector) * 2048;
    if (!guest_span(address, bytes)) return {};
    return Borrow{row, address};
}

Lease read(const disc::ArchiveRead &source, std::uint32_t size) {
    if (!source.read) throw std::runtime_error("named archive source unavailable");
    auto bytes = source.read();
    if (!bytes || bytes->size() != size)
        throw std::runtime_error("named archive source extent changed");
    return bytes;
}

// The worker owns a mounted-resource lease. A canceled job cannot publish;
// the mount can retain the immutable payload after the guest releases it.
class Worker {
    struct Job {
        disc::ArchiveRead source;
        std::uint32_t bytes;
        std::promise<Lease> result;
    };
public:
    ~Worker() {
        if (!thread_.joinable()) return;
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        thread_.join();
    }

    std::future<Lease> submit(disc::ArchiveRead source, std::uint32_t bytes) {
        std::optional<Job> job(std::in_place, std::move(source), bytes, std::promise<Lease>{});
        auto result = job->result.get_future();
        {
            const std::lock_guard lock(mutex_);
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
            // A displaced job belongs to a canceled timeline. Its source may
            // be the last owner of a whole mount, not just of one request.
            next_.swap(job);
        }
        ready_.notify_one();
        return result;
    }

    void cancel_queued() {
        std::optional<Job> retired;
        const std::lock_guard lock(mutex_);
        next_.swap(retired);
    }

private:
    void run() {
        for (;;) {
            std::optional<Job> job;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [&] { return stopping_ || next_.has_value(); });
                if (stopping_) return;
                next_.swap(job);
            }
            try { job->result.set_value(read(job->source, job->bytes)); }
            catch (...) { job->result.set_exception(std::current_exception()); }
            // Release the completed source before reacquiring the slot lock.
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::optional<Job> next_;
    std::thread thread_;
    bool stopping_{};
};

// A single optional job owns only mounted data, never guest RAM or GPU state.
// Demand IO has its own lane: unrelated requests never wait behind a hint.
class WarmWorker {
public:
    ~WarmWorker() {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        if (thread_.joinable()) thread_.join();
    }
    void submit(std::vector<std::function<void()>> plan) {
        const bool available = !plan.empty();
        {
            const std::lock_guard lock(mutex_);
            if (available && !thread_.joinable()) thread_ = std::thread([this] { run(); });
            // A new resolved request supersedes queued predictions. The
            // in-flight read owns its old mount and cannot publish to guest RAM.
            next_.swap(plan);
        }
        if (available) ready_.notify_one();
    }
    // A semantic scene hint never displaces a plan from an actual demand.
    void offer(std::function<void()> job) {
        if(!job)return;
        {
            const std::lock_guard lock(mutex_);
            if(!next_.empty())return;
            if(!thread_.joinable())thread_=std::thread([this]{run();});
            next_.push_back(std::move(job));
        }
        ready_.notify_one();
    }
    void cancel_queued() {submit({});}
private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [&] { return stopping_ || !next_.empty(); });
                if (stopping_) return;
                job=std::move(next_.front());
                next_.erase(next_.begin());
            }
            try { job(); } catch (...) {} // demand reports any actual read failure
        }
    }
    std::mutex mutex_;
    std::condition_variable ready_;
    std::vector<std::function<void()>> next_;
    std::thread thread_;
    bool stopping_{};
};
WarmWorker warm_worker;
at1::archive_lookahead::History warm_history;
std::uint64_t warm_mount{};
at1::archive_lookahead::Root warm_current;

std::uint32_t sectors(std::uint32_t bytes) {
    return bytes / disc::kSector + (bytes % disc::kSector != 0);
}

// 0x39C698 initializes the CRI file handle's transfer limit at +44.
// 0x102AD4 requests ceil(bytes/2048) sectors. Each following service may
// submit the next chunk once the active CDVDFSV command has completed.
constexpr std::uint32_t cri_chunk_sectors = 512;
enum class DevicePhase : std::uint8_t { cri, direct, granted };

struct DriveRead {
    std::uint32_t issued{};
    DevicePhase phase{DevicePhase::cri};
    iop::kernel::DiscReadDeadline deadline;

    void submit(std::uint32_t count) {
        sync_iop();
        deadline = iop::kernel::DiscReadDeadline::after(iop::kernel::cdvdfsv_read_cycles(count));
        issued += count;
    }

    void service(std::uint32_t total) {
        if (phase != DevicePhase::cri || !deadline.due()) return;
        if (issued == total) phase = DevicePhase::granted;
        else submit(std::min(cri_chunk_sectors, total - issued));
    }

    bool ready() const {
        return phase == DevicePhase::granted || (phase == DevicePhase::direct && deadline.due());
    }

    void state(state::Stream &stream, std::uint32_t total) {
        stream.pod(issued);
        stream.pod(phase);
        if (phase > DevicePhase::granted || issued > total || (phase != DevicePhase::cri && issued != total) ||
            (issued < total && issued % cri_chunk_sectors))
            throw std::runtime_error("invalid pending archive read progress");
        const auto chunk = phase == DevicePhase::direct || !issued ? issued : 1 + (issued - 1) % cri_chunk_sectors;
        const auto duration = chunk && phase != DevicePhase::granted ? iop::kernel::cdvdfsv_read_cycles(chunk) : 0;
        deadline.state(stream, duration);
    }
};

struct Pending {
    CacheTarget target;
    std::uint64_t mount;
    DriveRead drive;
    std::future<Lease> result;
};
Worker worker;
std::optional<Pending> pending;

void start(CacheTarget target, disc::ArchiveRead source, DriveRead drive) {
    if (!source.read || pending)
        throw std::runtime_error("cannot admit named archive prefetch");
    const auto mount = source.mount;
    pending.emplace(Pending{target, mount, drive, worker.submit(std::move(source), target.member.bytes)});
}

void publish(Borrow target, const Bytes &bytes) {
    const hitch_history::Scope publication("archive-publish", "ee", 0, target.address, bytes.size(),
                                            std::chrono::milliseconds(1));
    copy_to_ram(target.address, bytes.data(), bytes.size());
    if (target.row) st32(target.row + 12, ld32(target.row + 12) | ready_bit);
}

bool finish(bool block) {
    if (!pending) return false;
    if (!disc::native_read_current(pending->mount)) {
        reset();
        return false;
    }
    const auto destination = live_borrow(pending->target);
    if (!destination) {
        reset();
        return false;
    }
    if (!block && !pending->drive.ready()) return true;

    const auto member = pending->target.member;
    auto result = std::move(pending->result);
    pending.reset();
    Lease bytes;
    {
        const hitch_history::Scope await("archive-await", "ee", 0, member.ordinal, member.bytes,
                                         std::chrono::milliseconds(1));
        bytes = result.get();
    }
    publish(*destination, *bytes);
    return false;
}
}

static auto packed_bound(std::span<const PackedMember> members, std::string_view name) {
    return std::lower_bound(members.begin(), members.end(), name,
        [](const PackedMember &member, std::string_view key) { return guest_name(member.name) < key; });
}

static const PackedMember *find_packed(std::span<const PackedMember> members, std::string_view name) {
    const auto found = packed_bound(members, name);
    return found != members.end() && guest_name(found->name) == name ? &*found : nullptr;
}

ResourceSource resolve(std::span<const PackedMember> members, std::uint32_t logical_name) {
    const auto name = guest_name(logical_name);
    constexpr std::string_view suffix = ".lzr";
    std::array<char, guest_name_bytes - 1 + suffix.size()> key;
    const auto tail = std::copy(name.begin(), name.end(), key.begin());
    std::copy(suffix.begin(), suffix.end(), tail);
    const std::string_view compressed(key.data(), name.size() + suffix.size());
    const auto found = packed_bound(members, compressed);
    const auto packed = [](const PackedMember &m, bool decode) {
        return ResourceSource{ld32(0x409da8 + 12 * m.pack), m.row, decode};
    };
    if (found != members.end() && guest_name(found->name) == compressed) return packed(*found, true);
    if (found != members.begin()) {
        // The generated index contains one entry per distinct name. The raw name
        // immediately precedes its compressed form unless another suffix intervenes.
        const auto previous = found - 1;
        const auto prior = guest_name(previous->name);
        if (prior == name) return packed(*previous, false);
        if (prior > name) {
            if (const auto *raw = find_packed(members.first(previous - members.begin()), name))
                return packed(*raw, false);
        }
    }

    if (const auto root = disc::archive_member(compressed)) {
        if (root->ordinal >= archive_count) throw std::runtime_error("invalid mounted archive ordinal");
        return {ld32(archive_rows + 12 * root->ordinal), 0, true};
    }
    return {logical_name, 0, false};
}

void warm_source(std::uint32_t root_name) noexcept {
    try {
        const auto member = disc::archive_member(guest_name(root_name));
        using at1::archive_lookahead::Root;
        const auto current=member && member->ordinal<archive_count ? Root{member->ordinal,member->bytes} : Root{};
        const auto mount=disc::mount_revision();
        // Packed children share their root's queued or executing preparation.
        // Replacing that plan for every child only repeats cache lookups,
        // allocations and worker wakeups; demand validates any eventual reuse.
        if (mount==warm_mount && current==warm_current) return;
        const auto successors=warm_history.observe(mount,current);
        // Current demand takes priority, then at most two repeatedly
        // witnessed successors. No prediction creates another resource cache.
        std::vector<std::function<void()>> plan;
        std::size_t bytes=0;
        const auto append=[&](Root root) {
            if(!root || root.bytes>(4u<<20) || bytes+root.bytes>(8u<<20))return;
            if(auto job=disc::prepare_archive_warm({root.ordinal,root.bytes})) {
                bytes+=root.bytes;
                plan.push_back(std::move(job));
            }
        };
        append(current);
        for(auto root:successors)append(root);
        warm_worker.submit(std::move(plan));
        warm_mount=mount;
        warm_current=current;
    } catch (...) {} // the authoritative loader retains its original error path
}

// The field encounter owner can prepare the authenticated common battle
// pack before a particular enemy roster has even been selected.
void warm_battle_resources() noexcept {
    try {
        static std::uint64_t last_mount{};
        static auto next=std::chrono::steady_clock::time_point{};
        const auto mount=disc::mount_revision();
        const auto now=std::chrono::steady_clock::now();
        if(!mount || (mount==last_mount && now<next))return;
        last_mount=mount;next=now+std::chrono::seconds(2);
        const auto root=disc::archive_member(::at1::battle_materials::container);
        if(root && root->ordinal<archive_count && root->bytes && root->bytes<=(4u<<20))
            warm_worker.offer(disc::prepare_archive_warm(*root));
    } catch (...) {}
}

void lookup_packed(Cpu &cpu, std::span<const PackedMember> members, std::uint32_t name, std::uint32_t out) {
    const auto *member = find_packed(members, guest_name(name));
    if (member) st32(out, member->pack);
    cpu.r[2].d[0] = member ? member->row : 0u;
}

void lookup(Cpu &cpu) {
    const auto record = disc::archive_member(guest_name(cpu.r[4].w[0]));
    if (record && record->ordinal >= archive_count) throw std::runtime_error("invalid mounted archive ordinal");
    cpu.r[2].d[0] = record ? archive_rows + 12 * record->ordinal : 0u;
    cpu.pc = cpu.r[31].w[0];
}

void transfer(Cpu &cpu) {
    // At 0x102A70 the real cache allocator has supplied the destination.
    const auto end = cpu.r[19].w[0];
    const auto size = ld32(cpu.r[18].w[0]);
    const auto descriptor = cpu.r[17].w[0];
    const auto name = guest_name(cpu.r[20].w[0]);
    const auto member = disc::archive_member(name);
    if (!member || descriptor != archive_rows + 12 * member->ordinal || member->bytes != size ||
        !guest_span(end, size))
        throw std::runtime_error("invalid named archive cache allocation");

    wait();
    auto source = disc::prepare_archive_read(*member);
    // The guest cache index returned by 0x1054D0 is negative for standalone
    // allocations, which have no pending borrower to validate on completion.
    const auto slot = cpu.r[2].w[0];
    auto destination = live_borrow({*member, slot});
    if (slot < cache_count && (!destination || destination->address != end))
        throw std::runtime_error("named archive cache identity changed during allocation");
    if (cpu.r[21].d[0] && destination) {
        DriveRead drive;
        // 0x10222C selects the guest device. The direct path at 0x102B50
        // submits its whole range to 0x101FE0 before returning to the caller.
        if (!ld32(cpu.r[28].w[0] - 32464u)) {
            drive.phase = DevicePhase::direct;
            drive.submit(sectors(size));
        }
        start({*member, slot}, std::move(source), drive);
    } else {
        publish(destination.value_or(Borrow{0, end}), *read(source, size));
    }
    cpu.r[14].d[0] = end;
}

void service_device() {
    if (pending) pending->drive.service(sectors(pending->target.member.bytes));
}

bool busy() { return pending.has_value(); }
bool poll() { return finish(false); }
void wait() { finish(true); }

void reset() {
    pending.reset();
    worker.cancel_queued();
    warm_worker.cancel_queued();
    warm_history.interrupt();
    warm_mount=0;
    warm_current={};
}

void source_state(state::Stream &stream) {
    stream.tag("rpk-read");
    bool active = busy();
    stream.pod(active);
    if (!active) {
        if (stream.loading()) reset();
        return;
    }
    auto target = stream.saving() ? pending->target : CacheTarget{};
    stream.pod(target.member.ordinal);
    stream.pod(target.member.bytes);
    stream.pod(target.slot);
    auto drive = stream.saving() ? pending->drive : DriveRead{};
    drive.state(stream, sectors(target.member.bytes));
    if (stream.loading()) {
        reset();
        if (target.member.ordinal >= archive_count || !target.member.bytes || !live_borrow(target))
            throw std::runtime_error("invalid pending archive checkpoint");
        start(target, disc::prepare_archive_read(target.member), drive);
    }
}
}
