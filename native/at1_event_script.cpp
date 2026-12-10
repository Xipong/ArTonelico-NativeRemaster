#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "at1/event.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include <cstring>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace ps2 {
namespace {
namespace event = ::at1::event;
constexpr unsigned max_file = 1u << 20;
constexpr unsigned event_count = 976;
constexpr unsigned event_id_offset = 1440;
constexpr unsigned variable_offset = 23276;
constexpr unsigned width_address = 0x73abb0;
constexpr unsigned width_bytes = event::opcode_width_entries * 4;
constexpr unsigned campaign_link_return = 0x196104;
constexpr unsigned substitute_return = 0x19532c;
constexpr unsigned campaign_start_return = 0x196190;
static_assert(width_address + width_bytes <= kRamSize);

struct Range {
    std::uint32_t start;
    std::size_t length;
    bool valid() const {
        return !length || (start >= 0x100000 && start < kRamSize && length <= kRamSize - start);
    }
    bool overlaps(Range other) const {
        return length && other.length && start < other.start + other.length && other.start < start + length;
    }
};

std::span<const std::uint8_t> opcode_widths() {
    return {ram_access_range(width_address,width_bytes),width_bytes};
}

struct EventAsset {
    event::Script script;
    std::array<event::Program, 2> programs;
    disc::AssetBytes bytes;
};

// The phase-three power-plant refusal starts from the player's live position.
// Its relative jump can land inside the gear pillar. EVD 260 denies the same
// Q01 exit using the fixed upper stair at (27.5, 23.5), height 4.
void correct_hotaru_landing(disc::AssetBytes &bytes, event::Stream primary) {
    constexpr unsigned movement_word = 43;
    constexpr std::array relative{event::opcode_base + 0x84, std::uint32_t(-5), 15u, 20u,
                                  event::opcode_base + 0xac, 0u, 750u, 50u};
    if (primary.words < movement_word + relative.size()) return;
    const auto offset = primary.offset + movement_word * 4;
    if (std::memcmp(bytes->data() + offset, relative.data(), sizeof(relative)) != 0) return;

    auto corrected = std::make_shared<std::vector<std::uint8_t>>(*bytes);
    constexpr std::array absolute{270u, 230u, 40u, event::opcode_base + 0xb1};
    std::memcpy(corrected->data() + offset + 4, absolute.data(), sizeof(absolute));
    bytes = std::move(corrected);
}

// Only decoded immutable resources live here. An invocation's ID and guest
// pointers already live in its EE event context, including across nested events.
class EventCatalog {
public:
    const EventAsset *find(unsigned id) {
        const auto mount = disc::mount_revision();
        if (mount_ != mount) {
            events_ = {};
            mount_ = mount;
        }
        if (id >= events_.size()) return nullptr;
        auto &slot = events_[id];
        if (slot) return slot.get();

        auto bytes = disc::named_resource("Event/" + std::to_string(id) + ".evd", max_file);
        if (!bytes) return nullptr;
        auto script = event::parse(*bytes);
        if (script.dialogue.size() > 400)
            throw std::runtime_error("EVD exceeds dialogue record storage");
        if (id == 433) correct_hotaru_landing(bytes, script.streams[0]);
        const std::span<const std::uint8_t> source = *bytes;
        const auto decode_stream = [&](event::Stream stream) {
            return event::decode(source.subspan(stream.offset, std::size_t(stream.words) * 4), opcode_widths());
        };
        std::array programs{decode_stream(script.streams[0]), decode_stream(script.streams[1])};
        slot = std::make_unique<EventAsset>(EventAsset{std::move(script), std::move(programs), std::move(bytes)});
        return slot.get();
    }
private:
    std::uint64_t mount_{};
    std::array<std::unique_ptr<const EventAsset>, event_count> events_;
};

EventCatalog &event_catalog() {
    static EventCatalog catalog;
    return catalog;
}

struct GuestProgram {
    std::uint32_t context;
    std::uint32_t address;

    template<class Decode>
    auto read(Decode decode) const {
        // With no pending device write, use the same direct decoder as an
        // installed asset. Otherwise observe only each live word it reads.
        const auto length=kRamSize-address;
        if(!deferred_ram::pending.load(std::memory_order_relaxed))
            return decode(std::span<const std::uint8_t>{ram_access_range(address,length),length});
        return decode(event::WordSource{length/4,address,[](std::uint32_t base,std::uint32_t i) {
            return ld32(base+i*4);
        }});
    }
    Range range(std::uint32_t words) const { return {address, std::size_t(words) * 4}; }
};

GuestProgram guest_program(const Cpu &cpu, unsigned context_size) {
    const auto context = cpu.r[4].w[0];
    const auto address = cpu.r[5].w[0];
    if (context != cpu.r[4].d[0] || address != cpu.r[5].d[0] ||
        ((context | address) & 3) || !Range{context, context_size}.valid() ||
        !Range{address, 4}.valid() || ld32(context + 8) != address)
        throw std::runtime_error("invalid event program arguments");
    return {context, address};
}

const event::Program &campaign_program(GuestProgram guest, bool secondary = false) {
    if (!Range{guest.context, event_id_offset + 2}.valid())
        throw std::runtime_error("invalid campaign event context");
    const auto *asset = event_catalog().find(ld16(guest.context + event_id_offset));
    if (!asset) throw std::runtime_error("campaign event resource is missing");
    const unsigned channel = secondary ? 1u : 0u;
    const auto stream = asset->script.streams[channel];
    if (guest.address < stream.offset)
        throw std::runtime_error("invalid campaign event publication");
    const auto base = guest.address - stream.offset;
    if (!Range{base, asset->bytes->size()}.valid() || ld32(guest.address - 4) != stream.words ||
        ld32(guest.context + 8) != base + asset->script.streams[0].offset ||
        ld32(guest.context + 12) != base + asset->script.streams[1].offset)
        throw std::runtime_error("invalid campaign event publication");
    return asset->programs[channel];
}

void retire(Cpu &cpu, std::int32_t cost) {
    cpu.budget -= cost;
    const auto resume = cpu.r[31].w[0];
    // The guest scheduler still consumes this time. Publication of the private
    // event context is atomic and low budgets resume at the guest caller.
    const bool unwind = cpu.budget < 0 && preempt(cpu);
    cpu.pc = resume | (unwind ? kUnwind : 0u);
}
}

