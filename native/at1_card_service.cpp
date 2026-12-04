#include "at1_card_service.hpp"
#include "iop/sio2.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1_card_service {
namespace {

namespace owner = iop::sio2;
using card::Status;
constexpr auto status_code(unsigned low) { return static_cast<std::int32_t>(0x81010000u | low); }
constexpr auto invalid = status_code(0x5b);
constexpr unsigned directory_stride = 56;
constexpr unsigned card_page_count = 16384;
constexpr std::uint32_t count_directory_entries = UINT32_MAX;

struct Job {
    Operation operation{};
    bool wait_callback{};
    std::array<char, 128> path{};
    std::uint32_t data{}, offset{}, length{}, count{};
    bool applied{}, ready{};
    std::int32_t result{};
};

struct Service {
    bool started{}, opened{}, detected{};
    Job pending;
    owner::CardWriteReceipt persistence;
};

Service service;

void finish(Cpu &cpu, std::int32_t result) {
    cpu.r[2].sd[0] = result;
    cpu.pc = cpu.r[31].w[0];
}

std::span<std::uint8_t> ram(std::uint32_t address, std::size_t length) {
    const auto offset = ram_address::offset(address);
    if (!address || offset >= kRamSize || length > kRamSize - offset) return {};
    return {PS2_RAM + offset, length};
}

bool valid_buffer(std::uint32_t address, std::size_t bytes) {
    return bytes == 0 || !ram(address, bytes).empty();
}

bool take_path(Job &job, std::uint32_t address) {
    const auto offset = ram_address::offset(address);
    if (!address || offset >= kRamSize) return false;
    const auto size = std::min<std::size_t>(job.path.size(), kRamSize - offset);
    const auto *start = reinterpret_cast<const char *>(PS2_RAM + offset);
    const auto *end = std::find(start, start + size, '\0');
    if (end == start || end == start + size) return false;
    std::copy(start, end, job.path.begin());
    return true;
}

std::int32_t code(Status status) {
    switch (status) {
    case Status::ok: return 0;
    case Status::absent: return status_code(0x13);
    case Status::unformatted: return status_code(0x2f);
    case Status::corrupt: return status_code(0x14);
    case Status::missing: return status_code(0x02);
    case Status::exists: return status_code(0x11);
    case Status::denied: return status_code(0x0d);
    case Status::full: return status_code(0x1c);
    case Status::range: return status_code(0x16);
    }
    return invalid;
}

void publish_entry(std::uint32_t address, const card::Entry &entry) {
    const auto physical = ram_address::offset(address);
    copy_to_ram(physical, entry.created.data(), entry.created.size());
    copy_to_ram(physical + 8, entry.modified.data(), entry.modified.size());
    st32(physical + 16, entry.length);
    st16(physical + 20, entry.mode);
    const auto bytes = std::min<std::size_t>(entry.name.size() + 1, 32);
    copy_to_ram(physical + 24, entry.name.c_str(), bytes);
}

std::int32_t transfer(const Job &job) {
    const auto path = std::string_view(job.path.data());
    const auto physical = ram_address::offset(job.data);
    const std::size_t length = job.length != 0 || job.operation == Operation::write
        ? job.length : kRamSize - physical;
    if (!valid_buffer(job.data, length)) return invalid;
    auto buffer = ram(job.data, length);
    if (job.operation == Operation::write) {
        const auto result = owner::write_card_data(path, job.offset, buffer);
        return result.status == Status::ok ? static_cast<std::int32_t>(result.count) : code(result.status);
    }
    const auto result = owner::read_card_data(path, job.offset, buffer);
    if (result.status != Status::ok) return code(result.status);
    if (result.count) scene_registry_revision::written(physical, static_cast<unsigned>(result.count));
    return static_cast<std::int32_t>(result.count);
}

std::int32_t complete(const Job &job) {
    const std::string_view path(job.path.data());
    switch (job.operation) {
    case Operation::info: {
        const auto result = owner::card_capacity();
        const auto at = ram_address::offset(job.data);
        const bool present = result.status != Status::absent;
        const bool formatted = result.status == Status::ok;
        st32(at, present ? 2 : 0);
        st32(at + 4, formatted);
        st32(at + 8, static_cast<std::uint32_t>(result.count));
        if (!formatted) return code(result.status);
        return std::exchange(service.detected, true) ? 0 : status_code(0x9003);
    }
    case Operation::format:
    case Operation::unformat:
        return code(owner::format_card(job.operation == Operation::format));
    case Operation::create:
        return code(owner::create_card_file(path));
    case Operation::erase:
        return code(owner::delete_card_entry(path));
    case Operation::mkdir:
        return code(owner::create_card_directory(path));
    case Operation::set_mode: {
        const auto result = owner::set_card_directory_mode(path, static_cast<std::uint16_t>(job.offset));
        return result == Status::denied ? status_code(0x14) : code(result);
    }
    case Operation::stat: {
        card::Entry entry;
        const auto result = owner::stat_card_file(path, entry);
        if (result == Status::ok) publish_entry(job.data, entry);
        return code(result);
    }
    case Operation::list: {
        if (job.length == count_directory_entries) {
            const auto result = owner::count_card_files(path, job.offset);
            if (result.status != Status::ok) return code(result.status);
            if (job.count) st32(ram_address::offset(job.count), static_cast<std::uint32_t>(result.count));
            return 0;
        }
        std::vector<card::Entry> entries(job.length);
        const auto result = owner::list_card_files(path, job.offset, entries);
        if (result.status != Status::ok) return code(result.status);
        for (unsigned index = 0; index < result.count; ++index)
            publish_entry(job.data + index * directory_stride, entries[index]);
        if (job.count) st32(ram_address::offset(job.count), static_cast<std::uint32_t>(result.count));
        return 0;
    }
    case Operation::read:
    case Operation::write:
        return transfer(job);
    case Operation::idle:
        return -1;
    }
    return invalid;
}

bool mutates_card(Operation operation) {
    switch(operation) {
    case Operation::format:case Operation::unformat:case Operation::create:
    case Operation::erase:case Operation::mkdir:case Operation::set_mode:case Operation::write:
        return true;
    default:return false;
    }
}

bool settle_persistence(Job &job,owner::CardWriteReceipt &receipt,bool wait) {
    if(job.ready)return true;
    switch(owner::poll_card_persistence(receipt,wait)) {
    case owner::CardPersistence::pending:return false;
    case owner::CardPersistence::saved:break;
    case owner::CardPersistence::failed:job.result=status_code(0x05);break; // I/O error
    }
    job.ready=true;
    return true;
}

bool decode(Cpu &cpu, Job &job) {
    switch (job.operation) {
    case Operation::format:
    case Operation::unformat:
        return true;
    case Operation::info:
        job.data = cpu.r[5].w[0];
        return valid_buffer(job.data, 12);
    case Operation::idle:
        return false;
    default:
        if (!take_path(job, cpu.r[5].w[0])) return false;
        break;
    }
    switch (job.operation) {
    case Operation::list:
        job.offset = cpu.r[6].w[0];
        job.length = cpu.r[7].w[0];
        job.data = cpu.r[8].w[0];
        job.count = cpu.r[9].w[0];
        return true;
    case Operation::stat:
        job.data = cpu.r[6].w[0];
        return valid_buffer(job.data, directory_stride);
    case Operation::set_mode:
        job.offset = cpu.r[6].w[0] & 0xffff;
        return true;
    case Operation::read:
    case Operation::write:
        job.data = cpu.r[6].w[0];
        job.offset = cpu.r[7].w[0];
        job.length = cpu.r[8].w[0];
        return valid_buffer(job.data, job.length);
    default:
        return true;
    }
}

bool known_operation(Operation operation) {
    switch (operation) {
    case Operation::idle:
    case Operation::info:
    case Operation::format:
    case Operation::unformat:
    case Operation::create:
    case Operation::erase:
    case Operation::list:
    case Operation::mkdir:
    case Operation::set_mode:
    case Operation::stat:
    case Operation::read:
    case Operation::write: return true;
    }
    return false;
}

bool request_buffers_valid(const Job &job) {
    switch (job.operation) {
    case Operation::info: return valid_buffer(job.data, 12);
    case Operation::stat: return valid_buffer(job.data, directory_stride);
    case Operation::list:
        // Gust's existence check passes signed -1 and only consumes the
        // count. Its temporary directory entry has room for a single record.
        return (!job.count || valid_buffer(job.count, 4)) &&
               (job.length == count_directory_entries ||
                (job.length <= card_page_count && valid_buffer(job.data, job.length * directory_stride)));
    case Operation::read:
    case Operation::write: return valid_buffer(job.data, job.length);
    default: return true;
    }
}

}

