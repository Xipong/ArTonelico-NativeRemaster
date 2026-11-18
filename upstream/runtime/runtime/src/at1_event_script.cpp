#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "at1/event.hpp"
#include <cstring>
#include <stdexcept>
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include <charconv>
#include <cstdio>
#include <string>

namespace ps2::at1_event {
namespace {
constexpr unsigned max_file = 1u << 20;
struct Range {
    std::uint32_t start;
    std::size_t length;
    bool valid() const { return !length || (start >= 0x100000 && start < kRamSize && length <= kRamSize-start); }
    bool overlaps(Range other) const {
        return length && other.length && start < other.start+other.length && other.start < start+length;
    }
};
}

bool size(Cpu &c) {
    const auto id = c.r[4].d[0];
    if (g_watch_on || id >= 976) return false;
    const auto bytes = disc::named_resource("Event/" + std::to_string(id) + ".evd", max_file, nullptr);
    if (!bytes) return false;
    c.r[2].d[0] = bytes;
    c.pc = c.r[31].w[0];
    return true;
}

bool load(Cpu &c) {
    const Range frame{c.r[29].w[0],304}, descriptor{c.r[18].w[0],818};
    if (g_watch_on || !frame.valid() || !descriptor.valid() || descriptor.overlaps(frame) ||
        ((frame.start | descriptor.start | c.r[16].w[0]) & 3)) return false;
    // The original formatter has completed and both caller-owned destinations
    // are live. Only canonical paths from the mounted resource roster can open.
    const char *name = reinterpret_cast<const char *>(PS2_RAM + frame.start);
    const auto *end = static_cast<const char *>(std::memchr(name, 0, 32));
    if (!end) return false;
    const std::string_view path(name, end-name);
    if (!path.starts_with("Event/") || !path.ends_with(".evd") || path.size() <= 10) return false;
    const auto number = path.substr(6, path.size()-10);
    unsigned id = 0;
    auto [stop, error] = std::from_chars(number.data(), number.data()+number.size(), id);
    if (error != std::errc{} || stop != number.data()+number.size() || id >= 976) return false;
    std::vector<std::uint8_t> data;
    if (!disc::named_resource(path, max_file, &data)) return false;

    auto script = ::at1::event::parse(data);
    // The retail event context reserves 400 dialogue records starting at +23344.
    // Check every destination before publishing a new descriptor.
    if (script.dialogue.size() > 400) throw std::runtime_error("EVD exceeds dialogue record storage");
    const Range raw{c.r[16].w[0],data.size()};
    const Range records{ld32(descriptor.start+4),script.dialogue.size()*24};
    if (!raw.valid() || !records.valid() || (records.length && records.start % 4) ||
        raw.overlaps(frame) || raw.overlaps(descriptor) || records.overlaps(frame) ||
        records.overlaps(raw) || records.overlaps(descriptor)) return false;

    scene_registry_revision::written(raw.start, static_cast<unsigned>(raw.length));
    std::memcpy(PS2_RAM+raw.start, data.data(), data.size());
    st32(descriptor.start, static_cast<std::uint32_t>(script.dialogue.size()));
    auto record = records.start;
    for (const auto &line : script.dialogue) {
        const auto &m = line.metadata;
        st16(record, static_cast<std::uint16_t>(m[0]));
        st32(record+4,m[1]); st32(record+8,m[2]); st32(record+12,m[3]);
        st16(record+16,static_cast<std::uint16_t>(m[4]));
        st8(record+18,static_cast<std::uint8_t>(m[4] >> 16));
        st32(record+20,raw.start+line.text);
        record += 24;
    }
    st32(descriptor.start+8, raw.start+script.streams[0]);
    st32(descriptor.start+12, raw.start+script.streams[1]);
    st16(descriptor.start+816, static_cast<std::uint16_t>(script.choices.size()));
    auto group_slot = descriptor.start+16;
    for (const auto &group : script.choices) {
        auto slot = group_slot;
        for (const auto offset : group) { st32(slot,raw.start+offset); slot+=4; }
        st32(slot,0);
        group_slot += 40;
    }
    st32(frame.start+256, static_cast<std::uint32_t>(script.choices.size()));
    static unsigned reports = 0;
    if (reports++ < 8)
        std::fprintf(stderr,"[at1-event] loaded %.*s directly: %zu dialogues, %zu choice groups\n",
                     int(path.size()),path.data(),script.dialogue.size(),script.choices.size());
    return true;
}
}

namespace ps2::at1_event_vm {

bool link_labels(Cpu &cpu) {
    namespace event = ::at1::event;
    static_assert(detail::end == event::stream_end);
    constexpr unsigned label_offset = 1184, widths = 0x73abb0;
    constexpr unsigned label_bytes = event::label_slots * 4;
    constexpr unsigned width_bytes = event::opcode_width_entries * 4;
    static_assert(widths + width_bytes <= kRamSize);
    if (cpu.budget < event::minimum_label_budget || g_watch_on ||
        ld32(0x195040) != 0x0000102du)
        return false;
    const auto stream = detail::primary_stream(cpu, label_offset, label_bytes);
    if (!stream.count)
        return false;

    const auto table = cpu.r[4].w[0] + label_offset;
    // The retail prologue clears these slots before reading the widths.
    // Leave an overlapping table to the original routine.
    if (table < widths + width_bytes && widths < table + label_bytes)
        return false;
    const auto result = event::index_labels({PS2_RAM + stream.address, std::size_t(stream.count) * 4},
                                            {PS2_RAM + widths, width_bytes},
                                            static_cast<std::uint32_t>(cpu.budget));
    if (!result)
        return false;

    for (unsigned i = 0; i < result->entries.size(); ++i)
        st32(table + i * 4, result->entries[i]);

    const auto index = result->terminator_word;
    if (index) {
        cpu.r[10].d[0] = widths;
        cpu.r[11].d[0] = event::label_opcode;
        cpu.r[12].sd[0] = -2147479552LL;
        cpu.r[13].d[0] = event::stream_end;
        cpu.r[14].d[0] = stream.address + result->last_opcode_word * 4;
        cpu.r[15].d[0] = index * 4;
    } else {
        cpu.r[13].sd[0] = -1;
        cpu.r[14].d[0] = event::stream_end;
        cpu.r[15].d[0] = 0x740000;
    }
    cpu.r[2].d[0] = index + 1;
    cpu.budget -= static_cast<std::int32_t>(result->instruction_cost);
    cpu.pc = cpu.r[31].w[0];
    return true;
}
}