namespace at1_event {

void size(Cpu &c) {
    const auto id = c.r[4].d[0];
    const auto *asset = id < event_count ? event_catalog().find(static_cast<unsigned>(id)) : nullptr;
    c.r[2].d[0] = asset ? asset->bytes->size() : 0;
    c.pc = c.r[31].w[0];
}

bool load(Cpu &c) {
    const auto id = c.r[4].d[0];
    const Range frame{c.r[29].w[0],304}, descriptor{c.r[18].w[0],818};
    if (id >= event_count || !frame.valid() || !descriptor.valid() || descriptor.overlaps(frame) ||
        ((frame.start | descriptor.start | c.r[16].w[0]) & 3)) return false;
    const auto *asset = event_catalog().find(static_cast<unsigned>(id));
    if (!asset) return false;
    const auto &data = *asset->bytes;
    const auto &script = asset->script;
    const Range raw{c.r[16].w[0],data.size()};
    const Range records{ld32(descriptor.start+4),script.dialogue.size()*24};
    if (!raw.valid() || !records.valid() || (records.length && records.start % 4) ||
        raw.overlaps(frame) || raw.overlaps(descriptor) || records.overlaps(frame) ||
        records.overlaps(raw) || records.overlaps(descriptor)) return false;

    copy_to_ram(raw.start, data.data(), data.size());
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
    st32(descriptor.start+8, raw.start+script.streams[0].offset);
    st32(descriptor.start+12, raw.start+script.streams[1].offset);
    st16(descriptor.start+816, static_cast<std::uint16_t>(script.choices.size()));
    auto group_slot = descriptor.start+16;
    for (const auto &group : script.choices) {
        auto slot = group_slot;
        for (const auto offset : group) { st32(slot,raw.start+offset); slot+=4; }
        st32(slot,0);
        group_slot += 40;
    }
    static unsigned reports = 0;
    if (reports++ < 8)
        std::fprintf(stderr,"[at1-event] Event/%u.evd: %zu dialogues, %zu choice groups\n",
                     static_cast<unsigned>(id),script.dialogue.size(),script.choices.size());
    return true;
}

unsigned load_source(Cpu &c) {
    c.r[18].d[0] = c.r[5].d[0];
    c.r[16].d[0] = c.r[6].d[0];
    if (load(c)) return 0x196014;
    c.r[2].d[0] = 0;
    return 0x196018;
}
}

namespace at1_event_vm {

const event::Program &campaign_execution(std::uint32_t context, std::uint32_t address, bool secondary) {
    return campaign_program({context, address}, secondary);
}

bool embedded_execution(std::uint32_t address, event::Program &program) {
    if ((address & 3) || !Range{address, 4}.valid()) return false;
    auto decoded = GuestProgram{0,address}.read([](auto words) {return event::decode_embedded(words,opcode_widths());});
    if (!decoded) return false;
    program = std::move(*decoded);
    return true;
}

void link_labels(Cpu &cpu) {
    const auto guest = guest_program(cpu, 12);
    const bool campaign = cpu.r[31].w[0] == campaign_link_return;
    std::optional<event::LabelIndex> embedded;
    if (!campaign) embedded = guest.read([](auto words) {return event::index_labels(words,opcode_widths());});
    if (!campaign && !embedded) throw std::runtime_error("invalid embedded event labels");
    const auto &labels = campaign ? campaign_program(guest).labels : *embedded;
    publish_labels(guest.context, labels);
    cpu.r[2].d[0] = labels.words;
    const auto cost = labels.commands ? 371 + 16 * labels.commands + 5 * labels.definitions : 363;
    retire(cpu, static_cast<std::int32_t>(cost));
}

void substitute_variables(Cpu &cpu) {
    constexpr unsigned variable_bytes = event::variable_slots * 4;
    const auto guest = guest_program(cpu, variable_offset + variable_bytes);
    const Range frame{cpu.r[29].w[0], 24};
    // 0x1952ec saved its caller at SP+16. The campaign supplies a named
    // program here. Both embedded entry points supply an ELF or live stack span.
    const bool campaign = cpu.r[31].w[0] == substitute_return && frame.valid() &&
        ld32(frame.start + 16) == campaign_start_return;
    std::optional<event::VariableBindings> embedded;
    if (!campaign) embedded = guest.read([](auto words) {return event::bind_variables(words);});
    if (!campaign && !embedded) throw std::runtime_error("unterminated embedded event program");
    const auto &bindings = campaign ? campaign_program(guest).variables : *embedded;
    const Range variables{guest.context + variable_offset, variable_bytes};
    if (variables.overlaps(guest.range(bindings.words)))
        throw std::runtime_error("event variables overlap the command stream");

    for (const auto &use : bindings.uses)
        st32(guest.address + use.word * 4, ld32(variables.start + use.slot * 4));

    const auto cost = bindings.words == 1 ? 7 : 13 + 10 * (bindings.words - 1) + 5 * bindings.uses.size();
    retire(cpu, static_cast<std::int32_t>(cost));
}
}
}