void start(Cpu &cpu) {
    service.started = true;
    finish(cpu, 0);
}

void reset() { service = {}; }

void open(Cpu &cpu) {
    if (!service.started) {
        finish(cpu, status_code(0x8001));
        return;
    }
    service.opened = true;
    finish(cpu, 0);
}

void close(Cpu &cpu) {
    service.opened = false;
    service.pending = {};
    service.persistence={};
    finish(cpu, 0);
}

void stop(Cpu &cpu) {
    reset();
    finish(cpu, 0);
}

void submit(Cpu &cpu, Operation operation) {
    if (!service.opened || cpu.r[4].w[0] != 0) {
        finish(cpu, status_code(0x8002));
        return;
    }
    if (service.pending.operation != Operation::idle) {
        finish(cpu, status_code(0x8003));
        return;
    }
    Job job;
    job.operation = operation;
    // The game publishes the waiting screen through this registered callback.
    // Let it run once before releasing this completion, with no device polling.
    const auto hook = ram_address::offset(cpu.r[28].w[0] - 17264u);
    job.wait_callback = hook < kRamSize - 3 && ld32(hook) != 0;
    if (!decode(cpu, job) || !request_buffers_valid(job)) {
        finish(cpu, invalid);
        return;
    }
    service.pending = std::move(job);
    finish(cpu, 0);
}

void poll(Cpu &cpu) {
    auto &pending = service.pending;
    if (pending.operation == Operation::idle) {
        finish(cpu, -1);
        return;
    }
    const auto command = cpu.r[5].w[0], result = cpu.r[6].w[0];
    if (command && valid_buffer(command, 4))
        st32(ram_address::offset(command), static_cast<std::uint32_t>(pending.operation));
    if (std::exchange(pending.wait_callback, false) && cpu.r[4].w[0] != 0) {
        finish(cpu, 0);
        return;
    }
    // Execute each mutation exactly once. A successful RAM mutation is
    // not yet a successful game save; wait for its writer receipt, including
    // failures such as a full disk or refused atomic replacement.
    if(!pending.applied) {
        pending.result=complete(pending);
        pending.applied=true;
        pending.ready=pending.result<0 || !mutates_card(pending.operation);
    }
    if(!settle_persistence(pending,service.persistence,cpu.r[4].w[0]==0)) {
        finish(cpu,0);
        return;
    }
    const auto status=pending.result;
    pending={};
    service.persistence={};
    if (result && valid_buffer(result, 4)) st32(ram_address::offset(result), static_cast<std::uint32_t>(status));
    finish(cpu, 1);
}

void omit_module(Cpu &cpu) {
    st32(0xa7d440u + 4 * 4, UINT32_MAX);
    finish(cpu, 0);
}

void state(ps2::state::Stream &stream) {
    // Checkpoints do not contain the external card image. Resolve an
    // already-applied operation before saving its result, never replay it.
    if(stream.saving() && service.pending.applied && !service.pending.ready)
        (void)settle_persistence(service.pending,service.persistence,true);
    Service stored = service;
    stream.tag("at1-card");
    stream.pod(stored.started);
    stream.pod(stored.opened);
    stream.pod(stored.detected);
    auto &job = stored.pending;
    stream.pod(job.operation);
    stream.pod(job.wait_callback);
    stream.pod(job.path);
    stream.pod(job.data);
    stream.pod(job.offset);
    stream.pod(job.length);
    stream.pod(job.count);
    stream.pod(job.applied);
    stream.pod(job.ready);
    stream.pod(job.result);
    if (!stream.loading()) return;
    stored.persistence={};
    if (!known_operation(job.operation) || job.path.back() || !request_buffers_valid(job) ||
        (stored.opened && !stored.started) || (job.operation != Operation::idle && !stored.opened) ||
        (job.operation == Operation::idle && job.wait_callback) ||
        (job.applied && (!job.ready || job.wait_callback || !mutates_card(job.operation))) ||
        (!job.applied && (job.ready || job.result)))
        throw std::runtime_error("invalid game card checkpoint");
    service = stored;
}

}
